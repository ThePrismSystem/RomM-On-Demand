#include "shared_launch.hpp"
#include <algorithm>
#include <utility>
namespace romm {
using Json = BlockCache::Json;
SharedLaunch::SharedLaunch(BlockCache& cache, RomMApi& api, double share_after, std::size_t limit,
                           Ready ready)
    : cache_(cache), api_(api), share_after_(share_after), limit_(limit),
      ready_(std::move(ready)) {}
SharedLaunch::~SharedLaunch() {
    end();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable())
        thread_.join();
}
void SharedLaunch::begin(const Json& game, std::size_t files) {
    end();
    std::lock_guard<std::mutex> lock(mutex_);
    session_ = std::make_shared<Session>();
    session_->game = game.at("file_id").get<std::uint64_t>();
    session_->rom = game.at("rom_id").get<std::uint64_t>();
    session_->files = files;
    if (!thread_.joinable())
        thread_ = std::thread([this] { run(); });
    cv_.notify_all();
}
void SharedLaunch::opened(const Json& file) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!session_ || file.at("rom_id") != session_->rom ||
        !session_->open.insert(file.at("file_id").get<std::uint64_t>()).second)
        return;
    session_->added.push_back(file);
    cv_.notify_all();
}
void SharedLaunch::read(std::uint64_t file, std::uint64_t offset, std::size_t size) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!session_ || session_->full || share_after_.count() <= 0 || !size)
        return;
    auto& s = *session_;
    bool wake = false;
    if (!s.due) {
        s.due = Clock::now() + std::chrono::duration_cast<Clock::duration>(share_after_);
        wake = true;
    }
    bool fresh = false;
    for (auto u = offset / SharedOrder::smallest_unit;
         u <= (offset + size - 1) / SharedOrder::smallest_unit; ++u)
        fresh |= s.units.insert({file, u}).second;
    if (fresh) {
        if (!s.reads.empty() && s.reads.back().file == file &&
            s.reads.back().offset + s.reads.back().size == offset)
            s.reads.back().size += size;
        else
            s.reads.push_back({file, offset, size});
        for (auto b = offset / cache_.block_size; b <= (offset + size - 1) / cache_.block_size; ++b)
            s.blocks.insert({file, b});
        if (s.blocks.size() >= limit_)
            wake = s.full = true;
    }
    if (wake)
        cv_.notify_all();
}
void SharedLaunch::end() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!session_)
        return;
    session_->stop = true;
    session_.reset();
    cv_.notify_all();
}
void SharedLaunch::run() {
    std::shared_ptr<Session> last;
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [&] { return closed_ || (session_ && session_ != last); });
            if (closed_)
                return;
            last = session_;
        }
        try {
            play(*last);
        } catch (const std::exception&) {
            // The game only starts more slowly.
        }
    }
}
void SharedLaunch::play(Session& s) {
    const auto notes = api_.get_notes(s.rom, SharedOrder::tag, [&] { return s.stop.load(); });
    std::vector<SharedOrder::Order> orders;
    for (const auto& note : notes)
        if (auto content = note.find("content"); content != note.end() && content->is_string())
            if (auto order = SharedOrder::parse(content->get<std::string>()))
                orders.push_back(std::move(*order));
    SharedOrder::Found found;
    std::vector<Json> files;
    bool sharing = share_after_.count() > 0;
    for (;;) {
        std::vector<Json> added;
        std::vector<SharedOrder::Reading> reads;
        bool due;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            for (;;) {
                due = sharing && s.due && (s.full || Clock::now() >= *s.due);
                // Without an order, the parts of the files only matter for one to share.
                if (s.stop || due || (!orders.empty() && !s.added.empty()))
                    break;
                if (sharing && s.due)
                    cv_.wait_until(lock, *s.due);
                else
                    cv_.wait(lock);
            }
            if (s.stop)
                return;
            added = std::exchange(s.added, {});
            if (due)
                reads = s.reads;
        }
        for (auto& file : added) {
            found[file.at("file_id").get<std::uint64_t>()] = parts(file, s.stop);
            files.push_back(std::move(file));
        }
        if (!added.empty())
            if (const auto* order = SharedOrder::choose(orders, found, s.files))
                ready_(s.game, files,
                       SharedOrder::blocks(*order, found, cache_.block_size, limit_), s.stop);
        if (due) {
            sharing = false;
            share(s, reads, found, notes);
        }
    }
}
std::vector<SharedOrder::Part> SharedLaunch::parts(const Json& file, const std::atomic_bool& stop) {
    return SharedOrder::parts(file, [&](std::uint64_t offset, std::size_t size) {
        BlockCache::Bytes out;
        while (out.size() < size) {
            const auto at = offset + out.size(), block = at / cache_.block_size;
            if (at >= file.at("size_bytes").get<std::uint64_t>())
                break;
            // In the background, as the game doesn't wait for it.
            const auto data = cache_.fetch_run(file, block, block, true, &stop);
            const auto from = static_cast<std::size_t>(at % cache_.block_size);
            if (from >= data->size())
                break;
            const auto count = std::min(size - out.size(), data->size() - from);
            const auto first = data->begin() + static_cast<std::ptrdiff_t>(from);
            out.insert(out.end(), first, first + static_cast<std::ptrdiff_t>(count));
        }
        return out;
    });
}
void SharedLaunch::share(const Session& s, const std::vector<SharedOrder::Reading>& reads,
                         const SharedOrder::Found& found, const Json& notes) {
    const auto content = SharedOrder::write(reads, found);
    const auto written = SharedOrder::parse(content);
    if (!written)
        return;
    std::set<std::uint64_t> files;
    for (const auto& r : reads)
        if (auto f = found.find(r.file); f != found.end() && !f->second.empty())
            files.insert(r.file);
    for (const auto& note : notes)
        if (const auto order = SharedOrder::parse(note.value("content", std::string()));
            order && SharedOrder::covers(*order, found, files))
            return;
    // One note for each number of files. A new update replaces the order with the last one.
    const auto count = written->files.size();
    const auto title = "Read order (" + std::to_string(count) + (count == 1 ? " file)" : " files)");
    std::optional<std::uint64_t> id;
    for (const auto& note : notes)
        if (note.value("title", "") == title && note.value("username", "") == api_.username())
            id = note.at("id").get<std::uint64_t>();
    try {
        api_.save_note(s.rom, id,
                       {{"title", title}, {"content", content}, {"is_public", false},
                        {"tags", Json::array({SharedOrder::tag})}},
                       [&] { return s.stop.load(); });
    } catch (const HttpError&) {
        // At the next start again.
    }
}
} // namespace romm
