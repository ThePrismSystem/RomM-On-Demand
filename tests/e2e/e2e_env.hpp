// Helpers for the end-to-end tests: the throwaway RomM server that ci/romm-server.sh starts, its
// library manifest, an engine in a folder of its own, and SHA-1 for comparing file contents.
#pragma once

#include <romm/romm.h>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace e2e {

using Json = nlohmann::json;
using Bytes = std::vector<unsigned char>;

struct Server {
    std::string url, user, password;
    Json manifest;
};

// The server that ROMM_E2E_ENV names, or nothing when it is unset.
inline std::optional<Server> server() {
    const char* path = std::getenv("ROMM_E2E_ENV");
    if (!path || !*path)
        return std::nullopt;
    std::ifstream in(path);
    if (!in)
        throw std::runtime_error(std::string("Cannot read ") + path);
    std::map<std::string, std::string> values;
    for (std::string line; std::getline(in, line);) {
        const auto equals = line.find('=');
        if (equals != std::string::npos)
            values[line.substr(0, equals)] = line.substr(equals + 1);
    }
    std::ifstream manifest(values.at("ROMM_E2E_MANIFEST"));
    return Server{values.at("ROMM_E2E_URL"), values.at("ROMM_E2E_USER"),
                  values.at("ROMM_E2E_PASSWORD"), Json::parse(manifest)};
}

inline std::string sha1(const Bytes& data) {
    auto rotl = [](std::uint32_t v, int n) { return (v << n) | (v >> (32 - n)); };
    std::array<std::uint32_t, 5> h{0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    Bytes message = data;
    const std::uint64_t bits = static_cast<std::uint64_t>(data.size()) * 8;
    message.push_back(0x80);
    while (message.size() % 64 != 56)
        message.push_back(0);
    for (int i = 7; i >= 0; --i)
        message.push_back(static_cast<unsigned char>(bits >> (i * 8)));
    for (std::size_t chunk = 0; chunk < message.size(); chunk += 64) {
        std::array<std::uint32_t, 80> w{};
        for (int i = 0; i < 16; ++i)
            w[i] = std::uint32_t{message[chunk + 4 * i]} << 24 |
                   std::uint32_t{message[chunk + 4 * i + 1]} << 16 |
                   std::uint32_t{message[chunk + 4 * i + 2]} << 8 | message[chunk + 4 * i + 3];
        for (int i = 16; i < 80; ++i)
            w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        auto [a, b, c, d, e] = h;
        for (int i = 0; i < 80; ++i) {
            std::uint32_t f, k;
            if (i < 20) {
                f = (b & c) | (~b & d);
                k = 0x5A827999;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDC;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6;
            }
            const std::uint32_t t = rotl(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotl(b, 30);
            b = a;
            a = t;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    }
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (auto v : h)
        for (int i = 28; i >= 0; i -= 4)
            out.push_back(digits[(v >> i) & 0xF]);
    return out;
}

// A folder that is removed again with the object.
class Folder {
  public:
    Folder() {
        static std::atomic<unsigned> count{0};
        std::random_device random;
        path_ = std::filesystem::temp_directory_path() /
                ("romm-e2e-" + std::to_string(random()) + "-" + std::to_string(++count));
        std::filesystem::create_directories(path_);
    }
    ~Folder() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
    const std::filesystem::path& path() const {
        return path_;
    }

  private:
    std::filesystem::path path_;
};

// An engine with its own folder, connected to the test server.
class Engine {
  public:
    Engine(const Server& server, const std::filesystem::path& folder,
           const char* platforms = nullptr)
        : server_(server) {
        if (romm_engine_create(folder.u8string().c_str(), platforms, &engine_) != ROMM_OK)
            throw std::runtime_error("romm_engine_create failed");
    }
    ~Engine() {
        romm_engine_destroy(engine_);
    }
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    romm_engine_t* get() const {
        return engine_;
    }
    romm_result_t sign_in(int allow_http = 1) {
        return romm_engine_configure_session(engine_, server_.url.c_str(), server_.user.c_str(),
                                             server_.password.c_str(), allow_http);
    }
    romm_result_t connect(int synchronize = 1) {
        return romm_engine_connect(engine_, synchronize);
    }

    // The JSON of one of the engine's calls that fill a caller's buffer.
    template <class Call> Json json(Call call) {
        std::size_t required = 0;
        if (call(engine_, nullptr, 0, &required) != ROMM_ERROR_BUFFER_TOO_SMALL || !required)
            throw std::runtime_error("No JSON size");
        std::string buffer(required, '\0');
        if (call(engine_, buffer.data(), buffer.size(), &required) != ROMM_OK)
            throw std::runtime_error("No JSON");
        return Json::parse(buffer.c_str());
    }
    Json files() {
        return json(romm_engine_list_files);
    }
    Json content() {
        return json(romm_engine_list_content);
    }
    Json stats() {
        return json(romm_engine_stats);
    }

    // `size` bytes from `offset`, or fewer at the end of the file.
    Bytes read(std::uint64_t id, std::uint64_t offset, std::size_t size) {
        romm_handle_t handle = 0;
        if (romm_engine_open_file(engine_, id, &handle) != ROMM_OK)
            throw std::runtime_error("romm_engine_open_file failed");
        Bytes out(size);
        std::size_t done = 0;
        romm_result_t result = ROMM_OK;
        while (done < size) {
            std::size_t count = 0;
            result = romm_engine_read_at(engine_, handle, offset + done, out.data() + done,
                                         size - done, &count);
            if (result != ROMM_OK || count == 0)
                break;
            done += count;
        }
        romm_engine_close_file(engine_, handle);
        if (result != ROMM_OK)
            throw std::runtime_error(std::string("romm_engine_read_at: ") +
                                     romm_result_string(result));
        out.resize(done);
        return out;
    }
    Bytes read_all(const Json& file) {
        return read(file.at("file_id").get<std::uint64_t>(), 0,
                    file.at("size_bytes").get<std::size_t>());
    }

  private:
    const Server& server_;
    romm_engine_t* engine_ = nullptr;
};

// Where the engine shows a file of the manifest: roms/<path> as /<path>, bios/<path> as
// /.firmware/<path>.
inline std::string virtual_path(const Json& file) {
    const auto path = file.at("path").get<std::string>();
    const auto slash = path.find('/');
    const auto rest = path.substr(slash);
    return path.substr(0, slash) == "bios" ? "/.firmware" + rest : rest;
}

// Skips a test without a server, unless ROMM_E2E_REQUIRED says that one must be there.
class Test : public ::testing::Test {
  protected:
    void SetUp() override {
        auto found = server();
        if (!found) {
            const char* required = std::getenv("ROMM_E2E_REQUIRED");
            if (required && std::string(required) == "1")
                FAIL() << "ROMM_E2E_REQUIRED=1 but ROMM_E2E_ENV is unset";
            GTEST_SKIP() << "no RomM test server: start one with ci/romm-server.sh up and set "
                            "ROMM_E2E_ENV";
        }
        server_ = std::move(*found);
    }
    // The manifest entry of a file that the engine lists.
    const Json& entry(const Json& file) const {
        for (const auto& f : server_.manifest.at("files"))
            if (virtual_path(f) == file.at("virtual_path").get<std::string>())
                return f;
        throw std::runtime_error("Not in the manifest: " + file.dump());
    }
    Server server_;
    Folder folder_;
};

} // namespace e2e
