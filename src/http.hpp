#ifndef ROMM_HTTP_HPP
#define ROMM_HTTP_HPP

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace romm {

struct HttpResponse {
    long status = 0;
    std::map<std::string, std::string> headers;
    std::vector<unsigned char> body;
};

struct HttpOptions {
    long connect_timeout_ms = 10000;
    long transfer_timeout_ms = 60000;
    // Gives up when no data arrives for this long; 0 waits for transfer_timeout_ms. What `received`
    // takes doesn't count.
    long stall_timeout_ms = 0;
    // Doesn't reuse a connection, as an earlier one may have died without a sign.
    bool new_connection = false;
    std::size_t maximum_response_bytes = 32 * 1024 * 1024;
    bool allow_http = false;
    // Sends a POST without a body instead of a GET.
    bool post = false;
    std::function<bool()> cancelled;
    // Called with the response so far whenever more of its body has arrived. What it throws ends
    // the request and reaches the caller of get().
    std::function<void(const HttpResponse&)> received;
};

class HttpError : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};

// The received body exceeded the configured HTTP response byte limit.
class HttpResponseTooLarge : public HttpError {
  public:
    using HttpError::HttpError;
};

class HttpCancelled : public HttpError {
  public:
    using HttpError::HttpError;
};

// The server answered, with a status other than success.
class HttpStatusError : public HttpError {
  public:
    using HttpError::HttpError;
};

class AuthenticationError : public HttpError {
  public:
    using HttpError::HttpError;
};

class HttpProtocolError : public HttpError {
  public:
    using HttpError::HttpError;
};

class HttpClient {
  public:
    HttpClient(std::string username, std::string password);
    ~HttpClient();

    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;

    HttpResponse get(const std::string& url, const std::map<std::string, std::string>& headers = {},
                     const HttpOptions& options = {}) const;

    static std::string encode_path_segment(const std::string& value);

  private:
    std::string username_;
    std::string password_;

    struct State;
    std::unique_ptr<State> state_;
};

} // namespace romm

#endif
