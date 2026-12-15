# Distribution and versioning

RomM-On-Demand is distributed as source code under the MIT license.

Developers choose their own compiler, compatible dependencies,
linkage and integration strategy.

Optional standalone validator applications are available through
[GitHub Releases](https://github.com/joonboi/RomM-On-Demand/releases).

## Nintendo Switch dependencies

The reference Switch build uses SQLite 3.52.0 with a native
libnx virtual filesystem.

The dependency recipe is available in platform/switch/sqlite.

Use scripts/prepare-switch-sqlite.sh to prepare the dependency
from the recorded upstream source and SQLite amalgamation.

The reference build scripts accept the SQLite include directory
and compiled library through:

- ROMM_SWITCH_SQLITE_SOURCE
- ROMM_SWITCH_SQLITE_LIBRARY

Developers may supply their own compatible dependency configuration.

See platform/switch/sqlite/LICENSE.md for licensing information.

## Application distribution

RomM-On-Demand Desktop is a separate application with its own
distribution and update mechanism.

Standalone validators are optional applications for checking
engine compatibility.

## Versioning

The engine, Desktop application and validators are versioned
independently.

- Patch: backward-compatible fixes.
- Minor: backward-compatible functionality or API additions.
- Major: incompatible changes.
