# Current 模式工作方式

[English](CURRENT.md) · **中文**

Current 模式用于自动判断观众当前实际听到的 Deck, 并把该 Deck 的曲目信息, 封面, 播放状态和进度发布到 Discord Rich Presence. 它不会分析音频波形, 也不会简单选择正在播放的 Deck, 而是使用 VirtualDJ 提供的 `is_audible`, `get_volume` 和 `get_filepath` 状态完成选择.

## 每轮扫描

插件按照 Polling Interval 扫描 Deck 1-4, 默认每 100 ms 执行一次. 每个 Deck 会保存当前可听状态, 曲目路径和进入候选队列前取得的音量.

`is_audible` 决定该 Deck 是否能成为候选. 插件不会单独用播放或暂停状态判断可听性; VirtualDJ 返回的 `is_audible` 才是准入依据. 查询暂时失败时不会把失败当成不可听或空 Deck, 后续的曲目验证也会阻止不完整结果被发布.

## 音量阈值

Volume Threshold 是新 Deck 进入候选队列的门槛, 不是持续比较 Deck 音量的规则.

阈值为 80% 时, 一个可听 Deck 的音量达到 80% 才会进入候选队列. 进入后即使音量重新低于 80%, 只要它仍然可听且曲目路径没有变化, 就会继续留在队列中. 阈值设为 0% 时不查询音量, 可听且已加载路径的 Deck 可以直接进入队列.

调整阈值不会清空已经进入队列的曲目. 新阈值只影响之后尚未入队的 Deck.

## 候选队列与切换顺序

Current 使用候选队列记录 Deck 进入混音的先后顺序. 新达到准入条件的 Deck 加入队尾, 队尾就是当前来源.

例如 Deck 1 先入队, Deck 2 后入队, Current 会选择 Deck 2. Deck 2 之后不再可听或换歌时会从队列移除; 如果 Deck 1 仍然有效, Current 会回到 Deck 1.

多个 Deck 在同一次扫描中同时达到条件时, 编号较小的 Deck 优先. 实现会按 Deck 4 到 Deck 1 的顺序加入队列, 因此编号最小者最后进入队尾并成为当前来源.

## 换歌与身份校验

候选身份由 Deck 编号和文件路径共同确定. 同一个 Deck 换歌后, 旧路径立即失效, 新曲目的音量记录从 0 开始, 并需要重新满足准入条件.

选定 Deck 后, 插件读取 `loaded`, `play` 和 `get_filepath`, 最后再次检查加载状态和路径. VirtualDJ 的多条查询不是一次性事务; 再次核对可以丢弃查询过程中发生切歌的快照, 防止把两首歌的数据混在一起发布.

同一首歌从一个 Deck 切换到另一个 Deck 时, Current 会复用已经取得的文字信息和封面, 但播放状态, 进度, Display Mode (`VirtualDJ Deck Num`) 和 TARGET 会改为新的实际 Deck.

## 没有新候选时

候选队列为空不会立即清空 Discord Rich Presence. 如果上一首已发布的歌曲仍然加载在原 Deck 且路径没有变化, 插件会继续从该 Deck 同步播放状态和进度. 这可以避免接歌过渡结束后暂时没有新 Deck 达到条件时, Discord 状态突然消失.

如果上一首所在 Deck 已卸载, 或路径已经变成另一首尚未通过 Current 选择的歌曲, 插件会将上一张卡片视为分离暂停状态. 关闭 `Show When Paused` (默认) 时会隐藏 Discord 状态; 开启 `Show When Paused` 时会以 `Paused` 提示和定格进度条保留卡片. 两种情况下都不会推送未经选择的新曲目, TARGET 显示 `—`, 且 `VirtualDJ Deck Num` 模式在分离状态下不再附加 Deck 编号.

## 所有 Deck 清空

插件只有在 Deck 1-4 的 `loaded` 查询全部成功并且都返回 0 后, 才确认所有 Deck 为空. 随后会清除 Discord Rich Presence, 重置封面和进度状态并清空候选队列, TARGET 显示 `—`.

只要任意 Deck 的查询失败, 插件就保留上一次显示, 不会把查询失败误判为所有 Deck 已清空.

## Sandbox 预听

Sandbox 的优先级高于 Current 选择. 进入 Sandbox 后, 插件保留进入前已经发布的 Discord 状态, TARGET, 播放状态和冻结进度, 不把预听曲目加入 Current 队列, 尚未发布的 Publish Together 候选也会取消.

退出 Sandbox 后, 插件重新扫描正常播放环境并校准 Current 来源和进度.

## 发布

Current 确认选中新曲目后, 插件先记录选曲时间, 再等待封面. 例如从 A 切到 B, 在 B 的封面上传完成前又切回 A, 即使 Discord 没有显示 B, [曲目历史](FAQ_zh.md) 也会依次记录 A, B, A. 保留旧卡片或在 Sandbox 中预听不会新增记录.

开启 `Publish Together` 后, 等待新封面期间 `TARGET` 可能仍显示上一个 Deck. 它表示插件当前为卡片关联的 Deck, 不代表 Discord 已展示该卡片.

Current 的整体原则是: 最近正式进入混音的可听 Deck 优先; 音量阈值只负责准入; 已入队曲目由可听状态和路径决定是否留队; 没有新候选时保留上一首 (暂停或分离时遵循 `Show When Paused` 开关); 只有确认四个 Deck 全空后才彻底清空 Discord Rich Presence.
