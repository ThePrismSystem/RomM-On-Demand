#include "trace.hpp"
#include <algorithm>
#include <limits>
#include <system_error>
#include <utility>
namespace romm {
namespace {
std::uint16_t thread_number() {
    static std::atomic<std::uint16_t> next{0};
    thread_local const std::uint16_t number = next++;
    return number;
}
} // namespace
std::uint32_t Trace::microseconds(Clock::duration d) {
    const auto n = std::chrono::duration_cast<std::chrono::microseconds>(d).count();
    return static_cast<std::uint32_t>(std::clamp<long long>(n, 0, std::numeric_limits<std::uint32_t>::max()));
}
void Trace::start(const std::filesystem::path& path, const nlohmann::json& header,
                  std::uint64_t limit) {
    std::lock_guard<std::mutex> control(control_);
    const auto text = header.dump();
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    const auto length = static_cast<std::uint32_t>(text.size());
    out.write("RMTR", 4);
    out.write(reinterpret_cast<const char*>(&version), sizeof version);
    out.write(reinterpret_cast<const char*>(&length), sizeof length);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.flush();
    if (!out)
        throw std::filesystem::filesystem_error("Cannot write the recording", path,
                                                std::make_error_code(std::errc::io_error));
    finish();
    const auto used = 12 + text.size();
    out_ = std::move(out);
    left_ = limit > used ? limit - used : 0;
    buffer_.clear();
    files_.clear();
    lost_ = 0;
    closing_ = false;
    began_ = Clock::now();
    on_ = true;
    thread_ = std::thread([this] { run(); });
}
void Trace::stop() {
    std::lock_guard<std::mutex> control(control_);
    finish();
}
void Trace::finish() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        on_ = false;
        closing_ = true;
        cv_.notify_all();
    }
    if (thread_.joinable())
        thread_.join();
    out_.close();
}
void Trace::push_locked(const Record& r) {
    if (buffer_.size() >= buffered_records) {
        ++lost_;
        return;
    }
    buffer_.push_back(r);
    if (buffer_.size() == buffered_records / 4)
        cv_.notify_all();
}
std::uint16_t Trace::number_locked(std::uint64_t id, std::uint64_t size) {
    auto f = files_.emplace(id, std::make_pair(static_cast<std::uint16_t>(files_.size()), 0));
    auto& known = f.first->second;
    if (f.second || (size && known.second != size)) {
        known.second = size;
        Record r;
        r.kind = Kind::file;
        r.start = static_cast<std::uint64_t>((Clock::now() - began_).count());
        r.file = known.first;
        r.offset = size;
        r.size = static_cast<std::uint32_t>(id);
        push_locked(r);
    }
    return known.first;
}
void Trace::file(std::uint64_t id, std::uint64_t size) {
    if (!on())
        return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (on_)
        number_locked(id, size);
}
void Trace::add(Record r, std::uint64_t id, Clock::time_point started, Clock::time_point ended) {
    if (!on())
        return;
    r.thread = thread_number();
    r.duration = microseconds(ended - started);
    std::lock_guard<std::mutex> lock(mutex_);
    if (!on_)
        return;
    // What was under way when the recording began counts from there.
    r.start = static_cast<std::uint64_t>(
        std::chrono::nanoseconds(std::max(started, began_) - began_).count());
    if (id)
        r.file = number_locked(id, 0);
    push_locked(r);
}
void Trace::run() {
    std::vector<Record> writing;
    for (;;) {
        bool last;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait_for(lock, std::chrono::seconds(1),
                         [&] { return closing_ || buffer_.size() >= buffered_records / 4; });
            last = closing_;
            if (lost_) {
                Record r;
                r.kind = Kind::lost;
                r.start = static_cast<std::uint64_t>(
                    std::chrono::nanoseconds(Clock::now() - began_).count());
                r.size = std::exchange(lost_, 0);
                buffer_.push_back(r);
            }
            writing.swap(buffer_);
        }
        const auto count = std::min<std::uint64_t>(writing.size(), left_ / sizeof(Record));
        out_.write(reinterpret_cast<const char*>(writing.data()),
                   static_cast<std::streamsize>(count * sizeof(Record)));
        out_.flush();
        left_ -= count * sizeof(Record);
        if (count < writing.size() || !out_) {
            std::lock_guard<std::mutex> lock(mutex_);
            on_ = false;
            buffer_.clear();
            return;
        }
        writing.clear();
        if (last)
            return;
    }
}
} // namespace romm
