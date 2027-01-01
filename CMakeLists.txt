cmake_minimum_required(VERSION 3.20)

project(
    RomMOnDemand
    VERSION 1.2.3
    LANGUAGES C CXX
)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(BUILD_SHARED_LIBS "Build shared libraries" ON)
option(ROMM_POSITION_INDEPENDENT_CODE "Build position independent engine objects" ON)
if(BUILD_SHARED_LIBS AND NOT ROMM_POSITION_INDEPENDENT_CODE)
    message(FATAL_ERROR "Shared engine requires position independent code")
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include(CTest)
    set(ROMM_TEST_DEFAULT ${BUILD_TESTING})
else()
    set(ROMM_TEST_DEFAULT OFF)
endif()
option(ROMM_BUILD_TESTS "Build RomM regression tests" ${ROMM_TEST_DEFAULT})
option(ROMM_BUILD_FUZZERS "Build the libFuzzer targets in fuzz/ (Clang only)" OFF)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

find_package(CURL REQUIRED)
find_package(SQLite3 REQUIRED)
if(TARGET SQLite3::SQLite3)
    set(ROMM_SQLITE_TARGET SQLite3::SQLite3)
else()
    set(ROMM_SQLITE_TARGET SQLite::SQLite3)
endif()
option(ROMM_CRYPTO_MBEDTLS "Use SDK Mbed TLS crypto instead of OpenSSL" OFF)
if(ROMM_CRYPTO_MBEDTLS)
    list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
    find_package(RomMMbedTLS REQUIRED)
    set(ROMM_CRYPTO_TARGET RomMMbedTLS::Crypto)
else()
    find_package(OpenSSL REQUIRED)
    set(ROMM_CRYPTO_TARGET OpenSSL::Crypto)
endif()
find_package(nlohmann_json CONFIG REQUIRED)
find_package(Threads REQUIRED)

add_library(
    romm_http OBJECT
    src/http.cpp
    src/romm_api.cpp
    src/settings.cpp
    src/storage.cpp
    src/credentials.cpp
    src/protocol.cpp
    src/connection.cpp
    src/catalog.cpp
    src/catalog_sync.cpp
    src/streaming.cpp
    src/disk_cache.cpp
    src/launch.cpp
    src/trace.cpp
)

if(ROMM_CRYPTO_MBEDTLS)
    target_compile_definitions(romm_http PRIVATE ROMM_CRYPTO_MBEDTLS)
endif()

target_include_directories(romm_http PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)

target_link_libraries(
    romm_http PUBLIC
    CURL::libcurl
    ${ROMM_SQLITE_TARGET}
    ${ROMM_CRYPTO_TARGET}
    Threads::Threads
    nlohmann_json::nlohmann_json
)

set_target_properties(
    romm_http PROPERTIES
    POSITION_INDEPENDENT_CODE ${ROMM_POSITION_INDEPENDENT_CODE}
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
)

add_library(romm src/version.cpp src/engine.cpp)

if(WIN32)
    target_compile_definitions(romm_http PUBLIC NOMINMAX)
    target_compile_definitions(romm PRIVATE NOMINMAX)
endif()

target_sources(romm PRIVATE $<TARGET_OBJECTS:romm_http>)
target_link_libraries(romm PRIVATE CURL::libcurl ${ROMM_SQLITE_TARGET} ${ROMM_CRYPTO_TARGET} Threads::Threads nlohmann_json::nlohmann_json)

add_library(RomM::romm ALIAS romm)

target_include_directories(
    romm PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

set_target_properties(
    romm PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION 1
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
    POSITION_INDEPENDENT_CODE ${ROMM_POSITION_INDEPENDENT_CODE}
)

if(ANDROID)
    set_target_properties(romm PROPERTIES VERSION "" SOVERSION "")
endif()

if(BUILD_SHARED_LIBS)
    target_compile_definitions(
        romm
        PUBLIC ROMM_SHARED
        PRIVATE ROMM_BUILDING_LIBRARY
    )
endif()

if(BUILD_SHARED_LIBS AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(
        romm PRIVATE
        "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/exports.map"
    )

    set_property(
        TARGET romm APPEND PROPERTY
        LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/exports.map"
    )
elseif(BUILD_SHARED_LIBS AND APPLE)
    target_link_options(romm PRIVATE "LINKER:-exported_symbol,_romm_*")
endif()

if(MSVC)
    target_compile_options(romm PRIVATE /W4)
else()
    target_compile_options(
        romm PRIVATE
        -Wall -Wextra -Wpedantic
    )
endif()

if(ROMM_BUILD_TESTS)
    enable_testing()
    find_package(GTest CONFIG REQUIRED)

    add_executable(
        romm_cpp_tests
        tests/test_version.cpp
        tests/test_engine_disk_cache.cpp
        tests/test_c_api_contract.cpp
    )

    target_link_libraries(
        romm_cpp_tests PRIVATE
        romm GTest::gtest_main
    )


    add_executable(
        romm_http_tests
        tests/test_http.cpp
        tests/test_romm_api.cpp
        tests/test_settings.cpp
        tests/test_credentials.cpp
        tests/test_catalog.cpp
        tests/test_catalog_sync.cpp
        tests/test_streaming.cpp
        tests/test_disk_cache.cpp
        tests/test_launch.cpp
        tests/test_trace.cpp
    )

    target_include_directories(
        romm_http_tests PRIVATE src
    )

    target_link_libraries(
        romm_http_tests PRIVATE
        romm_http GTest::gtest_main
    )

    # Their test server uses POSIX sockets.
    if(NOT WIN32)
        target_sources(romm_cpp_tests PRIVATE tests/test_engine_connected.cpp)
        target_include_directories(romm_cpp_tests PRIVATE src)
        target_link_libraries(romm_cpp_tests PRIVATE nlohmann_json::nlohmann_json)
        target_sources(romm_http_tests PRIVATE tests/test_http_transfer.cpp tests/test_connection.cpp)
    endif()

    # The Android kit's native glue, which has no Android dependency outside the JNI file.
    add_executable(
        romm_kit_native_tests
        android/native/RomMEngine.cpp
        android/native/RomMLaunch.cpp
        android/native/RomMStreamStats.cpp
        android/native/RomMWait.cpp
        android/native/tests/RomMEngineTest.cpp
        android/native/tests/RomMFrameTimerTest.cpp
        android/native/tests/RomMLaunchTest.cpp
        android/native/tests/RomMStreamStatsTest.cpp
        android/native/tests/RomMWaitTest.cpp
    )

    if(UNIX)
        target_sources(romm_kit_native_tests PRIVATE android/native/tests/RomMOutageTest.cpp)
    endif()

    target_include_directories(romm_kit_native_tests PRIVATE android/native tests)

    target_link_libraries(
        romm_kit_native_tests PRIVATE
        romm GTest::gtest_main
    )

    include(GoogleTest)
    gtest_discover_tests(romm_http_tests)
    gtest_discover_tests(romm_cpp_tests)
    gtest_discover_tests(romm_kit_native_tests)
    add_subdirectory(tests/e2e)

    add_executable(
        romm_c_test
        tests/test_c_api.c
    )

    target_link_libraries(romm_c_test PRIVATE romm)

    add_test(
        NAME NativeAPI.CConsumer
        COMMAND romm_c_test
    )
endif()

install(
    TARGETS romm
    EXPORT RomMTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(
    DIRECTORY include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

option(ROMM_BUILD_TOOLS "Build native diagnostic tools" OFF)

if(ROMM_BUILD_TOOLS)
    add_executable(
        romm_live_api
        tools/live_api.cpp
    )

    target_include_directories(
        romm_live_api PRIVATE src
    )

    target_link_libraries(
        romm_live_api PRIVATE romm_http
    )

    add_executable(
        romm_vault_interop
        tools/vault_interop.cpp
    )

    target_include_directories(
        romm_vault_interop PRIVATE src
    )

    target_link_libraries(
        romm_vault_interop PRIVATE romm_http
    )

    add_executable(
        romm_protocol_probe
        tools/protocol_probe.cpp
    )

    target_include_directories(
        romm_protocol_probe PRIVATE src
    )

    target_link_libraries(
        romm_protocol_probe PRIVATE romm_http
    )

    add_executable(
        romm_connection_test
        tools/connection_test.cpp
    )

    target_include_directories(
        romm_connection_test PRIVATE src
    )

    target_link_libraries(
        romm_connection_test PRIVATE romm_http
    )
endif()

set(ROMM_PACKAGE_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/RomM")
configure_package_config_file(
    cmake/RomMConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/RomMConfig.cmake"
    INSTALL_DESTINATION "${ROMM_PACKAGE_DIR}"
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/RomMConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
if(ROMM_CRYPTO_MBEDTLS)
    install(FILES cmake/FindRomMMbedTLS.cmake DESTINATION "${ROMM_PACKAGE_DIR}")
endif()
install(EXPORT RomMTargets NAMESPACE RomM:: DESTINATION "${ROMM_PACKAGE_DIR}")
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/RomMConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/RomMConfigVersion.cmake"
    DESTINATION "${ROMM_PACKAGE_DIR}"
)

if(ROMM_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "ROMM_BUILD_FUZZERS needs Clang, for libFuzzer")
    endif()
    add_subdirectory(fuzz)
endif()
