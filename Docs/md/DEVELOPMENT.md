# Development

**English** · [中文](DEVELOPMENT_zh.md)

This document describes the v0.2.1 implementation. See the [FAQ](FAQ.md) for user-facing behavior and the [changelog](CHANGELOG.md) for release-level changes.

## Build requirements

The project targets Windows x64 and uses C++20. Install Visual Studio with Desktop development with C++, MSVC v145 and a Windows SDK. TagLib and zlib are linked statically and can be installed through vcpkg:

```powershell
.\vcpkg.exe install taglib:x64-windows-static
```

Set `VCPKG_ROOT` to the vcpkg root and reopen Visual Studio. The project reads `installed/x64-windows-static`; use the `TagLibRoot` property when supplying a separate build. Release uses `/MT` and Debug uses `/MTd`, so dependencies must match both the x64 architecture and the selected runtime.

Open [Discord RPC.vcxproj](../../Plugin/Discord%20RPC/Discord%20RPC.vcxproj), select **Release / x64**, and build the project. The DLL is written to `artifacts/x64/Release/Discord RPC.dll`. The required VirtualDJ SDK headers are included in the project.

## Source layout

Plugin code is stored under `Plugin/Discord RPC`.

| File | Responsibility |
| --- | --- |
| [Discord RPC.cpp](../../Plugin/Discord%20RPC/Discord%20RPC.cpp) | Plugin entry point, settings, lifecycle, VirtualDJ queries, Discord IPC coordination, progress sync and target history |
| [DiscordRPCClient.h](../../Plugin/Discord%20RPC/DiscordRPCClient.h) / [DiscordRPCClient.cpp](../../Plugin/Discord%20RPC/DiscordRPCClient.cpp) | Lightweight Win32 Named Pipe (`\\.\pipe\discord-ipc-0..9`) IPC client with `Listening` activity type, `status_display_type`, overlapped I/O cancellation and `PING`/`PONG` handling |
| [BridgeCore.h](../../Plugin/Discord%20RPC/BridgeCore.h) | Source mapping, Current selection, polling intervals, Display Mode, UTF-8 field normalization and timestamp calculation/debouncing |
| [Cover.h](../../Plugin/Discord%20RPC/Cover.h) / [Cover.cpp](../../Plugin/Discord%20RPC/Cover.cpp) | Asynchronous artwork worker, embedded tags, VirtualDJ cover cache, main database URL lookup, WIC JPEG resizing, SHA-256 URL cache and WinHTTP multipart uploads |
| [Logger.h](../../Plugin/Discord%20RPC/Logger.h) | English log formatting, synchronized writes and file-size handling |
| [UI/Discord RPC.xml](../../Plugin/Discord%20RPC/UI/Discord%20RPC.xml) / [UI/Discord RPC.png](../../Plugin/Discord%20RPC/UI/Discord%20RPC.png) | Dockable 220 × 360 VirtualDJ settings layout and its background image |
| [Discord RPC.rc](../../Plugin/Discord%20RPC/Discord%20RPC.rc) / [Discord RPC.def](../../Plugin/Discord%20RPC/Discord%20RPC.def) | DLL version resources and exports |

`Discord RPC.cpp` is arranged by responsibility: process-wide helpers and constants, plugin lifecycle and parameter mirrors, VirtualDJ queries, artwork coordination, target history, Discord IPC synchronization, one polling iteration and finally the bridge-worker entry point. Parameter fields belong to VirtualDJ's callback thread unless they are atomic; polling, retry, IPC presence and history state are owned exclusively by the bridge worker. `ArtworkWorker` communicates with the bridge only through generation tickets and a single latest-result slot.

## Runtime architecture

The plugin implements VirtualDJ's Basic interface (`IVdjPlugin8`) and uses the host query and command callbacks. It does not register DSP or StartStop interfaces, and enforces a process-wide single-instance guard (`g_owned`). VirtualDJ owns parameter persistence, while the custom XML panel exposes the registered controls. `Enable Discord RPC` starts and stops the bridge without unloading the plugin.

The panel is embedded from `UI/Discord RPC.xml` and `UI/Discord RPC.png` as DLL resources. It uses VirtualDJ's `effect_button` and `effect_slider` actions, so the XML is only a presentation layer over the registered parameters. The fixed 220 × 360 layout can float or dock through `effect_dock_gui`; no separate native window or settings process is created. `TARGET` reads `$DiscordRPC_PublishedDeck`. The bridge updates this variable after `SyncPresence` returns, even if IPC is unavailable. It identifies the Deck associated with the local activity, not an acknowledgement from Discord.

The controls are registered in panel order: `Enable Discord RPC`, `Share Cover`, `Share Text`, `Share Progress`, `Show When Paused`, `Use Cover Cache`, `Publish Together`, `Source`, `Polling Interval`, `Volume Threshold` and `Display Mode`, followed by the developer and version buttons. VirtualDJ persists their values. `Show When Paused` and `Use Cover Cache` default to disabled, while all other switches default to enabled; `Source` defaults to `Current`, `Polling Interval` defaults to `100 ms`, `Volume Threshold` defaults to `80%`, and `Display Mode` defaults to `VirtualDJ`.

The plugin uses a built-in public Discord Application ID (`1579470657920704582`, app name `VirtualDJ`) and uploaded Rich Presence art asset keys (`virtualdj_icon_main` and `virtualdj_icon_small`) for zero-config operation without an external `.ini` override file.

Shutdown signals the stop and wake events, joins the bridge worker (which flushes pending target history, sends `activity: null` when connected, and disconnects the pipe), cancels artwork work via `ArtworkWorker`'s destructor and closes the log file.

| Execution context | Owned work and state |
| --- | --- |
| VirtualDJ callback thread | Plugin lifecycle, registered parameter mirrors, UI callbacks and URL launches |
| Bridge worker | Host queries, Current/Sandbox resolution, Discord IPC connection and presence diffing, retries and target history |
| Artwork worker | COM MTA initialization, TagLib reads, cover-cache reads, `database.xml` scans, WIC JPEG encoding, SHA-256 URL cache and WinHTTP async uploads |

## State queries and metadata

VirtualDJ is polled at one of ten intervals from 100 to 1000 ms; the default is 100 ms. `WaitForMultipleObjects` lets the bridge wait for the stop event, wake event and polling (or Publish Together) deadline at the same time. Settings changes and completed artwork jobs wake the thread immediately.

Each read resolves the source to a concrete Deck, then queries `loaded`, `play` and `get_filepath`. Track identity includes the resolved Deck, loaded or confirmed-empty state, path and settings revision. Unchanged tracks reuse metadata instead of querying text on every poll.

On a new identity, the plugin reads `get_title_remix` first so suffixes such as Extended Mix are retained. It falls back to `get_title`, `get_filename`, and finally `VirtualDJ - Deck N`. It then rechecks the loaded state and path because VirtualDJ queries are not transactional. A snapshot spanning a track change is discarded.

If a title, artist or album query fails temporarily, fields already obtained are retained. The same track retries metadata at most once per second instead of once per polling interval. A new path or settings revision bypasses the old retry deadline and starts immediately.

Before sending to Discord, `FormatDiscordField` replaces control characters (`\r`, `\n`, `\t`) with spaces, strips non-printable bytes, trims outer spaces, truncates cleanly on UTF-8 codepoint boundaries to at most 128 bytes, and appends U+200B (`\xE2\x80\x8B`) when a non-empty string is only 1 byte long so Discord does not reject single-character fields.

An inconclusive source read keeps the last published presence and frozen progress. A confirmed empty Deck clears Discord Rich Presence, resets artwork and progress state, and resets `TARGET` to `—`.

## Sources

Deck 1-4 map directly. Left and Right resolve through `deck left get_deck` and `deck right get_deck`; Master resolves through `get_activedeck`. All queries for that poll use the resolved number captured for that iteration.

`Current`, the default source, scans Decks 1-4. An audible Deck enters the candidate queue when it meets the configured volume threshold; zero disables volume filtering. The newest admitted candidate wins, with the lower Deck number winning simultaneous admission. Once admitted, a candidate remains until its path changes or it is no longer audible. If no candidate remains but the published path is still loaded on its original Deck, that Deck continues supplying playback state and progress even below the threshold. If the previous Deck is unloaded or replaced by an unqualified track while another Deck remains loaded, the previous card becomes detached and paused (hidden when `Show When Paused` is off, or retained with `Paused` when on). Four confirmed empty Decks clear Discord Rich Presence completely, while any inconclusive load query preserves the current display.

All source modes check `sandbox` before reading a Deck. During preview, the bridge retains the published Discord status, `TARGET`, playback state and frozen progress, and cancels an unpublished `Publish Together` candidate. It resamples the selected source after Sandbox ends.

## Discord IPC and Display Mode

`DiscordRPCClient` connects directly to the local desktop Discord named pipe (`\\.\pipe\discord-ipc-0` through `discord-ipc-9`) using `FILE_FLAG_OVERLAPPED`. When a pipe reports `ERROR_PIPE_BUSY`, it calls `WaitNamedPipeW` for up to 200 ms. All overlapped reads and writes wait on both the I/O event and the bridge stop event, calling `CancelIoEx` on timeout or shutdown so plugin termination never blocks on stalled pipe I/O. Handshake timeout is 2000 ms, frame I/O timeout is 1500 ms, and frame size is bounded to 256 KiB.

Before sending `SET_ACTIVITY` (or clearing activity), `PumpIncoming` inspects pending bytes with `PeekNamedPipe` (up to 32 frames per pump), answers `PING` frames with `PONG`, logs `evt: ERROR` responses, and disconnects cleanly on `CLOSE`. Disconnects and failed connection attempts apply a 5-second reconnect cooldown (`kIpcReconnectCooldown`).

Payloads use `type: 2` (`Listening`), `details` (title), `state` (artist), `assets.large_image` (cover URL or `virtualdj_icon_main`), `assets.large_text` (album), `assets.small_image` (`virtualdj_icon_small`) and `assets.small_text` (`VirtualDJ` while playing, `Paused` while paused). `Display Mode` maps to Discord's `status_display_type` and optional `name` override as follows:

| Display Mode | `status_display_type` | `name` override |
| --- | --- | --- |
| `VirtualDJ` | `0` (Name) | None (uses app name `VirtualDJ`) |
| `VirtualDJ Deck Num` | `0` (Name) | `VirtualDJ Deck N` (when attached to Deck `N`) |
| `Title` | `2` (Details) | `details` (when non-empty) |
| `Artist` | `1` (State) | `state` (when non-empty) |
| `Album` | `0` (Name) | `large_text` (when non-empty) |

## Cover retrieval and publication

Artwork processing runs on a dedicated `ArtworkWorker` thread (initializing COM MTA for WIC) so tag parsing, XML scanning and network uploads never block state polling. Each track visit starts at most one request. Changing track, toggling `Share Cover` / `Use Cover Cache`, or stopping the plugin invalidates older work via generation tickets.

For `netsearch://` tracks, `get_vdj_folder` locates VirtualDJ's main `database.xml`. Streaming `IXmlReader` parsing matches either a `Song` `FilePath` or `Link` `NetSearch` value and extracts the `Link` `Cover` URL directly without downloading the image locally. DTD processing is prohibited; file size is capped at 512 MiB, nesting depth at 64, and scan time at 4 seconds. The extracted URL must pass `IsValidDiscordImageUrl` (HTTP/HTTPS, ASCII only, valid host, ≤ 256 bytes).

Local tracks first read embedded TagLib pictures (preferring `Front Cover`, up to 20 MB input). `Use Cover Cache` is disabled by default; when enabled, a missing usable tag falls back to VirtualDJ's `Cache/Covers` folder, matching `Artist - Title.jpg` with the `BI-`, `IT-`, `DC-` and `URL-` prefixes as well as the track filename stem and full filename.

Local images are validated and proportionally resized by WIC (`IWICImagingFactory`) to at most 512 × 512 pixels (rejecting inputs above 20 MB or 100 megapixels) and encoded as 24bpp BGR JPEG at quality 0.85 (capped at 2 MB). The encoded JPEG is hashed with SHA-256 and looked up in an in-memory `CoverUrlCache` (45-minute TTL, up to 128 entries with LRU eviction). On a cache miss, WinHTTP performs an async `multipart/form-data` HTTPS upload (`WINHTTP_FLAG_ASYNC`, cookies disabled, max 1 redirect, 32 KiB incremental write chunks for prompt cancellation): `sxcu.net/api/files/create` primary (8-second deadline) and `pomf.lain.la/upload.php` fallback (10-second deadline).

`Publish Together` is enabled by default. It retains the previous Discord presence for up to 5 seconds while waiting for the new track's cover URL. If a cover URL is ready within 5 seconds, metadata and cover publish in one `SET_ACTIVITY` update. If the 5-second wait expires while upload is still in flight, the plugin publishes metadata and progress immediately with the default asset **without cancelling** the upload, and hot-updates the cover automatically when the upload finishes. When disabled, metadata and progress publish immediately and the cover is applied once ready.

Artwork failures are not retried periodically. Revisiting the track, re-enabling the plugin or toggling `Share Cover` starts a new attempt.

## Playback progress and paused state

When `Share Progress` is enabled, the bridge reads `deck N get_time 'elapsed'`, `deck N get_time 'total'` and `deck N reverse`, then validates that the Deck is still loaded with the same path. VirtualDJ's adjusted timing (`Adjusted`) is always used because Discord advances timestamps at fixed 1.0× wall-clock time without a playback-rate field. Reverse playback, non-positive durations and durations exceeding 30 days omit timestamps.

- **Playing**: `endMs = nowEpochMs + max(0, totalMs - elapsedMs)` and `startMs = endMs - totalMs`.
- **Paused (`Show When Paused` enabled)**: `startMs = (nowEpochMs - elapsedMs) + 365 days` and `endMs = startMs + totalMs` (`CalcPausedTimestamps`), which suppresses Discord's default elapsed counter and keeps the progress bar static.

The bridge tracks the last published presence payload and skips `SET_ACTIVITY` whenever static fields are unchanged. Progress-only updates fire only when `|nextEndMs - lastSentEndMs| >= 1500 ms` (or paused elapsed drift ≥ 1500 ms) and at least 3 seconds have elapsed since the previous drift correction (`kProgressCorrectionCooldown`).

## Target history

The bridge records a visit in `Discord RPC Target History` when it validates the selected track, before waiting for artwork or connecting to Discord. It compares the path and source revision with the pending or last recorded visit, not the visible card. A return to A after selecting B counts as another visit even if B's artwork never finished uploading. Sandbox previews and retained cards do not start visits.

With `Share Text` enabled, the bridge waits up to 2 seconds for complete metadata. Metadata recovery, disabling `Share Text`, switching tracks, clearing the Deck or stopping the bridge flushes the pending entry. If the title is missing, the bridge uses the filename stem. Failed writes retry every 5 seconds in selection order, with a limit of 1024 records.

Files are named `YYYY-MM-DD.txt` using local dates. The first line is `HH:mm:ss Artist - Title`; the next line is the original track path. The bridge removes files older than 7 days once per day and retries cleanup after 1 minute if maintenance fails.

## Error handling and logging

`[IPC] Discord IPC unavailable` logs the first failed connection attempt after scanning all pipe slots. `pipe_not_found` means no pipe was found; `access_denied`, `pipe_busy` and handshake errors distinguish other failures. Retries stay quiet until `Discord IPC connection restored`. `[Session] Track selected` marks local selection, while `Publishing track` follows a successful IPC send, not a display acknowledgement.

If `SetActivity` or `PumpIncoming` fails, the IPC client disconnects, clears cached presence state and retries connection after the 5-second cooldown. Unexpected exceptions inside a poll cycle are caught, logged, and clear published state cleanly. If the bridge worker exits after a fatal error, the parameter string asks the user to re-enable Discord RPC; re-enabling joins the stopped worker and starts a replacement. An `ArtworkWorker` that exits unexpectedly is restarted by the next artwork request.

`Logger.h` serializes English records to `Discord RPC.log` beside the DLL. Each record contains a UTC timestamp, severity, category, process ID, thread ID and message (omitting full track paths and URLs). If the next write would exceed 10 MiB, the file is cleared before that record is written. Open or write failures disable file logging without changing plugin behavior.

Each enable starts a `[Lifecycle]` section with a version banner and a `Config` snapshot. `[Session]` describes local track selection, not confirmation from Discord. `[Progress] Timeline sent` follows a successful IPC send with timestamps. It reports position and duration, the trigger (`reason`), signed drift in milliseconds, sample count (`samples`) and seconds since the previous send (`dt`). Positive drift means the new position is ahead of the previous projection. `Timeline cleared` records why the timestamps were removed. Unchanged polls produce no progress entries.
