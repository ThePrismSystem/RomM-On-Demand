#pragma once
#include "progressive.hpp"
#include "catalog.hpp"
#include "content_id.hpp"
#include "disk_cache.hpp"
#include "shared_launch.hpp"
#include "storage.hpp"
#include <fstream>
namespace romm {
struct InvalidHandle : std::runtime_error {
    InvalidHandle() : std::runtime_error("Invalid file handle") {}
};
class VirtualLibrary {
    using Json = BlockCache::Json;
    struct Handle {
        uint64_t id = 0;
        std::chrono::steady_clock::time_point opened = std::chrono::steady_clock::now();
        uint64_t reads = 0;
        std::set<uint64_t> blocks;
        std::shared_ptr<std::atomic_bool> closed = std::make_shared<std::atomic_bool>(false);
        // Of the game being played: its file, or one open at the same time, such as an update.
        // An app also opens files to list them.
        bool played = false;
        std::set<uint64_t> used; // the blocks it read, if it is
    };
    BlockCache& cache_;
    ProgressiveDownloader& downloader_;
    Json settings_;
    std::mutex mutex_;
    std::map<uint64_t, Json> files_;
    std::map<std::string, uint64_t> paths_;
    std::map<std::string, std::set<std::string>> directories_;
    std::map<uint64_t, Handle> handles_;
    std::map<uint64_t, size_t> active_;
    std::set<uint64_t> progressive_;
    uint64_t played_ = 0;
    const std::filesystem::path launches_;
    LaunchOrder::Saved launch_;               // of the game being played
    std::map<std::string, uint64_t> matched_; // its files that have been found, by their content
    bool own_launch_ = false;                 // whether this device recorded it
    // What the files have in them. The recorder asks for it from its own thread.
    std::mutex content_mutex_;
    std::map<uint64_t, std::string> content_;
    // The same by version, of files without a hash that were played. Kept in `launches_`, so that
    // their next launch doesn't have to read them first.
    std::map<std::string, std::string> known_;
    LaunchRecorder recorder_;
    inline static std::mutex handle_id_mutex_;
    inline static uint64_t next_ = 1;
    bool closed_ = false;
    bool sharing_ = false;                // since the game being played is open
    std::unique_ptr<SharedLaunch> shared_; // last, as its thread uses the rest
    uint64_t open_locked(uint64_t id) {
        if (closed_)
            throw std::logic_error("Library closed");
        if (!files_.count(id))
            throw std::out_of_range("File not found");
        uint64_t h;
        {
            std::lock_guard<std::mutex> id_lock(handle_id_mutex_);
            if (!next_)
                throw std::overflow_error("Handle space exhausted");
            h = next_++;
        }
        cache_.attach(files_.at(id));
        Handle handle;
        handle.id = id;
        handles_.emplace(h, std::move(handle));
        ++active_[id];
        downloader_.opened(files_.at(id));
        play_locked();
        if (id == played_)
            download_locked(id);
        return h;
    }
    std::string content(uint64_t id) {
        std::lock_guard<std::mutex> lock(content_mutex_);
        auto i = content_.find(id);
        return i == content_.end() ? std::string() : i->second;
    }
    std::filesystem::path known_path() const {
        return launches_ / "content.json";
    }
    void load_known() {
        try {
            std::ifstream in(known_path(), std::ios::binary);
            if (in)
                Json::parse(in).get_to(known_);
        } catch (const std::exception&) {
            known_.clear(); // damaged: each file is read again
        }
    }
    // Finds out what a file has in it, once its first block has been read.
    void identify(const Json& file, bool played, const std::atomic_bool* cancel) {
        const auto id = file.at("file_id").get<uint64_t>();
        if (launches_.empty() || !content(id).empty())
            return;
        std::string name;
        try {
            name = DiskCache::content(file, cache_.block_size,
                                      cache_.fetch_run(file, 0, 0, false, cancel).get());
        } catch (const std::exception&) {
            return; // the block is gone again: at the next read
        }
        {
            std::lock_guard<std::mutex> lock(content_mutex_);
            content_[id] = name;
            if (played) {
                known_[cache_.version(file)] = name;
                try {
                    atomic_write(known_path(), Json(known_).dump(), false);
                } catch (const std::exception&) {
                    // The next launch only takes a little longer.
                }
            }
        }
        std::lock_guard<std::mutex> lock(mutex_);
        play_locked();
    }
    // Once the game being played is open and its content is known, its reads are recorded and
    // those of its last launch repeated. Other files join as soon as the same is true for them.
    void play_locked() {
        if (!active_.count(played_))
            return;
        for (auto& h : handles_)
            h.second.played = true;
        if (shared_ && !is_firmware_file_id(played_)) {
            const auto& game = files_.at(played_);
            if (!std::exchange(sharing_, true))
                shared_->begin(game, static_cast<size_t>(std::count_if(
                                         files_.begin(), files_.end(), [&](const auto& f) {
                                             return f.second.at("rom_id") == game.at("rom_id");
                                         })));
            for (const auto& f : active_)
                shared_->opened(files_.at(f.first));
        }
        std::set<uint64_t> found;
        if (!recorder_.active()) {
            const auto name = content(played_);
            if (launches_.empty() || name.empty())
                return;
            const auto path = launches_ / (name + ".json");
            launch_ = LaunchOrder::load(path);
            own_launch_ = !launch_.order.empty();
            matched_ = {{name, played_}};
            recorder_.begin(path, launch_, [this](uint64_t id) { return content(id); });
            found.insert(played_);
        }
        for (const auto& f : active_) {
            const auto name = content(f.first);
            if (std::find(launch_.files.begin(), launch_.files.end(), name) != launch_.files.end() &&
                matched_.emplace(name, f.first).second)
                found.insert(f.first);
        }
        if (!found.empty())
            launch_files_locked(found);
    }
    // These files have been added to those that the last launch is known for.
    void launch_files_locked(const std::set<uint64_t>& ids) {
        auto order = LaunchOrder::match(launch_, matched_);
        std::map<uint64_t, std::vector<uint64_t>> blocks;
        for (const auto& key : order)
            if (ids.count(key.first))
                blocks[key.first].push_back(key.second);
        for (const auto& f : blocks)
            cache_.launch(f.first, f.second);
        if (settings_.value("enabled", true))
            downloader_.replay(std::move(order));
    }
    // Starts a game that this device hasn't played yet like others did. Called from the thread of
    // `shared_`.
    void use_shared(uint64_t game, const std::vector<Json>& files, const LaunchOrder::Blocks& blocks,
                    const std::atomic_bool& stop) {
        for (const auto& f : files)
            identify(f, true, &stop);
        std::lock_guard<std::mutex> lock(mutex_);
        if (stop || game != played_ || own_launch_ || !recorder_.active())
            return;
        launch_ = LaunchOrder::by_content(blocks, [this](uint64_t id) { return content(id); });
        recorder_.known(launch_);
        matched_.clear();
        std::set<uint64_t> found;
        for (const auto& f : active_) {
            const auto name = content(f.first);
            if (std::find(launch_.files.begin(), launch_.files.end(), name) != launch_.files.end() &&
                matched_.emplace(name, f.first).second)
                found.insert(f.first);
        }
        if (!found.empty())
            launch_files_locked(found);
    }
    void stop_playing_locked() {
        if (shared_ && std::exchange(sharing_, false))
            shared_->end();
        recorder_.end();
        downloader_.end_replay();
    }
    void download_locked(uint64_t id) {
        if (progressive_.count(id) || !settings_.value("enabled", true))
            return;
        downloader_.start(files_.at(id), 0);
        progressive_.insert(id);
    }

  public:
    // What a game reads after this much has little to do with how it starts.
    static constexpr std::uint64_t launch_bytes = 1ULL << 30;
    // With `launches`, a folder, the order in which each game reads its data is kept there, by the
    // game's content. It also fits the same game on another server. With `api`, games share their
    // orders through RomM.
    VirtualLibrary(Catalog& catalog, BlockCache& cache, ProgressiveDownloader& downloader,
                   Json settings = {}, Catalog::Platforms platforms = std::nullopt,
                   std::filesystem::path launches = {}, RomMApi* api = nullptr)
        : cache_(cache), downloader_(downloader), settings_(std::move(settings)),
          launches_(std::move(launches)),
          recorder_(static_cast<std::size_t>(launch_bytes / cache.block_size)) {
        if (settings_.is_null())
            settings_ = Json::object();
        if (!launches_.empty())
            load_known();
        directories_["/"];
        for (auto& f : catalog.list_files(platforms)) {
            auto id = f.at("file_id").get<uint64_t>();
            auto path = f.at("virtual_path").get<std::string>();
            if (!files_.emplace(id, f).second || !paths_.emplace(path, id).second)
                throw std::runtime_error("Duplicate catalog entry");
            auto name = DiskCache::content(f, cache.block_size, nullptr);
            if (auto known = known_.find(cache.version(f)); name.empty() && known != known_.end())
                name = known->second;
            if (!name.empty())
                content_[id] = std::move(name);
            std::string parent = "/";
            size_t pos = 1;
            while (pos < path.size()) {
                auto end = path.find('/', pos);
                auto name = path.substr(pos, end == std::string::npos ? end : end - pos);
                directories_[parent].insert(name);
                if (end == std::string::npos)
                    break;
                parent = path.substr(0, end);
                pos = end + 1;
            }
        }
        for (const auto& p : paths_)
            if (directories_.count(p.first))
                throw std::runtime_error("File/directory collision");
        if (api && !launches_.empty() && settings_.value("enabled", true))
            shared_ = std::make_unique<SharedLaunch>(
                cache, *api, settings_.value("share_order_after_seconds", 150.0),
                static_cast<std::size_t>(launch_bytes / cache.block_size),
                [this](auto game, const auto& files, const auto& blocks, const auto& stop) {
                    use_shared(game, files, blocks, stop);
                });
    }
    Json list_files(bool include_firmware = true) {
        std::lock_guard<std::mutex> lock(mutex_);
        Json result = Json::array();
        for (const auto& p : paths_) {
            if (include_firmware || !is_firmware_file_id(p.second))
                result.push_back(files_.at(p.second));
        }
        return result;
    }
    uint64_t open_file(uint64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        return open_locked(id);
    }
    uint64_t open(const std::string& path) {
        std::lock_guard<std::mutex> lock(mutex_);
        return open_locked(paths_.at(path));
    }
    // What the recording needs to know about a read.
    struct ReadInfo {
        uint64_t file = 0, file_size = 0;
        uint8_t source = 0; // Trace::Source bits
    };
    BlockCache::Bytes read_at(uint64_t h, uint64_t offset, size_t size, ReadInfo* info = nullptr) {
        Json file;
        std::shared_ptr<std::atomic_bool> closed;
        bool played = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto i = handles_.find(h);
            if (i == handles_.end())
                throw InvalidHandle();
            file = files_.at(i->second.id);
            closed = i->second.closed;
            played = i->second.played;
        }
        if (info) {
            info->file = file.at("file_id").get<uint64_t>();
            info->file_size = file.at("size_bytes").get<uint64_t>();
        }
        auto data = cache_.read(file, offset, size, info ? &info->source : nullptr, closed.get());
        if (data.empty())
            return data;
        if (offset < cache_.block_size)
            identify(file, played, closed.get());
        std::unique_lock<std::mutex> lock(mutex_);
        auto i = handles_.find(h);
        if (i == handles_.end())
            return data;
        auto& entry = i->second;
        ++entry.reads;
        auto last = (offset + data.size() - 1) / cache_.block_size;
        auto minimum = settings_.value("minimum_unique_blocks", 2u);
        for (auto b = offset / cache_.block_size; b <= last && entry.blocks.size() < minimum; ++b)
            entry.blocks.insert(b);
        if (!progressive_.count(entry.id) && settings_.value("enabled", true) &&
            file.at("size_bytes").get<uint64_t>() >=
                settings_.value("minimum_file_size_mib", 32ULL) * 1048576ULL &&
            entry.reads >= settings_.value("minimum_read_calls", 8ULL) &&
            entry.blocks.size() >= minimum &&
            std::chrono::duration<double>(std::chrono::steady_clock::now() - entry.opened)
                    .count() >= settings_.value("minimum_open_seconds", .5)) {
            downloader_.start(file, last);
            progressive_.insert(entry.id);
        }
        const auto first = offset / cache_.block_size;
        std::vector<uint64_t> launch, later;
        if (entry.played)
            for (auto b = first; b <= last; ++b)
                if (entry.used.insert(b).second)
                    (recorder_.read({entry.id, b}) ? launch : later).push_back(b);
        if (entry.played && shared_)
            shared_->read(entry.id, offset, data.size());
        const bool expected = entry.played && downloader_.expected(entry.id, first, last);
        if (!expected && progressive_.count(entry.id))
            downloader_.notify_read(file, offset, data.size());
        lock.unlock();
        cache_.used(file, launch, true);
        cache_.used(file, later);
        return data;
    }
    void close_file(uint64_t h) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto i = handles_.find(h);
        if (i == handles_.end())
            throw InvalidHandle();
        auto id = i->second.id;
        *i->second.closed = true; // ends a read that waits for the server
        handles_.erase(i);
        if (--active_.at(id) == 0) {
            active_.erase(id);
            progressive_.erase(id);
            downloader_.stop(id);
            if (id == played_)
                stop_playing_locked();
        }
    }
    // Downloads the whole game while it is open, from the moment it opens, without waiting for
    // the read thresholds: for the game about to be played.
    void prefetch(uint64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (closed_)
            throw std::logic_error("Library closed");
        if (!files_.count(id))
            throw std::out_of_range("File not found");
        if (played_ != id)
            stop_playing_locked();
        played_ = id;
        play_locked();
        if (active_.count(id))
            download_locked(id);
    }
    // The file of the last prefetch call, or 0.
    uint64_t played() {
        std::lock_guard<std::mutex> lock(mutex_);
        return played_;
    }
    // Continues with the file that was marked in the library this one replaces.
    void keep_played(uint64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (files_.count(id))
            played_ = id;
    }
    bool idle() {
        std::lock_guard<std::mutex> lock(mutex_);
        return handles_.empty();
    }
    void shutdown() {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
        for (auto id : progressive_)
            downloader_.stop(id);
        progressive_.clear();
        for (const auto& f : active_)
            downloader_.stop(f.first);
        stop_playing_locked();
        active_.clear();
        handles_.clear();
    }
};
} // namespace romm
