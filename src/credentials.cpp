#include "credentials.hpp"
#include "storage.hpp"
#include "romm_api.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>

#include "crypto_backend.hpp"
#ifndef ROMM_CRYPTO_MBEDTLS
#include <openssl/evp.h>
#endif

#include <nlohmann/json.hpp>

namespace romm {
namespace {

constexpr std::size_t key_size = 32;
constexpr std::size_t nonce_size = 12;
constexpr std::size_t tag_size = 16;
constexpr std::size_t maximum_payload = std::size_t{1024} * 1024;

constexpr char magic[] = "ROMM1";
constexpr std::size_t magic_size = 5;

std::mutex vault_mutex;

#ifndef ROMM_CRYPTO_MBEDTLS
using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;
#endif

struct Secret {
    std::string bytes;

    explicit Secret(std::string value) : bytes(std::move(value)) {}

    ~Secret() {
        crypto::cleanse(bytes.data(), bytes.size());
    }

    Secret(const Secret&) = delete;
    Secret& operator=(const Secret&) = delete;
};

void require_crypto(int result) {
    if (result != 1)
        throw std::runtime_error("Credential encryption operation failed");
}

std::string random_bytes(std::size_t size) {
    std::string result(size, '\0');

    require_crypto(
        crypto::random(result.data(), size));

    return result;
}

void require_private_file(const std::filesystem::path& path) {
    const auto status = std::filesystem::symlink_status(path);

    if (!std::filesystem::is_regular_file(status))
        throw std::runtime_error("Invalid credential file");

#ifndef _WIN32
    using P = std::filesystem::perms;

    const auto forbidden = P::group_all | P::others_all;

    if ((status.permissions() & forbidden) != P::none)
        throw std::runtime_error("Credential file permissions are insecure");
#endif
}

std::string read_file(const std::filesystem::path& path, std::size_t limit) {
    require_private_file(path);

    const auto size = std::filesystem::file_size(path);

    if (size > limit)
        throw std::runtime_error("Credential file exceeds size limit");

    std::ifstream stream(path, std::ios::binary);

    if (!stream)
        throw std::runtime_error("Unable to open credential file");

    std::string data(static_cast<std::size_t>(size), '\0');

    if (!stream.read(data.data(), static_cast<std::streamsize>(size)))
        throw std::runtime_error("Unable to read credential file");

    if (stream.peek() != std::char_traits<char>::eof())
        throw std::runtime_error("Credential file changed during read");

    return data;
}

void prepare_directory(const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);

    if (!std::filesystem::is_directory(std::filesystem::symlink_status(directory)))
        throw std::runtime_error("Invalid credential directory");

#ifndef _WIN32
    std::filesystem::permissions(directory, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace);
#endif
}

ConnectionProfile normalize_profile(const ConnectionProfile& profile) {
    RomMApi candidate(profile.server, profile.username, profile.password, {}, profile.allow_http);

    return {candidate.server(), candidate.username(), profile.password,
            candidate.server().rfind("http://", 0) == 0};
}

std::string encrypt(const std::string& plaintext, const std::string& key) {
    if (key.size() != key_size || plaintext.size() > maximum_payload)
        throw std::runtime_error("Invalid credential encryption input");

    const auto nonce = random_bytes(nonce_size);
#ifdef ROMM_CRYPTO_MBEDTLS
    std::string ciphertext(plaintext.size(), '\0');
    std::array<unsigned char, tag_size> tag{};
    crypto::Gcm gcm(key);
    gcm.encrypt(plaintext, nonce, magic, magic_size, ciphertext, tag.data(), tag.size());
#else

    CipherContext context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);

    if (!context)
        throw std::runtime_error("Unable to initialize credential encryption");

    require_crypto(EVP_EncryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr));

    require_crypto(EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_IVLEN,
                                       static_cast<int>(nonce_size), nullptr));

    require_crypto(EVP_EncryptInit_ex(context.get(), nullptr, nullptr,
                                      reinterpret_cast<const unsigned char*>(key.data()),
                                      reinterpret_cast<const unsigned char*>(nonce.data())));

    int length = 0;

    require_crypto(EVP_EncryptUpdate(context.get(), nullptr, &length,
                                     reinterpret_cast<const unsigned char*>(magic),
                                     static_cast<int>(magic_size)));

    std::string ciphertext(plaintext.size() + 16, '\0');

    require_crypto(EVP_EncryptUpdate(context.get(),
                                     reinterpret_cast<unsigned char*>(ciphertext.data()), &length,
                                     reinterpret_cast<const unsigned char*>(plaintext.data()),
                                     static_cast<int>(plaintext.size())));

    int total = length;

    require_crypto(EVP_EncryptFinal_ex(
        context.get(), reinterpret_cast<unsigned char*>(ciphertext.data() + total), &length));

    total += length;
    ciphertext.resize(static_cast<std::size_t>(total));

    std::array<unsigned char, tag_size> tag{};

    require_crypto(EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_GET_TAG,
                                       static_cast<int>(tag.size()), tag.data()));

#endif
    return std::string(magic, magic_size) + nonce + ciphertext +
           std::string(reinterpret_cast<const char*>(tag.data()), tag.size());
}

std::string decrypt(const std::string& payload, const std::string& key) {
    constexpr auto overhead = magic_size + nonce_size + tag_size;

    if (key.size() != key_size || payload.size() < overhead ||
        payload.size() > maximum_payload + overhead || payload.compare(0, magic_size, magic) != 0)
        throw std::runtime_error("Invalid credential vault format");

    const auto ciphertext_size = payload.size() - overhead;

    const auto* nonce = payload.data() + magic_size;

    const auto* ciphertext = nonce + nonce_size;

    std::array<unsigned char, tag_size> tag{};

    std::copy_n(reinterpret_cast<const unsigned char*>(ciphertext + ciphertext_size), tag.size(),
                tag.begin());

#ifdef ROMM_CRYPTO_MBEDTLS
    Secret plaintext(std::string(ciphertext_size, '\0'));
    crypto::Gcm gcm(key);
    gcm.decrypt(ciphertext, ciphertext_size, nonce, nonce_size, magic, magic_size, tag.data(), tag.size(), plaintext.bytes);
    return plaintext.bytes;
#else
    CipherContext context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);

    if (!context)
        throw std::runtime_error("Unable to initialize credential decryption");

    require_crypto(EVP_DecryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr));

    require_crypto(EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_IVLEN,
                                       static_cast<int>(nonce_size), nullptr));

    require_crypto(EVP_DecryptInit_ex(context.get(), nullptr, nullptr,
                                      reinterpret_cast<const unsigned char*>(key.data()),
                                      reinterpret_cast<const unsigned char*>(nonce)));

    int length = 0;

    require_crypto(EVP_DecryptUpdate(context.get(), nullptr, &length,
                                     reinterpret_cast<const unsigned char*>(magic),
                                     static_cast<int>(magic_size)));

    Secret plaintext(std::string(ciphertext_size + 16, '\0'));

    require_crypto(EVP_DecryptUpdate(
        context.get(), reinterpret_cast<unsigned char*>(plaintext.bytes.data()), &length,
        reinterpret_cast<const unsigned char*>(ciphertext), static_cast<int>(ciphertext_size)));

    int total = length;

    require_crypto(EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_TAG,
                                       static_cast<int>(tag.size()), tag.data()));

    if (EVP_DecryptFinal_ex(context.get(),
                            reinterpret_cast<unsigned char*>(plaintext.bytes.data() + total),
                            &length) != 1)
        throw std::runtime_error("Credential vault authentication failed");

    total += length;

    return plaintext.bytes.substr(0, static_cast<std::size_t>(total));
#endif
}

} // namespace

CredentialVault::CredentialVault(std::filesystem::path directory)
    : directory_(std::move(directory)) {
    if (directory_.empty())
        throw std::invalid_argument("Credential directory required");
}

bool CredentialVault::exists() const {
    std::lock_guard<std::mutex> lock(vault_mutex);

    return std::filesystem::exists(directory_ / "connection.enc");
}

void CredentialVault::save(const ConnectionProfile& profile) const {
    std::lock_guard<std::mutex> lock(vault_mutex);

    const auto normalized = normalize_profile(profile);

    nlohmann::json document{{"server", normalized.server},
                            {"username", normalized.username},
                            {"password", normalized.password}};

    if (normalized.allow_http)
        document["allow_http"] = true;

    Secret plaintext(document.dump());

    if (plaintext.bytes.size() > maximum_payload)
        throw std::runtime_error("Credential profile exceeds size limit");

    prepare_directory(directory_);

    const auto key_path = directory_ / "vault.key";
    const auto profile_path = directory_ / "connection.enc";

    if (!std::filesystem::exists(key_path)) {
        if (std::filesystem::exists(profile_path))
            throw std::runtime_error("Existing credential vault key is missing");

        Secret generated(random_bytes(key_size));
        atomic_write(key_path, generated.bytes);
    }

    Secret key(read_file(key_path, key_size));

    const auto payload = encrypt(plaintext.bytes, key.bytes);

    atomic_write(profile_path, payload);
}

ConnectionProfile CredentialVault::load() const {
    std::lock_guard<std::mutex> lock(vault_mutex);

    Secret key(read_file(directory_ / "vault.key", key_size));

    const auto payload = read_file(directory_ / "connection.enc",
                                   maximum_payload + magic_size + nonce_size + tag_size);

    Secret plaintext(decrypt(payload, key.bytes));

    try {
        const auto profile = nlohmann::json::parse(plaintext.bytes);

        if (!profile.is_object() ||
            (profile.size() != 3 && !(profile.size() == 4 && profile.contains("allow_http") &&
                                      profile["allow_http"].is_boolean())))
            throw std::runtime_error("Invalid credential profile");

        return normalize_profile(
            {profile.at("server").get<std::string>(), profile.at("username").get<std::string>(),
             profile.at("password").get<std::string>(), profile.value("allow_http", false)});
    } catch (const nlohmann::json::exception&) {
        throw std::runtime_error("Invalid credential profile");
    }
}

void CredentialVault::forget() const {
    std::lock_guard<std::mutex> lock(vault_mutex);

    std::filesystem::remove(directory_ / "connection.enc");

    std::filesystem::remove(directory_ / "vault.key");
}

} // namespace romm
