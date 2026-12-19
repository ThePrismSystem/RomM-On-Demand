#pragma once
#include "launch.hpp"
#include <thread>
namespace romm {
// Moves the stored blocks of open files to RAM before the game reads them, one block at a time:
// first those of the game's last launch, then the blocks after the latest read, then the rest of
// the file while RAM has room for it.
class StoredBlockLoader {
    struct File {
        BlockCache::Json file;
        std::uint64_t total;
        std::uint64_t next = 0, ahead = 0; // the blocks to load after the latest read
        std::uint64_t other = 0, rest = 0; // the blocks to load into free RAM
        std::uint64_t last = 0;            // the last block of the latest read
        std::atomic_bool stop{false};
    };
    BlockCache& cache_;
    LaunchReplay& replay_;
    const std::size_t maximum_;
    const double fraction_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::map<std::uint64_t, std::shared_ptr<File>> files_;
    std::uint64_t latest_ = 0; // the file that was read last
    bool busy_ = false, closed_ = false;
    std::thread thread_;

    static bool waiting(const File& f) {
        return f.ahead || f.rest;
    }
    std::shared_ptr<File> pick() {
        auto i = files_.find(latest_);
        if (i != files_.end() && waiting(*i->second))
            return i->second;
        for (auto& f : files_)
            if (waiting(*f.second))
                return f.second;
        return nullptr;
    }
    void follow(File& f, std::uint64_t last) {
        f.last = last;
        f.next = last + 1;
        f.ahead = last + 1 < f.total
                      ? std::min(cache_.ahead_blocks(maximum_, fraction_), f.total - last - 1)
                      : 0;
    }
    void run() {
        std::unique_lock<std::mutex> lock(mutex_);
        for (;;) {
            std::shared_ptr<File> f;
            std::optional<LaunchReplay::Claim> claim;
            cv_.wait(lock, [&] {
                return closed_ || (claim = replay_.claim_stored()) || (f = pick());
            });
            if (closed_)
                return;
            if (claim) {
                lock.unlock();
                try {
                    cache_.load_stored(claim->file, claim->first, true, claim->stop.get());
                } catch (...) {
                    // closed, or no longer valid
                }
                replay_.done(*claim);
                lock.lock();
                continue;
            }
            const bool ahead = f->ahead != 0;
            std::uint64_t block;
            if (ahead) {
                block = f->next++;
                --f->ahead;
            } else {
                block = f->other;
                f->other = (f->other + 1) % f->total;
                --f->rest;
            }
            busy_ = true;
            lock.unlock();
            bool room = true, failed = false;
            try {
                room = cache_.load_stored(f->file, block, ahead, &f->stop);
            } catch (...) {
                failed = true; // closed, or no longer valid
            }
            lock.lock();
            busy_ = false;
            if (!room)
                f->rest = 0;
            if (failed)
                f->ahead = f->rest = 0;
        }
    }

  public:
    // Reads ahead like ProgressiveDownloader. With `maximum` 0 it does nothing.
    StoredBlockLoader(BlockCache& cache, LaunchReplay& replay, std::size_t maximum, double fraction)
        : cache_(cache), replay_(replay), maximum_(maximum), fraction_(fraction) {
        if (cache_.stores() && maximum_)
            thread_ = std::thread([this] { run(); });
    }
    ~StoredBlockLoader() {
        shutdown();
    }
    // The replay may have something to load.
    void wake() {
        std::lock_guard<std::mutex> lock(mutex_);
        cv_.notify_all();
    }
    // Follows a file's reads, of which the latest ended in block `last`. Without `ahead`, only the
    // rest of the file is loaded.
    void read(const BlockCache::Json& file, std::uint64_t last, bool ahead = true) {
        const auto id = file.at("file_id").get<std::uint64_t>(),
                   size = file.at("size_bytes").get<std::uint64_t>();
        std::lock_guard<std::mutex> lock(mutex_);
        if (closed_ || !thread_.joinable() || !size)
            return;
        latest_ = id;
        auto& f = files_[id];
        if (f && f->last == last)
            return;
        if (!f) {
            f = std::make_shared<File>();
            f->file = file;
            f->total = 1 + (size - 1) / cache_.block_size;
            f->other = last % f->total;
            f->rest = f->total;
        }
        if (ahead)
            follow(*f, last);
        cv_.notify_all();
    }
    void stop(std::uint64_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto i = files_.find(id);
        if (i == files_.end())
            return;
        i->second->stop = true;
        files_.erase(i);
    }
    bool idle() {
        std::lock_guard<std::mutex> lock(mutex_);
        return !busy_ && !pick();
    }
    void shutdown() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
            for (auto& f : files_)
                f.second->stop = true;
            cv_.notify_all();
        }
        if (thread_.joinable())
            thread_.join();
    }
};
} // namespace romm
