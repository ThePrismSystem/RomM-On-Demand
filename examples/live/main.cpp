#include <romm/romm.h>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using Json = nlohmann::json;

void check(romm_result_t result) {
    if (result != ROMM_OK)
        throw std::runtime_error(romm_result_string(result));
}

template<class F>
Json get_json(romm_engine_t* engine, F function) {
    size_t size = 0;
    auto result = function(engine, nullptr, 0, &size);
    if (result != ROMM_ERROR_BUFFER_TOO_SMALL)
        check(result);
    std::vector<char> buffer(size);
    check(function(engine, buffer.data(), buffer.size(), &size));
    return Json::parse(buffer.data());
}

int main(int argc, char** argv) {
    try {
        if (argc != 4)
            throw std::runtime_error("Usage: romm_live DIRECTORY PLATFORM FILE_ID");
        const char* password = std::getenv("ROMM_TEST_PASSWORD");
        if (!password)
            throw std::runtime_error("Set ROMM_TEST_PASSWORD in the environment");
        std::string server, username;
        std::cout << "Server: ";
        std::getline(std::cin, server);
        std::cout << "Username: ";
        std::getline(std::cin, username);
        romm_engine_t* raw = nullptr;
        auto platforms = Json::array({argv[2]}).dump();
        check(romm_engine_create(argv[1], platforms.c_str(), &raw));
        std::unique_ptr<romm_engine_t, decltype(&romm_engine_destroy)> engine(raw, romm_engine_destroy);
        check(romm_engine_configure_session(raw, server.c_str(), username.c_str(), password, 0));
        check(romm_engine_connect(raw, 1));
        auto files = get_json(raw, romm_engine_list_files);
        auto id = std::stoull(argv[3]);
        auto it = std::find_if(files.begin(), files.end(), [&](const Json& f) {
            return f.at("file_id").get<uint64_t>() == id;
        });
        if (it == files.end())
            throw std::runtime_error("File not found");
        auto size = it->at("size_bytes").get<uint64_t>();
        auto expected = it->at("md5_hash").get<std::string>();
        std::cout << it->at("virtual_path") << "\n";
        romm_handle_t handle = 0;
        check(romm_engine_open_file(raw, id, &handle));
        std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> md(EVP_MD_CTX_new(), EVP_MD_CTX_free);
        if (!md || EVP_DigestInit_ex(md.get(), EVP_md5(), nullptr) != 1)
            throw std::runtime_error("MD5 initialization failed");
        std::vector<unsigned char> buffer(65536);
        auto start = std::chrono::steady_clock::now();
        for (uint64_t offset = 0; offset < size;) {
            auto length = static_cast<size_t>(std::min<uint64_t>(buffer.size(), size - offset));
            size_t count = 0;
            check(romm_engine_read_at(raw, handle, offset, buffer.data(), length, &count));
            if (count != length || EVP_DigestUpdate(md.get(), buffer.data(), count) != 1)
                throw std::runtime_error("Incomplete read or digest failure");
            offset += count;
        }
        unsigned char digest[EVP_MAX_MD_SIZE];
        unsigned int length = 0;
        if (EVP_DigestFinal_ex(md.get(), digest, &length) != 1)
            throw std::runtime_error("Digest finalization failed");
        std::ostringstream hex;
        for (unsigned int i = 0; i < length; ++i)
            hex << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(digest[i]);
        std::cout << "Bytes: " << size << "\nSeconds: "
                  << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
                  << "\nExpected MD5: " << expected << "\nActual MD5: " << hex.str() << "\n";
        if (hex.str() != expected)
            throw std::runtime_error("Integrity mismatch");
        std::cout << get_json(raw, romm_engine_stats).dump(2) << "\n";
        check(romm_engine_close_file(raw, handle));
        check(romm_engine_disconnect(raw));
        check(romm_engine_connect(raw, 0));
        check(romm_engine_disconnect(raw));
        std::cout << "PASS: live validation\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        return 1;
    }
}
