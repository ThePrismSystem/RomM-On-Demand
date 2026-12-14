#include "protocol.hpp"

#include <iostream>
#include <string>

int main() {
    std::string address;

    if (!std::getline(std::cin, address))
        return 2;

    try {
        const auto result = romm::resolve_protocol(address);

        switch (result.status) {
        case romm::ProtocolStatus::HttpsAvailable:
            std::cout << "HTTPS_AVAILABLE\n";
            break;

        case romm::ProtocolStatus::HttpApprovalRequired:
            std::cout << "HTTP_APPROVAL_REQUIRED\n";
            break;

        case romm::ProtocolStatus::CertificateFailure:
            std::cout << "CERTIFICATE_FAILURE\n";
            break;

        case romm::ProtocolStatus::Unavailable:
            std::cout << "UNAVAILABLE\n";
            break;
        }

        std::cout << result.server << '\n';

        return 0;
    } catch (const std::exception&) {
        std::cerr << "Protocol detection failed\n";
        return 1;
    }
}
