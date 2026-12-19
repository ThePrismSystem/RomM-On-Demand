#pragma once
#include <algorithm>
#include "stored_loader.hpp"
#include <deque>
#include <thread>
#include <memory>
namespace romm {
// Fixed worker pool; each worker claims a run of consecutive queued blocks at a time. The blocks of
// the game's last launch go before all others.
class ProgressiveDownloader {
    struct Job {
        BlockCache::Json file;
        std::atomic_bool stop{false};
        std::deque<uint64_t> queue;
        std::set<uint64_t> inflight;
        bool rolling = false, finishing = false;
        std::optional<uint64_t> noted; // the last window in the recording
    };
    BlockCache& cache_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::map<uint64_t, std::shared_ptr<Job>> jobs_;
    std::map<uint64_t, std::pair<BlockCache::Json, uint64_t>> restart_;
    std::vector<std::thread> workers_;
    bool closed_ = false;
    size_t buffer_, maximum_;
    double fraction_;
    bool ahead_;
    uint64_t cursor_ = 0;
    bool have_cursor_ = false;
    LaunchReplay replay_;
    std::unique_ptr<StoredBlockLoader> loader_;
    void note(Trace::Kind kind, uint64_t id, uint64_t block, size_t blocks) {
        if (auto* t = cache_.trace()) {
            Trace::Record r;
            r.kind = kind;
            r.offset = block * cache_.block_size;
            r.size = static_cast<uint32_t>(blocks);
            t->add(r, id, Trace::Clock::now());
        }
    }
    void start_locked(const BlockCache::Json& f, uint64_t last) {
        auto id = f.at("file_id").get<uint64_t>();
        auto size = f.at("size_bytes").get<uint64_t>();
        if (closed_ || !size)
            return;
        auto old = jobs_.find(id);
        if (old != jobs_.end()) {
            if (old->second->stop)
                restart_[id] = {f, last};
            return;
        }
        auto j = std::make_shared<Job>();
        j->file = f;
        j->rolling = size > cache_.capacity();
        auto total = 1 + (size - 1) / cache_.block_size;
        if (j->rolling)
            fill(*j, last);
        else {
            auto n = std::min<uint64_t>(buffer_, total);
            auto tail = std::max(n, total - n);
            for (uint64_t b = 0; b < n; ++b)
                j->queue.push_back(b);
            for (uint64_t b = tail; b < total; ++b)
                j->queue.push_back(b);
            for (uint64_t b = n; b < tail; ++b)
                j->queue.push_back(b);
            note(Trace::Kind::window, id, 0, j->queue.size());
        }
        if (!j->queue.empty())
            jobs_[id] = j;
        cv_.notify_all();
    }
    void fill(Job& j, uint64_t last) {
        j.queue.clear();
        auto id = j.file.at("file_id").get<uint64_t>();
        auto total = 1 + (j.file.at("size_bytes").get<uint64_t>() - 1) / cache_.block_size;
        if (!ahead_ || last >= total - 1)
            return;
        auto count = std::min<uint64_t>(cache_.ahead_blocks(maximum_, fraction_), total - last - 1);
        for (uint64_t i = 0; i < count; ++i) {
            auto b = last + 1 + i;
            if (!j.inflight.count(b) && !cache_.contains({id, b}))
                j.queue.push_back(b);
        }
        if (std::exchange(j.noted, last) != last)
            note(Trace::Kind::window, id, last + 1, j.queue.size());
    }
    // Moves the blocks after a read to the front of a whole-file download, unless the block right
    // after it is downloaded or on its way: then the download is ahead of the game already.
    void follow(Job& j, uint64_t last) {
        auto id = j.file.at("file_id").get<uint64_t>();
        auto total = 1 + (j.file.at("size_bytes").get<uint64_t>() - 1) / cache_.block_size;
        auto next = last + 1;
        if (next >= total || j.queue.empty() || j.queue.front() == next ||
            j.inflight.count(next) || cache_.contains({id, next}))
            return;
        std::stable_sort(j.queue.begin(), j.queue.end(), [&](uint64_t a, uint64_t b) {
            return (a + total - next) % total < (b + total - next) % total;
        });
        note(Trace::Kind::window, id, next, j.queue.size());
    }
    void download(const BlockCache::Json& file, uint64_t next, uint64_t last,
                  const std::atomic_bool* stop) {
        const auto id = file.at("file_id").get<uint64_t>();
        while (next <= last) {
            if (cache_.contains({id, next})) {
                ++next;
                continue;
            }
            auto bytes = cache_.fetch_run(file, next, last, true, stop);
            if (bytes->empty())
                break;
            next += (bytes->size() + cache_.block_size - 1) / cache_.block_size;
        }
    }
    void download(const LaunchReplay::Claim& claim) {
        try {
            download(claim.file, claim.first, claim.last, claim.stop.get());
            replay_.done(claim);
        } catch (const StreamError& e) {
            replay_.failed(claim, e.code == StreamCode::network);
        } catch (...) {
            replay_.failed(claim, false);
        }
    }
    // Lets the threads look at the replay again.
    void wake() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
        }
        cv_.notify_all();
        loader_->wake();
    }
    void worker() {
        for (;;) {
            std::shared_ptr<Job> j;
            std::optional<LaunchReplay::Claim> claim;
            uint64_t id = 0, b = 0, last = 0;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [&] {
                    if (closed_ || (claim = replay_.claim_missing(cache_.run_blocks())))
                        return true;
                    for (auto& p : jobs_)
                        if (!p.second->stop && !p.second->queue.empty())
                            return true;
                    return false;
                });
                if (closed_)
                    return;
                if (claim) {
                    lock.unlock();
                    download(*claim);
                    continue;
                }
                auto pick = [&](auto first, auto end) {
                    for (auto i = first; i != end; ++i)
                        if (!i->second->stop && !i->second->queue.empty())
                            return i;
                    return jobs_.end();
                };
                auto i =
                    pick(have_cursor_ ? jobs_.upper_bound(cursor_) : jobs_.begin(), jobs_.end());
                if (i == jobs_.end())
                    i = pick(jobs_.begin(), jobs_.end());
                if (i == jobs_.end())
                    continue;
                id = i->first;
                cursor_ = id;
                have_cursor_ = true;
                j = i->second;
                b = last = j->queue.front();
                j->queue.pop_front();
                j->inflight.insert(b);
                while (!j->queue.empty() && j->queue.front() == last + 1 &&
                       last + 1 - b < cache_.run_blocks()) {
                    j->inflight.insert(++last);
                    j->queue.pop_front();
                }
            }
            try {
                download(j->file, b, last, &j->stop);
            } catch (...) {
                j->stop = true;
            }
            bool verify = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                for (auto k = b; k <= last; ++k)
                    j->inflight.erase(k);
                if (j->stop)
                    j->queue.clear();
                if (j->inflight.empty() && j->queue.empty() && !j->finishing) {
                    j->finishing = true;
                    verify = !j->rolling && !j->stop;
                } else
                    continue;
            }
            if (verify) {
                try {
                    cache_.verify(j->file);
                } catch (...) {
                    j->stop = true;
                }
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (j->stop)
                    j->queue.clear();
                if (!j->queue.empty() || !j->inflight.empty()) {
                    j->finishing = false;
                    cv_.notify_all();
                    continue;
                }
                jobs_.erase(id);
                note(Trace::Kind::settled, id, 0, 0);
                auto r = restart_.find(id);
                if (r != restart_.end()) {
                    auto next = std::move(r->second);
                    restart_.erase(r);
                    start_locked(next.first, next.second);
                }
            }
        }
    }

  public:
    explicit ProgressiveDownloader(BlockCache& cache, size_t buffer = 8, unsigned workers = 2,
                          bool ahead = true, size_t maximum = 64, double fraction = .25)
        : cache_(cache), buffer_(buffer), maximum_(maximum), fraction_(fraction), ahead_(ahead),
          replay_(cache) {
        if (!workers || !maximum || !(fraction > 0 && fraction <= 1))
            throw std::invalid_argument("Invalid progressive settings");
        try {
            loader_ = std::make_unique<StoredBlockLoader>(cache, replay_, ahead ? maximum : 0,
                                                         fraction);
            for (unsigned i = 0; i < workers; ++i)
                workers_.emplace_back([this] { worker(); });
        } catch (...) {
            shutdown();
            throw;
        }
    }
    ~ProgressiveDownloader() {
        shutdown();
    }
    // Fetches these blocks before anything else, as soon as their files are open, until the game
    // reads other data than that.
    void replay(LaunchOrder::Blocks blocks) {
        if (!ahead_)
            return;
        replay_.start(std::move(blocks));
        wake();
    }
    void end_replay() {
        replay_.end();
    }
    void opened(const BlockCache::Json& f) {
        replay_.opened(f);
        wake();
    }
    // Notes a read of the game. Returns whether the replay takes care of what comes next.
    bool expected(uint64_t id, uint64_t first, uint64_t last) {
        const bool expected = replay_.read(id, first, last);
        wake();
        return expected;
    }
    void start(const BlockCache::Json& f, uint64_t last = 0) {
        const bool replaying = replay_.active();
        loader_->read(f, last, !replaying);
        if (replaying && f.at("size_bytes").get<uint64_t>() > cache_.capacity())
            return;
        std::lock_guard<std::mutex> lock(mutex_);
        start_locked(f, last);
    }
    void notify_read(const BlockCache::Json& f, uint64_t offset, size_t size) {
        auto total = f.at("size_bytes").get<uint64_t>();
        if (!size || offset >= total)
            return;
        auto last = (offset + std::min<uint64_t>(size, total - offset) - 1) / cache_.block_size;
        auto id = f.at("file_id").get<uint64_t>();
        loader_->read(f, last);
        std::lock_guard<std::mutex> lock(mutex_);
        if (closed_)
            return;
        if (total <= cache_.capacity()) {
            auto i = jobs_.find(id);
            // Without a job the download is done, or failed, as when the network was away.
            if (i == jobs_.end() && last < (total - 1) / cache_.block_size &&
                !cache_.contains({id, last + 1})) {
                start_locked(f, last);
                i = jobs_.find(id);
            }
            if (i != jobs_.end() && !i->second->stop)
                follow(*i->second, last);
            return;
        }
        if (!ahead_)
            return;
        auto i = jobs_.find(id);
        if (i == jobs_.end())
            start_locked(f, last);
        else if (i->second->stop) {
            if (restart_.count(id))
                restart_[id] = {f, last};
        } else {
            fill(*i->second, last);
            cv_.notify_all();
        }
    }
    void stop(uint64_t id) {
        replay_.closed(id);
        loader_->stop(id);
        std::lock_guard<std::mutex> lock(mutex_);
        restart_.erase(id);
        auto i = jobs_.find(id);
        if (i != jobs_.end()) {
            i->second->stop = true;
            i->second->queue.clear();
            if (i->second->inflight.empty() && !i->second->finishing)
                jobs_.erase(i);
        }
        cv_.notify_all();
    }
    bool idle() {
        std::lock_guard<std::mutex> lock(mutex_);
        return jobs_.empty() && restart_.empty() && loader_->idle() && replay_.idle();
    }
    // Whether the file's background download is running.
    bool downloading(uint64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto i = jobs_.find(id);
        return i != jobs_.end() && !i->second->stop;
    }
    void shutdown() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
            restart_.clear();
            for (auto& p : jobs_)
                p.second->stop = true;
            cv_.notify_all();
        }
        if (loader_)
            loader_->shutdown();
        for (auto& t : workers_)
            if (t.joinable())
                t.join();
        std::lock_guard<std::mutex> lock(mutex_);
        jobs_.clear();
    }
};
} // namespace romm
