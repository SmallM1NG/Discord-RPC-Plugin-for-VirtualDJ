<p align="center">
  <img width="72%" alt="Discord RPC Plugin for VirtualDJ" src="Docs/imgs/title.png">
</p>

<p align="center"><b>Discord-RPC-Plugin-for-VirtualDJ</b></p>
<p align="center">
	<a href="https://github.com/SmallM1NG/Discord-RPC-Plugin-for-VirtualDJ/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/SmallM1NG/Discord-RPC-Plugin-for-VirtualDJ?color=brightgreen&label=Latest&style=for-the-badge"></a>
	<img alt="C++20" src="https://img.shields.io/badge/C%2B%2B-20-00599C.svg?logo=cplusplus&logoColor=white&style=for-the-badge">
	<img alt="Windows x64" src="https://img.shields.io/badge/Windows-x64-0078D6.svg?logo=windows&logoColor=white&style=for-the-badge">
	<img alt="VirtualDJ 2021+" src="https://img.shields.io/badge/VirtualDJ-2021%2B-E60000.svg?style=for-the-badge">
	<a href="LICENSE"><img alt="License: GPLv3" src="https://img.shields.io/badge/License-GPLv3-red.svg?style=for-the-badge"></a>
	<a href="https://github.com/SmallM1NG/Discord-RPC-Plugin-for-VirtualDJ/stargazers"><img alt="Stars" src="https://img.shields.io/github/stars/SmallM1NG/Discord-RPC-Plugin-for-VirtualDJ?style=for-the-badge"></a>
</p>

<p align="center"><b>English</b> · <a href="README_zh.md">中文</a></p>

<p align="center"><a href="#project-introduction">Project Introduction</a> · <a href="#feature-showcase">Feature Showcase</a> · <a href="#how-to-install">How to Install</a> · <a href="#how-to-use">How to Use</a> · <a href="#additional-information">Additional Information</a></p>
<p align="center"><a href="Docs/md/CURRENT.md">Current Mode</a> · <a href="Docs/md/FAQ.md">FAQ</a> · <a href="Docs/md/DEVELOPMENT.md">Development</a> · <a href="Docs/md/CHANGELOG.md">Changelog</a></p>

---

<a id="project-introduction"></a>
## Project Introduction ℹ️

This plugin connects your VirtualDJ to Discord Rich Presence (RPC).

It displays the current track's title, artist, album, cover and live progress bar on your Discord profile as a Listening status, supporting pitch-adjusted progress and optional paused display on the desktop Discord client.

The plugin uses a dockable settings panel inside VirtualDJ and lets you choose Deck 1-4, Left, Right, Master or Current as the source. Current is the default and follows the Deck that is actually being heard, while Sandbox preview keeps your published status unchanged.

Online track covers use cover links from VirtualDJ's main database. Local track covers are read from embedded file tags and uploaded to a public image host for Discord to display; you can disable Share Cover at any time to use the default icon instead.

> This project is open source under [GPLv3](LICENSE). Please comply with the license when using, modifying or distributing it.

> Looking for the Windows SMTC plugin? Check out [SMTC Plugin for VirtualDJ](https://github.com/SmallM1NG/SMTC-Plugin-for-VirtualDJ).

> This project is a branch of the SMTC plugin and inherits part of its logic and features. Due to platform limitations, some features are unavailable. Maintenance focuses primarily on the SMTC project, though compatible new features will also be ported here.

<a id="feature-showcase"></a>
## Feature Showcase ✨

<p align="center">
  <img width="580" src="Docs/imgs/demo_deck.png" alt="VirtualDJ Discord RPC demo (VirtualDJ Deck Num mode)">
</p>
<p align="center">
  <img width="580" src="Docs/imgs/demo_title.png" alt="VirtualDJ Discord RPC demo (Title mode)">
</p>

---

<a id="how-to-install"></a>
## How to Install 📥

This plugin supports only **VirtualDJ 2021 and later on Windows x64**, requires a **VirtualDJ Pro** license, and supports only the **desktop Discord** client (web Discord does not support local IPC).

<ol>
<li>

Download the **dll** file from the latest [release](https://github.com/SmallM1NG/Discord-RPC-Plugin-for-VirtualDJ/releases/latest) (currently [v0.2.1](https://github.com/SmallM1NG/Discord-RPC-Plugin-for-VirtualDJ/releases/tag/v0.2.1)).

</li>
<li>

Place **Discord RPC.dll** in the **Plugins64\AutoStart** folder inside your VirtualDJ data directory.

Versions before 2023 typically use `C:\Users\YourUsername\Documents\VirtualDJ\Plugins64\AutoStart`.  
Versions after 2023 typically use `C:\Users\YourUsername\AppData\Local\VirtualDJ\Plugins64\AutoStart`.  
If you changed the data directory, use your custom data directory.

</li>
<li>

Start VirtualDJ. Installation is successful when **Discord RPC** appears in the Master effects list.

</li>
<li>

Make sure the desktop **Discord** client is running and **Share your detected activities with others** is enabled under Discord Settings → Activity Privacy.

</li>
</ol>

---

<a id="how-to-use"></a>
## How to Use ▶️

### 1. Automatic Startup

The plugin starts automatically with VirtualDJ by default. If Discord is unavailable, the plugin retries every 5 seconds and logs the first connection failure and the eventual recovery.

### 2. Adjust Settings

To adjust the source or other settings, find **Discord RPC** in the Master effects list and click the small gear icon next to it to open the plugin's dockable settings panel.

<p align="center">
  <img src="Docs/imgs/settings.png" alt="Discord RPC settings entry reference">
</p>

- **Enable Discord RPC** (`RPC ON` / `RPC OFF`): Enable or disable the plugin's functionality.
- **TARGET**: Shows the Deck assigned to the current activity, or `—` if no Deck is attached. A Deck number does not confirm that Discord is connected or showing the activity.
- **Pin**: Switch the settings panel between docked and floating display.
- **X**: Close the settings panel without disabling Discord RPC.
- **Share Cover**: Share the track cover, enabled by default. Online tracks use cover URLs from VirtualDJ's main database; local covers are resized and uploaded to an anonymous image host. Disabling falls back to the default icon and cancels cover retrieval; re-enabling retrieves the cover for the current track.
- **Share Text**: Share the title, artist and album, enabled by default. Disabling clears these fields and stops text tag queries; re-enabling reads the current track.
- **Share Progress**: Enable or disable the Listening progress bar, enabled by default. Uses VirtualDJ's speed-adjusted elapsed and total time so pitched playback stays accurate.
- **Show When Paused**: Disabled by default. When disabled, pausing clears the Discord status. When enabled, pausing keeps the track card visible with a `Paused` indicator and a static progress bar.
- **Use Cover Cache**: Disabled by default. When enabled, a local track without a usable embedded cover also searches VirtualDJ's `Cache/Covers`. Online cover retrieval is unchanged.
- **Publish Together**: Enabled by default. It waits up to five seconds and publishes new track information with its cover in one update. If no cover is found, it publishes with the default icon; if an upload exceeds five seconds, it publishes immediately with the default icon and hot-updates the cover once the upload finishes. When disabled, track information is published immediately and the cover is added when ready.
- **Source**: Select Deck 1-4, Left, Right, Master or Current as the source for track information. The default is Current. During Sandbox preview, every source keeps its last published track, playback state and progress.
- **Polling Interval**: Set how often track information and playback state are queried, at 100-1000 ms in 100 ms steps (10 options). The default is 100 ms. Shorter intervals provide faster updates but increase the number of queries.
- **Volume Threshold**: In Current mode, a newly audible track takes over when its effective volume reaches this value (default 80%). Set it to 0% to admit any audible track. Lowering the volume after admission keeps the track selected while it remains audible. If all decks go off air, the last published track still follows its deck's playback state and progress while it remains loaded.
- **Display Mode**: Choose what Discord displays in the activity header and member-list summary, with five options in order: `VirtualDJ` (default), `VirtualDJ Deck Num` (`VirtualDJ Deck N`), `Title`, `Artist` and `Album`.

Settings are saved automatically when VirtualDJ closes.

> To disable the plugin's functionality, use the disable button in the plugin settings. Do not disable the plugin using VirtualDJ's small green indicator. Doing so will hide the plugin from the list, and you will need to restart VirtualDJ to restore it.

---

<a id="additional-information"></a>
## Additional Information 📚

<p align="center"><a href="Docs/md/CURRENT.md">Current Mode</a> · <a href="Docs/md/FAQ.md">FAQ</a> · <a href="Docs/md/DEVELOPMENT.md">Development</a> · <a href="Docs/md/CHANGELOG.md">Changelog</a></p>

---

### Bug Reports 😨

Please describe the issue in detail: what happens, whether it can be reproduced, and provide the Discord RPC plugin version, VirtualDJ version, Discord desktop version, Windows version, steps to reproduce, relevant screenshots and the log file (`Discord RPC.log`).

---

### Acknowledgements 🙌

The friends who tested this project

---

### LINK 🔗

<p align="center">
  <a href="https://space.bilibili.com/475951038">BILIBILI</a>
  ·
  <a href="https://www.virtualdj.com/wiki/Developers.html">VirtualDJ Developer Documentation</a>
</p>

---

### Donate 🧋

<p align="center">
  🥰Treat me to bubble tea, meow! Thank you, meow!🥰
</p>

<p align="center">
  <a href="https://ko-fi.com/P0Z2287YCM"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="ko-fi"></a>
</p>

<p align="center">
  <img width="420" src="Docs/imgs/alipay_wechat.jpg" alt="Treat me to bubble tea">
</p>
