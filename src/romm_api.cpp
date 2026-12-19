#include "romm_api.hpp"
#include "content_id.hpp"

#include <curl/curl.h>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <utility>

namespace romm {
namespace {

std::string normalize_server(std::string server, bool allow_http) {
    const auto first = server.find_first_not_of(" \t\r\n");

    if (first == std::string::npos)
        throw HttpError("Server address required");

    const auto last = server.find_last_not_of(" \t\r\n");

    server = server.substr(first, last - first + 1);

    if (server.rfind("http://", 0) == 0 && !allow_http)
        server.replace(0, 7, "https://");
    else if (server.find("://") == std::string::npos)
        server.insert(0, "https://");

    if ((server.rfind("https://", 0) != 0 && !(allow_http && server.rfind("http://", 0) == 0)) ||
        server.find('\0') != std::string::npos ||
        server.find_first_of("?#\r\n\t ") != std::string::npos)
        throw HttpError("Invalid HTTPS server address");

    std::unique_ptr<CURLU, decltype(&curl_url_cleanup)> url(curl_url(), curl_url_cleanup);

    if (!url ||
        curl_url_set(url.get(), CURLUPART_URL, server.c_str(), CURLU_DISALLOW_USER) != CURLUE_OK)
        throw HttpError("Invalid HTTPS server address");

    char* host = nullptr;

    if (curl_url_get(url.get(), CURLUPART_HOST, &host, 0) != CURLUE_OK)
        throw HttpError("Server hostname required");

    std::unique_ptr<char, decltype(&curl_free)> hostname(host, curl_free);

    if (!hostname || !*hostname)
        throw HttpError("Server hostname required");

    while (!server.empty() && server.back() == '/')
        server.pop_back();

    return server;
}

// RomM's session cookie as the response sets it, or nothing if it doesn't. RomM sets it to "null"
// when it doesn't know the session that came with the request.
std::optional<std::string> session_cookie(const HttpResponse& response) {
    static const std::string name = "romm_session=";
    const auto header = response.headers.find("set-cookie");
    if (header == response.headers.end())
        return std::nullopt;
    std::istringstream cookies(header->second);
    for (std::string cookie; std::getline(cookies, cookie);)
        if (cookie.rfind(name, 0) == 0)
            return cookie.substr(0, cookie.find(';'));
    return std::nullopt;
}

} // namespace

RomMApi::RomMApi(std::string server, std::string username, const std::string& password,
                 Transport transport, bool allow_http)
    : server_(normalize_server(std::move(server), allow_http)), username_(std::move(username)),
      http_(username_, password), transport_(std::move(transport)),
      allow_http_(server_.rfind("http://", 0) == 0) {
    if (username_.empty() || password.empty() || username_.find('\0') != std::string::npos ||
        password.find('\0') != std::string::npos)
        throw HttpError("Username and password required");
}

const std::string& RomMApi::server() const noexcept {
    return server_;
}

const std::string& RomMApi::username() const noexcept {
    return username_;
}

RomMApi::Json RomMApi::get_json(const std::string& endpoint, bool optional_resource,
                                const std::function<bool()>& is_cancelled) const {
    const auto url = server_ + endpoint;

    const std::map<std::string, std::string> headers{{"Accept", "application/json"}};

    HttpOptions options{};
    options.allow_http = allow_http_;
    options.cancelled = [&] { return cancelled() || (is_cancelled && is_cancelled()); };

    if (options.cancelled())
        throw HttpCancelled("API request cancelled");

    auto response = send(url, headers, options);

    if (options.cancelled())
        throw HttpCancelled("API request cancelled");

    if (response.status == 401)
        throw AuthenticationError("RomM credentials rejected");

    if (optional_resource &&
        (response.status == 403 || response.status == 404))
        return Json::array();

    if (response.status != 200)
        throw HttpStatusError("Unexpected RomM HTTP status: " + std::to_string(response.status));

    try {
        return Json::parse(response.body.begin(), response.body.end());
    } catch (const Json::exception&) {
        throw HttpProtocolError("Invalid RomM JSON response");
    }
}

RomMApi::Json RomMApi::authenticate() const {
    auto platforms = get_platforms();

    if (!platforms.is_array())
        throw HttpProtocolError("Invalid RomM platform response");

    return platforms;
}

void RomMApi::log_in(const std::function<bool()>& is_cancelled) const {
    HttpOptions options{};
    options.connect_timeout_ms = 5000;
    options.transfer_timeout_ms = 10000;
    options.allow_http = allow_http_;
    options.post = true;
    options.cancelled = is_cancelled;

    using Clock = std::chrono::steady_clock;
    std::string session;
    bool rejected = false;
    try {
        const auto url = server_ + "/api/login";
        const auto response = transport_ ? transport_(url, {}, options) : http_.get(url, {}, options);
        if (response.status == 200)
            session = session_cookie(response).value_or("");
        // RomM would reject the password again, and it logs every failed login.
        rejected = response.status == 401 || response.status == 403;
    } catch (const HttpCancelled&) {
        std::lock_guard<std::mutex> lock(session_mutex_);
        login_due_ = Clock::now();
        throw;
    } catch (const HttpError&) {
        // The requests that follow send the password, and report what is wrong.
    }

    std::lock_guard<std::mutex> lock(session_mutex_);
    session_ = std::move(session);
    login_due_.reset();
    if (session_.empty() && !rejected)
        login_due_ = Clock::now() + login_retry;
}

HttpResponse RomMApi::send(const std::string& url, std::map<std::string, std::string> headers,
                           const HttpOptions& options) const {
    std::string session;
    bool renew;
    {
        std::lock_guard<std::mutex> lock(session_mutex_);
        // One request logs in again, the others go on without waiting for it.
        renew = login_due_ && std::chrono::steady_clock::now() >= *login_due_;
        if (renew)
            login_due_.reset();
        session = session_;
    }
    if (renew) {
        log_in(options.cancelled);
        std::lock_guard<std::mutex> lock(session_mutex_);
        session = session_;
    }
    if (!session.empty())
        headers["Cookie"] = session;

    auto response = transport_ ? transport_(url, headers, options) : http_.get(url, headers, options);

    if (!session.empty() && session_cookie(response).value_or(session) != session) {
        std::lock_guard<std::mutex> lock(session_mutex_);
        if (session_ == session) {
            session_.clear();
            login_due_ = std::chrono::steady_clock::now();
        }
    }
    return response;
}

RomMApi::Json RomMApi::get_notes(std::uint64_t rom_id, const std::string& tag,
                                 const std::function<bool()>& is_cancelled) const {
    return get_json("/api/roms/" + std::to_string(rom_id) +
                        "/notes?tags=" + HttpClient::encode_path_segment(tag),
                    true, is_cancelled);
}

void RomMApi::save_note(std::uint64_t rom_id, std::optional<std::uint64_t> note_id,
                        const Json& note, const std::function<bool()>& is_cancelled) const {
    auto url = server_ + "/api/roms/" + std::to_string(rom_id) + "/notes";
    if (note_id)
        url += "/" + std::to_string(*note_id);

    HttpOptions options{};
    options.allow_http = allow_http_;
    options.cancelled = [&] { return cancelled() || is_cancelled(); };
    options.post = true;
    options.put = note_id.has_value();
    options.body = note.dump();

    // Without the login session, as RomM wants a token with every change that uses one.
    const std::map<std::string, std::string> headers{{"Content-Type", "application/json"}};
    const auto response =
        transport_ ? transport_(url, headers, options) : http_.get(url, headers, options);
    if (response.status < 200 || response.status > 299)
        throw HttpStatusError("Unexpected RomM HTTP status: " + std::to_string(response.status));
}

RomMApi::Json RomMApi::get_platforms() const {
    return get_json("/api/platforms");
}

RomMApi::Json RomMApi::get_firmware() const {
    const auto firmware = get_json("/api/firmware", true);

    if (!firmware.is_array())
        throw HttpProtocolError("Invalid RomM firmware response");

    return firmware;
}

RomMApi::Json RomMApi::get_rom(std::uint64_t rom_id) const {
    return get_json("/api/roms/" + std::to_string(rom_id));
}

RomMApi::Json RomMApi::get_roms(std::uint64_t limit, std::uint64_t offset,
                                const std::vector<std::uint64_t>& platform_ids) const {
    if (limit == 0)
        throw HttpError("Page size must be positive");

    std::string path = "/api/roms?limit=" + std::to_string(limit) +
                       "&offset=" + std::to_string(offset) +
                       "&with_files=true"
                       "&with_char_index=false"
                       "&with_filter_values=false"
                       "&with_rom_id_index=false"
                       "&with_total=true";
    for (const auto id : platform_ids)
        path += "&platform_ids=" + std::to_string(id);

    return get_json(path);
}

void RomMApi::for_each_rom(const std::function<void(const Json&)>& callback,
                           std::uint64_t page_size,
                           const std::vector<std::uint64_t>& platform_ids) const {
    if (!callback || page_size == 0)
        throw HttpError("Invalid catalog iteration");

    std::uint64_t offset = 0;

    while (true) {
        const auto page = get_roms(page_size, offset, platform_ids);

        if (!page.is_object() || !page.contains("items") || !page["items"].is_array() ||
            !page.contains("total") || !page["total"].is_number_integer())
            throw HttpError("Invalid RomM catalog page");

        const auto& items = page["items"];

        if (page["total"] < 0)
            throw HttpError("Invalid catalog total");

        const auto total = page["total"].get<std::uint64_t>();

        if (items.size() > page_size || offset > total || items.size() > total - offset)
            throw HttpError("Inconsistent catalog page");

        if (items.empty()) {
            if (offset < total)
                throw HttpError("Incomplete catalog response");

            return;
        }

        for (const auto& item : items)
            callback(item);

        offset += items.size();

        if (offset >= total)
            return;
    }
}

std::string RomMApi::content_url(std::uint64_t file_id, const std::string& filename) const {
    if (filename.empty() || filename == "." || filename == ".." ||
        filename.find('\0') != std::string::npos)
        throw HttpError("Invalid content filename");

    if (is_firmware_file_id(file_id))
        return server_ + "/api/firmware/" +
               std::to_string(firmware_remote_id(file_id)) +
               "/content/" + HttpClient::encode_path_segment(filename);

    return server_ + "/api/roms/" + std::to_string(file_id) + "/files/content/" +
           HttpClient::encode_path_segment(filename);
}

HttpResponse RomMApi::content_range(std::uint64_t id, const std::string& filename,
                                    const std::map<std::string, std::string>& headers,
                                    HttpOptions options) const {
    options.allow_http = allow_http_;
    auto previous = options.cancelled;
    options.cancelled = [this, previous] { return cancelled() || (previous && previous()); };

    if (options.cancelled())
        throw HttpCancelled("Content request cancelled");

    const auto url = content_url(id, filename);
    return send(url, headers, options);
}

} // namespace romm
