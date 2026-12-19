#include "launch.hpp"
#include "storage.hpp"
#include <algorithm>
#include <fstream>
#include <utility>
namespace romm {
using Json = nlohmann::json;
LaunchOrder::Blocks LaunchOrder::merge(const Blocks& newer, const Blocks& older,
                                       std::size_t limit) {
    Blocks out;
    std::set<Key> seen;
    for (const auto* blocks : {&newer, &older})
        for (const auto& key : *blocks)
            if (out.size() < limit && seen.insert(key).second)
                out.push_back(key);
    return out;
}
LaunchOrder::Blocks LaunchOrder::load(const std::filesystem::path& path, const Version& version) {
    Blocks out;
    try {
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return out;
        const auto saved = Json::parse(in);
        std::set<std::uint64_t> same;
        for (const auto& f : saved.at("files").items()) {
            const auto id = std::stoull(f.key());
            const auto name = version(id);
            if (!name.empty() && f.value() == name)
                same.insert(id);
        }
        // Pairs of a file's id and a block.
        const auto& order = saved.at("order");
        for (std::size_t i = 0; i < order.size(); i += 2) {
            if (!order.at(i).is_number_unsigned() || !order.at(i + 1).is_number_unsigned())
                return {};
            const Key key{order[i].get<std::uint64_t>(), order[i + 1].get<std::uint64_t>()};
            if (same.count(key.first))
                out.push_back(key);
        }
        return out;
    } catch (const std::exception&) {
        return {}; // damaged: the game starts like the first time
    }
}
void LaunchOrder::save(const std::filesystem::path& path, const Blocks& blocks,
                       const Version& version) {
    Json files = Json::object(), order = Json::array();
    for (const auto& key : blocks) {
        auto& name = files[std::to_string(key.first)];
        if (name.is_null())
            name = version(key.first);
        order.push_back(key.first);
        order.push_back(key.second);
    }
    atomic_write(path, Json{{"files", files}, {"order", order}}.dump(), false);
}
LaunchRecorder::~LaunchRecorder() {
    end();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable())
        thread_.join();
}
void LaunchRecorder::begin(std::filesystem::path path, LaunchOrder::Blocks older,
                           LaunchOrder::Version version) {
    end();
    std::lock_guard<std::mutex> lock(mutex_);
    session_ = std::make_shared<Session>(
        Session{std::move(path), std::move(older), {}, std::move(version)});
    seen_.clear();
    saved_ = 0;
}
bool LaunchRecorder::active() {
    std::lock_guard<std::mutex> lock(mutex_);
    return session_ != nullptr;
}
bool LaunchRecorder::read(LaunchOrder::Key key) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!session_)
        return false;
    if (seen_.count(key))
        return true;
    if (seen_.size() >= limit_)
        return false;
    seen_.insert(key);
    session_->blocks.push_back(key);
    if (session_->blocks.size() - saved_ >= save_every)
        save_locked();
    return true;
}
void LaunchRecorder::end() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_ && session_->blocks.size() > saved_)
        save_locked();
    session_.reset();
}
void LaunchRecorder::save_locked() {
    saved_ = session_->blocks.size();
    due_.push_back(*session_);
    if (!thread_.joinable())
        thread_ = std::thread([this] { run(); });
    cv_.notify_all();
}
void LaunchRecorder::flush() {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [&] { return due_.empty() && !saving_; });
}
void LaunchRecorder::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        cv_.wait(lock, [&] { return closed_ || !due_.empty(); });
        if (due_.empty())
            return;
        const auto due = std::exchange(due_, {});
        saving_ = true;
        lock.unlock();
        for (const auto& s : due) {
            try {
                LaunchOrder::save(s.path, LaunchOrder::merge(s.blocks, s.older, limit_), s.version);
            } catch (const std::exception&) {
                // The next launch is only slower without it.
            }
        }
        lock.lock();
        saving_ = false;
        cv_.notify_all();
    }
}
void LaunchReplay::start(LaunchOrder::Blocks list) {
    std::lock_guard<std::mutex> lock(mutex_);
    drop_locked();
    for (const auto& key : list)
        if (index_.emplace(key, list_.size()).second)
            list_.push_back({key});
}
void LaunchReplay::drop_locked() {
    list_.clear();
    index_.clear();
    outside_.clear();
    reads_ = missing_ = stored_ = 0;
    paused_ = false;
}
void LaunchReplay::end() {
    std::lock_guard<std::mutex> lock(mutex_);
    drop_locked();
}
bool LaunchReplay::active() {
    std::lock_guard<std::mutex> lock(mutex_);
    return !list_.empty();
}
void LaunchReplay::opened(const BlockCache::Json& file) {
    const auto id = file.at("file_id").get<std::uint64_t>();
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_.count(id))
        open_[id] = {file, std::make_shared<std::atomic_bool>(false)};
}
void LaunchReplay::closed(std::uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto i = open_.find(id);
    if (i == open_.end())
        return;
    *i->second.stop = true;
    open_.erase(i);
}
bool LaunchReplay::read(std::uint64_t id, std::uint64_t first, std::uint64_t last) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (list_.empty())
        return false;
    paused_ = false;
    bool listed = true;
    for (auto b = first; b <= last; ++b) {
        auto i = index_.find({id, b});
        if (i == index_.end()) {
            listed = false;
            outside_.insert({id, b});
        } else if (!std::exchange(list_[i->second].read, true))
            ++reads_;
    }
    if (outside_.size() > tolerated && outside_.size() > reads_) {
        drop_locked();
        return false;
    }
    return listed;
}
bool LaunchReplay::missing_locked(const LaunchOrder::Key& key) {
    return !cache_.contains(key);
}
bool LaunchReplay::stored_locked(const LaunchOrder::Key& key) {
    return !cache_.loaded(key) && cache_.contains(key);
}
std::optional<std::size_t> LaunchReplay::find_locked(std::size_t& cursor, Wanted wanted) {
    if (paused_ || cursor >= list_.size())
        return std::nullopt;
    // Blocks that were fetched and not read yet, those the game just read, and whatever else it
    // reads share the RAM cache. With more than a third of it ahead, the cache would evict blocks
    // that the game is about to read.
    const auto ahead = std::max<std::size_t>(1, cache_.limit() / cache_.block_size / 3);
    const auto end = std::min(list_.size(), reads_ + ahead);
    bool passed = true; // nothing between the cursor and `i` is left for later
    for (auto i = cursor; i < end; ++i) {
        const auto& entry = list_[i];
        if (!entry.claimed && !entry.read) {
            if (!open_.count(entry.key.first)) {
                passed = false;
                continue;
            }
            if ((this->*wanted)(entry.key))
                return i;
        }
        if (passed)
            cursor = i + 1;
    }
    return std::nullopt;
}
std::optional<LaunchReplay::Claim> LaunchReplay::claim_locked(std::size_t& cursor, Wanted wanted) {
    const auto i = find_locked(cursor, wanted);
    if (!i)
        return std::nullopt;
    auto& entry = list_[*i];
    const auto& file = open_.at(entry.key.first);
    entry.claimed = true;
    ++claims_;
    return Claim{file.file, entry.key.second, entry.key.second, *i, file.stop};
}
std::optional<LaunchReplay::Claim> LaunchReplay::claim_missing(std::uint64_t run) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto claim = claim_locked(missing_, &LaunchReplay::missing_locked);
    if (!claim)
        return claim;
    // The neighbours that also come next in the list.
    const auto id = list_[claim->index].key.first;
    for (auto i = claim->index + 1; i < list_.size() && claim->last - claim->first + 1 < run; ++i) {
        auto& entry = list_[i];
        if (entry.key != LaunchOrder::Key{id, claim->last + 1} || entry.claimed || entry.read ||
            !missing_locked(entry.key))
            break;
        entry.claimed = true;
        ++claim->last;
    }
    return claim;
}
std::optional<LaunchReplay::Claim> LaunchReplay::claim_stored() {
    std::lock_guard<std::mutex> lock(mutex_);
    return claim_locked(stored_, &LaunchReplay::stored_locked);
}
void LaunchReplay::done(const Claim&) {
    std::lock_guard<std::mutex> lock(mutex_);
    --claims_;
}
void LaunchReplay::failed(const Claim& claim, bool again) {
    const auto id = claim.file.at("file_id").get<std::uint64_t>();
    std::lock_guard<std::mutex> lock(mutex_);
    --claims_;
    if (!again)
        return;
    paused_ = true;
    for (auto b = claim.first; b <= claim.last; ++b) {
        auto i = index_.find({id, b});
        if (i == index_.end())
            continue; // another list by now
        list_[i->second].claimed = false;
        missing_ = std::min(missing_, i->second);
    }
}
bool LaunchReplay::idle() {
    std::lock_guard<std::mutex> lock(mutex_);
    return !claims_ && !find_locked(missing_, &LaunchReplay::missing_locked) &&
           !find_locked(stored_, &LaunchReplay::stored_locked);
}
} // namespace romm
