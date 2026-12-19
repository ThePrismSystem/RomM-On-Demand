#include "disk_cache.hpp"
#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
namespace romm {
namespace fs = std::filesystem;
namespace {
constexpr std::uint64_t fnv_prime = 1099511628211ULL;
std::string hex64(std::uint64_t v) {
    char out[17];
    std::snprintf(out, sizeof out, "%016" PRIx64, v);
    return out;
}
std::uint64_t fnv1a(const std::string& s) {
    std::uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : s)
        h = (h ^ c) * fnv_prime;
    return h;
}
// Finds blocks that were damaged, half written before a power loss, or stored for another tag.
std::uint64_t checksum(const std::string& tag, const unsigned char* data, std::size_t size) {
    auto h = fnv1a(tag);
    for (; size >= 8; data += 8, size -= 8) {
        std::uint64_t word;
        std::memcpy(&word, data, 8);
        h = (h ^ word) * fnv_prime;
        h ^= h >> 32;
    }
    for (; size; ++data, --size)
        h = (h ^ *data) * fnv_prime;
    return h;
}
std::string directory_name(const DiskCache::Json& file, const std::string& server,
                           std::size_t block) {
    auto text = [&](const char* key) {
        auto i = file.find(key);
        return i != file.end() && i->is_string() ? i->get<std::string>() : std::string();
    };
    // The server file's modification time first: updated_at also changes when RomM merely
    // rewrites the catalog row, for example during a library rescan.
    auto modified = text("last_modified");
    if (modified.empty())
        modified = text("updated_at");
    const std::string separator(1, '\0');
    return "f" + std::to_string(file.at("file_id").get<std::uint64_t>()) + "-s" +
           std::to_string(file.at("size_bytes").get<std::uint64_t>()) + "-b" +
           std::to_string(block) + "-t" +
           hex64(fnv1a(server + separator + text("full_path") + separator + text("md5_hash") +
                       separator + modified));
}
// Splits a directory name back into file id, size and block size.
bool parse_name(const std::string& name, std::uint64_t& id, std::uint64_t& size,
                std::uint64_t& block) {
    unsigned long long i = 0, s = 0, b = 0;
    char t[17] = {};
    if (std::sscanf(name.c_str(), "f%llu-s%llu-b%llu-t%16[0-9a-f]", &i, &s, &b, t) != 4)
        return false;
    id = i;
    size = s;
    block = b;
    return name == "f" + std::to_string(i) + "-s" + std::to_string(s) + "-b" + std::to_string(b) +
                       "-t" + t &&
           std::string(t).size() == 16;
}
bool parse_block(const fs::path& path, std::uint64_t& block) {
    if (path.extension() != ".blk")
        return false;
    auto stem = path.stem().string();
    if (stem.empty() || !std::all_of(stem.begin(), stem.end(), [](char c) { return c >= '0' && c <= '9'; }))
        return false;
    try {
        block = std::stoull(stem);
    } catch (...) {
        return false;
    }
    return std::to_string(block) == stem;
}
// Calls f for each entry of a directory until it returns false. An error ends the listing.
template <class F> void each_entry(const fs::path& dir, F f) {
    std::error_code ec;
    for (fs::directory_iterator i(dir, ec), end; !ec && i != end; i.increment(ec))
        if (!f(*i))
            return;
}
bool gone(const fs::path& path) {
    std::error_code ec;
    return fs::symlink_status(path, ec).type() == fs::file_type::not_found;
}
bool write_file(const fs::path& path, const void* data, std::size_t size, const void* end = nullptr,
                std::size_t end_size = 0) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    if (end)
        out.write(static_cast<const char*>(end), static_cast<std::streamsize>(end_size));
    out.close();
    return static_cast<bool>(out);
}
} // namespace
DiskCache::DiskCache(fs::path directory, std::uint64_t max, std::size_t block, FreeSpace free_space,
                     std::uint64_t reserve, std::size_t max_pending, Trace* trace)
    : max_bytes(max), root_(std::move(directory) / folder), block_size_(block),
      free_space_(std::move(free_space)), reserve_(reserve), max_pending_(max_pending),
      trace_(trace) {
    if (!block)
        throw std::invalid_argument("Invalid storage cache block size");
    if (!free_space_)
        free_space_ = [](const fs::path& p) {
            std::error_code ec;
            auto info = fs::space(p, ec);
            return ec ? std::numeric_limits<std::uint64_t>::max() : static_cast<std::uint64_t>(info.available);
        };
    std::error_code ec;
    fs::create_directories(root_, ec);
    if (!ec && fs::is_directory(root_, ec)) {
        auto probe = root_ / ".probe";
        usable_ = write_file(probe, "x", 1);
        fs::remove(probe, ec);
    }
    if (!usable_) {
        indexed_ = true;
        return;
    }
    free_ = free_space_(root_);
    writer_ = std::thread([this] { run(); });
}
DiskCache::~DiskCache() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
    }
    cv_.notify_all();
    if (writer_.joinable())
        writer_.join();
}
bool DiskCache::usable() const {
    return usable_;
}
std::uint64_t DiskCache::capacity() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!usable_ || failing_)
        return 0;
    if (free_ < reserve_)
        return total_ - std::min(total_, reserve_ - free_);
    return std::min(max_bytes, total_ + std::min(max_bytes, free_ - reserve_));
}
fs::path DiskCache::block_path(const std::string& dir, std::uint64_t block) const {
    return root_ / dir / (std::to_string(block) + ".blk");
}
std::uint64_t DiskCache::expected_size(std::uint64_t file_size, std::uint64_t block) const {
    auto start = block * block_size_;
    if (start / block_size_ != block)
        return 0;
    return start >= file_size ? 0 : std::min<std::uint64_t>(block_size_, file_size - start);
}
void DiskCache::add_locked(Key key, std::uint64_t size) {
    entries_[key] = {size, lru_.insert(lru_.end(), key)};
    total_ += size;
}
void DiskCache::drop_locked(Key key) {
    auto e = entries_.find(key);
    if (e == entries_.end())
        return;
    total_ -= e->second.size;
    lru_.erase(e->second.lru);
    entries_.erase(e);
}
std::vector<fs::path> DiskCache::evict_locked(std::uint64_t bytes) {
    std::vector<fs::path> victims;
    const auto until = total_ - std::min(total_, bytes);
    while (total_ > until) {
        const auto key = lru_.front();
        victims.push_back(block_path(stored_.at(key.first), key.second));
        drop_locked(key);
    }
    return victims;
}
template <class F> void DiskCache::drop_queued_locked(F matches) {
    queue_.erase(std::remove_if(queue_.begin(), queue_.end(),
                                [&](const Job& j) {
                                    if (!matches(j.id))
                                        return false;
                                    pending_ -= j.data.size();
                                    return true;
                                }),
                 queue_.end());
    if (storing_ && matches(*storing_))
        storing_.reset();
}
bool DiskCache::trash_locked(const std::string& name) {
    const auto from = root_ / name;
    if (gone(from))
        return true;
    std::error_code ec;
    fs::path to;
    do
        to = root_ / ("trash-" + std::to_string(++trashed_));
    while (fs::exists(fs::symlink_status(to, ec)));
    fs::rename(from, to, ec);
    if (!ec) {
        trash_.push_back(std::move(to));
        return true;
    }
    // Windows doesn't rename a directory while a file in it is open.
    fs::remove_all(from, ec);
    return gone(from);
}
void DiskCache::forget_locked(std::uint64_t id) {
    if (!indexed_)
        forgotten_.insert(id);
    for (auto i = entries_.lower_bound({id, 0}); i != entries_.end() && i->first.first == id;)
        drop_locked((i++)->first);
    drop_queued_locked([&](std::uint64_t queued) { return queued == id; });
    if (auto s = stored_.find(id); s != stored_.end()) {
        trash_locked(s->second);
        stored_.erase(s);
    }
    if (auto a = attached_.find(id); a != attached_.end())
        trash_locked(a->second.dir);
    cv_.notify_all();
}
void DiskCache::attach(const Json& file, const std::string& server) {
    if (!usable_)
        return;
    const auto id = file.at("file_id").get<std::uint64_t>();
    const auto name = directory_name(file, server, block_size_);
    auto attached_locked = [&] {
        auto a = attached_.find(id);
        return a != attached_.end() && a->second.dir == name;
    };
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (attached_locked())
            return;
    }
    std::ifstream in(root_ / name / "etag", std::ios::binary);
    std::string tag((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::lock_guard<std::mutex> lock(mutex_);
    if (attached_locked())
        return;
    auto s = stored_.find(id);
    if (attached_.count(id) || (s != stored_.end() && s->second != name))
        forget_locked(id);
    attached_[id] = {name, file.at("size_bytes").get<std::uint64_t>(),
                     tag.empty() ? std::nullopt : std::make_optional(std::move(tag))};
}
bool DiskCache::contains(std::uint64_t id, std::uint64_t block) {
    fs::path path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto a = attached_.find(id);
        if (a == attached_.end() || !a->second.tag)
            return false;
        if (indexed_)
            return entries_.count({id, block}) != 0;
        path = block_path(a->second.dir, block);
    }
    return !gone(path);
}
std::optional<DiskCache::Block> DiskCache::read(std::uint64_t id, std::uint64_t block) {
    const Key key{id, block};
    fs::path path;
    std::string tag;
    std::size_t size = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto a = attached_.find(id);
        auto e = entries_.find(key);
        if (a == attached_.end() || !a->second.tag || (indexed_ && e == entries_.end()))
            return std::nullopt;
        size = static_cast<std::size_t>(expected_size(a->second.size, block));
        if (!size)
            return std::nullopt;
        if (e != entries_.end())
            lru_.splice(lru_.end(), lru_, e->second.lru);
        path = block_path(a->second.dir, block);
        tag = *a->second.tag;
    }
    std::ifstream in(path, std::ios::binary);
    const bool found = in.is_open();
    Bytes data(size + checksum_bytes);
    in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    const bool complete = in && in.peek() == std::ifstream::traits_type::eof();
    in.close();
    std::error_code ec;
    if (complete) {
        std::uint64_t sum;
        std::memcpy(&sum, data.data() + size, checksum_bytes);
        if (sum == checksum(tag, data.data(), size)) {
            fs::last_write_time(path, fs::file_time_type::clock::now(), ec);
            data.resize(size);
            return Block{std::move(data), std::move(tag)};
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto& file = attached_.at(id);
    if (file.tag == tag && block_path(file.dir, block) == path) {
        drop_locked(key);
        if (found)
            fs::remove(path, ec);
    }
    return std::nullopt;
}
void DiskCache::write(std::uint64_t id, std::uint64_t block, Bytes data, const std::string& tag,
                      bool wait) {
    std::unique_lock<std::mutex> lock(mutex_);
    auto accepted = [&] {
        auto a = attached_.find(id);
        return usable_ && !closed_ && a != attached_.end() && !data.empty() &&
               data.size() == expected_size(a->second.size, block);
    };
    auto fits = [&] { return !pending_ || pending_ + data.size() <= max_pending_; };
    if (!accepted() || (!wait && !fits()))
        return;
    cv_.wait(lock, [&] { return !accepted() || fits(); });
    if (!accepted())
        return;
    auto& file = attached_.at(id);
    if (file.tag != tag) {
        forget_locked(id);
        file.tag = tag;
    }
    pending_ += data.size();
    queue_.push_back({id, block, std::move(data)});
    cv_.notify_all();
}
void DiskCache::run() {
    try {
        index();
        fs::path emptying;
        fs::directory_iterator files;
        for (;;) {
            Job job{};
            fs::path trash;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [&] {
                    return closed_ || (!busy_ && !(queue_.empty() && trash_.empty()));
                });
                if (closed_)
                    return;
                busy_ = true;
                if (!queue_.empty()) {
                    job = std::move(queue_.front());
                    queue_.pop_front();
                    storing_ = job.id;
                }
                if (!trash_.empty())
                    trash = trash_.front();
            }
            if (!job.data.empty())
                store(job);
            // One file at a time: on an SD card under Android each takes about 30 ms, and new
            // data shouldn't wait for a whole game. The next index deletes what closing leaves.
            bool emptied = false;
            if (!trash.empty()) {
                std::error_code ec;
                if (emptying != trash) {
                    emptying = trash;
                    files = fs::directory_iterator(trash, ec);
                }
                if (files == fs::directory_iterator()) {
                    fs::remove_all(trash, ec);
                    emptied = true;
                } else {
                    const auto file = files->path();
                    files.increment(ec);
                    fs::remove(file, ec);
                }
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (emptied)
                    trash_.pop_front();
                pending_ -= job.data.size();
                storing_.reset();
                busy_ = false;
            }
            cv_.notify_all();
        }
    } catch (...) {
        // Nothing here should throw, and games can be played without this cache.
        std::lock_guard<std::mutex> lock(mutex_);
        usable_ = false;
        indexed_ = true;
        busy_ = false;
        queue_.clear();
        trash_.clear();
        pending_ = 0;
        cv_.notify_all();
    }
}
void DiskCache::index() {
    struct Found {
        Key key;
        std::uint64_t size;
        fs::file_time_type time;
    };
    std::vector<Found> found;
    std::map<std::uint64_t, std::string> dirs;
    std::vector<std::string> unusable;
    const auto free = free_space_(root_);
    // The scan needs no lock: nothing is stored until it ends, and what is removed meanwhile is
    // noted in `forgotten_`.
    each_entry(root_, [&](const fs::directory_entry& d) {
        std::error_code ec;
        const auto name = d.path().filename().string();
        std::uint64_t id = 0, size = 0, block = 0;
        if (!d.is_directory(ec) || !parse_name(name, id, size, block) || block != block_size_ ||
            dirs.count(id)) {
            unusable.push_back(name);
            return !closed_;
        }
        const auto before = found.size();
        std::vector<fs::path> damaged;
        each_entry(d.path(), [&](const fs::directory_entry& f) {
            if (f.path().filename() == "etag")
                return true;
            std::uint64_t b = 0;
            const auto data = parse_block(f.path(), b) ? expected_size(size, b) : 0;
            std::error_code unsized, undated;
            const auto stored = f.file_size(unsized);
            const auto time = f.last_write_time(undated);
            if (data && !unsized && !undated && stored == data + checksum_bytes)
                found.push_back({{id, b}, data, time});
            else
                damaged.push_back(f.path());
            return !closed_;
        });
        if (found.size() == before) {
            unusable.push_back(name);
            return !closed_;
        }
        dirs.emplace(id, name);
        for (const auto& f : damaged)
            fs::remove(f, ec);
        return !closed_;
    });
    if (closed_)
        return;
    std::sort(found.begin(), found.end(),
              [](const Found& a, const Found& b) { return a.time < b.time; });
    std::vector<fs::path> victims;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        free_ = free;
        for (const auto& name : unusable)
            trash_locked(name);
        for (const auto& d : dirs) {
            auto a = attached_.find(d.first);
            if (forgotten_.count(d.first) || (a != attached_.end() && a->second.dir != d.second))
                trash_locked(d.second);
            else
                stored_.insert(d);
        }
        for (const auto& f : found)
            if (stored_.count(f.key.first))
                add_locked(f.key, f.size);
        victims = evict_locked(total_ - std::min(total_, max_bytes));
        forgotten_.clear();
        indexed_ = true;
        busy_ = true;
    }
    cv_.notify_all();
    std::error_code ec;
    for (const auto& v : victims)
        fs::remove(v, ec);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        busy_ = false;
    }
    cv_.notify_all();
}
void DiskCache::store(const Job& job) {
    const Key key{job.id, job.block};
    const std::uint64_t size = job.data.size();
    const auto free = free_space_(root_);
    File file;
    std::vector<fs::path> victims;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        free_ = free;
        if (!storing_ || entries_.count(key))
            return;
        file = attached_.at(job.id);
        // Room for the block within the limit, and for other apps on the drive.
        const auto over = total_ + size - std::min(total_ + size, max_bytes);
        const auto short_of = reserve_ + size - std::min(reserve_ + size, free);
        const auto needed = std::max(over, short_of);
        if (needed > total_)
            return;
        victims = evict_locked(needed);
    }
    // Adds what the writer thread did to the recording, if there is one.
    auto started = Trace::Clock::now();
    auto record = [&](Trace::Kind kind, std::uint64_t bytes, std::uint8_t detail) {
        if (!trace_ || !trace_->on())
            return;
        Trace::Record r;
        r.kind = kind;
        r.offset = job.block * block_size_;
        r.size = static_cast<std::uint32_t>(bytes);
        r.detail = detail;
        trace_->add(r, job.id, started);
        started = Trace::Clock::now();
    };
    std::error_code ec;
    for (const auto& v : victims)
        fs::remove(v, ec);
    if (!victims.empty())
        record(Trace::Kind::storage_delete, victims.size() * block_size_, Trace::background);
    const auto dir = root_ / file.dir;
    const auto path = block_path(file.dir, job.block);
    auto tmp = path;
    tmp += ".tmp";
    const auto sum = checksum(*file.tag, job.data.data(), job.data.size());
    bool written = true;
    if (fs::create_directories(dir, ec)) {
        written = write_file(dir / "etag", file.tag->data(), file.tag->size());
        if (!written)
            fs::remove_all(dir, ec);
    }
    written = written && write_file(tmp, job.data.data(), job.data.size(), &sum, checksum_bytes);
    bool kept = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (written && storing_) {
            fs::rename(tmp, path, ec);
            kept = written = !ec;
        }
        if (kept) {
            stored_[job.id] = file.dir;
            add_locked(key, size);
        }
        // Unless the file was removed meanwhile, along with the directory being written to.
        if (storing_)
            failing_ = !written;
    }
    if (!kept)
        fs::remove(tmp, ec);
    record(Trace::Kind::storage_write, size, Trace::background | (kept ? 0 : Trace::failed));
}
void DiskCache::remove(std::uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    forget_locked(id);
}
bool DiskCache::clear() {
    if (!usable_)
        return erase_directory(root_.parent_path());
    bool cleared = true;
    std::deque<fs::path> trash;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [&] { return indexed_ && !busy_; });
        busy_ = true;
        drop_queued_locked([](std::uint64_t) { return true; });
        entries_.clear();
        lru_.clear();
        stored_.clear();
        total_ = 0;
        std::vector<std::string> names;
        each_entry(root_, [&](const fs::directory_entry& e) {
            names.push_back(e.path().filename().string());
            return true;
        });
        for (const auto& name : names)
            cleared = trash_locked(name) && cleared;
        trash.swap(trash_);
    }
    std::error_code ec;
    for (const auto& t : trash) {
        fs::remove_all(t, ec);
        cleared = gone(t) && cleared;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        busy_ = false;
    }
    cv_.notify_all();
    return cleared;
}
void DiskCache::flush() {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [&] { return indexed_ && queue_.empty() && trash_.empty() && !busy_; });
}
std::uint64_t DiskCache::file_bytes(std::uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::uint64_t n = 0;
    for (auto i = entries_.lower_bound({id, 0}); i != entries_.end() && i->first.first == id; ++i)
        n += i->second.size;
    return n;
}
std::uint64_t DiskCache::total_bytes() {
    std::lock_guard<std::mutex> lock(mutex_);
    return total_;
}
bool DiskCache::erase_directory(const fs::path& directory) {
    std::error_code ec;
    fs::remove_all(directory / folder, ec);
    return gone(directory / folder);
}
} // namespace romm
