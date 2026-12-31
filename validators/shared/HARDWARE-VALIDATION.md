# RomM-On-Demand Validator 1.2.0

Supported validator targets: Nintendo Switch, Android arm64, and iOS/iPadOS arm64.
All use the same C++ catalog and content-read assertions against Engine 1.2.0.
No independent cartridge/disc mode is exposed. The engine's actual configured
RAM cache and file size determine the validation strategy; extensions, platforms
and categories do not.

## Hardware acceptance

- Initialize and verify engine version and ABI, authentication, TLS and settings.
- Verify unified enumeration against the legacy ROM-backed enumeration. Report
  game, update, DLC, firmware and unclassified counts; absent categories are SKIP.
- Select content that fits the RAM cache. Verify EOF, block boundaries where
  applicable, repeated and concurrent reads, incremental MD5/SHA1, supplied
  catalog checksums and a complete replay without additional network transfers.
- Select larger content. Verify bounded sequential/random reads, cache reuse,
  concurrent reads, cache pressure and eviction. A complete multi-gigabyte file
  download is not required.
- Select at least one available game and BIOS/firmware, plus a separate update
  and DLC where present. Bundled files are validated as opaque content; their
  internal formats are not parsed. If a category is absent, mark it SKIP.
- Confirm the native interface, navigation, readable fonts, and report export.
- Retrieve the timestamped local reports. Never include credentials or tokens.
- Disconnect and close normally.

PASS, FAIL, SKIP and INFO are explicit. A missing test is not a pass. Controlled
range faults, remote mutation and cancellation remain engine regression fixtures.

## Build inputs and tests

Use the matching stable Engine 1.2.0 SDK for each target, with no change to the
engine itself. Build only the validator when the SDK already exists.

Run the shared native regression fixture from the private engine checkout:

```sh
c++ -std=c++17 -O2 -pthread -I native/include -I validators/shared/vendor \
  validators/shared/validator_checks.cpp validators/shared/hash/md5.cpp \
  validators/shared/hash/sha1.cpp validators/shared/test_checks.cpp \
  -o /tmp/romm-validator-checks
/tmp/romm-validator-checks
```

Android: run `bash validators/android/render-branding.sh` before the existing
Gradle build; use the arm64 native SDK in `validators/android/engine-sdk`.
iOS/iPadOS: set `ROMM_IOS_SDK` to the extracted arm64 iOS SDK and run
`bash scripts/build-ios-validator.sh` on macOS with Xcode and librsvg.
Switch: install the devkitPro `switch-freetype` portlib alongside the existing
Switch dependencies, render branding using `validators/branding/render-console.py`,
then use the existing `scripts/build-console-validator.sh switch` pipeline.

The Switch renderer uses FreeType rasterization at native framebuffer resolution,
1280×720 handheld and requests 1920×1080 docked (720p fallback if unavailable).
Switch applet mode limits cache choices to 32/64 MiB to avoid excessive memory use.
Android and iOS use native text rendering and the common bundled Noto typefaces.
Noto Sans is not a full CJK or emoji font; unsupported glyphs can use platform
fallback on mobile, or a replacement glyph on Switch.
