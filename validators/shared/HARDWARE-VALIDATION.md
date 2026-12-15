# RomM-On-Demand hardware acceptance checklist

Use one report per hardware/OS combination. Record model, OS/firmware, target ABI,
engine version, validator version, source commit, configured cache and ROM sizes.
Never include credentials or authentication tokens in reports.

Targets: Switch, Vita, PSP, PS3, Wii U, Apple TV (tvOS), Apple Vision Pro
(visionOS), and Apple Silicon macOS. A simulator is not physical validation.

- [ ] Install and launch the validator on real hardware.
- [ ] Verify native engine version and ABI.
- [ ] Create engine and parse settings without network credentials.
- [ ] Enter server URL and session-only credentials.
- [ ] Verify HTTPS certificate and hostname validation; do not allow HTTP fallback.
- [ ] Authenticate and synchronize catalog; compare expected file count.
- [ ] Select cartridge ROM; verify EOF, cross-block reads when applicable, cache
  hits, complete read and catalog checksum where supplied.
- [ ] Select disc ROM exceeding cache capacity; verify sequential and random
  sector reads, EOF, cache reuse, concurrent reads and cache eviction.
- [ ] Verify memory remains within the target-specific configured cache budget
  and record device memory limitations.
- [ ] Save both timestamped text reports locally and retrieve them.
- [ ] Disconnect and close validator normally.

Record PASS, FAIL or SKIP with reason for every check. A missing test is not a pass.
Controlled network failures and remote mutation belong to the shared regression
suite, not mandatory hardware acceptance. If a target lacks a compatible TLS
backend, filesystem or thread implementation, record the blocker rather than
disabling verification or substituting a mock.

For tvOS and visionOS, verify on actual devices with a compatible signed build.
For Apple Silicon macOS, ensure native arm64 execution, not Rosetta.


## Engine 1.1.0 production validation

Validated December 14, 2026, using engine source commit
`f0e7e7a994ad9966c5957b3ca208ffa13cb9090b`.

| Platform | Device / OS | Result |
| --- | --- | --- |
| Nintendo Switch | Physical Switch | PASS |
| Android | Meta Quest 3, Android 14 API 34 | PASS |
| iOS | Physical iPhone, iOS 27.2.1 | PASS |
| iPadOS | Physical iPad, iPadOS 26.7 | PASS |

All four devices successfully initialized engine 1.1.0,
authenticated, synchronized the catalog and performed cartridge
and disc streaming tests.

The Apple and Android validators verified complete cartridge
checksums. Disc streaming, cache reuse and eviction passed.
Switch native SQLite validation also passed.

Android recorded two background HTTP errors when the headset
was briefly removed during testing. No streaming test failed.

Skipped tests were recorded with their reasons. These results
establish engine functionality, not emulator gameplay compatibility.

Linux AMD64 separately passed all 111 regression tests.
