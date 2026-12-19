#pragma once
#include "romm_api.hpp"
#include "memory.hpp"
#include "trace.hpp"
#include <atomic>
#include <condition_variable>
#include <functional>
#include <list>
#include <memory>
#include <set>
#include <mutex>
#include <optional>
#include <chrono>
#include <thread>
namespace romm {
class DiskCache;
enum class StreamCode {
    network,
    authentication,
    unavailable,
    changed,
    integrity,
    cancelled,
    protocol
};
struct StreamError : std::runtime_error {
    StreamCode code;
    double retry_after;
    StreamError(StreamCode c, const char* message, double delay = 0)
        : std::runtime_error(message), code(c), retry_after(delay) {}
};
class RequestScheduler {
    std::mutex mutex_;
    std::condition_variable cv_;
    bool closed_ = false;
    unsigned capacity_[2], active_[2] = {}, waiting_[2] = {};

  public:
    explicit RequestScheduler(unsigned foreground = 1, unsigned background = 2);
    class Slot {
        RequestScheduler& owner_;
        unsigned p_;

      public:
        Slot(RequestScheduler&, bool, const std::atomic_bool*);
        ~Slot();
        Slot(const Slot&) = delete;
        Slot& operator=(const Slot&) = delete;
    };
    void check(const std::atomic_bool* cancel = nullptr);
    bool cancelled(const std::atomic_bool* cancel = nullptr);
    void shutdown();
    void wake();
};
class BlockCache {
  public:
    using Bytes = std::vector<unsigned char>;
    // Cached blocks are shared with their readers, so that no block is copied under the lock.
    using Block = std::shared_ptr<const Bytes>;
    struct DiskBlock {
        Block data;
        std::string tag;
    };
    using Json = RomMApi::Json;
    using Key = std::pair<std::uint64_t, std::uint64_t>;
    BlockCache(RomMApi&, RequestScheduler&, std::size_t block = 1048576,
               std::size_t capacity = 2147483648ULL, unsigned attempts = 3, double delay = .5,
               HttpOptions options = {}, DiskCache* disk = nullptr, Trace* trace = nullptr);
    ~BlockCache();
    using Available = std::function<std::optional<std::uint64_t>()>;
    // Keeps the cache from using the last `reserve` bytes of memory that are available to apps,
    // measured again and again while it holds data. Call it once, before reading.
    void keep_free(std::uint64_t reserve, Available available = [] { return available_memory(); },
                   std::chrono::milliseconds interval = std::chrono::seconds(1));
    // The most bytes the cache may hold now: `max_size`, or less while memory is short.
    std::size_t limit();
    Bytes fetch(const Json&, std::uint64_t, bool background = false,
                const std::atomic_bool* cancel = nullptr);
    // Bytes from the start of block `first`: that block alone when it is cached, otherwise it and
    // the missing blocks after it, up to `last`, downloaded in one request.
    // Adds to `source` where the data came from, as Trace::Source bits.
    Block fetch_run(const Json&, std::uint64_t first, std::uint64_t last, bool background = false,
                    const std::atomic_bool* cancel = nullptr, std::uint8_t* source = nullptr);
    // The most blocks one request may download.
    std::uint64_t run_blocks() const;
    // How many blocks to read ahead: a part of what the cache may hold now, up to `maximum`.
    std::uint64_t ahead_blocks(std::size_t maximum, double fraction);
    // Tells that the game read these blocks, and whether that was while it started: storage keeps
    // them longest, and stores those it lacks from RAM.
    void used(const Json& file, const std::vector<std::uint64_t>& blocks, bool launch = false);
    // Tells which of a file's blocks the game will read while it starts.
    void launch(std::uint64_t id, const std::vector<std::uint64_t>& blocks);
    // Names the version of a file, as the catalog describes it.
    std::string version(const Json& file) const;
    // The larger of the RAM cache and a usable storage cache.
    std::uint64_t capacity();
    // Lets the storage cache keep a file's blocks. Call it before reading the file.
    void attach(const Json&);
    // Whether there is a storage cache.
    bool stores() const {
        return disk_ != nullptr;
    }
    // Moves a stored block to RAM, after the game's own reads from storage. Returns false when that
    // needs room and `evict` doesn't allow making some. Such a block is also the first to be
    // evicted.
    bool load_stored(const Json&, std::uint64_t block, bool evict, const std::atomic_bool* cancel);
    // The recording to add to, or null while there is none.
    Trace* trace() const {
        return trace_ && trace_->on() ? trace_ : nullptr;
    }
    // The game's reads that are waiting for storage.
    unsigned storage_reads();
    Bytes read(const Json&, std::uint64_t offset, std::size_t size, std::uint8_t* source = nullptr,
               const std::atomic_bool* cancel = nullptr);
    bool verify(const Json&);
    // Whether a block is in RAM or in the storage cache.
    bool contains(Key);
    // Whether a block is in RAM.
    bool loaded(Key);
    void clear();
    Json stats();
    Json priority_stats();
    Json per_file_stats();
    // One file's counters and bytes in memory, with the cache's totals.
    Json file_stats(std::uint64_t id);
    Json snapshot();
    const std::size_t block_size, max_size;
    std::size_t max_run_bytes = std::size_t{8} << 20;
    // What the cache may always use, however short memory is.
    std::size_t minimum_size = std::size_t{128} << 20;
    // The longest that one background request makes way for the game. Its connection times out
    // after a minute.
    std::chrono::milliseconds max_hold{10000};
    // Without data for this long, a request is tried again on a new connection. Each further
    // attempt waits twice as long, for servers whose drive has to start up first.
    std::chrono::milliseconds silence{10000};

  private:
    RomMApi& api_;
    RequestScheduler& scheduler_;
    unsigned attempts_;
    double delay_;
    HttpOptions options_;
    DiskCache* disk_;
    Trace* trace_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::set<Key> pending_; // on their way to RAM
    unsigned storage_reads_ = 0;
    unsigned game_transfers_ = 0;   // the game's own requests whose data is arriving
    std::multiset<Key> game_waits_; // pending blocks that the game waits for
    std::list<Key> lru_;
    std::map<Key, std::pair<Block, std::list<Key>::iterator>> blocks_;
    std::map<std::uint64_t, std::string> etags_;
    std::map<std::uint64_t, StreamCode> invalid_;
    std::size_t bytes_ = 0, limit_;
    std::condition_variable memory_cv_;
    bool closing_ = false;
    std::thread memory_; // measures it
    std::uint64_t hits_ = 0, misses_ = 0, requests_ = 0, downloaded_ = 0, evictions_ = 0,
                  errors_ = 0, waits_ = 0, disk_hits_ = 0;
    struct Counters {
        uint64_t requests = 0, bytes = 0, hits = 0, misses = 0, errors = 0, time_ms = 0,
                 disk_hits = 0;
        Json json() const {
            return {{"http_requests", requests}, {"downloaded_bytes", bytes},
                    {"cache_hits", hits},        {"cache_misses", misses},
                    {"http_errors", errors},     {"http_time_ms", time_ms},
                    {"disk_hits", disk_hits}};
        }
    };
    Counters priority_[2];
    std::map<uint64_t, Counters> files_;
    struct GameWait;
    struct GameTransfer;
    Json stats_locked() const;
    Json priority_stats_locked() const;
    Json per_file_stats_locked() const;
    void valid(std::uint64_t);
    void invalidate(std::uint64_t, StreamCode);
    void watch_memory(std::uint64_t reserve, const Available&, std::chrono::milliseconds interval);
    // Evicts the least recently used blocks until `size` more bytes fit.
    void make_room_locked(std::size_t size);
    // Adds a block to RAM, evicting the least recently used blocks to make room.
    void insert_locked(Key, Block);
    Block once(const Json&, std::uint64_t, std::uint64_t, bool, const std::atomic_bool*,
               std::uint8_t& source, unsigned attempt);
    // Called between the pieces of a background request that still has blocks `next` to `last` to
    // come. Waits while other data that the game waits for arrives, and adds that time to `held`.
    void make_way(std::uint64_t id, std::uint64_t next, std::uint64_t last, const std::atomic_bool*,
                  std::chrono::steady_clock::duration& held);
    // Reads a block from storage, for the recording too.
    std::optional<DiskBlock> from_storage(Key, bool background);
};
} // namespace romm
