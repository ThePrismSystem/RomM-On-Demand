#include "connection.hpp"

#include <utility>

namespace romm {

ConnectionManager::ConnectionManager(std::filesystem::path directory)
    : vault_(std::move(directory)) {}

bool ConnectionManager::has_saved_connection() const {
    std::lock_guard<std::mutex> lock(mutex_);

    return vault_.exists();
}

ProtocolResult ConnectionManager::discover(const std::string& address) const {
    return resolve_protocol(address);
}

ProtocolResult ConnectionManager::configure(const ConnectionProfile& profile) {
    std::lock_guard<std::mutex> lock(mutex_);

    const auto resolved = resolve_protocol(profile.server);

    const bool secure = resolved.status == ProtocolStatus::HttpsAvailable;

    const bool approved_http =
        resolved.status == ProtocolStatus::HttpApprovalRequired && profile.allow_http;

    if (!secure && !approved_http)
        return resolved;

    RomMApi candidate(resolved.server, profile.username, profile.password, {}, approved_http);

    // Authenticate before replacing credentials.
    candidate.authenticate();

    vault_.save({candidate.server(), candidate.username(), profile.password, approved_http});

    return resolved;
}

std::unique_ptr<RomMApi> ConnectionManager::open() const {
    std::lock_guard<std::mutex> lock(mutex_);

    const auto profile = vault_.load();

    return std::make_unique<RomMApi>(profile.server, profile.username, profile.password,
                                     RomMApi::Transport{}, profile.allow_http);
}

std::unique_ptr<RomMApi> ConnectionManager::connect() const {
    auto api = open();

    api->authenticate();

    return api;
}

void ConnectionManager::forget() {
    std::lock_guard<std::mutex> lock(mutex_);

    vault_.forget();
}

} // namespace romm
