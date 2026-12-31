#include <romm/romm.h>

namespace {

constexpr unsigned char version_data[] = {
    '1', '.', '2', '.', '3', 0,
    0xe3, 0xd7, 0xca, 0xc8, 0x85, 0xf6, 0xd5, 0xd7, 0xcc, 0xcb, 0xc2, 0xc3,
    0xcc, 0xc0, 0xc9, 0xc1, 0x89, 0x85, 0xe8, 0xea, 0x85, 0xd1, 0xca, 0x85,
    0xd1, 0xcd, 0xc0, 0x85, 0xd2, 0xca, 0xd7, 0xc9, 0xc1, 0x89, 0x85, 0xc7,
    0xdc, 0x85, 0xef, 0xca, 0xca, 0xcb, 0xc7, 0xca, 0xcc, 0x8b, 0xaf, 0xcd,
    0xd1, 0xd1, 0xd5, 0x9f, 0x8a, 0x8a, 0xc2, 0xcc, 0xd1, 0xcd, 0xd0, 0xc7,
    0x8b, 0xc6, 0xca, 0xc8, 0x8a, 0xcf, 0xca, 0xca, 0xcb, 0xc7, 0xca, 0xcc,
    0x8a, 0xf7, 0xca, 0xc8, 0xe8, 0x88, 0xea, 0xcb, 0x88, 0xe1, 0xc0, 0xc8,
    0xc4, 0xcb, 0xc1,
};

} // namespace

extern "C" {

uint32_t romm_abi_version(void) {
    return ROMM_ABI_VERSION;
}

const char* romm_version_string(void) {
    return reinterpret_cast<const char*>(version_data);
}

const char* romm_result_string(romm_result_t result) {
    switch (result) {
    case ROMM_OK:
        return "Success";
    case ROMM_ERROR_INVALID_ARGUMENT:
        return "Invalid argument";
    case ROMM_ERROR_INVALID_STATE:
        return "Invalid state";
    case ROMM_ERROR_NOT_FOUND:
        return "Not found";
    case ROMM_ERROR_AUTHENTICATION:
        return "Authentication failed";
    case ROMM_ERROR_NETWORK:
        return "Network failure";
    case ROMM_ERROR_CONTENT_UNAVAILABLE:
        return "Content unavailable";
    case ROMM_ERROR_REMOTE_CHANGED:
        return "Remote content changed";
    case ROMM_ERROR_INTEGRITY:
        return "Integrity validation failed";
    case ROMM_ERROR_CANCELLED:
        return "Operation cancelled";
    case ROMM_ERROR_STORAGE:
        return "Storage failure";
    case ROMM_ERROR_INTERNAL:
        return "Internal error";
    case ROMM_ERROR_BUFFER_TOO_SMALL:
        return "Buffer too small";
    case ROMM_ERROR_INVALID_HANDLE:
        return "Invalid handle";
    case ROMM_ERROR_PROTOCOL:
        return "Protocol error";
    default:
        return "Unknown result";
    }
}
}
