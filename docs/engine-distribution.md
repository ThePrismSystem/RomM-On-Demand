# RomM-On-Demand distribution policy

- One authoritative C++ engine source tree.
- One shared public C API and documented ABI.
- Platform-specific compatibility within the shared engine.
- Developer-controlled compilation, dependencies and integration.
- Public engine distribution through source code.
- Optional precompiled platform validators.
- No standalone public precompiled engine releases.
- Internal precompiled engine artifacts remain permitted.
- RomM-On-Demand Desktop retains its independently updatable
  precompiled engine and application distribution model.
- New platform development starts from the authoritative engine.
- Hardware-validated artifacts and their provenance are preserved.

## Switch dependency

The reference Switch build uses SQLite 3.52.0 and a pinned native
libnx VFS with the recorded compatibility patch.

The dependency recipe is in platform/switch/sqlite.

Use scripts/prepare-switch-sqlite.sh to reproduce the dependency
from the recorded upstream source and SQLite amalgamation.

The engine and validator reference build scripts accept the same
SQLite include directory and compiled library through:

- ROMM_SWITCH_SQLITE_SOURCE
- ROMM_SWITCH_SQLITE_LIBRARY

Developers integrating the engine through CMake may supply their
own compatible dependency configuration.

The pinned upstream Switch VFS is released into the public domain.
See platform/switch/sqlite/LICENSE.md for provenance.

## Public validator releases

Every platform's first public validator release is version 1.0.0,
independent of the engine version.

- Application name: RomM-On-Demand Validator
- Author: joonboi, wherever supported
- Consistent official branding
- Common validation workflow
- Reports identify both validator and engine versions
- Temporary development diagnostics disabled
- Compiled against the corresponding authoritative engine release
- Optional downloads through GitHub Releases

Previously validated development binaries and their reports must
be preserved until their public replacements have been validated.

The former console-validator GitHub Actions workflow referenced
a superseded engine artifact. It was retired during consolidation.
Future release builds must use the authoritative engine revision.


## Versioning policy

Engine, validator and Desktop App versions are independent.

Platform expansion, architecture additions, compilation
instructions and additional hardware validation do not
independently require an engine version increase when
existing engine behavior remains unchanged.

- Patch: bug fixes and reliability improvements.
- Minor: backward-compatible functionality or API additions.
- Major: incompatible API or ABI changes.

Platform compatibility revisions are recorded through Git
commits, build provenance and compatibility documentation.

Published release tags remain immutable.

Validators retain their application version when rebuilt
against a compatible engine without application changes.

Existing validators are not automatically rebuilt solely
because another platform gains support.
