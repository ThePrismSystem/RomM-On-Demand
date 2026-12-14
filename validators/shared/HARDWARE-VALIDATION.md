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
