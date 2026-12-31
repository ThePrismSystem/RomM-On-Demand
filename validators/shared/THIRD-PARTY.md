# Validator dependencies

- Niels Lohmann, JSON for Modern C++ 3.11.3, MIT license. Unmodified single header
  from https://github.com/nlohmann/json/tree/v3.11.3/single_include/nlohmann
  is vendored only for the validator to avoid introducing a system dependency
  on mobile builds. See vendor/nlohmann/LICENSE.MIT.
- Stephan Brumme, hash-library, zlib license. MD5 and SHA1 source adapted to
  load bytes explicitly, avoiding platform-specific endian headers and
  unaligned word access. Only used for comparing server-provided file
  checksums, not authentication or signing. See hash/LICENSE and
  https://github.com/stbrumme/hash-library.
- Noto Sans and Noto Sans Mono, SIL Open Font License 1.1. See
  ../branding/fonts/OFL.txt and ../branding/fonts/ATTRIBUTION.md.
- FreeType, supplied by the devkitPro Switch portlib, used for anti-aliased
  scalable text. Its license must accompany the console distribution.
