#include "streaming.hpp"
#include "disk_cache.hpp"
#include <algorithm>
#include <cmath>
#include <string_view>
#include <thread>
#include "crypto_backend.hpp"
#ifndef ROMM_CRYPTO_MBEDTLS
#include <openssl/evp.h>
#endif
#include <curl/curl.h>
#include <ctime>
#include <cctype>
namespace romm {
namespace {
// Checks the headers of a range response and returns its ETag.
std::string content_tag(const HttpResponse& r, std::uint64_t start, std::uint64_t end,
                        std::uint64_t size) {
    auto header = [&](const char* name) {
        auto i = r.headers.find(name);
        return i == r.headers.end() ? std::string() : i->second;
    };
    if (header("content-range") != "bytes " + std::to_string(start) + "-" + std::to_string(end) +
                                       "/" + std::to_string(size))
        throw StreamError(StreamCode::protocol, "Invalid range response");
    auto tag = header("etag");
    auto encoding = header("content-encoding");
    std::transform(encoding.begin(), encoding.end(), encoding.begin(),
                   [](unsigned char x) { return std::tolower(x); });
    if (tag.empty() || tag.rfind("W/", 0) == 0 || (!encoding.empty() && encoding != "identity"))
        throw StreamError(StreamCode::protocol, "Invalid content headers");
    return tag;
}
} // namespace
RequestScheduler::RequestScheduler(unsigned f, unsigned b) : capacity_{f, b} {
    if (!f || !b)
        throw std::invalid_argument("Invalid request slots");
}
RequestScheduler::Slot::Slot(RequestScheduler& s, bool bg, const std::atomic_bool* cancel)
    : owner_(s), p_(bg) {
    std::unique_lock<std::mutex> lock(s.mutex_);
    ++s.waiting_[p_];
    try {
        for (;;) {
            if (s.closed_ || (cancel && cancel->load()))
                throw StreamError(StreamCode::cancelled, "Request cancelled");
            if (s.active_[p_] < s.capacity_[p_] && (!p_ || !s.waiting_[0])) {
                ++s.active_[p_];
                break;
            }
            s.cv_.wait_for(lock, std::chrono::milliseconds(100));
        }
    } catch (...) {
        --s.waiting_[p_];
        s.cv_.notify_all();
        throw;
    }
    --s.waiting_[p_];
    s.cv_.notify_all();
}
RequestScheduler::Slot::~Slot() {
    std::lock_guard<std::mutex> lock(owner_.mutex_);
    --owner_.active_[p_];
    owner_.cv_.notify_all();
}
void RequestScheduler::check(const std::atomic_bool* c) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (closed_ || (c && c->load()))
        throw StreamError(StreamCode::cancelled, "Request cancelled");
}
bool RequestScheduler::cancelled(const std::atomic_bool* c) {
    std::lock_guard<std::mutex> lock(mutex_);
    return closed_ || (c && c->load());
}
void RequestScheduler::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    closed_ = true;
    cv_.notify_all();
}
void RequestScheduler::wake() {
    cv_.notify_all();
}
BlockCache::BlockCache(RomMApi& a, RequestScheduler& s, std::size_t b, std::size_t m, unsigned n,
                       double d, HttpOptions o, DiskCache* disk, Trace* trace)
    : block_size(b), max_size(m), api_(a), scheduler_(s), attempts_(n), delay_(d), options_(std::move(o)),
      disk_(disk), trace_(trace), limit_(m) {
    if (!b || m < b || !n || !(d >= 0))
        throw std::invalid_argument("Invalid cache settings");
}
BlockCache::~BlockCache() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        closing_ = true;
    }
    memory_cv_.notify_all();
    if (memory_.joinable())
        memory_.join();
}
void BlockCache::keep_free(std::uint64_t reserve, Available available,
                           std::chrono::milliseconds interval) {
    memory_ = std::thread([this, reserve, available = std::move(available), interval] {
        watch_memory(reserve, available, interval);
    });
}
void BlockCache::watch_memory(std::uint64_t reserve, const Available& available,
                              std::chrono::milliseconds interval) {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        memory_cv_.wait(lock, [&] { return closing_ || bytes_; });
        if (closing_)
            return;
        lock.unlock();
        const auto left = available();
        lock.lock();
        if (!left)
            return;
        const std::uint64_t usable = bytes_ + *left;
        limit_ = static_cast<std::size_t>(std::clamp<std::uint64_t>(
            usable - std::min(usable, reserve), std::min(minimum_size, max_size), max_size));
        if (auto* t = trace()) {
            Trace::Record r;
            r.kind = Trace::Kind::memory;
            r.offset = limit_;
            r.size = static_cast<std::uint32_t>(*left >> 20);
            t->add(r, 0, Trace::Clock::now());
        }
        make_room_locked(0);
        memory_cv_.wait_for(lock, interval, [&] { return closing_; });
    }
}
std::size_t BlockCache::limit() {
    std::lock_guard<std::mutex> lock(mutex_);
    return limit_;
}
std::uint64_t BlockCache::ahead_blocks(std::size_t maximum, double fraction) {
    const std::size_t blocks = limit() / block_size;
    return std::min({maximum, blocks - 1, static_cast<std::size_t>(blocks * fraction)});
}
void BlockCache::valid(std::uint64_t id) {
    auto i = invalid_.find(id);
    if (i != invalid_.end())
        throw StreamError(i->second, "Invalidated remote file");
}
void BlockCache::invalidate(std::uint64_t id, StreamCode code) {
    invalid_[id] = code;
    if (disk_)
        disk_->remove(id);
    for (auto i = blocks_.begin(); i != blocks_.end();) {
        if (i->first.first == id) {
            bytes_ -= i->second.first->size();
            lru_.erase(i->second.second);
            i = blocks_.erase(i);
        } else
            ++i;
    }
    cv_.notify_all();
}
BlockCache::Bytes BlockCache::fetch(const Json& f, std::uint64_t b, bool bg,
                                    const std::atomic_bool* c) {
    return *fetch_run(f, b, b, bg, c);
}
std::uint64_t BlockCache::run_blocks() const {
    return std::max<std::uint64_t>(1, std::min(max_run_bytes, max_size) / block_size);
}
std::uint64_t BlockCache::capacity() {
    return std::max<std::uint64_t>(limit(), disk_ ? disk_->capacity() : 0);
}
void BlockCache::attach(const Json& f) {
    if (disk_)
        disk_->attach(f, api_.server());
}
void BlockCache::make_room_locked(std::size_t size) {
    while (bytes_ && bytes_ + size > limit_) {
        auto old = lru_.front();
        if (auto* t = trace()) {
            Trace::Record r;
            r.kind = Trace::Kind::eviction;
            r.offset = old.second * block_size;
            r.size = static_cast<std::uint32_t>(blocks_.at(old).first->size());
            t->add(r, old.first, Trace::Clock::now());
        }
        bytes_ -= blocks_.at(old).first->size();
        blocks_.erase(old);
        lru_.pop_front();
        ++evictions_;
    }
}
void BlockCache::insert_locked(Key key, Block data) {
    auto n = data->size();
    make_room_locked(n);
    if (!bytes_)
        memory_cv_.notify_all();
    lru_.push_back(key);
    try {
        blocks_.emplace(key, std::make_pair(std::move(data), std::prev(lru_.end())));
    } catch (...) {
        lru_.pop_back();
        throw;
    }
    bytes_ += n;
}
// While the game waits for a block that is on its way. Needs mutex_, also for its end.
struct BlockCache::GameWait {
    GameWait(BlockCache& cache, const Key* key) : cache_(cache), counted_(key != nullptr) {
        if (counted_) {
            at_ = cache_.game_waits_.insert(*key);
            cache_.cv_.notify_all(); // the request with this block may be making way
        }
    }
    ~GameWait() {
        if (counted_) {
            cache_.game_waits_.erase(at_);
            cache_.cv_.notify_all();
        }
    }
    GameWait(const GameWait&) = delete;
    GameWait& operator=(const GameWait&) = delete;

  private:
    BlockCache& cache_;
    const bool counted_;
    std::multiset<Key>::iterator at_;
};
// While the data of a request of the game arrives.
struct BlockCache::GameTransfer {
    explicit GameTransfer(BlockCache& cache) : cache_(cache) {
        count(1);
    }
    ~GameTransfer() {
        count(-1);
    }
    GameTransfer(const GameTransfer&) = delete;
    GameTransfer& operator=(const GameTransfer&) = delete;

  private:
    void count(int change) {
        std::lock_guard<std::mutex> lock(cache_.mutex_);
        cache_.game_transfers_ += change;
        cache_.cv_.notify_all();
    }
    BlockCache& cache_;
};
BlockCache::Block BlockCache::fetch_run(const Json& f, std::uint64_t b, std::uint64_t last, bool bg,
                                        const std::atomic_bool* c, std::uint8_t* source) {
    last = std::max(b, std::min(last, b + run_blocks() - 1));
    std::uint8_t unused = 0;
    for (unsigned i = 0;; ++i) {
        try {
            return once(f, b, last, bg, c, source ? *source : unused, i);
        } catch (const StreamError& e) {
            if (e.code != StreamCode::network || i + 1 >= attempts_)
                throw;
            double d =
                std::min(60., std::max(e.retry_after, std::min(8., delay_ * std::pow(2., i))));
            auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(d);
            while (std::chrono::steady_clock::now() < until) {
                scheduler_.check(c);
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }
    }
}
std::optional<BlockCache::DiskBlock> BlockCache::from_storage(Key key, bool bg) {
    const auto started = Trace::Clock::now();
    auto stored = disk_->read(key.first, key.second);
    if (auto* t = trace(); t && stored) {
        Trace::Record r;
        r.kind = Trace::Kind::storage_read;
        r.offset = key.second * block_size;
        r.size = static_cast<std::uint32_t>(stored->data.size());
        r.detail = bg ? Trace::background : 0;
        t->add(r, key.first, started);
    }
    if (!stored)
        return std::nullopt;
    return DiskBlock{std::make_shared<const Bytes>(std::move(stored->data)), std::move(stored->tag)};
}
// A request that isn't read from fills its receive buffer, and then the server stops sending. That
// leaves the connection to the request the game waits for. Until that request's data arrives, the
// download goes on: the connection would be idle otherwise.
void BlockCache::make_way(std::uint64_t id, std::uint64_t next, std::uint64_t last,
                          const std::atomic_bool* c, std::chrono::steady_clock::duration& held) {
    std::unique_lock<std::mutex> lock(mutex_);
    auto in_the_way = [&] {
        if (game_waits_.empty())
            return game_transfers_ != 0;
        auto i = game_waits_.lower_bound({id, next});
        return i == game_waits_.end() || *i > Key{id, last};
    };
    while (held < max_hold && in_the_way()) {
        scheduler_.check(c);
        const auto from = std::chrono::steady_clock::now();
        cv_.wait_for(lock, std::min<std::chrono::steady_clock::duration>(max_hold - held,
                                                                        std::chrono::milliseconds(100)));
        held += std::chrono::steady_clock::now() - from;
    }
}
BlockCache::Block BlockCache::once(const Json& f, std::uint64_t b, std::uint64_t limit, bool bg,
                                   const std::atomic_bool* c, std::uint8_t& source,
                                   unsigned attempt) {
    auto id = f.at("file_id").get<std::uint64_t>(), size = f.at("size_bytes").get<std::uint64_t>();
    if (!size || b > (size - 1) / block_size)
        return std::make_shared<const Bytes>();
    limit = std::min(limit, (size - 1) / block_size);
    Key key{id, b};
    auto start = b * block_size;
    std::uint64_t last = b, count = 0, end = 0;
    // The blocks this request downloads: `b` and the missing blocks right after it.
    auto claim = [&] {
        last = b;
        while (last < limit && !blocks_.count({id, last + 1}) && !pending_.count({id, last + 1}) &&
               !(disk_ && disk_->contains(id, last + 1)))
            ++last;
        for (auto k = b; k <= last; ++k)
            pending_.insert({id, k});
        end = std::min(size, (last + 1) * block_size) - 1;
        count = end - start + 1;
    };
    auto hit = [&] {
        auto& v = blocks_.at(key);
        lru_.splice(lru_.end(), lru_, v.second);
        ++hits_;
        ++priority_[bg].hits;
        ++files_[id].hits;
        return v.first;
    };
    bool waited = false;
    for (;;) {
        scheduler_.check(c);
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (pending_.count(key)) {
                ++waits_;
                waited = true;
                GameWait wait(*this, bg ? nullptr : &key);
                while (pending_.count(key)) {
                    scheduler_.check(c);
                    cv_.wait_for(lock, std::chrono::milliseconds(100));
                }
            }
            valid(id);
            if (blocks_.count(key)) {
                source |= waited ? Trace::waited : Trace::ram;
                return hit();
            }
            storage_reads_ += disk_ && !bg;
        }
        struct StorageRead {
            BlockCache& cache;
            bool counted;
            ~StorageRead() {
                std::lock_guard<std::mutex> lock(cache.mutex_);
                done_locked();
            }
            void done_locked() {
                if (std::exchange(counted, false) && !--cache.storage_reads_)
                    cache.cv_.notify_all();
            }
        };
        if (disk_) {
            StorageRead reading{*this, !bg};
            auto stored = from_storage(key, bg);
            std::lock_guard<std::mutex> lock(mutex_);
            // Holds the lock until the block is in RAM, or load_stored() would load it once more.
            reading.done_locked();
            if (stored) {
                source |= Trace::storage;
                auto& data = stored->data;
                valid(id);
                if (blocks_.count(key))
                    return hit();
                // The rest of the file has to be the version this block came from.
                if (!pending_.count(key) &&
                    etags_.emplace(id, stored->tag).first->second == stored->tag) {
                    ++disk_hits_;
                    ++priority_[bg].disk_hits;
                    ++files_[id].disk_hits;
                    insert_locked(key, data);
                    cv_.notify_all();
                    return data;
                }
            }
        }
        const auto queued = Trace::Clock::now();
        std::optional<GameTransfer> arriving;
        RequestScheduler::Slot slot(scheduler_, bg, c);
        std::map<std::string, std::string> headers;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            valid(id);
            if (blocks_.count(key))
                return hit();
            if (pending_.count(key))
                continue;
            if (etags_.count(id))
                headers["If-Match"] = etags_.at(id);
            files_.try_emplace(id);
            claim();
            headers["Range"] = "bytes=" + std::to_string(start) + "-" + std::to_string(end);
            auto blocks = last - b + 1;
            misses_ += blocks;
            ++requests_;
            priority_[bg].misses += blocks;
            ++priority_[bg].requests;
            ++files_[id].requests;
            files_[id].misses += blocks;
        }
        source |= Trace::network;
        const auto started = std::chrono::steady_clock::now();
        auto first = started; // when data began to arrive
        std::chrono::steady_clock::duration held{};
        auto record = [&](bool ok) {
            auto* t = trace();
            if (!t)
                return;
            const auto ended = Trace::Clock::now();
            Trace::Record r;
            r.kind = Trace::Kind::request;
            r.offset = start;
            r.size = static_cast<std::uint32_t>(count);
            r.queued = Trace::microseconds(started - queued);
            r.first = Trace::microseconds((first == started ? ended : first) - started);
            r.held = static_cast<std::uint16_t>(std::min<std::int64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(held).count(), UINT16_MAX));
            r.detail = (bg ? Trace::background : 0) | (ok ? 0 : Trace::failed);
            t->add(r, id, started, ended);
        };
        // Both need mutex_.
        auto finished = [&] {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - started - held)
                                     .count();
            priority_[bg].time_ms += elapsed;
            files_[id].time_ms += elapsed;
        };
        auto next = b; // the first block that hasn't arrived
        auto failed = [&] {
            for (; next <= last; ++next)
                pending_.erase({id, next});
            ++errors_;
            ++priority_[bg].errors;
            ++files_[id].errors;
            finished();
            record(false);
            cv_.notify_all();
        };
        std::string tag;
        // Makes every block that has arrived available, so that a read doesn't wait for the rest
        // of the request.
        auto publish = [&](const HttpResponse& r) {
            if (r.status != 206)
                return;
            if (tag.empty())
                tag = content_tag(r, start, end, size);
            while (next <= last) {
                const auto from = static_cast<std::size_t>((next - b) * block_size);
                const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(block_size, count - from));
                if (r.body.size() < from + n)
                    return;
                const auto arrived = next;
                auto block =
                    std::make_shared<const Bytes>(r.body.begin() + from, r.body.begin() + from + n);
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    valid(id);
                    if (etags_.emplace(id, tag).first->second != tag)
                        throw StreamError(StreamCode::changed, "ETag changed");
                    insert_locked({id, arrived}, block);
                    pending_.erase({id, arrived});
                    ++next;
                    downloaded_ += n;
                    priority_[bg].bytes += n;
                    files_[id].bytes += n;
                    cv_.notify_all();
                }
                if (disk_)
                    disk_->write(id, arrived, *block, tag, bg);
            }
        };
        try {
            auto options = options_;
            options.maximum_response_bytes = static_cast<std::size_t>(count) + 1;
            options.cancelled = [this, c] { return scheduler_.cancelled(c); };
            options.stall_timeout_ms = static_cast<long>(silence.count()) << std::min(attempt, 2u);
            options.new_connection = attempt != 0;
            options.received = [&](const HttpResponse& r) {
                if (first == started) {
                    first = Trace::Clock::now();
                    if (!bg)
                        arriving.emplace(*this);
                }
                publish(r);
                if (bg && next <= last)
                    make_way(id, next, last, c, held);
            };
            HttpResponse r;
            try {
                r = api_.content_range(id, f.at("filename").get<std::string>(), headers, std::move(options));
            } catch (const HttpCancelled&) {
                throw StreamError(StreamCode::cancelled, "HTTP transfer cancelled");
            } catch (const HttpError&) {
                scheduler_.check(c);
                throw StreamError(StreamCode::network, "HTTP transfer failed");
            }
            scheduler_.check(c);
            if (r.status == 401)
                throw StreamError(StreamCode::authentication, "Credentials rejected");
            if (r.status == 403 || r.status == 404 || r.status == 410)
                throw StreamError(StreamCode::unavailable, "Content unavailable");
            if (r.status == 412 || r.status == 416)
                throw StreamError(StreamCode::changed, "Remote content changed");
            if (r.status == 408 || r.status == 429 || r.status == 500 || r.status == 502 ||
                r.status == 503 || r.status == 504) {
                double delay = 0;
                auto value = r.headers["retry-after"];
                try {
                    std::size_t pos = 0;
                    auto n = std::stod(value, &pos);
                    if (pos == value.size() && std::isfinite(n))
                        delay = std::max(0., n);
                } catch (...) {
                    auto t = curl_getdate(value.c_str(), nullptr);
                    if (t != -1)
                        delay = std::max(0., std::difftime(t, std::time(nullptr)));
                }
                throw StreamError(StreamCode::network, "Transient HTTP status", delay);
            }
            if (r.status != 206)
                throw StreamError(StreamCode::protocol, "Invalid range response");
            publish(r);
            if (r.body.size() != count)
                throw StreamError(StreamCode::network, "Incorrect response size");
            record(true);
            std::lock_guard<std::mutex> lock(mutex_);
            finished();
            return std::make_shared<const Bytes>(std::move(r.body));
        } catch (const StreamError& e) {
            std::lock_guard<std::mutex> lock(mutex_);
            failed();
            if (e.code == StreamCode::changed || e.code == StreamCode::integrity)
                invalidate(id, e.code);
            throw;
        } catch (...) {
            std::lock_guard<std::mutex> lock(mutex_);
            failed();
            throw;
        }
    }
}
bool BlockCache::load_stored(const Json& f, std::uint64_t b, bool evict, const std::atomic_bool* c) {
    const Key key{f.at("file_id").get<std::uint64_t>(), b};
    {
        std::unique_lock<std::mutex> lock(mutex_);
        for (;; cv_.wait_for(lock, std::chrono::milliseconds(100))) {
            scheduler_.check(c);
            if (!storage_reads_)
                break;
        }
        valid(key.first);
        if (blocks_.count(key) || pending_.count(key))
            return true;
        if (!evict && bytes_ + block_size > limit_)
            return false;
        if (!disk_->contains(key.first, b))
            return true;
        pending_.insert(key);
    }
    std::optional<DiskBlock> stored;
    try {
        stored = from_storage(key, true);
    } catch (const std::bad_alloc&) {
        // The game reads it itself.
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.erase(key);
    cv_.notify_all();
    valid(key.first);
    // The rest of the file has to be the version this block came from.
    if (stored && etags_.emplace(key.first, stored->tag).first->second == stored->tag) {
        ++disk_hits_;
        ++priority_[1].disk_hits;
        ++files_[key.first].disk_hits;
        insert_locked(key, std::move(stored->data));
        if (!evict)
            lru_.splice(lru_.begin(), lru_, std::prev(lru_.end()));
    }
    return true;
}
unsigned BlockCache::storage_reads() {
    std::lock_guard<std::mutex> lock(mutex_);
    return storage_reads_;
}
BlockCache::Bytes BlockCache::read(const Json& f, std::uint64_t offset, std::size_t size,
                                   std::uint8_t* source, const std::atomic_bool* cancel) {
    auto total = f.at("size_bytes").get<std::uint64_t>();
    Bytes out;
    if (offset >= total)
        return out;
    size = std::min<std::uint64_t>(size, total - offset);
    out.reserve(size);
    const auto last = (offset + size - 1) / block_size;
    while (size) {
        auto first = offset / block_size;
        auto b = fetch_run(f, first, last, false, cancel, source);
        auto pos = offset - first * block_size;
        if (pos >= b->size())
            throw StreamError(StreamCode::protocol, "Missing block bytes");
        auto n = std::min(size, b->size() - static_cast<std::size_t>(pos));
        out.insert(out.end(), b->data() + pos, b->data() + pos + n);
        offset += n;
        size -= n;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    valid(f.at("file_id").get<std::uint64_t>());
    return out;
}
void BlockCache::launch(std::uint64_t id, const std::vector<std::uint64_t>& blocks) {
    if (disk_)
        disk_->launch(id, blocks);
}
std::string BlockCache::version(const Json& f) const {
    return DiskCache::version(f, api_.server(), block_size);
}
void BlockCache::used(const Json& f, const std::vector<std::uint64_t>& blocks, bool launch) {
    if (!disk_)
        return;
    const auto id = f.at("file_id").get<std::uint64_t>();
    for (auto b : blocks) {
        if (!disk_->use(id, b, launch ? DiskCache::Rank::launch : DiskCache::Rank::read))
            continue;
        Block data;
        std::string tag;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto i = blocks_.find({id, b});
            auto e = etags_.find(id);
            if (i == blocks_.end() || e == etags_.end())
                continue;
            data = i->second.first;
            tag = e->second;
        }
        disk_->write(id, b, *data, tag, false);
    }
}
bool BlockCache::loaded(Key k) {
    std::lock_guard<std::mutex> lock(mutex_);
    return blocks_.count(k) != 0;
}
bool BlockCache::contains(Key k) {
    std::lock_guard<std::mutex> lock(mutex_);
    return blocks_.count(k) != 0 || (disk_ && disk_->contains(k.first, k.second));
}
void BlockCache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!pending_.empty())
        throw std::logic_error("Active downloads");
    blocks_.clear();
    lru_.clear();
    etags_.clear();
    invalid_.clear();
    bytes_ = 0;
}
BlockCache::Json BlockCache::stats_locked() const {
    return {{"cached_blocks", blocks_.size()},   {"cached_bytes", bytes_},
            {"downloaded_bytes", downloaded_},   {"cache_hits", hits_},
            {"cache_misses", misses_},           {"http_requests", requests_},
            {"evictions", evictions_},           {"pending_waits", waits_},
            {"pending_blocks", pending_.size()}, {"http_errors", errors_},
            {"disk_hits", disk_hits_},
            {"disk_bytes", disk_ ? disk_->total_bytes() : 0},
            {"disk_max_bytes", disk_ && disk_->usable() ? disk_->max_bytes : 0},
            {"disk_usable", disk_ && disk_->usable()}};
}
BlockCache::Json BlockCache::priority_stats_locked() const {
    return {{"foreground", priority_[0].json()}, {"background", priority_[1].json()}};
}
BlockCache::Json BlockCache::per_file_stats_locked() const {
    Json out = Json::object();
    for (auto& p : files_)
        out[std::to_string(p.first)] = p.second.json();
    return out;
}
BlockCache::Json BlockCache::stats() {
    std::lock_guard<std::mutex> lock(mutex_);
    return stats_locked();
}

BlockCache::Json BlockCache::priority_stats() {
    std::lock_guard<std::mutex> lock(mutex_);
    return priority_stats_locked();
}

BlockCache::Json BlockCache::file_stats(std::uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::uint64_t cached = 0;
    for (auto i = blocks_.lower_bound({id, 0}); i != blocks_.end() && i->first.first == id; ++i)
        cached += i->second.first->size();
    auto file = files_.find(id);
    auto out = file == files_.end() ? Counters{}.json() : file->second.json();
    out["cached_bytes"] = cached;
    out["total_cached_bytes"] = bytes_;
    out["max_cached_bytes"] = limit_;
    out["total_downloaded_bytes"] = downloaded_;
    out["disk_cached_bytes"] = disk_ ? disk_->file_bytes(id) : 0;
    out["total_disk_bytes"] = disk_ ? disk_->total_bytes() : 0;
    out["max_disk_bytes"] = disk_ && disk_->usable() ? disk_->max_bytes : 0;
    out["disk_usable"] = disk_ && disk_->usable();
    return out;
}
BlockCache::Json BlockCache::per_file_stats() {
    std::lock_guard<std::mutex> lock(mutex_);
    return per_file_stats_locked();
}

BlockCache::Json BlockCache::snapshot() {
    std::lock_guard<std::mutex> lock(mutex_);

    return {{"cache", stats_locked()},
            {"priority", priority_stats_locked()},
            {"files", per_file_stats_locked()}};
}

namespace {
// The bytes that can tell an archive from other files.
constexpr std::size_t archive_head_size = 262;

// The kinds of archive RomM looks into: zip, 7z, gzip, bzip2, xz and tar.
bool is_archive(const std::string& head) {
    auto has = [&](std::size_t offset, std::string_view magic) {
        return head.size() > offset && head.compare(offset, magic.size(), magic) == 0;
    };
    return has(0, "PK\x03\x04") || has(0, "7z\xBC\xAF\x27\x1C") || has(0, "\x1F\x8B") ||
           has(0, "BZh") || has(0, std::string_view("\xFD" "7zXZ\0", 6)) || has(257, "ustar");
}
} // namespace

bool BlockCache::verify(const Json& f) {
    auto id = f.at("file_id").get<std::uint64_t>(), size = f.at("size_bytes").get<std::uint64_t>();
    // Holds the lock only to look a block up: hashing a whole game takes seconds.
    auto find = [&](std::uint64_t b) -> Block {
        std::lock_guard<std::mutex> lock(mutex_);
        valid(id);
        auto i = blocks_.find({id, b});
        return i == blocks_.end() ? nullptr : i->second.first;
    };
#ifdef ROMM_CRYPTO_MBEDTLS
    crypto::Md5 ctx;
#else
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!ctx || EVP_DigestInit_ex(ctx.get(), EVP_md5(), nullptr) != 1)
        throw StreamError(StreamCode::integrity, "MD5 initialization failed");
#endif
    std::string head;
    for (std::uint64_t i = 0; i < size / block_size + (size % block_size != 0); ++i) {
        auto b = find(i);
        if (!b)
            return false;
        if (head.size() < archive_head_size)
            head.append(b->begin(),
                        b->begin() + std::min(b->size(), archive_head_size - head.size()));
#ifdef ROMM_CRYPTO_MBEDTLS
        if (!ctx.update(b->data(), b->size()))
#else
        if (EVP_DigestUpdate(ctx.get(), b->data(), b->size()) != 1)
#endif
            throw StreamError(StreamCode::integrity, "MD5 update failed");
    }
#ifdef ROMM_CRYPTO_MBEDTLS
    unsigned char digest[16];
    unsigned n = sizeof(digest);
    if (!ctx.finish(digest))
#else
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned n = 0;
    if (EVP_DigestFinal_ex(ctx.get(), digest, &n) != 1)
#endif
        throw StreamError(StreamCode::integrity, "MD5 finalization failed");
    if (!f.contains("md5_hash") || f["md5_hash"].is_null())
        return false;
    auto expected = f["md5_hash"].get<std::string>();
    if (expected.empty())
        return false;
    std::transform(expected.begin(), expected.end(), expected.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    std::string actual;
    for (unsigned i = 0; i < n; ++i) {
        actual += "0123456789abcdef"[digest[i] >> 4];
        actual += "0123456789abcdef"[digest[i] & 15];
    }
    if (actual != expected) {
        // RomM gives an archive the hash of the game in it, which says nothing about the file.
        if (is_archive(head))
            return false;
        std::lock_guard<std::mutex> lock(mutex_);
        invalidate(id, StreamCode::integrity);
        throw StreamError(StreamCode::integrity, "MD5 mismatch");
    }
    return true;
}
} // namespace romm
