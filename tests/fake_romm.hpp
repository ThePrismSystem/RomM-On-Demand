#pragma once
// A RomM server on a loopback port with one GameCube game (file 101), one PlayStation game (file
// 102) and a PlayStation BIOS. POSIX sockets. It can also fail in the ways a home network does.
#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <list>
#include <mutex>
#include <netinet/in.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

class FakeRomM {
  public:
    static constexpr std::uint64_t file_size = 2u << 20;
    // While set, the ROM list or file contents wait; contents stop after `hold_after` bytes.
    std::atomic_bool hold_list{false}, hold_content{false};
    std::atomic<std::uint64_t> hold_after{0};
    // Requests that are waiting because of a hold.
    std::atomic<unsigned> held{0};
    // Answers more than one request per connection, as a web server does.
    std::atomic_bool keep_alive{false};
    // Hangs up on every request, like a server that restarts.
    std::atomic_bool away{false};
    // Answers file requests with 404, like a proxy whose RomM is down.
    std::atomic_bool missing{false};
    // Answers every request with 401, like a server whose password changed.
    std::atomic_bool reject_credentials{false};
    std::atomic<unsigned> connections{0};
    std::atomic_bool drop_firmware{false}, fail_firmware{false};
    std::atomic<unsigned> platform_requests{0}, list_requests{0}, logins{0};
    // Requests for which a server would have to check the password.
    std::atomic<unsigned> password_checks{0};
    // Requests that carried a password.
    std::atomic<unsigned> passwords{0};
    // The Basic credentials of the last request that carried a password, as sent.
    std::string credentials() const {
        std::lock_guard<std::mutex> lock(credentials_mutex_);
        return credentials_;
    }

    FakeRomM() {
        listener_ = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof address;
        if (listener_ < 0 || ::bind(listener_, reinterpret_cast<sockaddr*>(&address), length) ||
            ::listen(listener_, 64) ||
            ::getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &length))
            throw std::runtime_error("No loopback server");
        port_ = ntohs(address.sin_port);
        accepting_ = std::thread([this] { accept(); });
    }
    ~FakeRomM() {
        closed_ = true;
        ::shutdown(listener_, SHUT_RDWR);
        ::close(listener_);
        accepting_.join();
        for (auto& c : connections_)
            c.join();
    }
    // Never answers on the connections open now, like a network that changed underneath them.
    void go_silent() {
        silent_ = connections.load();
    }
    std::string address() const {
        return "127.0.0.1:" + std::to_string(port_);
    }
    static char at(std::uint64_t offset) {
        return static_cast<char>('a' + (offset / 65536 + offset) % 26);
    }

  private:
    int listener_ = -1;
    unsigned short port_ = 0;
    std::atomic_bool closed_{false};
    std::atomic<unsigned> silent_{0};
    std::thread accepting_;
    std::list<std::thread> connections_;

    void accept() {
        while (!closed_) {
            auto socket = ::accept(listener_, nullptr, nullptr);
            if (socket < 0)
                continue;
            connections_.emplace_back([this, socket, number = ++connections] {
                while (answer(socket, number) && keep_alive) {
                }
                ::close(socket);
            });
        }
    }
    std::string connection() const {
        return keep_alive ? "keep-alive" : "close";
    }
    static bool send(int socket, const std::string& data) {
        for (std::size_t sent = 0; sent < data.size();) {
            auto n = ::send(socket, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
            if (n <= 0)
                return false;
            sent += static_cast<std::size_t>(n);
        }
        return true;
    }
    void wait(const std::atomic_bool& hold) {
        if (!hold)
            return;
        ++held;
        while (hold && !closed_)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        --held;
    }
    static std::string rom(int id, int platform, const std::string& slug) {
        auto name = "Game" + std::to_string(id) + ".iso", size = std::to_string(file_size);
        auto path = "roms/" + slug;
        return R"({"id":)" + std::to_string(id) + R"(,"platform_id":)" + std::to_string(platform) +
               R"(,"platform_slug":")" + slug + R"(","platform_fs_slug":")" + slug +
               R"(","name":"Game","fs_name":")" + name + R"(","fs_path":")" + path +
               R"(","full_path":")" + path + "/" + name + R"(","fs_size_bytes":)" + size +
               R"(,"has_file_on_disk":true,"missing_from_fs":false,"files":[{"id":)" +
               std::to_string(100 + id) + R"(,"rom_id":)" + std::to_string(id) +
               R"(,"file_name":")" + name + R"(","file_path":")" + path + R"(","full_path":")" +
               path + "/" + name + R"(","file_size_bytes":)" + size +
               R"(,"last_modified":"2026-01-01T00:00:00"}]})";
    }
    void json(int socket, const std::string& body) {
        send(socket, "HTTP/1.1 200 OK\r\nConnection: " + connection() + "\r\nContent-Length: " +
                         std::to_string(body.size()) + "\r\n\r\n" + body);
    }
    void content(int socket, const std::string& request) {
        auto range = request.find("bytes=");
        auto start = std::stoull(request.substr(range + 6));
        auto end = std::stoull(request.substr(request.find('-', range) + 1));
        std::string body;
        for (auto i = start; i <= end; ++i)
            body += at(i);
        send(socket, "HTTP/1.1 206 Partial Content\r\nConnection: " + connection() +
                         "\r\nETag: \"v1\"\r\nContent-Range: bytes " + std::to_string(start) + "-" + std::to_string(end) +
                         "/" + std::to_string(file_size) + "\r\nContent-Length: " +
                         std::to_string(body.size()) + "\r\n\r\n");
        auto first = std::min<std::size_t>(body.size(), hold_content ? hold_after.load() : body.size());
        send(socket, body.substr(0, first));
        if (first < body.size())
            wait(hold_content);
        send(socket, body.substr(first));
    }
    // Returns false when the client is gone or should be.
    bool answer(int socket, unsigned number) {
        std::string request;
        char buffer[4096];
        // A TLS handshake doesn't start with a method: hang up, so the engine tries plain HTTP.
        while (request.find("\r\n\r\n") == std::string::npos) {
            auto n = ::recv(socket, buffer, sizeof buffer, 0);
            if (n <= 0)
                return false;
            request.append(buffer, static_cast<std::size_t>(n));
            if (request[0] != 'G' && request[0] != 'P')
                return false;
        }
        if (away)
            return false;
        while (number <= silent_ && !closed_)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        auto target = request.find(' ') + 1;
        auto path = request.substr(target, request.find(' ', target) - target);
        if (const auto at = request.find("\r\nAuthorization: Basic "); at != std::string::npos) {
            const auto start = at + std::strlen("\r\nAuthorization: Basic ");
            std::lock_guard<std::mutex> lock(credentials_mutex_);
            credentials_ = request.substr(start, request.find("\r\n", start) - start);
            ++passwords;
        }
        if (reject_credentials) {
            send(socket,
                 "HTTP/1.1 401 Unauthorized\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
            return false;
        }
        if (path == "/api/login" && request[0] == 'P') {
            ++logins;
            send(socket, "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 4\r\n"
                         "Set-Cookie: romm_csrftoken=c; path=/\r\n"
                         "Set-Cookie: romm_session=s1; path=/\r\n\r\nnull");
            return false;
        }
        if (request.find("\r\nCookie: romm_session=s1\r\n") == std::string::npos)
            ++password_checks;
        if (path.rfind("/api/platforms", 0) == 0) {
            ++platform_requests;
            json(socket, R"([{"id":7,"slug":"ngc","fs_slug":"gc"},{"id":9,"slug":"psx","fs_slug":"psx"}])");
        } else if (path.rfind("/api/firmware", 0) == 0) {
            if (fail_firmware) {
                send(socket, "HTTP/1.1 500 Internal Server Error\r\nConnection: close\r\n"
                             "Content-Length: 0\r\n\r\n");
                return false;
            }
            if (drop_firmware)
                return false;
            json(socket, R"([{"id":1,"platform_id":9,"file_name":"scph.bin","file_path":"bios/psx",)"
                             R"("full_path":"bios/psx/scph.bin","file_size_bytes":4}])");
        } else if (path.rfind("/api/roms?", 0) == 0) {
            ++list_requests;
            wait(hold_list);
            auto all = path.find("platform_ids=") == std::string::npos;
            std::string items;
            int total = 0;
            for (auto& r : {std::make_pair(1, 7), std::make_pair(2, 9)}) {
                if (!all && path.find("platform_ids=" + std::to_string(r.second)) == std::string::npos)
                    continue;
                items += (total++ ? "," : "") + rom(r.first, r.second, r.second == 7 ? "gc" : "psx");
            }
            json(socket, R"({"total":)" + std::to_string(total) + R"(,"items":[)" + items + "]}");
        } else if (!missing && path.find("/files/content/") != std::string::npos) {
            content(socket, request);
        } else {
            send(socket, "HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
            return false;
        }
        return true;
    }
    mutable std::mutex credentials_mutex_;
    std::string credentials_;
};

// A loopback port that refuses connections: bound, so that nothing else takes it, but not
// listening.
class RefusingPort {
  public:
    RefusingPort() {
        socket_ = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof(address);
        if (socket_ < 0 || ::bind(socket_, reinterpret_cast<sockaddr*>(&address), size) != 0 ||
            ::getsockname(socket_, reinterpret_cast<sockaddr*>(&address), &size) != 0)
            throw std::runtime_error("Unable to reserve a port");
        port_ = ntohs(address.sin_port);
    }
    RefusingPort(const RefusingPort&) = delete;
    RefusingPort& operator=(const RefusingPort&) = delete;
    ~RefusingPort() {
        ::close(socket_);
    }
    std::string address() const {
        return "127.0.0.1:" + std::to_string(port_);
    }

  private:
    int socket_ = -1;
    unsigned short port_ = 0;
};
