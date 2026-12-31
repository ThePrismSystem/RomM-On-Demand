#pragma once
#include "romm_api.hpp"
#include "trace.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>
namespace romm {
// Downloaded blocks kept on local storage, one file per block, so they outlive the process.
//
// Everything lives in `<directory>/romm-cache-v1`, in one directory per version of a RomM file.
// Its name comes from what the catalog says about the file (server, id, path, size, hash and
// modification time) and the block size, so a file that changes never meets its old blocks. The
// server's ETag is kept in it too; every block ends with a checksum that also covers the ETag.
//
// When the cache is full, the blocks no game has read are deleted first, and of those the one that
// was used longest ago. How much each block is worth (Rank) is kept in the file `ranks`, one byte
// per block of the file, stored or not.
//
// One thread writes, deletes and, first of all, indexes what is stored. Nothing waits for the
// index: until it is ready, stored blocks are looked up on the drive, `file_bytes` and
// `total_bytes` are 0, and writes queue.
class DiskCache {
  public:
    using Bytes = std::vector<unsigned char>;
    using Json = RomMApi::Json;
    using FreeSpace = std::function<std::uint64_t(const std::filesystem::path&)>;
    struct Block {
        Bytes data;
        std::string tag; // the ETag it was downloaded with
    };
    // What is deleted last comes last.
    enum class Rank : std::uint8_t {
        unread, // downloaded ahead
        read,   // by the game
        launch  // read while the game started
    };
    static constexpr std::size_t ranks = 3;
    static constexpr const char* folder = "romm-cache-v1";
    static constexpr std::size_t checksum_bytes = 8;
    static constexpr std::uint64_t reserve_default = 1ULL << 30;
    static constexpr std::size_t pending_default = 64u << 20;
    DiskCache(std::filesystem::path directory, std::uint64_t max_bytes, std::size_t block_size,
              FreeSpace free_space = {}, std::uint64_t reserve_bytes = reserve_default,
              std::size_t max_pending_bytes = pending_default, Trace* trace = nullptr);
    // Drops the blocks still queued for writing.
    ~DiskCache();
    DiskCache(const DiskCache&) = delete;
    DiskCache& operator=(const DiskCache&) = delete;
    bool usable() const;
    // The most data the cache can hold now: the limit, or less when the drive is nearly full, and
    // nothing while the drive refuses writes.
    std::uint64_t capacity();
    // Makes a file's blocks readable and writable, deleting what is stored for another version.
    void attach(const Json& file, const std::string& server = {});
    bool contains(std::uint64_t id, std::uint64_t block);
    std::optional<Block> read(std::uint64_t id, std::uint64_t block);
    // Queues a block downloaded with the ETag `tag`; blocks stored with another tag are deleted.
    // With `wait` false nothing waits for a full queue: a block the game has read replaces unread
    // ones there, and any other is dropped.
    void write(std::uint64_t id, std::uint64_t block, Bytes data, const std::string& tag,
               bool wait);
    // Raises a block's rank. Returns whether the block is neither stored nor about to be.
    bool use(std::uint64_t id, std::uint64_t block, Rank rank = Rank::read);
    // Says which of a file's blocks are read while the game starts. Those that were before count
    // as read from now on.
    void launch(std::uint64_t id, const std::vector<std::uint64_t>& blocks);
    // Names the version of a file, as the catalog describes it.
    static std::string version(const Json& file, const std::string& server, std::size_t block_size);
    // Names what a file has in it, the same for every server: by its size and its hash, or without
    // a hash by its first block. Empty when both are missing. Can be part of a file's name.
    static std::string content(const Json& file, std::size_t block_size,
                               const std::vector<unsigned char>* first_block);
    void remove(std::uint64_t id);
    // Deletes everything stored. Returns whether the drive allowed it.
    bool clear();
    // Returns once the stored blocks are indexed and all queued work is finished.
    void flush();
    std::uint64_t file_bytes(std::uint64_t id);
    std::uint64_t total_bytes();
    const std::uint64_t max_bytes;
    // Deletes `directory/romm-cache-v1` and nothing else. Returns whether it is gone.
    static bool erase_directory(const std::filesystem::path& directory);

  private:
    using Key = std::pair<std::uint64_t, std::uint64_t>;
    struct Entry {
        std::uint64_t size;
        Rank rank;
        std::list<Key>::iterator lru;
    };
    using Ranks = std::vector<unsigned char>;
    struct File {
        std::string dir;
        std::uint64_t size;
        std::optional<std::string> tag; // of the stored blocks, once there are any
        Ranks ranks;                    // empty while all are unread
        bool changed = false;           // `ranks`, since they were saved
    };
    struct Job {
        std::uint64_t id, block;
        Bytes data;
    };
    using Clock = std::chrono::steady_clock;
    // An app can be ended at any time, so ranks are saved while a game runs.
    static constexpr std::chrono::seconds save_interval{5};
    const std::filesystem::path root_;
    const std::size_t block_size_;
    FreeSpace free_space_;
    const std::uint64_t reserve_;
    const std::size_t max_pending_;
    Trace* const trace_;
    std::atomic_bool usable_{false}, closed_{false};
    std::mutex mutex_;
    std::condition_variable cv_;
    std::map<std::uint64_t, File> attached_;
    // What is stored, for eviction and totals.
    std::map<Key, Entry> entries_;
    std::array<std::list<Key>, ranks> lru_; // by rank
    std::map<std::uint64_t, std::string> stored_; // the directory each file's entries are in
    std::uint64_t total_ = 0, free_ = 0;
    bool indexed_ = false, failing_ = false;
    bool busy_ = false; // while the writer thread or clear() changes the folder
    // Threads that have a file in the folder open without the lock. clear() waits until there are
    // none: Windows doesn't move or delete a folder while a file in it is open.
    unsigned reading_ = 0;
    // Counts one of those threads, from its construction under the lock to its destruction.
    struct Reading {
        explicit Reading(DiskCache& owner) : cache(owner) {
            ++cache.reading_;
        }
        Reading(const Reading&) = delete;
        Reading& operator=(const Reading&) = delete;
        ~Reading();
        DiskCache& cache;
    };
    std::set<std::uint64_t> forgotten_; // files removed before the index was ready
    std::deque<Job> queue_;
    std::size_t pending_ = 0;
    std::optional<Key> storing_; // the block being written, unless its file was removed since
    std::optional<Clock::time_point> unsaved_; // since when there are ranks to save
    unsigned flushing_ = 0;
    std::deque<std::filesystem::path> trash_; // deleted one file at a time, between writes
    std::uint64_t trashed_ = 0;
    std::thread writer_;
    std::filesystem::path block_path(const std::string& dir, std::uint64_t block) const;
    std::uint64_t expected_size(std::uint64_t file_size, std::uint64_t block) const;
    std::uint64_t capacity_locked() const;
    // Reads the ranks saved for a file of `size` bytes.
    Ranks load_ranks(const std::string& dir, std::uint64_t size) const;
    void save_ranks();
    static Rank rank_of(const Ranks& ranks, std::uint64_t block);
    void set_rank_locked(Key key, File& file, Rank rank);
    void run();
    void index();
    void store(const Job& job);
    void add_locked(Key key, std::uint64_t size, Rank rank);
    void drop_locked(Key key);
    // Takes at least `bytes` of the blocks for which `may_go` is true out of the index, the least
    // needed first, and returns their files. Takes none when there aren't enough.
    template <class F>
    std::optional<std::vector<std::filesystem::path>> evict_locked(std::uint64_t bytes, F may_go);
    // Forgets a file's blocks, stored and queued, and puts their directory in the trash.
    void forget_locked(std::uint64_t id);
    // Renames an entry of the folder, which is quick, for the writer thread to delete. Returns
    // whether it is out of the way.
    bool trash_locked(const std::string& name);
    template <class F> void drop_queued_locked(F matches);
};
} // namespace romm
