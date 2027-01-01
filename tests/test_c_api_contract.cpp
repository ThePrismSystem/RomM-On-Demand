// The contract of the public C API that every host relies on: argument checks, the two-call buffer
// protocol, the calls that need a connection and the result strings.
#include <gtest/gtest.h>
#include <romm/romm.h>

#include <cstring>
#include <filesystem>
#include <functional>
#include <random>
#include <set>
#include <string>
#include <vector>

#ifndef _WIN32
#include "fake_romm.hpp"
#endif

namespace fs = std::filesystem;

namespace {

using Text = std::function<romm_result_t(romm_engine_t*, char*, size_t, size_t*)>;

class CApi : public ::testing::Test {
  protected:
    void SetUp() override {
        std::random_device random;
        root = fs::temp_directory_path() /
               ("romm-c-api-" + std::to_string(random()) + "-" + std::to_string(random()));
        ASSERT_EQ(romm_engine_create((root / "engine").string().c_str(), nullptr, &engine),
                  ROMM_OK);
    }
    void TearDown() override {
        romm_engine_destroy(engine);
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }

    // The two-call protocol: the size, then a buffer one byte short, then the right size. The
    // buffer has one byte more than the call is told, which must stay as it was.
    static void check_buffer_contract(romm_engine_t* engine, const Text& call, const char* name) {
        SCOPED_TRACE(name);
        size_t required = 0;
        ASSERT_EQ(call(engine, nullptr, 0, &required), ROMM_ERROR_BUFFER_TOO_SMALL);
        ASSERT_GT(required, 1u);
        std::vector<char> buffer(required + 1, 'x');
        size_t again = 0;
        EXPECT_EQ(call(engine, buffer.data(), required - 1, &again), ROMM_ERROR_BUFFER_TOO_SMALL);
        EXPECT_EQ(again, required);
        EXPECT_EQ(buffer[required - 1], 'x');
        again = 0;
        EXPECT_EQ(call(engine, buffer.data(), required, &again), ROMM_OK);
        EXPECT_EQ(again, required);
        EXPECT_EQ(buffer[required - 1], '\0');
        EXPECT_EQ(buffer[required], 'x');
        EXPECT_EQ(std::strlen(buffer.data()), required - 1);
        EXPECT_EQ(call(engine, nullptr, 1, &again), ROMM_ERROR_INVALID_ARGUMENT);
        EXPECT_EQ(call(engine, buffer.data(), required, nullptr), ROMM_ERROR_INVALID_ARGUMENT);
    }

    fs::path root;
    romm_engine_t* engine = nullptr;
};

const Text stats = romm_engine_stats;
const Text settings = romm_engine_get_settings;
const Text files = romm_engine_list_files;
const Text content = romm_engine_list_content;

} // namespace

TEST_F(CApi, NullArgumentsAreRejected) {
    constexpr auto invalid = ROMM_ERROR_INVALID_ARGUMENT;
    char buffer[8] = {};
    size_t size = 0;
    int flag = 0;
    romm_handle_t handle = 0;
    romm_protocol_status_t status = 0;
    romm_engine_t* created = nullptr;

    EXPECT_EQ(romm_engine_create(nullptr, nullptr, &created), invalid);
    EXPECT_EQ(romm_engine_create((root / "other").string().c_str(), nullptr, nullptr), invalid);
    romm_engine_destroy(nullptr);

    EXPECT_EQ(romm_engine_configure(nullptr, "https://example.invalid", "u", "p", 0), invalid);
    EXPECT_EQ(romm_engine_configure(engine, nullptr, "u", "p", 0), invalid);
    EXPECT_EQ(romm_engine_configure(engine, "https://example.invalid", nullptr, "p", 0), invalid);
    EXPECT_EQ(romm_engine_configure(engine, "https://example.invalid", "u", nullptr, 0), invalid);
    EXPECT_EQ(romm_engine_configure_session(nullptr, "https://example.invalid", "u", "p", 0),
              invalid);
    EXPECT_EQ(romm_engine_configure_session(engine, nullptr, "u", "p", 0), invalid);
    EXPECT_EQ(romm_engine_configure_session(engine, "https://example.invalid", nullptr, "p", 0),
              invalid);
    EXPECT_EQ(romm_engine_configure_session(engine, "https://example.invalid", "u", nullptr, 0),
              invalid);
    EXPECT_EQ(romm_engine_has_connection(nullptr, &flag), invalid);
    EXPECT_EQ(romm_engine_has_connection(engine, nullptr), invalid);
    EXPECT_EQ(romm_engine_forget_connection(nullptr), invalid);
    EXPECT_EQ(romm_engine_connect(nullptr, 0), invalid);
    EXPECT_EQ(romm_engine_disconnect(nullptr), invalid);
    EXPECT_EQ(romm_engine_refresh_catalog(nullptr, 0, &flag), invalid);
    EXPECT_EQ(romm_engine_refresh_catalog(engine, 0, nullptr), invalid);
    EXPECT_EQ(romm_engine_test_connection(nullptr), invalid);
    for (const auto& call : {stats, settings, files, content}) {
        EXPECT_EQ(call(nullptr, buffer, sizeof(buffer), &size), invalid);
        EXPECT_EQ(call(engine, buffer, sizeof(buffer), nullptr), invalid);
    }
    EXPECT_EQ(romm_engine_file_stats(nullptr, 1, buffer, sizeof(buffer), &size), invalid);
    EXPECT_EQ(romm_engine_file_stats(engine, 1, buffer, sizeof(buffer), nullptr), invalid);
    EXPECT_EQ(romm_engine_open_file(nullptr, 1, &handle), invalid);
    EXPECT_EQ(romm_engine_open_file(engine, 1, nullptr), invalid);
    EXPECT_EQ(romm_engine_read_at(nullptr, 1, 0, buffer, sizeof(buffer), &size), invalid);
    EXPECT_EQ(romm_engine_read_at(engine, 1, 0, buffer, sizeof(buffer), nullptr), invalid);
    EXPECT_EQ(romm_engine_read_at(engine, 1, 0, nullptr, sizeof(buffer), &size), invalid);
    EXPECT_EQ(romm_engine_close_file(nullptr, 1), invalid);
    EXPECT_EQ(romm_engine_prefetch_file(nullptr, 1), invalid);
    EXPECT_EQ(romm_engine_start_trace(nullptr, (root / "trace").string().c_str()), invalid);
    EXPECT_EQ(romm_engine_start_trace(engine, nullptr), invalid);
    EXPECT_EQ(romm_engine_stop_trace(nullptr), invalid);
    EXPECT_EQ(romm_engine_trace_frame(nullptr, 1), invalid);
    EXPECT_EQ(romm_engine_clear_disk_cache(nullptr), invalid);
    EXPECT_EQ(romm_engine_probe_protocol(nullptr, &status), invalid);
    EXPECT_EQ(romm_engine_probe_protocol("https://example.invalid", nullptr), invalid);
    EXPECT_EQ(romm_engine_set_settings(nullptr, "{}"), invalid);
    EXPECT_EQ(romm_engine_set_settings(engine, nullptr), invalid);
    EXPECT_EQ(romm_engine_reset_settings(nullptr), invalid);
}

TEST_F(CApi, TwoCallBufferContract) {
    check_buffer_contract(engine, settings, "get_settings");
}

TEST_F(CApi, CallsThatNeedAConnection) {
    char buffer[8] = {};
    size_t size = 0;
    int published = 0;
    romm_handle_t handle = 0;
    // The counters belong to the caches of a connection.
    EXPECT_EQ(stats(engine, buffer, sizeof(buffer), &size), ROMM_ERROR_INVALID_STATE);
    EXPECT_EQ(romm_engine_file_stats(engine, 1, buffer, sizeof(buffer), &size),
              ROMM_ERROR_INVALID_STATE);
    EXPECT_EQ(files(engine, buffer, sizeof(buffer), &size), ROMM_ERROR_INVALID_STATE);
    EXPECT_EQ(content(engine, buffer, sizeof(buffer), &size), ROMM_ERROR_INVALID_STATE);
    EXPECT_EQ(romm_engine_open_file(engine, 1, &handle), ROMM_ERROR_INVALID_STATE);
    EXPECT_EQ(romm_engine_read_at(engine, 1, 0, buffer, sizeof(buffer), &size),
              ROMM_ERROR_INVALID_STATE);
    EXPECT_EQ(romm_engine_close_file(engine, 1), ROMM_ERROR_INVALID_STATE);
    EXPECT_EQ(romm_engine_prefetch_file(engine, 1), ROMM_ERROR_INVALID_STATE);
    EXPECT_EQ(romm_engine_refresh_catalog(engine, 0, &published), ROMM_ERROR_INVALID_STATE);
}

TEST(CApiResults, ResultStringsCoverEveryCode) {
    std::set<std::string> seen;
    for (romm_result_t code = ROMM_OK; code <= ROMM_ERROR_PROTOCOL; ++code) {
        const char* text = romm_result_string(code);
        ASSERT_NE(text, nullptr) << code;
        EXPECT_GT(std::strlen(text), 0u) << code;
        EXPECT_TRUE(seen.insert(text).second) << "repeated: " << text;
    }
    for (const romm_result_t unknown : {-1, ROMM_ERROR_PROTOCOL + 1})
        EXPECT_NE(romm_result_string(unknown), nullptr) << unknown;
}

#ifndef _WIN32
namespace {

class CApiConnected : public CApi {
  protected:
    void connect() {
        ASSERT_EQ(romm_engine_configure_session(engine, server.address().c_str(), "u", "p", 1),
                  ROMM_OK);
        ASSERT_EQ(romm_engine_connect(engine, 0), ROMM_OK);
    }
    FakeRomM server;
};

} // namespace

TEST_F(CApiConnected, TwoCallBufferContract) {
    connect();
    check_buffer_contract(engine, files, "list_files");
    check_buffer_contract(engine, content, "list_content");
    check_buffer_contract(engine, stats, "stats");
    check_buffer_contract(
        engine,
        [](romm_engine_t* e, char* b, size_t n, size_t* r) {
            return romm_engine_file_stats(e, 101, b, n, r);
        },
        "file_stats");
}

TEST_F(CApiConnected, HandlesAfterDisconnect) {
    connect();
    romm_handle_t handle = 0;
    ASSERT_EQ(romm_engine_open_file(engine, 101, &handle), ROMM_OK);
    char buffer[8] = {};
    size_t count = 0;
    ASSERT_EQ(romm_engine_read_at(engine, handle, 0, buffer, sizeof(buffer), &count), ROMM_OK);
    ASSERT_EQ(romm_engine_disconnect(engine), ROMM_OK);
    const auto after = romm_engine_read_at(engine, handle, 0, buffer, sizeof(buffer), &count);
    EXPECT_TRUE(after == ROMM_ERROR_INVALID_HANDLE || after == ROMM_ERROR_INVALID_STATE) << after;
    // A handle of the last connection doesn't read through the next one, even once the next one
    // has handles of its own.
    ASSERT_EQ(romm_engine_connect(engine, 0), ROMM_OK);
    romm_handle_t fresh = 0;
    ASSERT_EQ(romm_engine_open_file(engine, 101, &fresh), ROMM_OK);
    EXPECT_EQ(romm_engine_read_at(engine, handle, 0, buffer, sizeof(buffer), &count),
              ROMM_ERROR_INVALID_HANDLE);
    EXPECT_EQ(romm_engine_close_file(engine, handle), ROMM_ERROR_INVALID_HANDLE);
}
#endif
