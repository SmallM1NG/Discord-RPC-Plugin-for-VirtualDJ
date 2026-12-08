#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// 与 VirtualDJ SDK 和 Win32 IPC 无关的核心规则。
// 这里集中保存来源映射、Current 选择、曲目身份、显示模式、文本规范化与时间戳防抖，便于独立验证。
// Core rules independent of the VirtualDJ SDK and Win32 IPC.
// Source mapping, Current selection, track identity, display mode, text normalization and timestamp debouncing stay testable here.
namespace drpc {
// 一次宿主采样的统一结果。loaded、empty 和 detached 分别表达可用、确认为空和保留显示但已脱离原 Deck。
// Unified host snapshot. loaded, empty and detached mean available, confirmed empty, and detached display-only respectively.
struct Track {
    int deck = 1;
    bool loaded = false;
    bool empty = false; // 宿主明确确认空 Deck，不是查询失败。 / The host explicitly confirmed an empty deck; this is not a query failure.
    bool playing = false;
    bool metadataRead = false;
    std::string path, title, artist, album;
    unsigned revision = 0;
    bool detached = false; // 无法核实原曲时保留显示并视为暂停。 / Retain the card as paused if the original track cannot be verified.

    bool SameMedia(const Track& other) const noexcept {
        return loaded && other.loaded && revision == other.revision && path == other.path;
    }

    bool SameIdentity(const Track& other) const noexcept {
        return deck == other.deck && loaded == other.loaded && empty == other.empty &&
            path == other.path && revision == other.revision;
    }
};

inline constexpr int CurrentSource = 7;
inline constexpr float MasterPosition = 6.f / 7.f;
inline int DeckFromSlider(float value) noexcept {
    if (!std::isfinite(value)) return 0;
    const int selection = static_cast<int>(std::lround(std::clamp(value, 0.f, 1.f) * 7.f));
    if (selection == 7) return CurrentSource;
    return selection == 6 ? 0 : selection + 1;
}

struct DeckSample {
    std::string path;
    bool audible = false;
    int volume = 0;
};

// Current 模式的候选队列。新达到准入条件的曲目进入队尾，队尾即当前来源。
// Candidate queue for Current mode. Newly admitted tracks enter at the back, which is the active source.
struct CurrentSelector {
    std::array<DeckSample, 4> samples;
    struct Candidate { int deck; std::string path; };
    std::vector<Candidate> queue;

    bool Contains(int deck, const std::string& path) const {
        return std::any_of(queue.begin(), queue.end(), [&](const Candidate& c) {
            return c.deck == deck && c.path == path;
        });
    }
    int Select(int threshold) {
        std::erase_if(queue, [&](const Candidate& c) {
            const auto& s = samples[c.deck - 1];
            return !s.audible || s.path != c.path;
        });
        // 同轮入队时编号最小者在队尾；已入队者只按可听状态和路径留队。
        // Append lower decks last on a tie; admitted tracks stay until inaudible or replaced.
        for (int deck = 4; deck >= 1; --deck) {
            const auto& s = samples[deck - 1];
            if (s.audible && !s.path.empty() && s.volume >= threshold && !Contains(deck, s.path))
                queue.push_back({deck, s.path});
        }
        return queue.empty() ? 0 : queue.back().deck;
    }
};

inline constexpr float DefaultPollingValue = 0.f;
inline unsigned PollingMilliseconds(float value) noexcept {
    // 十档按间隔递增排列，无效输入回退到默认 100 ms。
    // Ten increasing intervals; invalid input falls back to 100 ms.
    constexpr unsigned intervals[] = {100, 200, 300, 400, 500, 600, 700, 800, 900, 1000};
    if (!std::isfinite(value)) return 100;
    const auto index = static_cast<unsigned>(std::lround(std::clamp(value, 0.f, 1.f) * 9.f));
    return intervals[index];
}

// Discord 顶部标题与好友列表摘要显示模式（滑块五档依次为 VirtualDJ / VirtualDJ Deck / Title / Artist / Album）。
// Discord title and status display mode (five slider stops: VirtualDJ / VirtualDJ Deck / Title / Artist / Album).
enum class DisplayMode : int {
    VirtualDJ = 0,     // Discord status_display_type = 0 (Name: VirtualDJ)
    VirtualDJDeck = 1, // Discord status_display_type = 0 (Name: VirtualDJ Deck N)
    Title = 2,         // Discord status_display_type = 2 (Details: <Title>)
    Artist = 3,        // Discord status_display_type = 1 (State: <Artist>)
    Album = 4          // Discord status_display_type = 0 (Name: <Album>)
};

inline DisplayMode DisplayModeFromSlider(float value) noexcept {
    if (!std::isfinite(value)) return DisplayMode::VirtualDJ;
    const int selection = static_cast<int>(std::lround(std::clamp(value, 0.f, 1.f) * 4.f));
    switch (selection) {
    case 1: return DisplayMode::VirtualDJDeck;
    case 2: return DisplayMode::Title;
    case 3: return DisplayMode::Artist;
    case 4: return DisplayMode::Album;
    default: return DisplayMode::VirtualDJ;
    }
}

inline int DiscordStatusDisplayType(DisplayMode mode) noexcept {
    switch (mode) {
    case DisplayMode::Title: return 2;  // Details
    case DisplayMode::Artist: return 1; // State
    case DisplayMode::VirtualDJ:
    case DisplayMode::VirtualDJDeck:
    case DisplayMode::Album:
    default: return 0;                  // Name
    }
}

inline const char* DisplayModeName(DisplayMode mode) noexcept {
    switch (mode) {
    case DisplayMode::VirtualDJDeck: return "VirtualDJ Deck Num";
    case DisplayMode::Title: return "Title";
    case DisplayMode::Artist: return "Artist";
    case DisplayMode::Album: return "Album";
    case DisplayMode::VirtualDJ:
    default: return "VirtualDJ";
    }
}

// 按 UTF-8 字符边界安全截断，并满足 Discord 最小字节长度要求（非空字段至少 2 字节）。
// Truncate safely on UTF-8 codepoint boundaries and satisfy Discord's minimum byte length (non-empty >= 2 bytes).
inline std::string FormatDiscordField(std::string_view input,
    std::size_t maxBytes = 128, std::size_t minBytes = 2) {
    std::string cleaned;
    cleaned.reserve(input.size());
    for (unsigned char ch : input) {
        if (ch == '\r' || ch == '\n' || ch == '\t') cleaned.push_back(' ');
        else if (ch >= 0x20 && ch != 0x7f) cleaned.push_back(static_cast<char>(ch));
    }
    const auto first = cleaned.find_first_not_of(' ');
    if (first == std::string::npos) return {};
    const auto last = cleaned.find_last_not_of(' ');
    cleaned = cleaned.substr(first, last - first + 1);
    if (cleaned.size() > maxBytes) {
        std::size_t cut = maxBytes;
        // 避免把多字节 UTF-8 序列截断在中间（0x80..0xBF 为续字节）。
        // Avoid slicing inside a multi-byte UTF-8 sequence (0x80..0xBF are continuation bytes).
        while (cut > 0 && (static_cast<unsigned char>(cleaned[cut]) & 0xC0u) == 0x80u)
            --cut;
        cleaned.resize(cut);
        while (!cleaned.empty() && cleaned.back() == ' ') cleaned.pop_back();
    }
    if (cleaned.empty()) return {};
    if (cleaned.size() < minBytes && cleaned.size() + 3 <= maxBytes) {
        // 使用零宽空格（UTF-8 3 字节）避免 1 字节字符串被 Discord 拒绝或被尾部去空格裁掉。
        // Append U+200B (3 UTF-8 bytes) so 1-byte fields are accepted without visible trailing spaces.
        cleaned.append("\xE2\x80\x8B");
    }
    return cleaned;
}

struct ProgressTiming {
    std::int64_t elapsedMs = 0;
    std::int64_t totalMs = 0;
};

inline std::optional<ProgressTiming> MakeAdjustedProgress(
    double elapsedMs, double totalMs, bool reverse) noexcept {
    if (!std::isfinite(elapsedMs) || !std::isfinite(totalMs) || totalMs <= 0.0 || reverse)
        return {};
    constexpr double kMaxMs = 86400.0 * 30.0 * 1000.0; // 30 天上限防止溢出 / 30-day cap against overflow
    if (totalMs > kMaxMs) return {};
    const double clampedElapsed = std::clamp(elapsedMs, 0.0, totalMs);
    const auto total = static_cast<std::int64_t>(std::llround(totalMs));
    const auto elapsed = std::clamp(static_cast<std::int64_t>(std::llround(clampedElapsed)), 0LL, total);
    if (total <= 0) return {};
    return ProgressTiming{elapsed, total};
}

struct PresenceTimestamps {
    std::int64_t startMs = 0;
    std::int64_t endMs = 0;
};

inline constexpr std::int64_t kPausedTimestampShiftMs = 365LL * 24 * 60 * 60 * 1000;

inline PresenceTimestamps CalcPlayingTimestamps(
    std::int64_t nowEpochMs, const ProgressTiming& timing) noexcept {
    const std::int64_t remainingMs = (std::max)(0LL, timing.totalMs - timing.elapsedMs);
    const std::int64_t endMs = nowEpochMs + remainingMs;
    const std::int64_t startMs = endMs - timing.totalMs;
    return {startMs, endMs};
}

// 借鉴 Music Presence / InfLink-rs：暂停时将开始和结束时间戳同时平移一年，顶掉 Discord 默认正计时并保持进度条静止。
// Adapted from Music Presence / InfLink-rs: shift start and end +1 year so Discord hides the default elapsed timer and keeps the bar still.
inline PresenceTimestamps CalcPausedTimestamps(
    std::int64_t nowEpochMs, const ProgressTiming& timing) noexcept {
    const std::int64_t futureStart = (nowEpochMs - timing.elapsedMs) + kPausedTimestampShiftMs;
    const std::int64_t futureEnd = futureStart + timing.totalMs;
    return {futureStart, futureEnd};
}

inline constexpr std::int64_t kDefaultTimestampDriftMs = 1500;

inline bool ShouldUpdateEndTimestamp(std::optional<std::int64_t> lastSentEndMs,
    std::int64_t nextEndMs, std::int64_t thresholdMs = kDefaultTimestampDriftMs) noexcept {
    if (!lastSentEndMs) return true;
    const std::int64_t diff = *lastSentEndMs >= nextEndMs
        ? (*lastSentEndMs - nextEndMs)
        : (nextEndMs - *lastSentEndMs);
    return diff >= thresholdMs;
}
}
