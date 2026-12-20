# FAQ ❓

**English** · [中文](FAQ_zh.md)

**1.** <b style="font-size: 1.15em">Q:</b> <b style="font-size: 1.15em">Why do some tracks have no cover, and how are local covers displayed on Discord?</b>

&emsp;**A:** Discord Rich Presence only accepts public HTTP/HTTPS image URLs or preset Discord asset keys. With Share Cover enabled, online tracks (`netsearch://`) read their public cover URL directly from VirtualDJ's main `database.xml` without downloading locally. Local tracks read embedded file tags first (or fall back to VirtualDJ's `Cache/Covers` when Use Cover Cache is enabled), resize the image to ≤ 512 × 512 JPEG (quality 0.85, max 2 MB) via WIC, deduplicate in memory by SHA-256 hash for 45 minutes, and upload to an anonymous image host (`sxcu.net` primary, `pomf.lain.la` fallback).

If no cover is found, the input exceeds 20 MB or 100 megapixels, decoding fails, the URL exceeds 256 characters, or both upload hosts fail, the plugin falls back to the built-in default icon without periodic retries. Switching away and back, re-enabling the plugin or re-enabling Share Cover triggers another attempt. If you do not want local covers uploaded, disable Share Cover to always display the default icon.

**2.** <b style="font-size: 1.15em">Q:</b> <b style="font-size: 1.15em">Why do edited track tags not update immediately?</b>

&emsp;**A:** The title, artist and album are normally read only when the track changes, the source changes, the plugin is re-enabled or Share Text is re-enabled. If a host query fails, the same track retries incomplete metadata at most once per second until it succeeds or the track changes.

**3.** <b style="font-size: 1.15em">Q:</b> <b style="font-size: 1.15em">Why is nothing showing on Discord?</b>

&emsp;**A:** Check the following items:
- Make sure the **desktop Discord** client is running (web Discord does not expose local IPC pipes). If Discord starts or restarts after VirtualDJ, the plugin reconnects automatically every 5 seconds.
- In Discord Settings → Activity Privacy, make sure **Share your detected activities with others** is enabled.
- When playback is paused and `Show When Paused` is disabled (default), the Discord status is intentionally cleared.
- Check `Discord RPC.log` beside `Discord RPC.dll` to verify IPC connection and publication events.

**4.** <b style="font-size: 1.15em">Q:</b> <b style="font-size: 1.15em">How is playback progress shared, and why are Allow Seeking and Timeline Mode not included?</b>

&emsp;**A:** Discord Rich Presence is display-only and does not provide playback or seek callbacks, so there is no Allow Seeking control. In addition, the Discord client always advances Listening timestamps at a fixed 1.0× wall-clock rate and does not support a playback-rate field. The plugin therefore always uses VirtualDJ's speed-adjusted elapsed and total time (`Adjusted`) so the progress bar remains accurate during pitched sets.

During normal playback, the plugin does not send redundant IPC updates. State, track or setting changes publish immediately; position drift of 1500 ms or more triggers a correction subject to a 3-second cooldown. When `Show When Paused` is enabled, paused tracks shift their start and end timestamps forward by one year so Discord hides its default elapsed counter and displays a static progress bar. Empty Decks, unknown or overly long durations (> 30 days) and reverse playback omit timestamps.

**5.** <b style="font-size: 1.15em">Q:</b> <b style="font-size: 1.15em">What does Display Mode change?</b>

&emsp;**A:** Display Mode controls what Discord shows in the Listening activity header and member-list summary. The five slider stops are:
- `VirtualDJ` (default): shows `VirtualDJ` as the activity name.
- `VirtualDJ Deck Num`: shows `VirtualDJ Deck N` (for example, `VirtualDJ Deck 1`) while attached to a concrete Deck.
- `Title`: promotes the track title to the status summary.
- `Artist`: promotes the artist name to the status summary.
- `Album`: displays the album name as the activity header (falls back to `VirtualDJ` if the album is empty or Share Text is off).

**6.** <b style="font-size: 1.15em">Q:</b> <b style="font-size: 1.15em">Where can I find the log?</b>

&emsp;**A:** Logs are saved as **Discord RPC.log** in the same folder as the DLL. They are written in English and include UTC timestamps, severity levels, categories, process/thread IDs and diagnostic messages (omitting full track paths and URLs). Once the log exceeds 10 MiB, it is cleared and writing starts again.

Find the latest `Session started` banner and check `Config` for the settings in effect at startup. `[Session]` shows track changes, `[IPC]` covers the Discord connection and `[Progress]` shows when the plugin sends or clears timestamps. During normal playback, a gap between progress entries is expected.

**7.** <b style="font-size: 1.15em">Q:</b> <b style="font-size: 1.15em">Where is the track history stored?</b>

&emsp;**A:** The plugin creates a **Discord RPC Target History** folder beside the DLL. Each entry in `YYYY-MM-DD.txt` contains the local selection time and `Artist - Title` on the first line and the track path on the second. The plugin deletes files older than 7 days.

History records tracks selected by the plugin, even if you switch tracks while a cover is uploading or Discord is offline. An entry does not mean Discord displayed the track. Sandbox previews do not appear in history.
