#pragma once
#include "romm_api.hpp"
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>
namespace romm {
// Downloaded blocks kept on local storage, one file per block, so they outlive the process.
//
// Everything lives in `<directory>/romm-cache-v1`, one directory per RomM file identity (file id,
// size, block size and the file's modification time on the server), so a file that changes on the server
// never meets its old blocks. Blocks are written to a temporary name and renamed, so a block file
// that exists is complete. The block read longest ago is deleted first when the cache is full.
//
// Opening doesn't wait for the stored blocks to be indexed: the writer thread indexes them first.
// Until then `contains`, `file_bytes` and `total_bytes` see only part of the cache, and `read`,
// `set_etag`, `remove`, `clear` and `flush` wait for the index.
class DiskCache {
  public:
    using Bytes = std::vector<unsigned char>;
    using Json = RomMApi::Json;
    using FreeSpace = std::function<std::uint64_t(const std::filesystem::path&)>;
    static constexpr const char* folder = "romm-cache-v1";
    // `before_index` runs right before the stored blocks are indexed.
    DiskCache(std::filesystem::path directory, std::uint64_t max_bytes, std::size_t block_size,
              FreeSpace free_space = {}, std::uint64_t reserve_bytes = 1ULL << 30,
              std::size_t max_pending_bytes = 64u << 20, std::function<void()> before_index = {});
    ~DiskCache();
    DiskCache(const DiskCache&) = delete;
    DiskCache& operator=(const DiskCache&) = delete;
    bool usable() const;
    // Makes a file's blocks readable and writable, deleting what is stored for an older identity
    // of the same file id.
    void attach(const Json& file);
    bool contains(std::uint64_t id, std::uint64_t block);
    std::optional<Bytes> read(std::uint64_t id, std::uint64_t block);
    // Queues a block for writing. With `wait` false the block is dropped when the queue is full.
    void write(std::uint64_t id, std::uint64_t block, Bytes data, bool wait);
    std::optional<std::string> etag(std::uint64_t id);
    // Records the server's ETag for a file; a different stored tag drops the file's blocks first.
    void set_etag(std::uint64_t id, const std::string& tag);
    void remove(std::uint64_t id);
    void clear();
    // Returns once the stored blocks are indexed and every queued write is finished.
    void flush();
    std::uint64_t file_bytes(std::uint64_t id);
    std::uint64_t total_bytes();
    const std::uint64_t max_bytes;
    // Deletes `directory/romm-cache-v1` and nothing else.
    static void erase_directory(const std::filesystem::path& directory);

  private:
    using Key = std::pair<std::uint64_t, std::uint64_t>;
    struct Entry {
        std::string dir;
        std::uint64_t size;
        std::list<Key>::iterator lru;
    };
    struct Identity {
        std::string dir;
        std::uint64_t size;
    };
    struct Job {
        std::uint64_t id, block, epoch;
        std::string dir;
        Bytes data;
    };
    const std::filesystem::path root_;
    const std::size_t block_size_;
    FreeSpace free_space_;
    std::function<void()> before_index_;
    const std::uint64_t reserve_;
    const std::size_t max_pending_;
    bool usable_ = false;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::map<Key, Entry> entries_;
    std::list<Key> lru_;
    std::map<std::uint64_t, Identity> attached_;
    std::map<std::uint64_t, std::string> stored_;
    std::map<std::uint64_t, std::uint64_t> epochs_;
    std::deque<Job> queue_;
    std::size_t pending_ = 0;
    std::uint64_t total_ = 0;
    bool indexed_ = false;
    std::atomic_bool closed_{false};
    std::thread writer_;
    std::filesystem::path block_path(const std::string& dir, std::uint64_t block) const;
    std::uint64_t expected_size(std::uint64_t file_size, std::uint64_t block) const;
    void index();
    void wait_indexed(std::unique_lock<std::mutex>& lock);
    void run();
    void store(Job job);
    // Removes a file id's index entries and returns its directory to delete, if any.
    std::optional<std::filesystem::path> forget_locked(std::uint64_t id);
    std::vector<std::filesystem::path> evict_locked();
};
} // namespace romm
