# Changelog

**English** · [中文](CHANGELOG_zh.md)

## v0.2.1

### 🤨 What's Changed

#### ⚡ Improved

- Added a session banner and configuration snapshot to `Discord RPC.log`. Track events now show the source, Deck, playback state, metadata and cover status. The log also explains when a track detaches or the plugin clears the activity or its timestamps.
- Progress entries now show the playback position and duration, drift and trigger reason only when the plugin sends timestamps to Discord. Playback synchronization and update frequency are unchanged.
- The IPC log reports the first connection failure and its cause, then notes when the connection recovers. Retries do not repeat the warning. Separate `Track selected` and `Publishing track` entries distinguish local selection from an IPC send.

#### 🐛 Fixed

- Fixed missing history entries when switching tracks before the cover upload finishes. History now uses the local selection time, even when Discord is offline.

## v0.2.0

### 🤨 What's Changed

Built on [SMTC Plugin for VirtualDJ](https://github.com/SmallM1NG/SMTC-Plugin-for-VirtualDJ) v0.2.0, inheriting its dockable settings panel, source selection (including Current mode and Sandbox protection), cover cache, Publish Together, metadata recovery, logging and shared-track history.

#### ✨ Added

- Added desktop Discord Rich Presence output, displaying the current track's title, artist, album, cover and live progress bar as a Listening status with automatic reconnection.
- Added five Display Mode options (`VirtualDJ`, `VirtualDJ Deck Num`, `Title`, `Artist`, `Album`) to customize the Discord activity header and status summary.
- Added Show When Paused toggle. When disabled, pausing clears the Discord status; when enabled, it keeps the track card visible with a `Paused` indicator and a static progress bar.

#### ⚡ Changed

- Adapted cover retrieval for Discord: online tracks use public cover links directly from VirtualDJ's main database; local tracks read embedded tags or cover cache, resize and upload to a public image host. When Publish Together times out, the track publishes with the default icon and updates the cover once the upload finishes.
- Playback progress always uses VirtualDJ's speed-adjusted time (`Adjusted`) to match Discord's fixed 1.0× progress bar.

#### 🗑️ Removed

- Removed Allow Seeking, system media controls (play, pause, previous, next) and Timeline Mode (`Original + Pitch`), as Discord Rich Presence is display-only and does not support playback control or playback rates.
