#include <gtest/gtest.h>
#include <romm/romm.h>

TEST(NativeAPI, ABIVersion) {
    EXPECT_EQ(romm_abi_version(), ROMM_ABI_VERSION);
}

TEST(NativeAPI, VersionString) {
    EXPECT_STREQ(romm_version_string(), "1.2.3");
}

TEST(NativeAPI, ResultDescriptions) {
    for (romm_result_t result = ROMM_OK; result <= ROMM_ERROR_PROTOCOL; ++result) {
        EXPECT_STRNE(romm_result_string(result), "Unknown result");
    }
}

TEST(NativeAPI, UnknownResult) {
    EXPECT_STREQ(romm_result_string(-1), "Unknown result");
}

TEST(NativeAPI, FileIdentifiersAre64Bit) {
    EXPECT_EQ(sizeof(romm_file_id_t), 8u);
    EXPECT_EQ(sizeof(romm_handle_t), 8u);
}

#include <filesystem>
#include <random>
#include <vector>
#include <memory>
#include <string>

namespace {
class EngineAPI : public testing::Test {
  protected:
    std::filesystem::path directory;
    romm_engine_t* engine = nullptr;
    void SetUp() override {
        directory = std::filesystem::temp_directory_path() /
                    ("romm-api-" + std::to_string(std::random_device{}()));
        ASSERT_TRUE(std::filesystem::create_directory(directory));
        ASSERT_EQ(romm_engine_create(directory.u8string().c_str(), nullptr, &engine), ROMM_OK);
    }
    void TearDown() override {
        romm_engine_destroy(engine);
        std::error_code ec;
        std::filesystem::remove_all(directory, ec);
    }
    std::string settings() {
        size_t required = 0;
        EXPECT_EQ(romm_engine_get_settings(engine, nullptr, 0, &required),
                  ROMM_ERROR_BUFFER_TOO_SMALL);
        std::vector<char> buffer(required);
        EXPECT_EQ(romm_engine_get_settings(engine, buffer.data(), buffer.size(), &required),
                  ROMM_OK);
        return buffer.empty() ? std::string{} : std::string(buffer.data());
    }
};
} // namespace

TEST_F(EngineAPI, SettingsPersistAndReset) {
    const auto defaults = settings();
    ASSERT_EQ(romm_engine_set_settings(engine, R"({"cache":{"max_size_mib":512}})"), ROMM_OK);
    const auto changed = settings();
    EXPECT_NE(changed, defaults);
    romm_engine_destroy(engine);
    engine = nullptr;
    ASSERT_EQ(romm_engine_create(directory.u8string().c_str(), nullptr, &engine), ROMM_OK);
    EXPECT_EQ(settings(), changed);
    ASSERT_EQ(romm_engine_reset_settings(engine), ROMM_OK);
    EXPECT_EQ(settings(), defaults);
}

TEST_F(EngineAPI, InvalidSettingsPreserveConfiguration) {
    const auto before = settings();
    EXPECT_EQ(romm_engine_set_settings(engine, "{"), ROMM_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(romm_engine_set_settings(engine, "[]"), ROMM_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(romm_engine_set_settings(engine, R"({"cache":{"max_size_mib":0}})"),
              ROMM_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(settings(), before);
}

TEST_F(EngineAPI, DisconnectedContracts) {
    int configured = -1;
    EXPECT_EQ(romm_engine_has_connection(engine, &configured), ROMM_OK);
    EXPECT_EQ(configured, 0);
    EXPECT_EQ(romm_engine_connect(engine, 0), ROMM_ERROR_INVALID_STATE);
    EXPECT_EQ(romm_engine_test_connection(engine), ROMM_ERROR_INVALID_STATE);
    EXPECT_EQ(romm_engine_disconnect(engine), ROMM_OK);
    EXPECT_EQ(romm_engine_configure_session(engine, nullptr, "user", "password", 0),
              ROMM_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(romm_engine_has_connection(engine, &configured), ROMM_OK);
    EXPECT_EQ(configured, 0);
}

TEST(NativeAPI, ProtocolProbeRejectsMissingArguments) {
    romm_protocol_status_t status = ROMM_PROTOCOL_UNAVAILABLE;
    EXPECT_EQ(romm_engine_probe_protocol(nullptr, &status), ROMM_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(romm_engine_probe_protocol("", &status), ROMM_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(romm_engine_probe_protocol("localhost", nullptr), ROMM_ERROR_INVALID_ARGUMENT);
}
