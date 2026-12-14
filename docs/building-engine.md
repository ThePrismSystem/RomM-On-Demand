# Building RomM-On-Demand

All supported targets compile the same engine source in the repository root.

The build system does not prescribe how applications integrate,
package, distribute or update the engine.

## Standard CMake interface

Configure:

    cmake -S . -B build/engine \
        -DCMAKE_BUILD_TYPE=Release \
        -DROMM_BUILD_TESTS=OFF

Compile:

    cmake --build build/engine --config Release

Optionally install the library and development headers:

    cmake --install build/engine --prefix /your/install/path

For cross-compilation, provide the appropriate SDK and toolchain
configuration during the CMake configuration step.

Use a separate build directory for each target, architecture
and incompatible build configuration.

## Optional build helper

    ./scripts/build-engine.sh build/engine

Additional CMake options are passed directly to the configuration.

For example, to request a static engine:

    ./scripts/build-engine.sh build/static \
        -DBUILD_SHARED_LIBS=OFF

For cross-compilation:

    ./scripts/build-engine.sh build/target \
        -DCMAKE_TOOLCHAIN_FILE=/path/to/toolchain.cmake

The developer supplies the appropriate target dependencies
and any additional SDK configuration.

Environment options:

- ROMM_BUILD_CONFIG: build configuration, defaults to Release.
- ROMM_BUILD_JOBS: parallel compilation jobs, defaults to 2.

## Integrating into an existing CMake project

    add_subdirectory(path/to/RomM-On-Demand)
    target_link_libraries(my_application PRIVATE RomM::romm)

Alternatively, install the engine locally and use:

    find_package(RomM CONFIG REQUIRED)
    target_link_libraries(my_application PRIVATE RomM::romm)

Projects are also free to use their own build systems.

## Dependencies

The engine requires compatible target builds of:

- libcurl
- SQLite
- OpenSSL Crypto or the supported Mbed TLS backend
- nlohmann_json
- Threading support

Dependencies must match the target architecture and toolchain.

## Build options

- BUILD_SHARED_LIBS
- ROMM_POSITION_INDEPENDENT_CODE
- ROMM_CRYPTO_MBEDTLS
- ROMM_BUILD_TESTS
- ROMM_BUILD_TOOLS

Static and shared library availability depends on the target.

## Platform configurations

### Linux, Windows and macOS

Use the appropriate native or cross-compilation toolchain
and compatible dependency packages.

### iOS and iPadOS

Use an Apple iPhoneOS SDK and compatible ARM64 dependencies.

The validated reference configuration uses Apple SecTrust
for certificate verification.

See scripts/build-ios-engine.sh for the existing reference
dependency configuration and internal packaging procedure.

### Android

Use the Android NDK and the desired supported ABI.

The validated ARM64 configuration uses an application-provided
trusted CA bundle through the engine API.

See scripts/build-android-engine.sh for the reference build.

### Nintendo Switch

Use the devkitA64/libnx toolchain and compatible dependencies.

The validated reference configuration uses Mbed TLS and the
native libnx SQLite VFS.

See:

- platform/switch/sqlite/
- scripts/prepare-switch-sqlite.sh
- scripts/build-console-engine.sh
- scripts/build-console-validator.sh

### Future platforms

Additional platform configurations must extend the shared
engine source rather than introduce independent engine forks.

## Regression testing

    cmake -S . -B build/tests \
        -DROMM_BUILD_TESTS=ON \
        -DCMAKE_BUILD_TYPE=Release

    cmake --build build/tests --config Release

    ctest --test-dir build/tests \
        -C Release --output-on-failure

Platform validators supplement these shared regression tests.

## Distribution

The public engine is distributed as source code.

Optional compiled validators are separate applications.

Platform packaging scripts remain available as reference
implementations and for internal development.

RomM-On-Demand Desktop retains its independently updatable
precompiled engine distribution.

See engine-distribution.md for the distribution policy.
