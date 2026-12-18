#include "streaming.hpp"
#include <algorithm>
#include <cmath>
#include <thread>
#include "crypto_backend.hpp"
#ifndef ROMM_CRYPTO_MBEDTLS
#include <openssl/evp.h>
#endif
#include <curl/curl.h>
#include <ctime>
#include <cctype>
namespace romm {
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
                       double d, HttpOptions o)
    : block_size(b), max_size(m), api_(a), scheduler_(s), attempts_(n), delay_(d), options_(std::move(o)) {
    if (!b || m < b || !n || !(d >= 0))
        throw std::invalid_argument("Invalid cache settings");
}
void BlockCache::valid(std::uint64_t id) {
    auto i = invalid_.find(id);
    if (i != invalid_.end())
        throw StreamError(i->second, "Invalidated remote file");
}
void BlockCache::invalidate(std::uint64_t id, StreamCode code) {
    invalid_[id] = code;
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
BlockCache::Block BlockCache::fetch(const Json& f, std::uint64_t b, bool bg,
                                    const std::atomic_bool* c) {
    for (unsigned i = 0;; ++i) {
        try {
            return once(f, b, bg, c);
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
BlockCache::Block BlockCache::once(const Json& f, std::uint64_t b, bool bg,
                                   const std::atomic_bool* c) {
    auto id = f.at("file_id").get<std::uint64_t>(), size = f.at("size_bytes").get<std::uint64_t>();
    if (!size || b > (size - 1) / block_size)
        return std::make_shared<const Bytes>();
    Key key{id, b};
    auto start = b * block_size;
    auto count = std::min<std::uint64_t>(block_size, size - start);
    auto end = start + count - 1;
    auto hit = [&] {
        auto& v = blocks_.at(key);
        lru_.splice(lru_.end(), lru_, v.second);
        ++hits_;
        ++priority_[bg].hits;
        ++files_[id].hits;
        return v.first;
    };
    for (;;) {
        scheduler_.check(c);
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (pending_.count(key))
                ++waits_;
            while (pending_.count(key)) {
                scheduler_.check(c);
                cv_.wait_for(lock, std::chrono::milliseconds(100));
            }
            valid(id);
            if (blocks_.count(key))
                return hit();
        }
        RequestScheduler::Slot slot(scheduler_, bg, c);
        std::map<std::string, std::string> headers{
            {"Range", "bytes=" + std::to_string(start) + "-" + std::to_string(end)}};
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
            pending_.insert(key);
            ++misses_;
            ++requests_;
            ++priority_[bg].misses;
            ++priority_[bg].requests;
            ++files_[id].requests;
            ++files_[id].misses;
        }
        auto started = std::chrono::steady_clock::now();
        try {
            auto options = options_;
            options.maximum_response_bytes = static_cast<std::size_t>(count) + 1;
            options.cancelled = [this, c] { return scheduler_.cancelled(c); };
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
            if (r.status != 206 || r.headers["content-range"] != "bytes " + std::to_string(start) +
                                                                     "-" + std::to_string(end) +
                                                                     "/" + std::to_string(size))
                throw StreamError(StreamCode::protocol, "Invalid range response");
            auto tag = r.headers["etag"];
            auto encoding = r.headers["content-encoding"];
            std::transform(encoding.begin(), encoding.end(), encoding.begin(),
                           [](unsigned char x) { return std::tolower(x); });
            if (tag.empty() || tag.rfind("W/", 0) == 0 ||
                (!encoding.empty() && encoding != "identity"))
                throw StreamError(StreamCode::protocol, "Invalid content headers");
            if (r.body.size() != count)
                throw StreamError(StreamCode::network, "Incorrect response size");
            auto block = std::make_shared<const Bytes>(std::move(r.body));
            std::lock_guard<std::mutex> lock(mutex_);
            valid(id);
            if (etags_.count(id) && etags_.at(id) != tag)
                throw StreamError(StreamCode::changed, "ETag changed");
            etags_[id] = tag;
            while (bytes_ > max_size - block->size()) {
                auto k = lru_.front();
                bytes_ -= blocks_.at(k).first->size();
                blocks_.erase(k);
                lru_.pop_front();
                ++evictions_;
            }
            lru_.push_back(key);
            try {
                blocks_.emplace(key, std::make_pair(block, std::prev(lru_.end())));
            } catch (...) {
                lru_.pop_back();
                throw;
            }
            bytes_ += block->size();
            downloaded_ += block->size();
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - started)
                               .count();
            priority_[bg].bytes += block->size();
            files_[id].bytes += block->size();
            priority_[bg].time_ms += elapsed;
            files_[id].time_ms += elapsed;
            pending_.erase(key);
            cv_.notify_all();
            return block;
        } catch (const StreamError& e) {
            std::lock_guard<std::mutex> lock(mutex_);
            pending_.erase(key);
            ++errors_;
            ++priority_[bg].errors;
            ++files_[id].errors;
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - started)
                                     .count();
            priority_[bg].time_ms += elapsed;
            files_[id].time_ms += elapsed;
            cv_.notify_all();
            if (e.code == StreamCode::changed || e.code == StreamCode::integrity)
                invalidate(id, e.code);
            throw;
        } catch (...) {
            std::lock_guard<std::mutex> lock(mutex_);
            pending_.erase(key);
            ++errors_;
            ++priority_[bg].errors;
            ++files_[id].errors;
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - started)
                                     .count();
            priority_[bg].time_ms += elapsed;
            files_[id].time_ms += elapsed;
            cv_.notify_all();
            throw;
        }
    }
}
BlockCache::Bytes BlockCache::read(const Json& f, std::uint64_t offset, std::size_t size) {
    auto total = f.at("size_bytes").get<std::uint64_t>();
    Bytes out;
    if (offset >= total)
        return out;
    size = std::min<std::uint64_t>(size, total - offset);
    out.reserve(size);
    while (size) {
        auto b = fetch(f, offset / block_size);
        auto pos = offset % block_size;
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
bool BlockCache::contains(Key k) {
    std::lock_guard<std::mutex> lock(mutex_);
    return blocks_.count(k) != 0;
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
            {"pending_blocks", pending_.size()}, {"http_errors", errors_}};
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
    for (std::uint64_t i = 0; i < size / block_size + (size % block_size != 0); ++i) {
        auto b = find(i);
        if (!b)
            return false;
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
        std::lock_guard<std::mutex> lock(mutex_);
        invalidate(id, StreamCode::integrity);
        throw StreamError(StreamCode::integrity, "MD5 mismatch");
    }
    return true;
}
} // namespace romm
