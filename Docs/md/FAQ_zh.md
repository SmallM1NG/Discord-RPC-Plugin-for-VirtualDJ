# FAQ ❓

中文 · [English](FAQ.md)

**1.** <b style="font-size: 1.15em">Q:</b> <b style="font-size: 1.15em">为什么有些歌曲没有封面? 本地封面是如何显示到 Discord 的?</b>

&emsp;**A:** Discord Rich Presence 协议仅接受公网 HTTP/HTTPS 图片链接或预设图标资源. 开启 Share Cover 后, 在线曲目 (`netsearch://`) 会直接从 VirtualDJ 主数据库 `database.xml` 提取公开封面链接交给 Discord, 无需本地下载; 本地曲目优先读取文件标签中的内嵌封面 (开启 Use Cover Cache 后, 无可用标签封面时会回退查找 VirtualDJ 的 `Cache/Covers`), 通过 WIC 等比例压缩为 ≤ 512 × 512 JPEG (质量 0.85, 上限 2 MB), 在内存中按 SHA-256 哈希去重缓存 45 分钟, 再上传至匿名图床 (主用 `sxcu.net`, 失败自动回退 `pomf.lain.la`).

如果没有封面, 输入图片超过 20 MB 或 1 亿像素, 无法解码, 链接超过 256 字符或图床均上传失败, 插件会回退为内置默认图标, 不定时重试. 切走再切回来, 重新启用插件或重新启用 Share Cover 时会再次尝试. 如不希望上传本地封面, 关闭 Share Cover 即可始终显示默认图标.

**2.** <b style="font-size: 1.15em">Q:</b> <b style="font-size: 1.15em">修改歌曲标签后为什么没有立即更新?</b>

&emsp;**A:** 标题, 艺术家和专辑通常只在切歌, 切换来源, 重新启用插件或重新启用 Share Text 时读取. 如果宿主查询失败, 同一曲目最多每 1 秒重试一次未完成的元数据, 直到成功或切换曲目.

**3.** <b style="font-size: 1.15em">Q:</b> <b style="font-size: 1.15em">为什么 Discord 上看不到状态?</b>

&emsp;**A:** 请依次检查:
- 确认**桌面端 Discord** 正在运行 (网页版不支持本地 IPC 管道). 如果 Discord 晚于 VirtualDJ 启动或中途重启, 插件每 5 秒会自动重连.
- 在 Discord 设置 → 活动隐私 中确认已开启“与其他人分享你检测到的活动”.
- 若当前处于暂停状态且 `Show When Paused` 关闭 (默认), Discord 状态会按设计自动清除.
- 查看 `Discord RPC.dll` 同目录的 `Discord RPC.log`, 确认 IPC 连接与发布记录.

**4.** <b style="font-size: 1.15em">Q:</b> <b style="font-size: 1.15em">播放进度如何共享? 为什么没有 Allow Seeking 和 Timeline Mode?</b>

&emsp;**A:** Discord Rich Presence 仅用于单向状态展示, 不提供播放控制或拖动进度回调, 因此不包含 Allow Seeking. 同时 Discord 客户端固定按 1.0 倍真实时钟推进 Listening 进度条, 不支持倍速字段, 因此插件统一使用 VirtualDJ 随速度折算后的已播时长与总时长 (Adjusted), 确保变速打碟时进度条准确.

正常播放期间插件不会重复发送 IPC 更新; 切歌, 播放状态或设置变更时立即发布, 位置偏差达到或超过 1500 ms 且满足 3 秒冷却时自动校正. 开启 `Show When Paused` 后, 暂停时会将起止时间戳同时平移 +1 年以隐藏 Discord 默认正计时并保持进度条静止. 空 Deck, 无有效时长 (或超过 30 天) 以及反向播放时不发送进度条.

**5.** <b style="font-size: 1.15em">Q:</b> <b style="font-size: 1.15em">Display Mode 的五档选项有什么区别?</b>

&emsp;**A:** Display Mode 控制 Discord 正在听卡片顶部标题与好友列表摘要的展示方式, 五档依次为:
- `VirtualDJ` (默认): 显示默认活动名 `VirtualDJ`.
- `VirtualDJ Deck Num`: 绑定到具体 Deck 时显示 `VirtualDJ Deck N` (例如 `VirtualDJ Deck 1`).
- `Title`: 在状态摘要中优先展示歌曲标题.
- `Artist`: 在状态摘要中优先展示艺术家名称.
- `Album`: 将专辑名作为活动标题展示 (专辑为空或关闭 Share Text 时回退为 `VirtualDJ`).

**6.** <b style="font-size: 1.15em">Q:</b> <b style="font-size: 1.15em">如何查看运行日志?</b>

&emsp;**A:** 日志保存在 DLL 同目录的 **Discord RPC.log** 中. 日志使用英语, 包含 UTC 时间, 级别, 分类, 进程与线程编号及诊断内容 (不记录完整曲目路径与网址). 超过 10 MiB 后自动清空并重新写入.

先找到最近一次 `Session started`, 查看下方 `Config` 中的启动设置. `[Session]` 记录曲目变化, `[IPC]` 记录 Discord 连接情况, `[Progress]` 记录时间戳的发送与清除. 正常播放时, 两条进度日志之间可能相隔很久.

**7.** <b style="font-size: 1.15em">Q:</b> <b style="font-size: 1.15em">曲目历史保存在哪里?</b>

&emsp;**A:** 插件会在 DLL 同目录创建 **Discord RPC Target History** 文件夹. 每条记录追加到按 `YYYY-MM-DD.txt` 命名的文件中: 第一行记录选中曲目时的本地时间与 `艺术家 - 标题`, 第二行记录曲目路径. 超过 7 天的文件会自动删除.

插件选中曲目后, 即使封面上传完成前就切歌或 Discord 处于离线状态, 也会留下历史记录. 这不代表 Discord 已展示该曲目. Sandbox 预听曲目不会写入历史.
