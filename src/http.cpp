#include "http.hpp"
#include "android_trust.hpp"
#include <romm/romm.h>

#include <curl/curl.h>
#include <algorithm>
#include <chrono>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <utility>
#include <condition_variable>
#include "crypto_backend.hpp"

#ifdef __ANDROID__
extern "C" ROMM_API romm_result_t romm_android_set_ca_bundle(const char* pem, size_t length) {
    if (!pem || !length || length > 8 * 1024 * 1024) return ROMM_ERROR_INVALID_ARGUMENT;
    try {
        std::string bundle(pem, length);
        if (bundle.find("-----BEGIN CERTIFICATE-----") == std::string::npos ||
            bundle.find('\0') != std::string::npos) return ROMM_ERROR_INVALID_ARGUMENT;
        std::lock_guard<std::mutex> lock(romm::android_trust_mutex);
        romm::android_trust_pem.swap(bundle);
        return ROMM_OK;
    } catch (...) { return ROMM_ERROR_INTERNAL; }
}
#endif

namespace romm {
namespace {

class CurlRuntime {
  public:
    CurlRuntime() {
        if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
            throw HttpError("Unable to initialize HTTP runtime");
    }

    ~CurlRuntime() {
        curl_global_cleanup();
    }
};

void initialize_curl() {
    static CurlRuntime runtime;
    (void)runtime;
}

struct ResponseState {
    HttpResponse response;
    std::size_t maximum;
    CURL* handle;
    const std::function<void(const HttpResponse&)>& received;
    const std::function<bool()>& cancelled;
    const std::chrono::milliseconds stall_timeout;
    bool failed = false, stalled = false, limit_exceeded = false;
    std::exception_ptr error;
    std::chrono::steady_clock::time_point last_data = std::chrono::steady_clock::now();
};

// curl calls this at least once a second, but not while a callback below runs.
int transfer_progress(void* context, curl_off_t, curl_off_t, curl_off_t, curl_off_t) noexcept {
    auto& state = *static_cast<ResponseState*>(context);
    state.stalled = state.stall_timeout.count() > 0 &&
                    std::chrono::steady_clock::now() - state.last_data >= state.stall_timeout;
    try {
        return state.stalled || (state.cancelled && state.cancelled()) ? 1 : 0;
    } catch (...) {
        return 1;
    }
}

std::size_t write_body(char* data, std::size_t size, std::size_t count, void* context) noexcept {
    auto& state = *static_cast<ResponseState*>(context);

    if (size && count > std::numeric_limits<std::size_t>::max() / size) {
        state.limit_exceeded = true;
        return 0;
    }

    const auto bytes = size * count;

    if (bytes > state.maximum - state.response.body.size()) {
        state.limit_exceeded = true;
        return 0;
    }

    try {
        const auto* begin = reinterpret_cast<const unsigned char*>(data);

        state.response.body.insert(state.response.body.end(), begin, begin + bytes);
        state.last_data = std::chrono::steady_clock::now();
    } catch (...) {
        state.failed = true;
        return 0;
    }

    if (!state.received)
        return bytes;

    try {
        curl_easy_getinfo(state.handle, CURLINFO_RESPONSE_CODE, &state.response.status);
        state.received(state.response);
        state.last_data = std::chrono::steady_clock::now();

        return bytes;
    } catch (...) {
        state.error = std::current_exception();
        return 0;
    }
}

std::string trim(const std::string& value) {
    const auto first = value.find_first_not_of(" \t\r\n");

    if (first == std::string::npos)
        return {};

    const auto last = value.find_last_not_of(" \t\r\n");

    return value.substr(first, last - first + 1);
}

std::size_t write_header(char* data, std::size_t size, std::size_t count, void* context) noexcept {
    auto& state = *static_cast<ResponseState*>(context);

    if (size && count > std::numeric_limits<std::size_t>::max() / size)
        return 0;

    const auto bytes = size * count;

    try {
        std::string line(data, bytes);

        if (line.rfind("HTTP/", 0) == 0) {
            state.response.headers.clear();
            return bytes;
        }

        const auto colon = line.find(':');

        if (colon != std::string::npos) {
            auto name = trim(line.substr(0, colon));

            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
                return static_cast<char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
            });

            auto value = trim(line.substr(colon + 1));
            auto& header = state.response.headers[name];
            // A server sets every cookie in a header of its own: keep them all, one per line.
            header = name == "set-cookie" && !header.empty() ? header + '\n' + value : value;
        }

        return bytes;
    } catch (...) {
        state.failed = true;
        return 0;
    }
}

class HeaderList {
  public:
    ~HeaderList() {
        curl_slist_free_all(list);
    }

    void append(const std::string& value) {
        auto* next = curl_slist_append(list, value.c_str());

        if (!next)
            throw HttpError("Unable to allocate HTTP headers");

        list = next;
    }

    curl_slist* list = nullptr;
};

} // namespace

struct HttpClient::State {
    using Handle = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;
    std::mutex mutex;
    std::condition_variable cv;
    std::vector<Handle> idle;
    unsigned active = 0;
    static constexpr unsigned limit = 32;
    State() {
        initialize_curl();
        idle.reserve(limit);
    }
    Handle acquire() {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return active < limit; });
        Handle h(nullptr, curl_easy_cleanup);
        if (!idle.empty()) {
            h = std::move(idle.back());
            idle.pop_back();
        } else
            h.reset(curl_easy_init());
        if (!h)
            throw HttpError("Unable to create HTTP client");
        ++active;
        return h;
    }
    void release(Handle h) noexcept {
        curl_easy_reset(h.get());
        std::lock_guard<std::mutex> lock(mutex);
        idle.push_back(std::move(h));
        --active;
        cv.notify_one();
    }
};

HttpClient::~HttpClient() {
    if (!password_.empty())
        crypto::cleanse(password_.data(), password_.size());
}

HttpClient::HttpClient(std::string username, std::string password)
    : username_(std::move(username)), password_(std::move(password)),
      state_(std::make_unique<State>()) {}

HttpResponse HttpClient::get(const std::string& url,
                             const std::map<std::string, std::string>& headers,
                             const HttpOptions& options) const {
    const bool secure = url.rfind("https://", 0) == 0;
    const bool approved_http = options.allow_http && url.rfind("http://", 0) == 0;

    if ((!secure && !approved_http) || url.find('\0') != std::string::npos)
        throw HttpError("HTTPS or explicitly approved HTTP required");

    if (options.connect_timeout_ms <= 0 || options.transfer_timeout_ms <= 0 ||
        options.maximum_response_bytes == 0)
        throw HttpError("Invalid HTTP options");

    HeaderList request_headers;

    request_headers.append("Accept-Encoding: identity");

    for (const auto& entry : headers) {
        if (entry.first.empty() || entry.first.find_first_of(":\r\n") != std::string::npos ||
            entry.second.find_first_of("\r\n") != std::string::npos ||
            entry.first.find('\0') != std::string::npos ||
            entry.second.find('\0') != std::string::npos)
            throw HttpError("Invalid HTTP header");

        request_headers.append(entry.first + ": " + entry.second);
    }

    auto handle = state_->acquire();
    struct Lease {
        State& state;
        State::Handle& handle;
        ~Lease() {
            state.release(std::move(handle));
        }
    } lease{*state_, handle};
    curl_easy_reset(handle.get());

    ResponseState state{{},
                        options.maximum_response_bytes,
                        handle.get(),
                        options.received,
                        options.cancelled,
                        std::chrono::milliseconds(options.stall_timeout_ms)};

    auto set = [&](CURLoption option, auto value) {
        if (curl_easy_setopt(handle.get(), option, value) != CURLE_OK)
            throw HttpError("Unable to configure HTTP request");
    };

    set(CURLOPT_URL, url.c_str());
#if LIBCURL_VERSION_NUM >= 0x075500
    set(CURLOPT_PROTOCOLS_STR, secure ? "https" : "http");
#else
    set(CURLOPT_PROTOCOLS, static_cast<long>(secure ? CURLPROTO_HTTPS : CURLPROTO_HTTP));
#endif
    set(CURLOPT_DISALLOW_USERNAME_IN_URL, 1L);
    set(CURLOPT_NETRC, static_cast<long>(CURL_NETRC_IGNORED));
    set(CURLOPT_FOLLOWLOCATION, 0L);
    set(CURLOPT_SSL_VERIFYPEER, 1L);
    set(CURLOPT_SSL_VERIFYHOST, 2L);
#ifdef __ANDROID__
    if (secure && configure_android_trust(handle.get()) != CURLE_OK)
        throw HttpError("Android CA bundle unavailable");
#endif
    set(CURLOPT_HTTPAUTH, static_cast<long>(CURLAUTH_BASIC));
    set(CURLOPT_USERNAME, username_.c_str());
    set(CURLOPT_PASSWORD, password_.c_str());
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_CONNECTTIMEOUT_MS, options.connect_timeout_ms);
    set(CURLOPT_TIMEOUT_MS, options.transfer_timeout_ms);
    set(CURLOPT_FRESH_CONNECT, options.new_connection ? 1L : 0L);
    set(CURLOPT_HTTPHEADER, request_headers.list);
    if (options.post) {
        set(CURLOPT_POST, 1L);
        set(CURLOPT_POSTFIELDSIZE, 0L);
        set(CURLOPT_POSTFIELDS, "");
    }
    set(CURLOPT_HTTP_CONTENT_DECODING, 0L);
    set(CURLOPT_WRITEFUNCTION, write_body);
    set(CURLOPT_WRITEDATA, &state);
    set(CURLOPT_HEADERFUNCTION, write_header);
    set(CURLOPT_HEADERDATA, &state);

    if (options.cancelled && options.cancelled())
        throw HttpCancelled("HTTP request cancelled");

    if (options.cancelled || options.stall_timeout_ms > 0) {
        set(CURLOPT_NOPROGRESS, 0L);
        set(CURLOPT_XFERINFOFUNCTION, transfer_progress);
        set(CURLOPT_XFERINFODATA, &state);
    }

    const auto result = curl_easy_perform(handle.get());

    if (result == CURLE_ABORTED_BY_CALLBACK && state.stalled)
        throw HttpError("No data from the server");

    if (result == CURLE_ABORTED_BY_CALLBACK)
        throw HttpCancelled("HTTP request cancelled");

    if (state.error)
        std::rethrow_exception(state.error);

    if (state.limit_exceeded)
        throw HttpResponseTooLarge("HTTP response exceeded the configured byte limit");

    if (state.failed)
        throw HttpError("HTTP response could not be stored");

    if (result != CURLE_OK)
        throw HttpError(curl_easy_strerror(result));

    if (curl_easy_getinfo(handle.get(), CURLINFO_RESPONSE_CODE, &state.response.status) != CURLE_OK)
        throw HttpError("Unable to retrieve HTTP status");

    return std::move(state.response);
}

std::string HttpClient::encode_path_segment(const std::string& value) {
    static constexpr char hex[] = "0123456789ABCDEF";

    std::string result;

    for (unsigned char c : value) {
        const bool unreserved = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
                                c == '~';

        if (unreserved) {
            result += static_cast<char>(c);
        } else {
            result += '%';
            result += hex[c >> 4];
            result += hex[c & 15];
        }
    }

    return result;
}

} // namespace romm
