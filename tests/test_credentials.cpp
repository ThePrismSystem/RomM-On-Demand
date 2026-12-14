#include <gtest/gtest.h>

#include "credentials.hpp"
#include "storage.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <openssl/rand.h>

using romm::ConnectionProfile;
using romm::CredentialVault;

namespace {

class CredentialPersistence : public testing::Test {
  protected:
    std::filesystem::path directory;

    const ConnectionProfile profile{"https://example.invalid", "synthetic-user",
                                    "synthetic-password"};

    void SetUp() override {
        unsigned char bytes[16];
        ASSERT_EQ(RAND_bytes(bytes, sizeof(bytes)), 1);

        static constexpr char hex[] = "0123456789abcdef";

        std::string name = "romm-credentials-";

        for (auto byte : bytes) {
            name += hex[byte >> 4];
            name += hex[byte & 15];
        }

        directory = std::filesystem::temp_directory_path() / name;

        ASSERT_TRUE(std::filesystem::create_directory(directory));
    }

    void TearDown() override {
        if (!directory.empty())
            std::filesystem::remove_all(directory);
    }

    std::string read(const std::string& name) {
        std::ifstream stream(directory / name, std::ios::binary);

        return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    }
};

} // namespace

TEST_F(CredentialPersistence, InitiallyEmpty) {
    CredentialVault vault(directory);
    EXPECT_FALSE(vault.exists());
    EXPECT_THROW(vault.load(), std::exception);
}

TEST_F(CredentialPersistence, RoundTrip) {
    CredentialVault vault(directory);
    vault.save(profile);

    CredentialVault reopened(directory);
    ASSERT_TRUE(reopened.exists());

    const auto loaded = reopened.load();

    EXPECT_EQ(loaded.server, profile.server);
    EXPECT_EQ(loaded.username, profile.username);
    EXPECT_EQ(loaded.password, profile.password);
}

TEST_F(CredentialPersistence, EncryptsAllFields) {
    CredentialVault vault(directory);
    vault.save(profile);

    const auto data = read("connection.enc");

    EXPECT_EQ(data.substr(0, 5), "ROMM1");

    EXPECT_EQ(data.find(profile.server), std::string::npos);

    EXPECT_EQ(data.find(profile.username), std::string::npos);

    EXPECT_EQ(data.find(profile.password), std::string::npos);

    EXPECT_EQ(read("vault.key").size(), 32u);
}

TEST_F(CredentialPersistence, UsesFreshNonce) {
    CredentialVault vault(directory);
    vault.save(profile);

    const auto first = read("connection.enc");
    const auto key = read("vault.key");

    vault.save(profile);

    const auto second = read("connection.enc");

    EXPECT_NE(first.substr(5, 12), second.substr(5, 12));
    EXPECT_EQ(read("vault.key"), key);
}

TEST_F(CredentialPersistence, UpdatesProfile) {
    CredentialVault vault(directory);
    vault.save(profile);

    auto updated = profile;
    updated.password = "replacement-password";

    vault.save(updated);

    EXPECT_EQ(vault.load().password, updated.password);
}

TEST_F(CredentialPersistence, NormalizesAddress) {
    CredentialVault vault(directory);

    auto updated = profile;
    updated.server = "example.invalid/";

    vault.save(updated);

    EXPECT_EQ(vault.load().server, "https://example.invalid");
}

TEST_F(CredentialPersistence, InvalidUpdatePreservesProfile) {
    CredentialVault vault(directory);
    vault.save(profile);

    const auto original = read("connection.enc");

    auto invalid = profile;
    invalid.password.clear();

    EXPECT_THROW(vault.save(invalid), std::exception);

    EXPECT_EQ(read("connection.enc"), original);
    EXPECT_EQ(vault.load().password, profile.password);
}

TEST_F(CredentialPersistence, RejectsTampering) {
    CredentialVault vault(directory);
    vault.save(profile);

    auto data = read("connection.enc");
    data.back() ^= 1;

    romm::atomic_write(directory / "connection.enc", data);

    EXPECT_THROW(vault.load(), std::exception);
}

TEST_F(CredentialPersistence, RejectsWrongKey) {
    CredentialVault vault(directory);
    vault.save(profile);

    auto key = read("vault.key");
    key.front() ^= 1;

    romm::atomic_write(directory / "vault.key", key);

    EXPECT_THROW(vault.load(), std::exception);
}

TEST_F(CredentialPersistence, RejectsTruncatedProfile) {
    CredentialVault vault(directory);
    vault.save(profile);

    romm::atomic_write(directory / "connection.enc", "ROMM1");

    EXPECT_THROW(vault.load(), std::exception);
}

TEST_F(CredentialPersistence, DoesNotReplaceMissingKey) {
    CredentialVault vault(directory);
    vault.save(profile);

    const auto original = read("connection.enc");

    std::filesystem::remove(directory / "vault.key");

    EXPECT_THROW(vault.load(), std::exception);
    EXPECT_THROW(vault.save(profile), std::exception);

    EXPECT_FALSE(std::filesystem::exists(directory / "vault.key"));

    EXPECT_EQ(read("connection.enc"), original);
}

TEST_F(CredentialPersistence, RestrictsPermissions) {
    CredentialVault vault(directory);
    vault.save(profile);

#ifndef _WIN32
    using P = std::filesystem::perms;

    EXPECT_EQ(std::filesystem::status(directory).permissions(), P::owner_all);

    for (const auto& name : {"vault.key", "connection.enc"}) {
        EXPECT_EQ(std::filesystem::status(directory / name).permissions(),
                  P::owner_read | P::owner_write);
    }
#endif
}

TEST_F(CredentialPersistence, RejectsInsecurePermissions) {
    CredentialVault vault(directory);
    vault.save(profile);

#ifndef _WIN32
    std::filesystem::permissions(directory / "vault.key", std::filesystem::perms::group_read,
                                 std::filesystem::perm_options::add);

    EXPECT_THROW(vault.load(), std::exception);
#endif
}

TEST_F(CredentialPersistence, ForgetsProfile) {
    CredentialVault vault(directory);
    vault.save(profile);

    vault.forget();
    vault.forget();

    EXPECT_FALSE(vault.exists());

    EXPECT_FALSE(std::filesystem::exists(directory / "vault.key"));

    EXPECT_THROW(vault.load(), std::exception);
}

TEST_F(CredentialPersistence, PreservesApprovedHTTP) {
    CredentialVault vault(directory);

    auto updated = profile;

    updated.server = "http://example.invalid:8080";
    updated.allow_http = true;

    vault.save(updated);

    const auto loaded = vault.load();

    EXPECT_EQ(loaded.server, updated.server);
    EXPECT_EQ(loaded.username, updated.username);
    EXPECT_EQ(loaded.password, updated.password);
    EXPECT_TRUE(loaded.allow_http);
}

TEST_F(CredentialPersistence, HTTPRequiresApproval) {
    CredentialVault vault(directory);

    auto updated = profile;

    updated.server = "http://example.invalid";

    vault.save(updated);

    const auto loaded = vault.load();

    EXPECT_EQ(loaded.server, "https://example.invalid");
    EXPECT_FALSE(loaded.allow_http);
}

TEST_F(CredentialPersistence, HTTPSClearsHTTPApproval) {
    CredentialVault vault(directory);

    auto updated = profile;

    updated.server = "http://example.invalid";
    updated.allow_http = true;

    vault.save(updated);

    updated.server = "https://example.invalid";

    vault.save(updated);

    const auto loaded = vault.load();

    EXPECT_EQ(loaded.server, updated.server);
    EXPECT_FALSE(loaded.allow_http);
}
