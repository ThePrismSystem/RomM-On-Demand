<p align="center">
  <img src="assets/icons/logo.svg" alt="RomM-On-Demand logo" width="192">
</p>

<h1 align="center">RomM-On-Demand</h1>

**One game library, available on demand.**

RomM-On-Demand is an independent, open-source engine that lets applications access games hosted on a [RomM](https://romm.app/) server without downloading the entire game first. It streams and caches game data as needed.

It is designed for emulator, frontend and application developers. The engine provides access to the data; the application decides how to use it.

## Features

- On-demand streaming and RAM caching.
- Access to games, updates, DLC, BIOS and firmware.
- Support for catalog entries such as ROM hacks, mods, demos, translations and prototypes.
- Library discovery with platform filtering.
- Configurable cache settings and streaming statistics.
- Authenticated server connections, with HTTPS recommended.

See [Unified Content Access](docs/content-access.md) for supported content types. Applications are responsible for handling the formats they support.

## Supported platforms

| Platform | Architecture |
| --- | --- |
| Linux | AMD64, ARM64 |
| Windows 10+ | AMD64, ARM64 |
| macOS 13+ | Intel, Apple Silicon |
| iOS / iPadOS 17+ | ARM64 |
| Android | ARM64 |
| Nintendo Switch | ARM64 |

Platform support refers to the engine; it does not mean native console game loading is supported. App and hardware compatibility may vary.

## See it in action

The validators demonstrate connection, browsing and streaming on real hardware. They are test applications, not emulators.

### Nintendo Switch

<p align="center">
  <img src="assets/screenshots/switch-streaming.jpg" width="80%" alt="Switch validator 1.2.0 catalog and streaming validation">
</p>

<p align="center">
  <img src="assets/screenshots/switch-connection.jpg" width="48%" alt="Switch validator 1.2.0 connection screen">
  <img src="assets/screenshots/switch-validation.jpg" width="48%" alt="Switch validator 1.2.0 database validation">
</p>

### Android — Meta Quest 3

<p align="center">
  <img src="assets/screenshots/android-quest3.png" width="65%" alt="Android validator on Meta Quest 3">
</p>

### iOS and iPadOS

<p align="center">
  <img src="assets/screenshots/iphone.png" width="36%" alt="iPhone validator 1.2.0 connection">
  <img src="assets/screenshots/iphone-streaming.png" width="36%" alt="iPhone validator 1.2.0 streaming validation">
</p>

<p align="center">
  <img src="assets/screenshots/ipad-connection.png" width="48%" alt="iPad validator 1.2.0 connection">
  <img src="assets/screenshots/ipad-catalog.png" width="48%" alt="iPad validator 1.2.0 content filtering and catalog">
</p>

<p align="center">
  <img src="assets/screenshots/ipad-streaming.png" width="80%" alt="iPad validator 1.2.0 catalog and streaming validation">
</p>

## Try it

- [Engine releases](https://github.com/joonboi/RomM-On-Demand/releases) — engine source and available packages for developers (not standalone apps).
- [Validator downloads](https://github.com/joonboi/RomM-On-Demand/releases/tag/validator-v1.2.0) — Android APK, iOS/iPadOS IPA and Nintendo Switch NRO.
- [RomM-On-Demand Desktop](https://github.com/joonboi/RomM-On-Demand-Desktop) — a standalone desktop application for Linux, Windows and macOS.

The current validator release is 1.2.0, built against engine 1.2.0. Validators and the desktop application are versioned separately from the engine.

Android requires a compatible ARM64 device. The iOS/iPadOS IPA needs compatible signing, and the Nintendo Switch NRO requires a homebrew environment. The reference Switch build uses an older libcurl version with [known security advisories](https://curl.se/docs/vuln-7.69.1.html); use a trusted server and network.

## Community integrations

- [Dolphin-RomM](https://github.com/ThePrismSystem/dolphin-romm) — GameCube and Wii streaming.
- [Eden Duo RomM](https://github.com/ThePrismSystem/eden-duo-romm) — Nintendo Switch streaming.

These are independently maintained projects using ThePrismSystem's fork of RomM-On-Demand, not official upstream emulator integrations.

Thank you to [ThePrismSystem](https://github.com/ThePrismSystem) for contributing improvements to the engine and exploring new ways to use it.

## For developers

RomM-On-Demand is a native C++17 library with a C-compatible API. Developers can link it into their own projects and choose their own user interface, filesystem integration and distribution method.

- [Build guide](docs/building-engine.md)
- [Developer reference](docs/developer-reference.md)
- [Public API](include/romm/romm.h)
- [Engine architecture](docs/architecture.md)
- [Validator source](validators/)
- [Distribution and versioning](docs/engine-distribution.md)

Feedback, compatibility reports and contributions are welcome through [GitHub Issues](https://github.com/joonboi/RomM-On-Demand/issues).

## Acknowledgements and license

RomM-On-Demand is an independent, unofficial project. It complements RomM but is not affiliated with or endorsed by the RomM project.

The original RomM logo is incorporated into the RomM-On-Demand logo with permission. The original name and artwork remain the property of their respective owners.

This project is developed with AI assistance, guided by the maintainer's requirements, testing and review.

RomM-On-Demand is licensed under the [MIT License](LICENSE). Third-party dependencies retain their respective licenses.
