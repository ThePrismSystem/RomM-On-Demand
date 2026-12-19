#ifndef ROMM_NATIVE_API_HPP
#define ROMM_NATIVE_API_HPP

#include "http.hpp"

#include <cstdint>
#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <vector>
#include <nlohmann/json.hpp>

namespace romm {

class RomMApi {
  public:
    using Json = nlohmann::json;

    using Transport = std::function<HttpResponse(
        const std::string&, const std::map<std::string, std::string>&, const HttpOptions&)>;

    RomMApi(std::string server, std::string username, const std::string& password,
            Transport transport = {}, bool allow_http = false);

    // Checks the credentials by requesting the platform list, and returns it.
    Json authenticate() const;
    // Starts a login session for the requests that follow. RomM takes about 200 ms to check a
    // password, and does so for every request without a session. A failed login is no error, since
    // every request also carries the password. Throws HttpCancelled when it is cancelled.
    void log_in() const {
        log_in([this] { return cancelled(); });
    }
    // The wait after a failed login before a request tries again. A login that the server rejects
    // isn't tried again.
    std::chrono::milliseconds login_retry{60000};
    void cancel() noexcept {
        cancelled_.store(true);
    }
    bool cancelled() const noexcept {
        return cancelled_.load();
    }

    Json get_platforms() const;
    Json get_firmware() const;

    Json get_rom(std::uint64_t rom_id) const;

    // An empty platform_ids requests every platform.
    Json get_roms(std::uint64_t limit = 100, std::uint64_t offset = 0,
                  const std::vector<std::uint64_t>& platform_ids = {}) const;

    void for_each_rom(const std::function<void(const Json&)>& callback,
                      std::uint64_t page_size = 100,
                      const std::vector<std::uint64_t>& platform_ids = {}) const;

    // The notes of a game that the user can see and that have this tag.
    Json get_notes(std::uint64_t rom_id, const std::string& tag,
                   const std::function<bool()>& is_cancelled) const;
    // Adds a note to a game, or replaces one of the user's own.
    void save_note(std::uint64_t rom_id, std::optional<std::uint64_t> note_id, const Json& note,
                   const std::function<bool()>& is_cancelled) const;

    std::string content_url(std::uint64_t file_id, const std::string& filename) const;

    HttpResponse content_range(std::uint64_t file_id, const std::string& filename,
                               const std::map<std::string, std::string>& headers,
                               HttpOptions options) const;

    const std::string& server() const noexcept;
    const std::string& username() const noexcept;

  private:
    Json get_json(const std::string& endpoint, bool optional_resource = false,
                  const std::function<bool()>& is_cancelled = {}) const;
    void log_in(const std::function<bool()>& is_cancelled) const;
    // Sends a request with the login session, if there is one.
    HttpResponse send(const std::string& url, std::map<std::string, std::string> headers,
                      const HttpOptions& options) const;

    std::string server_;
    std::string username_;
    HttpClient http_;
    Transport transport_;
    bool allow_http_{false};
    std::atomic_bool cancelled_{false};
    mutable std::mutex session_mutex_;
    mutable std::string session_; // the cookie to send
    // When a request may log in again, if at all.
    mutable std::optional<std::chrono::steady_clock::time_point> login_due_;
};

} // namespace romm

#endif
