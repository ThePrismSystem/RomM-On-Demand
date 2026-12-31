// Saved connections: what ConnectionManager writes to the vault and reads back, against a RomM
// server on a loopback port.
#include "connection.hpp"
#include "fake_romm.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <random>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
using romm::ConnectionManager;
using romm::ConnectionProfile;
using romm::ProtocolStatus;

namespace {

class SavedConnection : public ::testing::Test {
  protected:
    void SetUp() override {
        std::random_device random;
        dir = fs::temp_directory_path() /
              ("romm-connection-" + std::to_string(random()) + "-" + std::to_string(random()));
    }
    void TearDown() override {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    }
    ConnectionProfile profile(const std::string& username = "user", bool allow_http = true) const {
        return {server.address(), username, "secret", allow_http};
    }
    fs::path dir;
    FakeRomM server;
};

} // namespace

TEST_F(SavedConnection, ConfigureSavesTheConnection) {
    ConnectionManager manager(dir);
    EXPECT_FALSE(manager.has_saved_connection());
    EXPECT_EQ(manager.configure(profile()).status, ProtocolStatus::HttpApprovalRequired);
    EXPECT_TRUE(manager.has_saved_connection());
    EXPECT_GT(server.passwords, 0u);
    EXPECT_EQ(manager.open()->username(), "user");
}

TEST_F(SavedConnection, HttpWithoutApprovalSavesNothing) {
    ConnectionManager manager(dir);
    EXPECT_EQ(manager.configure(profile("user", false)).status,
              ProtocolStatus::HttpApprovalRequired);
    EXPECT_FALSE(manager.has_saved_connection());
    EXPECT_EQ(server.passwords, 0u);
}

TEST_F(SavedConnection, ForgetDeletesTheVault) {
    ConnectionManager manager(dir);
    manager.configure(profile());
    ASSERT_TRUE(fs::exists(dir / "connection.enc"));
    ASSERT_TRUE(fs::exists(dir / "vault.key"));
    manager.forget();
    EXPECT_FALSE(manager.has_saved_connection());
    EXPECT_FALSE(fs::exists(dir / "connection.enc"));
    EXPECT_FALSE(fs::exists(dir / "vault.key"));
}

TEST_F(SavedConnection, OpenWithoutASavedConnectionThrows) {
    ConnectionManager manager(dir);
    EXPECT_THROW(manager.open(), std::runtime_error);
    EXPECT_THROW(manager.connect(), std::runtime_error);
}

TEST_F(SavedConnection, DiscoverSendsNoPassword) {
    EXPECT_EQ(ConnectionManager(dir).discover(server.address()).status,
              ProtocolStatus::HttpApprovalRequired);
    EXPECT_EQ(server.passwords, 0u);
}

TEST_F(SavedConnection, ConfigureReplacesTheSavedConnection) {
    ConnectionManager manager(dir);
    manager.configure(profile("user"));
    manager.configure(profile("other"));
    EXPECT_EQ(manager.open()->username(), "other");
}

TEST_F(SavedConnection, AnotherInstanceReadsTheVault) {
    ConnectionManager(dir).configure(profile());
    ConnectionManager other(dir);
    ASSERT_TRUE(other.has_saved_connection());
    const auto api = other.open();
    EXPECT_EQ(api->server(), "http://" + server.address());
    EXPECT_EQ(api->username(), "user");
    const auto before = server.platform_requests.load();
    EXPECT_NE(other.connect(), nullptr);
    EXPECT_EQ(server.platform_requests, before + 1);
    EXPECT_EQ(server.credentials(), "dXNlcjpzZWNyZXQ="); // user:secret
}

TEST_F(SavedConnection, RejectedCredentialsKeepTheSavedConnection) {
    ConnectionManager manager(dir);
    manager.configure(profile());
    server.reject_credentials = true;
    EXPECT_THROW(manager.configure(profile("other")), romm::AuthenticationError);
    EXPECT_EQ(manager.open()->username(), "user");
    EXPECT_THROW(manager.connect(), romm::AuthenticationError);
}

TEST_F(SavedConnection, UnreachableServerKeepsTheSavedConnection) {
    ConnectionManager manager(dir);
    manager.configure(profile());
    const RefusingPort closed;
    EXPECT_EQ(manager.configure({closed.address(), "other", "secret", true}).status,
              ProtocolStatus::Unavailable);
    EXPECT_EQ(manager.open()->username(), "user");
}
