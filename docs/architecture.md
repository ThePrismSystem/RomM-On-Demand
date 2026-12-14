# Native engine architecture

## Purpose

The native C++ engine is the intended primary public implementation
of RomM OnDemand. The existing Python engine remains the behavioral
reference until native parity is established.

## Requirements

- C++17 implementation.
- C99-compatible public API.
- Static and shared library builds.
- No Python runtime dependency.
- No FUSE, WinFsp or macFUSE dependency in the engine.
- No graphical interface or service manager dependency.
- MIT license for project-owned source.
- UTF-8 public strings and 64-bit file identifiers and offsets.

## Proposed internal components

- HTTP transport and RomM API client
- SQLite catalog and synchronization
- Settings and credential vault
- Request scheduler
- Bounded RAM block cache
- Progressive downloader
- Rolling read-ahead
- Virtual library and file handles
- Engine lifecycle
- Public C API

## Compatibility requirements

Preserve the reference implementation's behavior, including:

- File-ID-based content requests.
- HTTP range, ETag and content-length validation.
- Foreground priority and reserved request capacity.
- Background fairness and cancellation.
- Progressive activation thresholds.
- Oversized-file rolling read-ahead.
- Platform filtering.
- Multi-file virtual directory structure.
- Deferred publication of changed catalogs.
- Preservation of unchanged cached content.
- Authenticated credential encryption.
- Orderly concurrent shutdown.

Evaluate compatibility with existing JSON settings, SQLite schema
version 1 and the ROMM1 credential vault format.

## Public API contract

The public API uses opaque engine handles and explicit result codes.
Consumers own read buffers. C++ exceptions must never escape the
C boundary.

Future metadata enumeration should use stable snapshots or explicit
copy operations, not borrowed pointers into mutable catalogs.

Lifecycle, connection management, catalog enumeration, refresh,
virtual file access, statistics and shutdown will be exposed as
their implementations become available.

Destroying an engine must require the consumer to stop issuing new
calls. Concurrent shutdown behavior must be documented and tested.

## Portability

HTTP, database and cryptographic dependencies remain internal.
Platform-specific filesystem and service integration belong in
standalone application adapters.

Desktop and restricted-platform compatibility must be established
through compilation and runtime testing, not assumed.

## Current implementation status

Initial ABI and build infrastructure only. Streaming, credentials,
catalogs and engine lifecycle are not implemented in this native
development checkpoint.
