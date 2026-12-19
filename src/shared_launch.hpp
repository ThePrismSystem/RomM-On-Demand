#pragma once
// Gets the read orders of the game being played from RomM, and adds one there when this game has
// none yet. Works in a thread of its own, so that the game never waits for it.
#include "shared_order.hpp"
#include <chrono>
namespace romm {
class SharedLaunch {
  public:
    // Takes the blocks that the game will read, and the files whose parts are known by now. Called
    // again when more files open.
    using Ready = std::function<void(std::uint64_t game, const std::vector<BlockCache::Json>& files,
                                     const LaunchOrder::Blocks&, const std::atomic_bool& stop)>;
    // Shares an order once a game has run for `share_after` seconds, or has read `limit` blocks
    // before that. With 0 it only uses those of others.
    SharedLaunch(BlockCache&, RomMApi&, double share_after, std::size_t limit, Ready);
    ~SharedLaunch();
    SharedLaunch(const SharedLaunch&) = delete;
    SharedLaunch& operator=(const SharedLaunch&) = delete;
    // A game starts that has this many files in RomM.
    void begin(const BlockCache::Json& game, std::size_t files);
    // One of the game's files is open.
    void opened(const BlockCache::Json& file);
    void read(std::uint64_t file, std::uint64_t offset, std::size_t size);
    void end();

  private:
    using Clock = std::chrono::steady_clock;
    struct Session {
        std::uint64_t game = 0, rom = 0;
        std::size_t files = 0;
        std::atomic_bool stop{false};
        std::set<std::uint64_t> open;
        std::vector<BlockCache::Json> added; // open, but not looked at yet
        std::vector<SharedOrder::Reading> reads;
        std::set<std::pair<std::uint64_t, std::uint64_t>> units;
        std::set<LaunchOrder::Key> blocks;
        std::optional<Clock::time_point> due; // when to share the order
        bool full = false;
    };
    BlockCache& cache_;
    RomMApi& api_;
    const std::chrono::duration<double> share_after_;
    const std::size_t limit_;
    const Ready ready_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::shared_ptr<Session> session_; // of the game that is open
    bool closed_ = false;
    std::thread thread_; // started with the first game
    void run();
    void play(Session&);
    std::vector<SharedOrder::Part> parts(const BlockCache::Json& file, const std::atomic_bool& stop);
    void share(const Session&, const std::vector<SharedOrder::Reading>&, const SharedOrder::Found&,
               const BlockCache::Json& notes);
};
} // namespace romm
