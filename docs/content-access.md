# Unified Content Access

Introduced in RomM-On-Demand 1.2.0.

## Supported content

- Base games
- Game updates
- Downloadable content (DLC)
- Hacks, mods, demos, translations and prototypes
- BIOS
- Firmware

Games, updates and DLC are discovered through the RomM ROM file
catalog. BIOS and firmware are discovered through the firmware API.

Content categories are taken from server metadata. The engine does not
inspect, extract, decompress or interpret game package contents. Files
containing bundled games, updates and DLC are streamed as opaque files.

Unclassified ROM files remain accessible for compatibility with older
servers and existing libraries.

## Public C API

The existing function `romm_engine_list_files` continues to enumerate
ROM-backed content without including firmware.

The new function `romm_engine_list_content` enumerates all supported
content, including BIOS and firmware, using the existing caller-owned
JSON buffer contract.

Firmware entries have category `firmware` and a null `rom_id`, because
they do not belong to an individual game.

Content identifiers are opaque 64-bit engine identifiers. Firmware
identifiers occupy a separate namespace to avoid collisions with ROM
file identifiers.

All content uses the existing functions:

- `romm_engine_open_file`
- `romm_engine_read_at`
- `romm_engine_close_file`

The public ABI remains version 1.

## Caching and streaming

All supported content types share the same HTTP transport, random-access
streaming, RAM and storage block caches, request scheduler and progressive
downloader.

Small files can be cached in their entirety. Larger files use the
existing cache capacity and progressive read-ahead policies.

Firmware is exposed under the virtual directory `/.firmware/`, organized
by platform.

The catalog schema migrates to version 2 and requires one catalog refresh
when upgrading a version 1 catalog.

Older servers without an accessible firmware endpoint remain usable for
ROM-backed content. If the server fails to list its firmware, or lists an
entry the engine cannot place, the games still synchronize without it. If
the connection is lost meanwhile, the stored catalog stays as it was.

Save synchronization, save states, screenshots, collections, package
installation and server-side content management are outside the scope
of the engine.
