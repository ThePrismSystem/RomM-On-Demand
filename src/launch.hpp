#pragma once
// A game reads mostly the same data in the same order every time it starts. The first reads of a
// session are recorded, so that the next one can fetch them ahead of the game.
#include "streaming.hpp"
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>
namespace romm {
namespace LaunchOrder {
using Key = BlockCache::Key; // file and block
using Blocks = std::vector<Key>;
// Names the content of a file, or returns nothing while it is unknown.
using Name = std::function<std::string(std::uint64_t)>;
// An order for any server, where the same files can have other ids: its blocks have a place in
// `files` where a Key has a file's id.
struct Saved {
    std::vector<std::string> files; // names of their content
    Blocks order;
};
// Leaves out files without a name.
Saved by_content(const Blocks&, const Name&);
// The blocks of the files that are `here`, a list of names and ids.
Blocks match(const Saved&, const std::map<std::string, std::uint64_t>& here);
// Up to `limit` blocks: all of `newer`, then what only `older` has.
Saved merge(const Saved& newer, const Saved& older, std::size_t limit);
// Empty when there is nothing to read.
Saved load(const std::filesystem::path&);
void save(const std::filesystem::path&, const Saved&);
} // namespace LaunchOrder

// Notes the order of a game's first reads. A thread of its own saves them every now and then, as
// an app can be ended at any time.
class LaunchRecorder {
  public:
    static constexpr std::size_t save_every = 64; // blocks
    // Records up to `limit` blocks per session.
    explicit LaunchRecorder(std::size_t limit) : limit_(limit) {}
    ~LaunchRecorder();
    LaunchRecorder(const LaunchRecorder&) = delete;
    LaunchRecorder& operator=(const LaunchRecorder&) = delete;
    // A game starts. `older` is its order from the sessions before.
    void begin(std::filesystem::path path, LaunchOrder::Saved older, LaunchOrder::Name name);
    bool active();
    // Replaces the order from before, which may become known while the game runs, and saves it.
    void known(LaunchOrder::Saved older);
    // Adds a block that the game read. Returns whether it is part of the launch.
    bool read(LaunchOrder::Key);
    void end();
    // Returns once everything that is due has been saved.
    void flush();

  private:
    struct Session {
        std::filesystem::path path;
        LaunchOrder::Saved older;
        LaunchOrder::Blocks blocks;
        LaunchOrder::Name name;
    };
    const std::size_t limit_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::shared_ptr<Session> session_;
    std::set<LaunchOrder::Key> seen_;
    std::size_t saved_ = 0;
    std::vector<Session> due_;
    bool saving_ = false, closed_ = false;
    std::thread thread_; // started with the first save
    void save_locked();
    void run();
};

// Hands out the blocks of the last launch in their order, the ones to download and the ones to
// load from storage separately.
class LaunchReplay {
  public:
    struct Claim {
        BlockCache::Json file;
        std::uint64_t first = 0, last = 0; // blocks
        std::size_t index = 0;             // in the list
        std::shared_ptr<std::atomic_bool> stop;
    };
    explicit LaunchReplay(BlockCache& cache) : cache_(cache) {}
    // Replaces the list. Its files can be opened before or after. Blocks that were also in the last
    // list keep their state.
    void start(LaunchOrder::Blocks list);
    void end();
    bool active();
    void opened(const BlockCache::Json& file);
    void closed(std::uint64_t id);
    // Notes a read of the game. Returns whether the list has all of it, and with that what the
    // game reads next. Drops the list when the game does something else this time.
    bool read(std::uint64_t id, std::uint64_t first, std::uint64_t last);
    // The next blocks to download, up to `run` neighbours, or the next block to load from storage.
    // Each claim ends with a call of done() or failed().
    std::optional<Claim> claim_missing(std::uint64_t run);
    std::optional<Claim> claim_stored();
    void done(const Claim&);
    // With `again`, the blocks are handed out once more after the next read that works.
    void failed(const Claim&, bool again);
    // Whether nothing is claimed, and nothing can be until the game reads on.
    bool idle();

  private:
    struct Entry {
        LaunchOrder::Key key;
        bool claimed = false, read = false;
    };
    struct Open {
        BlockCache::Json file;
        std::shared_ptr<std::atomic_bool> stop;
    };
    // Reads outside the list that don't mean anything yet.
    static constexpr std::size_t tolerated = 32;
    BlockCache& cache_;
    std::mutex mutex_;
    std::vector<Entry> list_;
    std::map<LaunchOrder::Key, std::size_t> index_;
    std::map<std::uint64_t, Open> open_;
    std::set<LaunchOrder::Key> outside_;
    std::size_t reads_ = 0;                // entries the game has read
    std::size_t missing_ = 0, stored_ = 0; // where each search goes on
    unsigned claims_ = 0;
    bool paused_ = false;
    void drop_locked();
    bool missing_locked(const LaunchOrder::Key&);
    bool stored_locked(const LaunchOrder::Key&);
    using Wanted = bool (LaunchReplay::*)(const LaunchOrder::Key&);
    // The next entry to hand out, if the game is close enough to it.
    std::optional<std::size_t> find_locked(std::size_t& cursor, Wanted);
    std::optional<Claim> claim_locked(std::size_t& cursor, Wanted);
};
} // namespace romm
