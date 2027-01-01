// Fuzzes the settings that a host or a settings file supplies: settings that normalize must stay
// the same when they are normalized again.
#include "settings.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const auto parsed = romm::Settings::parse(data, data + size, nullptr, false);
    if (parsed.is_discarded())
        return 0;
    romm::Settings once;
    try {
        once = romm::normalize_settings(parsed);
    } catch (const std::exception&) {
        return 0;
    }
    if (romm::normalize_settings(once) != once)
        __builtin_trap();
    return 0;
}
