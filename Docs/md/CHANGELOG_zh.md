# 更改日志

[English](CHANGELOG.md) · **中文**

## v0.2.1

### 🤨更新内容

#### ⚡ 优化

- 为 `Discord RPC.log` 添加启动会话横幅与配置快照. 曲目日志补充来源, Deck, 播放状态, 元数据和封面状态, 并记录曲目分离, 清除活动或移除进度条的原因.
- 仅在向 Discord 发送时间戳时记录播放位置, 总时长, 偏差和触发原因, 方便排查进度问题. 进度同步逻辑与更新频率不变.
- IPC 日志记录首次连接失败的原因和恢复时间, 连续重试时不重复输出警告. `Track selected` 和 `Publishing track` 分别表示本地选中曲目和通过 IPC 发送曲目信息.

#### 🐛 修复

- 修复封面上传完成前切歌导致历史漏记的问题. 历史记录采用本地选中曲目的时间, Discord 离线时也会记录.

## v0.2.0

### 🤨更新内容

基于 [SMTC Plugin for VirtualDJ](https://github.com/SmallM1NG/SMTC-Plugin-for-VirtualDJ) v0.2.0 构建, 继承其可停靠设置面板, 来源选择 (含 Current 模式与 Sandbox 保护), 封面缓存, Publish Together, 元数据恢复, 运行日志与共享曲目历史.

#### ✨ 新增

- 接入桌面端 Discord Rich Presence, 以“正在听”状态展示当前曲目的标题, 艺术家, 专辑, 封面与实时进度条, 支持自动重连.
- 添加五档 Display Mode (`VirtualDJ`, `VirtualDJ Deck Num`, `Title`, `Artist`, `Album`), 用于自定义 Discord 标题与状态摘要显示.
- 添加 Show When Paused 开关. 关闭时暂停会清除 Discord 状态; 开启后保留曲目卡片, 显示 `Paused` 提示并定格进度条.

#### ⚡ 调整

- 调整封面获取方式以适配 Discord: 在线曲目直接读取 VirtualDJ 主数据库中的公开封面链接; 本地曲目读取标签或封面缓存后压缩并上传至公开图床. Publish Together 超时后先以默认图标发布, 上传完成后自动更新封面.
- 播放进度统一采用 VirtualDJ 折算后的时间 (`Adjusted`), 以匹配 Discord 固定 1.0 倍速推进的进度条.

#### 🗑️ 移除

- 移除 Allow Seeking, 系统媒体控制 (播放, 暂停, 上一首, 下一首) 与 Timeline Mode (`Original + Pitch`), 因 Discord Rich Presence 仅用于状态展示且不支持播放控制与倍速.
