# Engine architecture

RomM-On-Demand is a native C++17 library that provides
on-demand access to ROMs hosted on a RomM server.

## Components

- HTTP transport and RomM API client.
- SQLite catalog storage and synchronization.
- Settings and encrypted credential storage.
- Concurrent request scheduling.
- Bounded RAM block cache.
- Optional storage cache, kept between runs.
- Progressive downloading and read-ahead.
- Random-access file handles.
- C-compatible public API.

## Streaming

Applications open a ROM using its catalog file identifier and
request data at specific offsets. The engine retrieves and caches
the required blocks, allowing applications to access remote files
without first downloading their complete contents.

Foreground reads are prioritized while background downloading
can populate the cache progressively.

## Application integration

The engine does not provide emulation, a graphical interface,
a mounted filesystem or a service manager.

Host applications manage their own user interface, platform
integration and emulation logic.

The public API uses opaque handles, explicit result codes,
caller-owned buffers and UTF-8 strings.

See [romm.h](../include/romm/romm.h) for the API contract and
[building-engine.md](building-engine.md) for compilation instructions.

## Dependencies

HTTP, database and cryptographic implementations are managed
within the engine. Applications may use compatible platform
dependencies and choose static or shared linkage where supported.
