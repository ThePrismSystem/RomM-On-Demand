#include "credentials.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>

int main(int argc, char** argv) {
    if (argc != 3)
        return 2;

    try {
        romm::CredentialVault vault(argv[2]);

        const std::string operation = argv[1];

        if (operation == "save") {
            nlohmann::json profile;
            std::cin >> profile;

            vault.save({profile.at("server").get<std::string>(),
                        profile.at("username").get<std::string>(),
                        profile.at("password").get<std::string>()});
        } else if (operation == "load") {
            const auto profile = vault.load();

            std::cout << nlohmann::json{{"server", profile.server},
                                        {"username", profile.username},
                                        {"password", profile.password}}
                             .dump()
                      << '\n';
        } else {
            return 2;
        }

        return 0;
    } catch (const std::exception&) {
        std::cerr << "Vault interoperability operation failed\n";
        return 1;
    }
}
