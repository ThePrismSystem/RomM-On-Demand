#pragma once
// Records what a play session does to the caches: every read and where its data came from, every
// download, the use of storage, and the slow frames the host reports. For finding out where a game
// waits, and for replaying the same reads against other settings (tools/trace).
//
// The file starts with "RMTR", a version, the length of a JSON header and that header; fixed-size
// records follow, in the order in which things ended. Files appear by number only.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <thread>
#include <vector>
#include <nlohmann/json.hpp>
namespace romm {
class Trace {
  public:
    using Clock = std::chrono::steady_clock;
    enum class Kind : std::uint8_t {
        file = 1,      // a file's number; offset: its size, size: its id in RomM
        read,          // by the host; detail: Source bits
        request,       // to the server; detail: Flag bits
        storage_read,  // detail: Flag bits
        storage_write, // detail: Flag bits
        storage_delete,
        window,   // read-ahead moved; offset: its start, size: the blocks to fetch
        eviction, // from RAM; offset: the block's
        settled,  // a file's background download has nothing left to do
        frame,    // a slow one, reported by the host
        lost,     // size: the records that were dropped because writing fell behind
        memory    // offset: the bytes the RAM cache may hold; size: the MiB available to apps
    };
    // Where a read's data came from. A read over several blocks can have more than one.
    enum Source : std::uint8_t { ram = 1, storage = 2, waited = 4, network = 8, error = 128 };
    enum Flag : std::uint8_t { background = 1, missing = 2, failed = 128 };
    struct Record {
        std::uint64_t start = 0; // nanoseconds since the recording began
        std::uint64_t offset = 0;
        std::uint32_t duration = 0; // microseconds, like the next two
        std::uint32_t first = 0;    // request: from the start until data arrived
        std::uint32_t queued = 0;   // request: the wait for a free slot before the start
        std::uint32_t size = 0;
        std::uint16_t file = 0;
        std::uint16_t thread = 0;
        Kind kind = Kind::read;
        std::uint8_t detail = 0;
        std::uint16_t held = 0; // background request: milliseconds it made way for the game
    };
    static constexpr std::uint32_t version = 1;
    static constexpr std::uint64_t default_limit = 256ULL << 20;

    Trace() = default;
    ~Trace() {
        stop();
    }
    Trace(const Trace&) = delete;
    Trace& operator=(const Trace&) = delete;
    // Whether to record. Check it before collecting anything.
    bool on() const noexcept {
        return on_.load(std::memory_order_relaxed);
    }
    // Ends a running recording first. Stops by itself after `limit` bytes.
    void start(const std::filesystem::path& path, const nlohmann::json& header,
               std::uint64_t limit = default_limit);
    void stop();
    // Fills in the record's times, thread and file number. `file_id` 0 is no file.
    void add(Record record, std::uint64_t file_id, Clock::time_point started,
             Clock::time_point ended = Clock::now());
    // Notes a file's size.
    void file(std::uint64_t id, std::uint64_t size);
    static std::uint32_t microseconds(Clock::duration);

  private:
    static constexpr std::size_t buffered_records = 1u << 18;
    std::atomic_bool on_{false};
    std::mutex control_; // start and stop
    std::mutex mutex_;
    std::condition_variable cv_;
    bool closing_ = false;
    Clock::time_point began_;
    std::vector<Record> buffer_;
    std::uint32_t lost_ = 0;
    std::map<std::uint64_t, std::pair<std::uint16_t, std::uint64_t>> files_; // number and size
    std::ofstream out_;
    std::uint64_t left_ = 0;
    std::thread thread_;
    void finish();
    void run();
    std::uint16_t number_locked(std::uint64_t id, std::uint64_t size);
    void push_locked(const Record&);
};
static_assert(sizeof(Trace::Record) == 40, "The recording's format");
} // namespace romm
