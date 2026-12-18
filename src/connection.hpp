#ifndef ROMM_CONNECTION_HPP
#define ROMM_CONNECTION_HPP

#include "credentials.hpp"
#include "protocol.hpp"
#include "romm_api.hpp"

#include <memory>
#include <mutex>

namespace romm {

class ConnectionManager {
  public:
    explicit ConnectionManager(std::filesystem::path directory);

    bool has_saved_connection() const;

    ProtocolResult discover(const std::string& address) const;

    ProtocolResult configure(const ConnectionProfile& profile);

    // The saved connection's API, before any request.
    std::unique_ptr<RomMApi> open() const;

    // The same, once the server has accepted the credentials.
    std::unique_ptr<RomMApi> connect() const;

    void forget();

  private:
    CredentialVault vault_;
    mutable std::mutex mutex_;
};

} // namespace romm

#endif
