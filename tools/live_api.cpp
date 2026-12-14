#include "romm_api.hpp"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <set>
#include <string>

int main() {
    std::string server;
    std::string username;
    std::string password;

    if (!std::getline(std::cin, server) || !std::getline(std::cin, username) ||
        !std::getline(std::cin, password)) {
        std::cerr << "Unable to read connection information\n";
        return 1;
    }

    try {
        romm::RomMApi api(server, username, password);

        const auto start = std::chrono::steady_clock::now();

        api.authenticate();

        std::cout << "Authentication: PASS\n";

        const auto platforms = api.get_platforms();

        std::cout << "Platforms returned: " << platforms.size() << '\n';

        std::uint64_t rom_count = 0;
        std::uint64_t file_count = 0;
        std::uint64_t first_id = 0;
        std::set<std::uint64_t> rom_ids;
        std::set<std::uint64_t> file_ids;

        api.for_each_rom(
            [&](const auto& item) {
                const auto id = item.at("id").template get<std::uint64_t>();

                if (!rom_ids.insert(id).second)
                    throw romm::HttpError("Duplicate ROM ID");

                if (rom_count == 0)
                    first_id = id;

                ++rom_count;

                const auto& files = item.at("files");

                if (!files.is_array())
                    throw romm::HttpError("Invalid file metadata");

                for (const auto& file : files) {
                    const auto file_id = file.at("id").template get<std::uint64_t>();

                    if (!file_ids.insert(file_id).second)
                        throw romm::HttpError("Duplicate file ID");

                    ++file_count;
                }
            },
            100);

        std::cout << "ROMs discovered: " << rom_count << '\n';

        std::cout << "Files discovered: " << file_count << '\n';

        std::cout << "Duplicate ROM IDs: 0\n";
        std::cout << "Duplicate file IDs: 0\n";

        if (rom_count > 0) {
            const auto detail = api.get_rom(first_id);

            if (detail.at("id").get<std::uint64_t>() != first_id)
                throw romm::HttpError("ROM detail ID mismatch");

            std::cout << "ROM detail retrieval: PASS\n";
        }

        const auto elapsed =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

        std::cout << "Elapsed seconds: " << elapsed << '\n';

        std::cout << "LIVE API VALIDATION: PASS\n";

        return 0;

    } catch (const romm::HttpError& error) {
        std::cerr << "HTTP/API failure: " << error.what() << '\n';
    } catch (const std::exception&) {
        std::cerr << "Unexpected metadata or internal error\n";
    }

    return 1;
}
