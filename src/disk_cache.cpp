#include "disk_cache.hpp"
#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <fstream>
#include <limits>
namespace romm {
namespace fs = std::filesystem;
namespace {
std::string hex64(std::uint64_t v) {
    char out[17];
    std::snprintf(out, sizeof out, "%016" PRIx64, v);
    return out;
}
std::uint64_t fnv1a(const std::string& s) {
    std::uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}
std::string stamp(const DiskCache::Json& file) {
    // The server file's modification time first: updated_at also changes when RomM merely
    // rewrites the catalog row, for example during a library rescan.
    for (auto key : {"last_modified", "updated_at"}) {
        auto i = file.find(key);
        if (i != file.end() && i->is_string() && !i->get<std::string>().empty())
            return i->get<std::string>();
    }
    return {};
}
std::string identity_name(std::uint64_t id, std::uint64_t size, std::size_t block,
                          const std::string& stamp) {
    return "f" + std::to_string(id) + "-s" + std::to_string(size) + "-b" + std::to_string(block) +
           "-t" + hex64(fnv1a(stamp));
}
// Splits an identity directory name back into file id, size and block size.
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
} // namespace
DiskCache::DiskCache(fs::path directory, std::uint64_t max, std::size_t block, FreeSpace free_space,
                     std::uint64_t reserve, std::size_t max_pending,
                     std::function<void()> before_index)
    : max_bytes(max), root_(std::move(directory) / folder), block_size_(block),
      free_space_(std::move(free_space)), before_index_(std::move(before_index)), reserve_(reserve),
      max_pending_(max_pending) {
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
        { std::ofstream(probe, std::ios::binary) << 'x'; }
        usable_ = fs::exists(probe, ec);
        fs::remove(probe, ec);
    }
    if (!usable_) {
        indexed_ = true;
        return;
    }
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
fs::path DiskCache::block_path(const std::string& dir, std::uint64_t block) const {
    return root_ / dir / (std::to_string(block) + ".blk");
}
std::uint64_t DiskCache::expected_size(std::uint64_t file_size, std::uint64_t block) const {
    auto start = block * block_size_;
    if (block_size_ && start / block_size_ != block)
        return 0;
    return start >= file_size ? 0 : std::min<std::uint64_t>(block_size_, file_size - start);
}
void DiskCache::index() {
    if (before_index_)
        before_index_();
    struct Found {
        Key key;
        std::string dir;
        std::uint64_t size;
        fs::file_time_type time;
    };
    std::vector<Found> found;
    std::map<std::uint64_t, std::string> stored;
    std::error_code ec;
    // The scan runs without the lock; nothing else touches the folder until `indexed_` is set.
    for (auto& d : fs::directory_iterator(root_, ec)) {
        if (closed_)
            return;
        auto name = d.path().filename().string();
        std::uint64_t id = 0, size = 0, block = 0;
        if (!d.is_directory(ec) || !parse_name(name, id, size, block) || block != block_size_ ||
            stored.count(id)) {
            fs::remove_all(d.path(), ec);
            continue;
        }
        stored[id] = name;
        for (auto& f : fs::directory_iterator(d.path(), ec)) {
            if (closed_)
                return;
            if (f.path().filename() == "etag")
                continue;
            std::uint64_t b = 0;
            auto expected = parse_block(f.path(), b) ? expected_size(size, b) : 0;
            auto actual = f.is_regular_file(ec) ? f.file_size(ec) : 0;
            if (!expected || ec || actual != expected) {
                fs::remove(f.path(), ec);
                continue;
            }
            found.push_back({{id, b}, name, actual, f.last_write_time(ec)});
        }
    }
    std::sort(found.begin(), found.end(),
              [](const Found& a, const Found& b) { return a.time < b.time; });
    std::vector<fs::path> victims, stale_dirs;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stored_ = std::move(stored);
        for (auto& f : found) {
            lru_.push_back(f.key);
            entries_[f.key] = {f.dir, f.size, std::prev(lru_.end())};
            total_ += f.size;
        }
        // Files attached during the scan: their older stored versions go, as `attach` does.
        for (auto& a : attached_) {
            auto s = stored_.find(a.first);
            if (s != stored_.end() && s->second != a.second.dir)
                if (auto stale = forget_locked(a.first))
                    stale_dirs.push_back(*stale);
        }
        victims = evict_locked();
    }
    for (auto& d : stale_dirs)
        fs::remove_all(d, ec);
    for (auto& p : victims)
        fs::remove(p, ec);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        indexed_ = true;
    }
    cv_.notify_all();
}
void DiskCache::wait_indexed(std::unique_lock<std::mutex>& lock) {
    cv_.wait(lock, [&] { return indexed_ || closed_; });
}
std::vector<fs::path> DiskCache::evict_locked() {
    std::vector<fs::path> victims;
    while (total_ > max_bytes && !lru_.empty()) {
        auto key = lru_.front();
        auto& e = entries_.at(key);
        victims.push_back(block_path(e.dir, key.second));
        total_ -= e.size;
        lru_.pop_front();
        entries_.erase(key);
    }
    return victims;
}
std::optional<fs::path> DiskCache::forget_locked(std::uint64_t id) {
    ++epochs_[id];
    for (auto i = entries_.lower_bound({id, 0}); i != entries_.end() && i->first.first == id;) {
        total_ -= i->second.size;
        lru_.erase(i->second.lru);
        i = entries_.erase(i);
    }
    auto s = stored_.find(id);
    if (s == stored_.end())
        return std::nullopt;
    auto dir = root_ / s->second;
    stored_.erase(s);
    return dir;
}
void DiskCache::attach(const Json& file) {
    if (!usable_)
        return;
    auto id = file.at("file_id").get<std::uint64_t>();
    auto size = file.at("size_bytes").get<std::uint64_t>();
    auto name = identity_name(id, size, block_size_, stamp(file));
    std::optional<fs::path> stale;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto a = attached_.find(id);
        if (a != attached_.end() && a->second.dir == name)
            return;
        auto s = stored_.find(id);
        if (s != stored_.end() && s->second != name)
            stale = forget_locked(id);
        attached_[id] = {name, size};
    }
    if (stale) {
        std::error_code ec;
        fs::remove_all(*stale, ec);
    }
}
bool DiskCache::contains(std::uint64_t id, std::uint64_t block) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto a = attached_.find(id);
    auto e = entries_.find({id, block});
    return a != attached_.end() && e != entries_.end() && e->second.dir == a->second.dir;
}
std::optional<DiskCache::Bytes> DiskCache::read(std::uint64_t id, std::uint64_t block) {
    fs::path path;
    std::uint64_t size = 0;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        wait_indexed(lock);
        auto a = attached_.find(id);
        auto e = entries_.find({id, block});
        if (a == attached_.end() || e == entries_.end() || e->second.dir != a->second.dir)
            return std::nullopt;
        lru_.splice(lru_.end(), lru_, e->second.lru);
        path = block_path(e->second.dir, block);
        size = e->second.size;
    }
    Bytes data(size);
    std::ifstream in(path, std::ios::binary);
    if (in)
        in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size));
    if (!in || in.gcount() != static_cast<std::streamsize>(size) || in.peek() != std::ifstream::traits_type::eof()) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto e = entries_.find({id, block});
        if (e != entries_.end() && block_path(e->second.dir, block) == path) {
            total_ -= e->second.size;
            lru_.erase(e->second.lru);
            entries_.erase(e);
        }
        std::error_code ec;
        fs::remove(path, ec);
        return std::nullopt;
    }
    std::error_code ec;
    fs::last_write_time(path, fs::file_time_type::clock::now(), ec);
    return data;
}
void DiskCache::write(std::uint64_t id, std::uint64_t block, Bytes data, bool wait) {
    if (!usable_)
        return;
    std::unique_lock<std::mutex> lock(mutex_);
    auto a = attached_.find(id);
    if (a == attached_.end() || closed_ || data.size() != expected_size(a->second.size, block) ||
        data.empty())
        return;
    auto fits = [&] { return closed_ || !pending_ || pending_ + data.size() <= max_pending_; };
    if (!fits()) {
        if (!wait)
            return;
        cv_.wait(lock, fits);
        if (closed_)
            return;
        a = attached_.find(id);
        if (a == attached_.end())
            return;
    }
    pending_ += data.size();
    queue_.push_back({id, block, epochs_[id], a->second.dir, std::move(data)});
    cv_.notify_all();
}
void DiskCache::run() {
    index();
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [&] { return closed_ || !queue_.empty(); });
            if (queue_.empty())
                return;
            job = std::move(queue_.front());
            queue_.pop_front();
        }
        auto size = job.data.size();
        store(std::move(job));
        {
            std::lock_guard<std::mutex> lock(mutex_);
            pending_ -= size;
        }
        cv_.notify_all();
    }
}
void DiskCache::store(Job job) {
    if (free_space_(root_) < reserve_)
        return;
    std::error_code ec;
    auto dir = root_ / job.dir;
    fs::create_directories(dir, ec);
    auto path = block_path(job.dir, job.block);
    auto tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(job.data.data()),
                  static_cast<std::streamsize>(job.data.size()));
        out.close();
        if (!out) {
            fs::remove(tmp, ec);
            return;
        }
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return;
    }
    std::vector<fs::path> victims;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto a = attached_.find(job.id);
        if (epochs_[job.id] != job.epoch || a == attached_.end() || a->second.dir != job.dir) {
            victims.push_back(path);
        } else {
            Key key{job.id, job.block};
            auto e = entries_.find(key);
            if (e != entries_.end()) {
                total_ -= e->second.size;
                lru_.erase(e->second.lru);
                entries_.erase(e);
            }
            lru_.push_back(key);
            entries_[key] = {job.dir, job.data.size(), std::prev(lru_.end())};
            total_ += job.data.size();
            stored_[job.id] = job.dir;
            victims = evict_locked();
        }
    }
    for (auto& v : victims)
        fs::remove(v, ec);
}
std::optional<std::string> DiskCache::etag(std::uint64_t id) {
    fs::path path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto a = attached_.find(id);
        if (!usable_ || a == attached_.end())
            return std::nullopt;
        path = root_ / a->second.dir / "etag";
    }
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return std::nullopt;
    std::string tag((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return tag;
}
void DiskCache::set_etag(std::uint64_t id, const std::string& tag) {
    {
        std::unique_lock<std::mutex> lock(mutex_);
        wait_indexed(lock);
    }
    auto old = etag(id);
    if (old == tag)
        return;
    if (old)
        remove(id);
    fs::path dir;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto a = attached_.find(id);
        if (!usable_ || a == attached_.end())
            return;
        dir = root_ / a->second.dir;
        stored_[id] = a->second.dir;
    }
    std::error_code ec;
    fs::create_directories(dir, ec);
    auto tmp = dir / "etag.tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << tag;
    }
    fs::rename(tmp, dir / "etag", ec);
}
void DiskCache::remove(std::uint64_t id) {
    std::optional<fs::path> dir;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        wait_indexed(lock);
        dir = forget_locked(id);
    }
    if (dir) {
        std::error_code ec;
        fs::remove_all(*dir, ec);
    }
}
void DiskCache::clear() {
    if (!usable_)
        return;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        wait_indexed(lock);
        for (auto& e : epochs_)
            ++e.second;
        for (auto& a : attached_)
            ++epochs_[a.first];
        for (auto& j : queue_)
            pending_ -= j.data.size();
        queue_.clear();
        entries_.clear();
        lru_.clear();
        stored_.clear();
        total_ = 0;
    }
    cv_.notify_all();
    std::error_code ec;
    for (auto& d : fs::directory_iterator(root_, ec))
        fs::remove_all(d.path(), ec);
}
void DiskCache::flush() {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [&] { return (indexed_ || closed_) && queue_.empty() && !pending_; });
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
void DiskCache::erase_directory(const fs::path& directory) {
    std::error_code ec;
    fs::remove_all(directory / folder, ec);
}
} // namespace romm
