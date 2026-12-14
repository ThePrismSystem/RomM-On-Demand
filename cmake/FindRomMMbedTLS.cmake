find_path(RomMMbedTLS_INCLUDE_DIR NAMES mbedtls/gcm.h)
find_library(RomMMbedTLS_CRYPTO_LIBRARY NAMES mbedcrypto)
include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(RomMMbedTLS REQUIRED_VARS RomMMbedTLS_INCLUDE_DIR RomMMbedTLS_CRYPTO_LIBRARY)
if(RomMMbedTLS_FOUND AND NOT TARGET RomMMbedTLS::Crypto)
    add_library(RomMMbedTLS::Crypto UNKNOWN IMPORTED)
    set_target_properties(RomMMbedTLS::Crypto PROPERTIES
        IMPORTED_LOCATION "${RomMMbedTLS_CRYPTO_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${RomMMbedTLS_INCLUDE_DIR}")
endif()
