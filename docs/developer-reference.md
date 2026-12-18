# RomM-On-Demand developer reference

For an overview of the engine, see the [README](../README.md). For supported content, see [Unified Content Access](content-access.md).

## Build requirements

- CMake 3.20 or newer
- C and C++17 compilers
- libcurl 7.85 or newer recommended; see the Switch exception below
- SQLite3
- OpenSSL (libcrypto), or the supported Mbed TLS backend
- nlohmann/json
- Platform thread support

Run the following commands from the repository root. Use a separate build directory for each linkage, architecture and toolchain.

### Linux

Install the development dependencies using your distribution's package manager.

**Debian-based distributions:**

```sh
sudo apt install build-essential cmake libcurl4-openssl-dev libsqlite3-dev libssl-dev nlohmann-json3-dev
```

**Arch-based distributions:**

```sh
sudo pacman -S --needed base-devel cmake curl sqlite openssl nlohmann-json
```

**Fedora-based distributions:**

```sh
sudo dnf install gcc gcc-c++ make cmake libcurl-devel sqlite-devel openssl-devel json-devel
```

Ensure the distribution supplies the required libcurl version.

```sh
cmake -S . -B build/linux-shared -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON -DROMM_BUILD_TESTS=OFF
cmake --build build/linux-shared --config Release --parallel
cmake --install build/linux-shared --config Release --prefix "$HOME/.local"
```

For a static build, use a different build directory and set `-DBUILD_SHARED_LIBS=OFF`.

The same build instructions apply to native Linux ARM64 systems. On memory-constrained devices, use `--parallel 1` when building and configure an appropriate RAM cache capacity through the public API.

### Windows

Install Visual Studio 2022 or Build Tools with the Desktop development with C++ workload and a Windows SDK, CMake, Git and a bootstrapped vcpkg checkout.

From an x64 Native Tools Command Prompt, start PowerShell. Set `$vcpkg` to your vcpkg installation directory:

```powershell
$vcpkg = "$HOME/Projects/vcpkg"
& "$vcpkg/vcpkg.exe" install 'curl[core,ssl,sspi]:x64-windows' sqlite3:x64-windows openssl:x64-windows nlohmann-json:x64-windows
cmake -S . -B build/windows-shared -G "Visual Studio 17 2022" -A x64 "-DCMAKE_TOOLCHAIN_FILE=$vcpkg/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows -DBUILD_SHARED_LIBS=ON -DROMM_BUILD_TESTS=OFF
cmake --build build/windows-shared --config Release --parallel
cmake --install build/windows-shared --config Release --prefix "$HOME/RomM-SDK"
```

For static RomM linkage, use a separate build directory and `-DBUILD_SHARED_LIBS=OFF`. The x64-windows triplet still uses shared third-party dependencies. Deploy the required dependency DLLs and MSVC runtime alongside the application or in an appropriate runtime search path. Shared RomM consumers also need romm.dll; the .lib produced by a shared build is its import library.

For Windows ARM64, install the same dependencies using the `arm64-windows` triplet, select `-A ARM64` and set `-DVCPKG_TARGET_TRIPLET=arm64-windows`. Use a separate build directory and installation prefix. Use `-DBUILD_SHARED_LIBS=OFF` for the available ARM64 static build configuration. Install the ARM64 C++ build tools in Visual Studio or Build Tools first.

### macOS

Install Xcode Command Line Tools, CMake, Git and a bootstrapped vcpkg checkout. For Intel macOS:

```sh
VCPKG="$HOME/Projects/vcpkg"
export MACOSX_DEPLOYMENT_TARGET=13.0
export VCPKG_MAX_CONCURRENCY=2
"$VCPKG/vcpkg" install 'curl[openssl]:x64-osx' sqlite3:x64-osx openssl:x64-osx nlohmann-json:x64-osx
cmake -S . -B build/macos-shared -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=x86_64 -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 -DCMAKE_TOOLCHAIN_FILE="$VCPKG/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-osx -DBUILD_SHARED_LIBS=ON -DROMM_BUILD_TESTS=OFF
cmake --build build/macos-shared --config Release --parallel 2
cmake --install build/macos-shared --config Release --prefix "$HOME/RomM-SDK"
```

For static linkage, use a separate build directory and `-DBUILD_SHARED_LIBS=OFF`. The x64-osx triplet links third-party libraries statically. Shared library consumers must arrange for the installed RomM dylib to be available through their application runtime search paths.

For Apple Silicon, use the `arm64-osx` triplet for all dependencies and set `-DCMAKE_OSX_ARCHITECTURES=arm64` and `-DVCPKG_TARGET_TRIPLET=arm64-osx`. Use a separate build directory and installation prefix. Use `-DBUILD_SHARED_LIBS=OFF` for the available Apple Silicon static build configuration.

### Mobile and console compilation

The validated Nintendo Switch SDK uses libcurl 7.69.1.
This older dependency has known upstream security advisories.
Use the validator with trusted RomM servers and networks.
Functional compatibility testing is not a security audit.
See https://curl.se/docs/vuln-7.69.1.html for details.


The same engine source is compiled using the appropriate
platform SDK and compatible dependencies.

Reference build configurations:

- [iOS / iPadOS](../scripts/build-ios-engine.sh)
- [Android](../scripts/build-android-engine.sh)
- [Nintendo Switch](../scripts/build-console-engine.sh)

See the [build guide](building-engine.md) for the
common CMake interface and configuration options.

These scripts are optional reference implementations.
Developers may use their own compatible build systems.

## Integration

### Installed CMake package

```cmake
cmake_minimum_required(VERSION 3.20)
project(MyApplication LANGUAGES C CXX)

find_package(RomM CONFIG REQUIRED)
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE RomM::romm)
```

Set `CMAKE_PREFIX_PATH` to the RomM installation prefix if it is not searched automatically. For static packages, the dependency development libraries must also be available to CMake. When using vcpkg, configure the consumer with the same toolchain and compatible triplet, compiler and architecture as the library. Use separate installation prefixes when retaining both RomM linkage variants.

### Source integration

Add the native library source directory to the host project, for example:

```cmake
add_subdirectory(external/RomM-On-Demand)
target_link_libraries(my_app PRIVATE RomM::romm)
```

Select the desired linkage through BUILD_SHARED_LIBS (default ON). This is a conventional CMake setting that may affect other targets in the host project.

### Public API

Include `<romm/romm.h>` from C or C++. The API uses opaque engine pointers, numeric file handles, UTF-8 strings and caller-owned buffers. The CMake target supplies the required include paths and shared-library definitions. Non-CMake Windows shared consumers must define ROMM_SHARED and link the import library; static consumers must not define it and must link the required third-party dependencies.

A typical integration follows this lifecycle:

1. Create an engine using an application-owned writable state directory and an optional JSON array of supported platform slugs. NULL exposes all platforms; an empty array exposes none. Applications may specify the platform slugs they support.
2. Probe the server protocol with `romm_engine_probe_protocol`. Require explicit user approval for HTTP. Configure saved credentials using `romm_engine_configure`, or use `romm_engine_configure_session` for host-managed credentials.
3. Connect with `romm_engine_connect(engine, 1)` to synchronize the catalog. Passing zero reuses existing catalog metadata when available.
4. Enumerate available files with `romm_engine_list_files`. Parse the JSON metadata and select the desired file_id.
5. Open the file with `romm_engine_open_file`, then serve emulator reads with `romm_engine_read_at`. Use the returned byte count rather than assuming every read fills the requested buffer.
6. Close the handle, disconnect when finished and destroy the engine after all API calls have returned.

For example, this C function reads data from an already connected engine:

```c
#include <romm/romm.h>

romm_result_t read_file_header(romm_engine_t *engine,
                               romm_file_id_t id,
                               void *buffer,
                               size_t capacity,
                               size_t *count) {
    romm_handle_t handle;
    romm_result_t result = romm_engine_open_file(engine, id, &handle);
    if (result != ROMM_OK)
        return result;

    result = romm_engine_read_at(engine, handle, 0, buffer, capacity, count);
    romm_result_t closed = romm_engine_close_file(engine, handle);
    return result == ROMM_OK ? closed : result;
}
```

For ongoing emulation, retain the open handle and issue offset-based reads until the game closes.

JSON-returning functions use a two-call buffer contract: pass NULL and zero capacity to obtain the required byte count (including the terminating NUL), allocate a buffer, then retry. Repeat if ROMM_ERROR_BUFFER_TOO_SMALL is returned because the data changed between calls.

Check every result against ROMM_OK and use `romm_result_string` for error descriptions. Network operations may block; interactive hosts should run them outside their UI thread.

Use `romm_engine_get_settings` and `romm_engine_set_settings` to access and update configuration. Changes require a disconnected engine. Use `romm_engine_refresh_catalog` to refresh metadata; a successful call may report that publication is deferred. Retry with reuse_staged set to 1 when active operations finish. `romm_engine_stats` exposes cache and request counters.

The platform list passed to `romm_engine_create` (RomM slugs or folder names) limits what is downloaded as well as what is listed. A later connection with platforms the stored catalog lacks synchronizes it again.

See [romm.h](../include/romm/romm.h) for all public declarations and API contracts.

## Storage and security

Catalog metadata and settings persist in the supplied state directory. ROM payloads are cached in RAM; the configured cache capacity limits cached payload, not total process memory. OS swapping and host application behavior can write data to disk.

Saved credentials are encrypted using AES-GCM with a local key. Filesystem access controls remain important: access to both the encrypted profile and its key can expose credentials. Session credentials avoid writing a connection profile to the vault and remain available until replaced, forgotten or the engine is destroyed.

Use a private application state directory. Do not distribute existing catalogs, connection profiles, encryption keys or private logs. Certificate validation is enabled; do not bypass certificate failures.
