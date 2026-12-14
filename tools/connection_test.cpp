#include "connection.hpp"

#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition, const char* description) {
    if (!condition)
        throw std::runtime_error(description);

    std::cout << "PASS: " << description << '\n';
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3)
        return 2;

    try {
        romm::ConnectionManager manager(argv[2]);

        romm::ConnectionProfile profile{argv[1], "synthetic-user", "synthetic-password", false};

        require(!manager.has_saved_connection(), "Initially no saved connection");

        const auto detected = manager.configure(profile);

        require(detected.status == romm::ProtocolStatus::HttpApprovalRequired,
                "HTTP approval required");

        require(!manager.has_saved_connection(), "Unapproved connection not saved");

        profile.allow_http = true;

        manager.configure(profile);

        require(manager.has_saved_connection(), "Approved authenticated connection saved");

        romm::ConnectionManager reopened(argv[2]);

        auto api = reopened.connect();

        require(api->server().rfind("http://", 0) == 0, "Saved HTTP protocol restored");

        require(api->get_platforms().is_array(), "Authenticated platform request");

        require(api->get_roms().at("total") == 0, "Authenticated catalog request");

        auto invalid = profile;
        invalid.password = "incorrect-password";

        bool rejected = false;

        try {
            reopened.configure(invalid);
        } catch (const romm::HttpError&) {
            rejected = true;
        }

        require(rejected, "Incorrect replacement credentials rejected");

        auto restored = reopened.connect();

        require(restored->get_platforms().is_array(), "Previous valid connection preserved");

        restored.reset();
        api.reset();

        reopened.forget();

        require(!reopened.has_saved_connection(), "Saved credentials removed");

        std::cout << "=== CONNECTION VALIDATION PASSED ===\n";

        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
