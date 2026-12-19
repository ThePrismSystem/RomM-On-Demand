<p align="center">
  <img src="assets/icons/logo.svg" alt="RomM-On-Demand logo" width="192">
</p>

<h1 align="center">RomM-On-Demand</h1>

RomM-On-Demand is a C++17 library for accessing ROMs hosted on a RomM server through on-demand streaming and RAM caching. Designed for integration into emulators, frontends and standalone applications, it provides catalog synchronization, random-access file reads and progressive downloading through a C-compatible API.

The library supports shared and static builds. The host application provides the user interface, file selection and, where needed, filesystem integration.

## Features

See [Unified Content Access](docs/content-access.md) for supported content types and the unified native API.

- Authenticated RomM connections with HTTPS preferred and explicit approval required for HTTP.
- Persistent local catalog metadata and platform-filtered library discovery.
- Seekable, read-only access to games, updates, DLC, BIOS and firmware using 64-bit file identifiers and offsets.
- Bounded RAM block cache, concurrent request deduplication and progressive background downloading.
- Optional storage cache that keeps downloaded data between runs.
- Catalog refresh, configurable cache settings and streaming statistics.
- Encrypted saved connection profiles or host-managed session credentials.

## Platform compatibility

RomM-On-Demand uses one shared C++ engine across desktop,
mobile and console platforms.

| Platform | Architectures |
| --- | --- |
| Linux | AMD64, ARM64 |
| Windows 10+ | AMD64, ARM64 |
| macOS 13+ | Intel, Apple Silicon |
| iOS / iPadOS 17+ | ARM64 |
| Android | ARM64 |
| Nintendo Switch | ARM64 |

## Screenshots

The standalone validators demonstrate native RomM connectivity,
library access and on-demand ROM streaming on compatible devices.

### Nintendo Switch

<p align="center">
  <img src="assets/screenshots/switch-streaming.jpg" width="80%" alt="Nintendo Switch streaming">
</p>

<p align="center">
  <img src="assets/screenshots/switch-initialization.jpg" width="48%" alt="Nintendo Switch initialization">
  <img src="assets/screenshots/switch-library.jpg" width="48%" alt="Nintendo Switch library browsing">
</p>

### Android — Meta Quest 3

<p align="center">
  <img src="assets/screenshots/android-quest3.png" width="65%" alt="Android validator on Meta Quest 3">
</p>

### iOS and iPadOS

<p align="center">
  <img src="assets/screenshots/iphone.png" width="30%" alt="iPhone validator">
  <img src="assets/screenshots/ipad.png" width="60%" alt="iPad validator">
</p>

## Getting started

RomM-On-Demand is distributed as source code. Developers
choose their own compiler, dependencies, linking method,
integration and distribution strategy.

Optional standalone validators allow developers to test
the engine on compatible hardware before integrating it.

The engine is not an emulator or a replacement for RomM.
It provides the streaming and file-access capabilities
that other applications can build upon.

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

- [iOS / iPadOS](scripts/build-ios-engine.sh)
- [Android](scripts/build-android-engine.sh)
- [Nintendo Switch](scripts/build-console-engine.sh)

See the [build guide](docs/building-engine.md) for the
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

Use `romm_engine_get_settings` and `romm_engine_set_settings` to access and update configuration. A connected engine applies changes at once when no file is open or downloading in the background; otherwise it returns `ROMM_ERROR_INVALID_STATE`, so retry once the game closes. Use `romm_engine_refresh_catalog` to refresh metadata; a successful call may report that publication is deferred. Retry with reuse_staged set to 1 when active operations finish. `romm_engine_stats` exposes cache and request counters, and `romm_engine_file_stats` those of one file.

The platform list passed to `romm_engine_create` (RomM slugs or folder names) limits what is downloaded as well as what is listed. A later connection with platforms the stored catalog lacks synchronizes it again.

When a game starts, `romm_engine_prefetch_file` marks its file: while the file is open, all of it downloads in the background instead of only after a number of reads. The mark stays until another file replaces it.

Games read mostly the same data in the same order each time they start. The engine records the first 1 GiB that a marked game reads, from its own file and from files open at the same time, such as an update. It keeps that order in the `launch` folder of its state directory. The next time, those blocks are fetched before all others, from storage or from the server, until the game reads something else. The order belongs to the content of the files: their size and MD5 hash, or their size and first block when RomM has no hash. It still fits when the game moves, gets another ID or comes from another server.

The first start of a game on a device can use an order from another one. The engine looks for it in the game's notes in RomM, under the tag `read-order`. If no note fits the files in use, it adds one after the game has run for 150 seconds, as a private note of the signed-in user. Such an order names the files inside an NSP or XCI and the positions in them, so the one from an NSP also fits an XCI. For other games it names the file by its MD5 hash. `cache.progressive.share_order_after_seconds` changes the time, and 0 stops the engine from adding notes.

A read that fails because of the network is tried three times, then returns `ROMM_ERROR_NETWORK`. A connection that stays silent for 10 seconds counts as lost, and the next attempt opens a new one. To keep a game waiting through a longer outage, call `romm_engine_read_at` again. To end a read that waits, for example because the player quits, close its file from another thread.

`cache.block_size_mib` can be a fraction, in steps of 0.0625 (64 KiB). Small blocks answer small reads sooner, and consecutive missing blocks are still fetched in one request. Versions up to 1.2.0 can't read a configuration with a fractional block size or a storage cache.

`cache.max_size_mib` is the most RAM the cache uses. With `cache.memory_reserve_mib` set, the cache also leaves that much of the device's available memory alone: it stops growing and gives memory back when other apps need it, down to 128 MiB. It works on Linux and Android and is off by default. Versions up to 1.2.0 can't read a configuration that has it.

### Storage cache

Set `cache.disk.path` to a directory to keep downloaded blocks there, up to `cache.disk.max_size_mib`:

```json
{"cache": {"disk": {"path": "/path/to/directory", "max_size_mib": 16384}}}
```

It is off by default. The engine only uses the `romm-cache-v1` folder inside that directory and leaves 1 GiB of the drive free. When the limit is reached, it first deletes data that was downloaded ahead and never read by a game, then what was read longest ago. A game that fits in the cache is stored whole and can replace all others. Files that change on the server are downloaded again. Use a directory of its own for each engine instance.

Changing or clearing the path deletes the old `romm-cache-v1` folder, and `romm_engine_clear_disk_cache` empties the current one.

See [romm.h](include/romm/romm.h) for all public declarations and API contracts.

## Validators

Validators demonstrate engine compatibility independently
of an emulator or frontend.

Compiled validators are distributed through [GitHub Releases](https://github.com/joonboi/RomM-On-Demand/releases).
Version 1.0.0 uses engine 1.1.0.

- iOS / iPadOS: IPA, requiring compatible signing.
- Android: APK, installed on a compatible device.
- Nintendo Switch: NRO, launched through a homebrew environment.

Launch the validator, provide your RomM connection details
and follow the application instructions to test catalog
access, streaming, caching and random-access file reads.

Reports can help identify compatibility problems. Remove
private server and library details before sharing them.

The initial public validator version is 1.0.0.
Validator versions are independent of engine versions.

[Validator source code](validators/)

## Potential integrations

Emulators can use the engine to provide seekable access
to remotely hosted ROM files. Frontends can integrate
catalog discovery and file selection. Standalone
applications can provide their own virtual filesystem
or ROM library interface.

The application remains responsible for its interface,
emulation logic and filesystem integration.

## RomM-On-Demand Desktop

RomM-On-Demand Desktop is a separate standalone application
built around this engine.

Unlike the source-only engine distribution, the Desktop
App includes a precompiled engine and manages its own
application and engine updates.

Its packaging decisions do not restrict other developers.

## Versioning

The engine, Desktop App and validators are versioned
independently.

Platform expansion does not independently require an
engine version increase when existing engine behavior
remains unchanged.

See the [distribution and versioning policy](docs/engine-distribution.md).

## Storage and security

Catalog metadata and settings persist in the supplied state directory. ROM payloads are cached in RAM and, with the storage cache turned on, unencrypted in its directory; the configured capacities limit cached payload, not total process memory. OS swapping and host application behavior can write data to disk.

Saved credentials are encrypted using AES-GCM with a local key. Filesystem access controls remain important: access to both the encrypted profile and its key can expose credentials. Session credentials avoid writing a connection profile to the vault and remain available until replaced, forgotten or the engine is destroyed.

Use a private application state directory. Do not distribute existing catalogs, connection profiles, encryption keys or private logs. Certificate validation is enabled; do not bypass certificate failures.

## AI-assisted development

AI tools were used to accelerate development, assist with implementation, and support debugging, testing and documentation. Development decisions, platform validation and release approval remain the responsibility of the project maintainer.

## Branding and acknowledgements

RomM-On-Demand is an independent, unofficial project designed to integrate with [RomM](https://romm.app/). It is not an official RomM application and is not affiliated with or endorsed by the RomM project.

The original RomM logo was created by the [RomM project](https://github.com/rommapp/romm) and is incorporated into the RomM-On-Demand logo with permission.

All rights to the original RomM name and artwork remain with their respective owners. Their use is separate from the MIT license covering the RomM-On-Demand software.

## License

RomM-On-Demand is licensed under the [MIT License](LICENSE). Third-party dependencies retain their respective licenses.
