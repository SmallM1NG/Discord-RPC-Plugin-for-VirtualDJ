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

<p align="center"><a href="README.md">English</a> · <b>中文</b></p>

<p align="center"><a href="#项目介绍">项目介绍</a> · <a href="#功能展示">功能展示</a> · <a href="#如何安装">如何安装</a> · <a href="#如何使用">如何使用</a> · <a href="#其他内容">其他内容</a></p>
<p align="center"><a href="Docs/md/CURRENT_zh.md">Current 模式</a> · <a href="Docs/md/FAQ_zh.md">FAQ</a> · <a href="Docs/md/DEVELOPMENT_zh.md">开发相关</a> · <a href="Docs/md/CHANGELOG_zh.md">更改日志</a></p>

---

<a id="项目介绍"></a>
## 项目介绍 ℹ️

这是一款可以将你的 VirtualDJ 接入 Discord Rich Presence (RPC) 的插件.

插件可以在你的 Discord 个人资料中以“正在听”状态展示当前曲目的标题, 艺术家, 专辑, 封面和实时进度条, 兼容变速进度, 支持暂停状态保留, 适用于桌面端 Discord.

使用 VirtualDJ 内置的可停靠设置面板, 支持选择 Deck 1-4, Left, Right, Master 或 Current 作为来源. 默认使用 Current, 自动跟随观众实际听到的 Deck; Sandbox 预听期间会保留当前已发布的状态.

网络曲目封面直接读取 VirtualDJ 主数据库中的封面链接; 本地曲目封面从文件标签中读取并上传至公开图床以供 Discord 显示, 如不希望上传可随时关闭 Share Cover 改用默认图标.

> 本项目以 [GPLv3](LICENSE) 开源, 使用, 修改或分发时请遵守该协议.

> 在找 Windows SMTC 插件? 请前往 [SMTC Plugin for VirtualDJ](https://github.com/SmallM1NG/SMTC-Plugin-for-VirtualDJ).

> 本项目是基于 SMTC 插件的一个分支, 继承部分逻辑与功能. 由于平台支持原因, 部分功能无法使用; 日常主要维护 SMTC 项目, 若新增功能适用于本项目也会同步更新.

<a id="功能展示"></a>
## 功能展示 ✨

<p align="center">
  <img width="580" src="Docs/imgs/demo_deck.png" alt="VirtualDJ Discord RPC 功能展示 (VirtualDJ Deck Num 模式)">
</p>
<p align="center">
  <img width="580" src="Docs/imgs/demo_title.png" alt="VirtualDJ Discord RPC 功能展示 (Title 模式)">
</p>

---

<a id="如何安装"></a>
## 如何安装 📥

本插件仅支持 **Windows x64** 的 **VirtualDJ 2021 及以上版本**, 需拥有 **VirtualDJ Pro** 许可证才可使用, 仅支持 **桌面端 Discord** 客户端 (网页版不支持本地 IPC).

<ol>
<li>

从 [Releases](https://github.com/SmallM1NG/Discord-RPC-Plugin-for-VirtualDJ/releases/latest) 下载最新发行版 **dll** 文件 (当前为 [v0.2.1](https://github.com/SmallM1NG/Discord-RPC-Plugin-for-VirtualDJ/releases/tag/v0.2.1)).

</li>
<li>

将 **Discord RPC.dll** 放入 VirtualDJ 数据目录的 **Plugins64\AutoStart** 文件夹中.

2023之前的版本, 通常在 `C:\Users\用户名\Documents\VirtualDJ\Plugins64\AutoStart`  
2023之后的版本, 通常在 `C:\Users\用户名\AppData\Local\VirtualDJ\Plugins64\AutoStart`  
如果你更改了数据目录, 请放入你自定义的数据目录内.

</li>
<li>

启动 VirtualDJ, 在 Master 效果列表中看到 **Discord RPC** 字样, 则为安装成功.

</li>
<li>

确保桌面端 **Discord** 已启动, 并在 Discord 设置 → 活动隐私 中开启了“与其他人分享你检测到的活动”.

</li>
</ol>

---

<a id="如何使用"></a>
## 如何使用 ▶️

### 1. 自动启动

插件默认随 VirtualDJ 自动启动. 若 Discord 尚未打开或中途重启, 插件会每 5 秒自动重连, 并在日志中记录首次连接失败的原因和连接恢复事件.

### 2. 调整设置

如果你想调整来源等设置, 在 Master 效果列表内找到 **Discord RPC** 字样, 点击旁边的小齿轮打开插件的可停靠设置面板.

<p align="center">
  <img src="Docs/imgs/settings.png" alt="Discord RPC 设置入口示意">
</p>

- **Enable Discord RPC** (`RPC ON` / `RPC OFF`): 控制插件功能的启用和停用.
- **TARGET**: 显示当前活动卡片对应的 Deck 编号, 未关联 Deck 时显示 `—`. 显示编号不代表 Discord 已连接或已展示该卡片.
- **图钉**: 在停靠与浮动显示之间切换设置面板.
- **X**: 关闭设置面板, 不会停用 Discord RPC 功能.
- **Share Cover**: 控制是否共享封面, 默认启用. 在线曲目直接使用数据库封面链接, 本地曲目缩放后上传至匿名图床. 关闭时回退默认图标并取消封面获取任务, 重新启用后获取当前曲目封面.
- **Share Text**: 控制是否共享标题, 艺术家和专辑, 默认启用. 关闭时清除这些信息并停止文字标签查询, 重新启用后读取当前曲目.
- **Share Progress**: 控制是否共享 Listening 播放进度条, 默认启用. 按 VirtualDJ 随速度折算后的当前位置与总时长计算, 兼容变速播放与跳转.
- **Show When Paused**: 默认关闭. 关闭时暂停会清除 Discord 状态; 开启后暂停仍保留曲目卡片, 角标提示 `Paused` 并定格进度条.
- **Use Cover Cache**: 默认关闭. 开启后, 本地曲目没有可用内嵌封面时还会查找 VirtualDJ 的 `Cache/Covers`. 在线曲目的封面获取方式不变.
- **Publish Together**: 默认开启. 最多等待 5 秒, 将新曲目信息和封面一起发布. 找不到封面时按默认图标发布; 若上传超过 5 秒, 会先以默认图标发布曲目信息与进度, 后台上传完成后自动热更新封面. 关闭后立即发布曲目信息, 封面就绪后再补充.
- **Source**: 选择 Deck 1-4, Left, Right, Master 或 Current 作为曲目信息来源, 默认使用 Current. Sandbox 预听期间, 所有来源均保留进入前已发布的曲目, 播放状态和进度.
- **Polling Interval**: 设置曲目信息和播放状态的查询间隔, 可选 100-1000 ms (每 100 ms 一档), 共十档, 默认 100 ms. 数值越小, 更新越及时, 查询次数也越多.
- **Volume Threshold**: Current 模式下, 新进入混音的曲目达到设定的有效音量才会被选中, 默认 80%. 设为 0% 后, 曲目可听即可入队. 入队后调低音量, 只要曲目仍可听就会留在队列中. 如果所有 Deck 都不可听, 上次发布的曲目只要仍加载在原 Deck, 就会继续同步实际播放状态和进度.
- **Display Mode**: 选择 Discord 顶部标题与好友列表摘要的显示内容, 五档依次为 `VirtualDJ` (默认), `VirtualDJ Deck Num` (显示 `VirtualDJ Deck N`), `Title`, `Artist` 和 `Album`.

设置会在 VirtualDJ 关闭时自动保存.

> 如果想关闭插件功能, 请点击插件设置内的关闭按钮, 不要点击 VirtualDJ 提供的插件关闭功能 (小绿点). 这会导致插件在列表中不可见, 需要重启 VirtualDJ 才能恢复.

---

<a id="其他内容"></a>
## 其他内容 📚

<p align="center"><a href="Docs/md/CURRENT_zh.md">Current 模式</a> · <a href="Docs/md/FAQ_zh.md">FAQ</a> · <a href="Docs/md/DEVELOPMENT_zh.md">开发相关</a> · <a href="Docs/md/CHANGELOG_zh.md">更改日志</a></p>

---

### BUG 汇报 😨

请详细描述遇到的问题: 具体行为, 是否可以复现, 并提供 Discord RPC 插件版本, VirtualDJ 版本, 桌面端 Discord 版本, Windows 版本, 复现步骤, 相关截图以及运行日志文件 (`Discord RPC.log`).

---

### 鸣谢 🙌

为此项目测试的朋友们

---

### LINK 🔗

<p align="center">
  <a href="https://space.bilibili.com/475951038">BILIBILI</a>
  ·
  <a href="https://cn.virtualdj.com/wiki/Developers.html">VirtualDJ 开发者文档</a>
</p>

---

### 捐赠 🧋

<p align="center">
  🥰请我喝奶茶喵 谢谢你喵🥰
</p>

<p align="center">
  <a href="https://ko-fi.com/P0Z2287YCM"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="ko-fi"></a>
</p>

<p align="center">
  <img width="420" src="Docs/imgs/alipay_wechat.jpg" alt="请我喝奶茶">
</p>
