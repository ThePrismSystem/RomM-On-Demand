cmake_minimum_required(VERSION 3.20)
project(RomMConsoleValidator C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(RomM CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
add_executable(romm-validator main.cpp)
set(BRAND_DIR "${CMAKE_CURRENT_SOURCE_DIR}/generated")
target_include_directories(romm-validator PRIVATE "${BRAND_DIR}")
target_link_libraries(romm-validator PRIVATE RomM::romm nlohmann_json::nlohmann_json)
if(ROMM_TARGET STREQUAL "switch")
    find_package(ZLIB REQUIRED)
    target_link_libraries(romm-validator PRIVATE nx CURL::libcurl ZLIB::ZLIB)
    find_program(NACPTOOL nacptool HINTS "$ENV{DEVKITPRO}/tools/bin" REQUIRED)
    set(VALIDATOR_NACP "${CMAKE_CURRENT_BINARY_DIR}/validator.nacp")

    add_custom_command(
        OUTPUT "${VALIDATOR_NACP}"
        COMMAND "${NACPTOOL}" --create
            "RomM-On-Demand Validator"
            "joonboi"
            "1.0.0"
            "${VALIDATOR_NACP}"
        DEPENDS "${CMAKE_CURRENT_LIST_FILE}"
        COMMENT "Generating Switch validator metadata"
        VERBATIM)

    add_custom_target(validator-nacp DEPENDS "${VALIDATOR_NACP}")
    add_dependencies(romm-validator validator-nacp)

    nx_create_nro(romm-validator
        NACP "${VALIDATOR_NACP}"
        ICON "${BRAND_DIR}/icon.jpg")
else()
    message(FATAL_ERROR "Unsupported validator target")
endif()


# Switch diagnostic validator requires direct SQLite API access.
if(ROMM_TARGET STREQUAL "switch")
    target_include_directories(romm-validator PRIVATE
        "${SQLite3_INCLUDE_DIR}"
    )
endif()
