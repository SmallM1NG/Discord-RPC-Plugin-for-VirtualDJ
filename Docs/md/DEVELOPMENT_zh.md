# 开发相关

[English](DEVELOPMENT.md) · **中文**

本文说明 v0.2.1 的实现. 用户可见行为参见 [FAQ](FAQ_zh.md), 版本变更参见[更改日志](CHANGELOG_zh.md).

## 构建基础

工程需要 Windows x64, Visual Studio C++ 桌面开发组件, MSVC v145 和 Windows SDK, 使用 C++20. 第三方依赖为 TagLib 与 zlib, 可通过 vcpkg 安装:

```powershell
.\vcpkg.exe install taglib:x64-windows-static
```

设置环境变量 `VCPKG_ROOT` 为 vcpkg 根目录并重新打开 Visual Studio. 工程会读取 `installed/x64-windows-static`; 自行编译依赖时, 可用 `TagLibRoot` 指定安装目录. Release 使用 `/MT`, Debug 使用 `/MTd`, 依赖的架构和运行库需要一致.

打开 [Discord RPC.vcxproj](../../Plugin/Discord%20RPC/Discord%20RPC.vcxproj), 选择 **Release / x64** 并生成项目. DLL 输出到 `artifacts/x64/Release/Discord RPC.dll`. SDK 头文件和依赖配置已包含在工程中.

## 源码结构

插件代码位于 `Plugin/Discord RPC`. VirtualDJ 官方 SDK 头文件已包含在该目录中.

| 文件 | 职责 |
| --- | --- |
| [Discord RPC.cpp](../../Plugin/Discord%20RPC/Discord%20RPC.cpp) | 插件入口, 设置, 生命周期, VirtualDJ 查询, Discord IPC 协调, 进度同步与目标历史 |
| [DiscordRPCClient.h](../../Plugin/Discord%20RPC/DiscordRPCClient.h) / [DiscordRPCClient.cpp](../../Plugin/Discord%20RPC/DiscordRPCClient.cpp) | 轻量 Win32 Named Pipe (`\\.\pipe\discord-ipc-0..9`) IPC 客户端, 支持 `Listening` 活动类型, `status_display_type`, 重叠 I/O 取消与 `PING`/`PONG` 响应 |
| [BridgeCore.h](../../Plugin/Discord%20RPC/BridgeCore.h) | 来源映射, Current 选择, 轮询间隔, Display Mode, UTF-8 字段规范化与时间戳计算/防抖 |
| [Cover.h](../../Plugin/Discord%20RPC/Cover.h) / [Cover.cpp](../../Plugin/Discord%20RPC/Cover.cpp) | 异步封面工作线程, 内嵌标签, VirtualDJ 封面缓存, 主数据库 URL 查询, WIC JPEG 压缩, SHA-256 链接缓存与 WinHTTP 异步上传 |
| [Logger.h](../../Plugin/Discord%20RPC/Logger.h) | 英文日志格式, 同步写入与文件大小管理 |
| [UI/Discord RPC.xml](../../Plugin/Discord%20RPC/UI/Discord%20RPC.xml) / [UI/Discord RPC.png](../../Plugin/Discord%20RPC/UI/Discord%20RPC.png) | 可停靠的 220 × 360 VirtualDJ 设置布局及其背景图 |
| [Discord RPC.rc](../../Plugin/Discord%20RPC/Discord%20RPC.rc) / [Discord RPC.def](../../Plugin/Discord%20RPC/Discord%20RPC.def) | DLL 版本资源与导出定义 |

`Discord RPC.cpp` 按职责依次排列为进程级辅助函数与常量, 插件生命周期与设置镜像, VirtualDJ 查询, 封面协调, Target History, Discord IPC 同步, 单次轮询和桥接线程入口. 参数字段附近的普通状态由 VirtualDJ 回调线程管理, 需要跨线程读取的状态使用原子变量; 轮询, 重试, IPC 发布与历史记录状态只属于桥接线程. `ArtworkWorker` 仅通过递增票号和单槽最新结果与桥接线程通信.

## 运行结构

插件使用 VirtualDJ 的 Basic 接口 (`IVdjPlugin8`), 通过宿主提供的查询和命令接口取得状态, 不注册 DSP 或 StartStop 接口, 并通过进程级原子锁 (`g_owned`) 防止重复实例化. 参数持久化由 VirtualDJ 负责, 自定义 XML 面板负责展示已注册参数. `Enable Discord RPC` 开关负责启动和停止桥接功能, 不卸载插件本身.

设置面板由 `UI/Discord RPC.xml` 与 `UI/Discord RPC.png` 作为 DLL 资源嵌入. 控件使用 VirtualDJ 的 `effect_button` 和 `effect_slider` 动作, 因此 XML 只负责展示已注册参数, 不另外实现一套设置状态. 固定 220 × 360 的界面通过 `effect_dock_gui` 在浮动与停靠状态间切换, 不创建独立原生窗口或设置进程. `TARGET` 读取 `$DiscordRPC_PublishedDeck`. 桥接线程在 `SyncPresence` 返回后更新该变量, 即使 IPC 未连接也会更新. 它表示本地活动卡片关联的 Deck, 不代表 Discord 已确认展示.

控件按面板顺序注册为 `Enable Discord RPC`, `Share Cover`, `Share Text`, `Share Progress`, `Show When Paused`, `Use Cover Cache`, `Publish Together`, `Source`, `Polling Interval`, `Volume Threshold` 和 `Display Mode`, 最后注册开发者与版本按钮. 参数值由 VirtualDJ 保存. 除 `Show When Paused` 和 `Use Cover Cache` 默认关闭外, 其他开关默认启用; `Source` 默认 `Current`, `Polling Interval` 默认 `100 ms`, `Volume Threshold` 默认 `80%`, `Display Mode` 默认 `VirtualDJ`.

插件内置公开 Discord Application ID (`1579470657920704582`, 应用名 `VirtualDJ`) 与已上传的默认图标资源键 (`virtualdj_icon_main`, `virtualdj_icon_small`), 开箱即用, 不依赖外部 `.ini` 覆盖配置.

停止时触发停止和唤醒事件并等待桥接线程退出 (桥接线程退出前会刷新待写入的目标历史, 在已连接时发送 `activity: null` 清除状态并断开管道), 通过 `ArtworkWorker` 析构函数取消并回收封面线程, 最后关闭日志文件.

| 执行环境 | 负责的工作与状态 |
| --- | --- |
| VirtualDJ 回调线程 | 插件生命周期, 参数镜像, 设置面板回调与外链打开 |
| 桥接线程 | 宿主查询, Current/Sandbox 解析, Discord IPC 连接与状态差分同步, 重试与目标历史 |
| 封面线程 | COM MTA 初始化, TagLib 标签解析, 封面缓存读取, `database.xml` 扫描, WIC JPEG 编码, SHA-256 链接缓存与 WinHTTP 异步上传 |

## 状态查询与元数据更新

VirtualDJ 状态通过轮询获取, 间隔为 100-1000 ms (每 100 ms 一档), 共十档, 默认 100 ms. 桥接线程使用 `WaitForMultipleObjects` 同时等待停止事件, 唤醒事件和轮询 (或 Publish Together) 超时. 设置变更与封面完成事件会主动唤醒线程, 无需等待下一次轮询超时.

每次查询先解析来源 Deck, 再读取 `loaded`, `play` 和 `get_filepath`. 曲目身份包含实际 Deck 编号, 加载状态, 空 Deck 状态, 路径和设置修订号. 信息共享开启且身份不变时复用标题, 艺术家和专辑, 减少文字查询与重复发布.

身份变化时优先读取 `get_title_remix`, 保留 Extended Mix 等版本信息; 无结果时依次回退到 `get_title`, `get_filename` 和 `VirtualDJ - Deck N` 占位标题. 元数据读取结束后再次检查加载状态与路径, 丢弃查询期间已切歌的快照. 宿主查询并非事务, 这层检查用于降低混用两首曲目信息的可能性.

标题, 艺术家或专辑查询出现临时失败时, 插件保留已经取得的字段, 同一曲目最多每 1 秒重试一次, 不按 100 ms 轮询间隔持续请求. 换曲或来源修订变化会立即开始新曲目的查询, 不受旧曲目退避时间影响.

发送到 Discord 前, `FormatDiscordField` 会将 `\r`, `\n`, `\t` 替换为空格, 过滤不可打印字符并裁剪首尾空格, 按 UTF-8 字符边界安全截断至不超过 128 字节; 对非空但仅 1 字节的字段附加零宽空格 U+200B (`\xE2\x80\x8B`), 避免被 Discord 拒绝.

如果无法确认所选曲目或其加载状态, 插件保留上一次发布的 Discord 状态与冻结进度. 指定的物理 Deck 一旦确认为空, 就清除 Discord 状态, 重置封面和进度并让 `TARGET` 显示 `—`.

## Deck 来源

固定来源直接使用 Deck 1-4. Left 和 Right 分别通过 `deck left get_deck` 与 `deck right get_deck` 解析实际编号, Master 使用 `get_activedeck`. 同一轮内的所有后续查询都绑定解析后的编号.

`Current` 是默认来源, 在桥接线程内扫描 Deck 1-4. Deck 可听且有效音量达到阈值时, 以路径和 Deck 编号入队; 阈值为 0 时跳过音量检查. 最近入队者优先, 同轮入队时编号小的优先. 已入队的曲目在换曲或不再可听时离队. 队列为空时保留上一张已发布的卡片: 原 Deck 仍加载同一路径时, 即使音量为零也继续同步实际播放状态和进度; 如果确认原曲已更换或卸载且仍有其他曲目已加载, 旧卡片进入分离暂停状态 (关闭 `Show When Paused` 时隐藏, 开启时显示 `Paused` 并冻结进度). 同一轮查询中四个 Deck 的 `loaded` 均返回 0 时, Current 立即清除 Discord 状态; 如果无法确认加载状态, 则保留上一次的显示. 同路径跨 Deck 时复用曲目信息和封面, 更新进度与 `TARGET`.

所有来源均在读取 Deck 前检查 `sandbox`. 预听时保留已发布的 Discord 状态, `TARGET`, 播放状态和冻结进度, 并取消 Publish Together 尚未发布的候选. 退出 Sandbox 后重新采样所选来源并校准进度.

## Discord IPC 与 Display Mode

`DiscordRPCClient` 直接连接本机桌面端 Discord 命名管道 (`\\.\pipe\discord-ipc-0` 到 `discord-ipc-9`), 并使用 `FILE_FLAG_OVERLAPPED` 异步模式. 遇到 `ERROR_PIPE_BUSY` 时调用 `WaitNamedPipeW` 最多等待 200 ms. 所有重叠读写同时等待 I/O 事件与停止事件, 超时或停止时调用 `CancelIoEx`, 避免插件停用时卡死在管道 I/O 上. 握手超时 2000 ms, 帧读写超时 1500 ms, 单帧大小上限 256 KiB.

每次发送 `SET_ACTIVITY` (或清除活动) 前, `PumpIncoming` 通过 `PeekNamedPipe` 排空管道回包 (单次最多 32 帧), 收到 `PING` 时立即回复 `PONG`, 收到 `evt: ERROR` 时记录警告, 收到 `CLOSE` 时主动断开. 断线或连接失败后采用 5 秒重连冷却 (`kIpcReconnectCooldown`).

发送负载使用 `type: 2` (`Listening`), `details` (标题), `state` (艺术家), `assets.large_image` (封面 URL 或 `virtualdj_icon_main`), `assets.large_text` (专辑), `assets.small_image` (`virtualdj_icon_small`) 和 `assets.small_text` (播放时 `VirtualDJ`, 暂停时 `Paused`). `Display Mode` 与 `status_display_type` 及可选 `name` 覆盖的映射如下:

| Display Mode | `status_display_type` | `name` 覆盖值 |
| --- | --- | --- |
| `VirtualDJ` | `0` (Name) | 无 (使用应用默认名称 `VirtualDJ`) |
| `VirtualDJ Deck Num` | `0` (Name) | `VirtualDJ Deck N` (未分离且绑定 Deck `N` 时) |
| `Title` | `2` (Details) | `details` (非空时) |
| `Artist` | `1` (State) | `state` (非空时) |
| `Album` | `0` (Name) | `large_text` (非空时) |

## 封面解析与异步发布

封面处理运行在独立的 `ArtworkWorker` 线程中 (内部初始化 COM MTA 供 WIC 使用), 避免标签读取, XML 扫描和网络上传阻塞状态轮询. 每次曲目访问最多提交一个任务. 换歌, 切换 `Share Cover` / `Use Cover Cache` 或停用插件时, 通过递增票号使旧任务失效.

路径以 `netsearch://` 开头时, 插件通过 `get_vdj_folder` 找到主数据库 `database.xml`, 使用流式 `IXmlReader` 匹配 `Song` 的 `FilePath` 或 `Link` 的 `NetSearch` 属性并直接读取 `Link` 的 `Cover` 链接, 无需本地下载. XML 解析禁止 DTD, 限制文件大小不超过 512 MiB, 嵌套深度不超过 64, 扫描限时 4 秒. 提取的链接需通过 `IsValidDiscordImageUrl` 校验 (HTTP/HTTPS, 纯 ASCII, 合法主机名, 不超过 256 字节).

本地文件先通过 TagLib 读取内嵌图片 (优先 `Front Cover`, 输入上限 20 MB). `Use Cover Cache` 默认关闭; 开启后无可用标签封面时回退到 VirtualDJ 数据目录的 `Cache/Covers`, 按 `BI-`, `IT-`, `DC-`, `URL-` 前缀的 `艺术家 - 标题.jpg` 以及文件名 (含/不含扩展名) 查找.

本地图片经 WIC (`IWICImagingFactory`) 校验并等比例缩放至最长边不超过 512 像素 (拒绝超过 20 MB 或 1 亿像素的输入), 编码为 24bpp BGR JPEG (质量 0.85, 输出上限 2 MB). 随后计算 SHA-256 哈希并在内存 `CoverUrlCache` 中查重 (45 分钟有效期, 最多 128 条 LRU 淘汰). 未命中时由 WinHTTP 以异步 `multipart/form-data` HTTPS 上传 (`WINHTTP_FLAG_ASYNC`, 禁用 Cookie, 最多 1 次重定向, 按 32 KiB 分块写入以便迅速响应取消): 主用 `sxcu.net/api/files/create` (8 秒超时), 失败自动回退 `pomf.lain.la/upload.php` (10 秒超时).

`Publish Together` 默认开启, 保留上一首的 Discord 状态并最多等待 5 秒, 将新曲目信息与封面一起发布. 如果超过 5 秒封面上传仍在进行, 插件会先以默认图标立即发布曲目信息和进度, **不取消**后台上传任务, 待上传完成后自动热更新封面. 关闭 `Publish Together` 后立即发布曲目信息, 封面就绪后再补充.

封面失败不定时重试. 重新访问该曲目, 重新启用插件或重新开启 `Share Cover` 时再发起新尝试.

## 播放进度与暂停状态

开启 `Share Progress` 后, 桥接线程读取 `deck N get_time 'elapsed'`, `deck N get_time 'total'` 与 `deck N reverse`, 并复核该 Deck 仍加载同一曲目路径. 由于 Discord 客户端固定按 1.0 倍真实时钟推进时间戳且无倍速字段, 插件统一使用 VirtualDJ 折算后的时间 (`Adjusted`). 反向播放, 无效时长或超过 30 天的时长不发送时间戳.

- **播放中**: `endMs = nowEpochMs + max(0, totalMs - elapsedMs)`, `startMs = endMs - totalMs`.
- **暂停中 (开启 `Show When Paused`)**: `startMs = (nowEpochMs - elapsedMs) + 365 天`, `endMs = startMs + totalMs` (`CalcPausedTimestamps`), 以顶掉 Discord 默认正计时并保持进度条静止.

桥接线程会对比上次发布的负载, 静态字段不变时不重复发送 `SET_ACTIVITY`. 仅进度变化时, 仅当结束时间 (或暂停已播位置) 偏差达到或超过 1500 ms 且距上次偏差校正已满 3 秒 (`kProgressCorrectionCooldown`) 才触发校正.

## 目标曲目历史

插件在 DLL 同目录维护 `Discord RPC Target History`. 桥接线程确认选中曲目后即开始记录, 不等待封面或 Discord 连接. 去重时比较当前路径和来源修订号与待写入或上次已记录的曲目, 不依赖卡片显示内容. 从 A 切到 B 再回到 A, 即使 B 的封面未上传完成也会记录三次访问. Sandbox 预听和保留旧卡片不算新访问.

开启 `Share Text` 时, 插件最多等待 2 秒获取完整元数据. 关闭 `Share Text`, 元数据恢复完成, 切到下一首, 清空 Deck 或停止插件时立即写入. 若无标题则回退到文件名主干. 写入失败的记录按选曲顺序留在队列中, 每 5 秒重试一次, 队列上限 1024 条.

每个 `YYYY-MM-DD.txt` 文件使用选中曲目时的本地时间记录 `时:分:秒 艺术家 - 标题`, 下一行记录曲目路径. 桥接循环每天清理一次 7 天前的文件, 清理失败时每分钟重试.

## 异常处理与日志

扫描全部管道槽位仍未连接时, `[IPC] Discord IPC unavailable` 记录首次失败的原因. `pipe_not_found` 表示未找到管道, `access_denied` 表示访问被拒绝, `pipe_busy` 表示管道忙, 另有握手失败提示. 连续重试不重复记录, 恢复后记录 `Discord IPC connection restored`. `[Session] Track selected` 表示本地选中曲目, `Publishing track` 表示 IPC 已成功发送曲目信息, 不代表 Discord 已确认展示.

`SetActivity` 或 `PumpIncoming` 失败时, IPC 客户端断开连接并清空缓存状态, 等待 5 秒冷却后自动重连. 单轮轮询中的未预期异常会被捕获记录并清除已发布状态. 桥接线程整体退出后, 参数文本会提示重新启用 Discord RPC; 重新启用会回收已退出线程并创建新线程. 封面线程异常退出后, 下一次封面请求负责重新启动它.

日志由 `Logger.h` 串行写入 DLL 同目录的 `Discord RPC.log`, 记录 UTC 时间, 级别, 分类, 进程与线程编号及英文内容 (不记录完整曲目路径和网址). 下一条记录使文件超过 10 MiB 时, 清空原文件再写入. 打开或写入失败时停止文件日志, 不阻断 Discord RPC 功能.

每次启用时, `[Lifecycle]` 记录版本横幅和 `Config` 配置快照. `[Session]` 描述本地选曲, 不代表 Discord 已确认展示. IPC 成功发送带时间戳的活动后, `[Progress] Timeline sent` 记录播放位置和总时长, 触发原因 (`reason`), 毫秒偏差 (`drift`), 采样次数 (`samples`) 和距上次发送的秒数 (`dt`). 偏差为正表示新位置领先于上次推算的位置. `Timeline cleared` 记录移除时间戳的原因. 未触发发送的轮询不写进度日志.
