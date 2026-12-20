#pragma once

#include <windows.h>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// 轻量 Win32 Named Pipe Discord IPC 客户端（支持现代 Listening 活动类型、进度条与 status_display_type）。
// Lightweight Discord IPC client using Win32 named pipes for Listening activities, timestamps and status_display_type.
namespace drpc {

enum class IpcOpcode : std::uint32_t {
    Handshake = 0,
    Frame = 1,
    Close = 2,
    Ping = 3,
    Pong = 4
};

struct ActivityPayload {
    int type = 2;                 // 2 = Listening
    int statusDisplayType = 0;    // 0 = Name, 1 = State, 2 = Details
    std::string name;             // 可选覆盖活动名 / Optional activity name override
    std::string details;          // 标题 / Track title
    std::string state;            // 艺术家 / Track artist
    std::string largeImage;       // 封面 URL 或 Asset Key / Cover URL or asset key
    std::string largeText;        // 专辑名 / Album tooltip
    std::string smallImage;       // 小角标 Asset Key / Small icon asset key
    std::string smallText;        // 播放或暂停状态文案 / Playing or Paused tooltip
    std::optional<std::int64_t> startMs;
    std::optional<std::int64_t> endMs;
};

std::string EscapeJson(std::string_view value);
std::string BuildHandshakeJson(std::string_view clientId);
std::string BuildSetActivityJson(std::uint32_t pid, std::string_view nonce, const ActivityPayload& activity);
std::string BuildClearActivityJson(std::uint32_t pid, std::string_view nonce);

class DiscordRPCClient {
public:
    DiscordRPCClient() = default;
    ~DiscordRPCClient();
    DiscordRPCClient(const DiscordRPCClient&) = delete;
    DiscordRPCClient& operator=(const DiscordRPCClient&) = delete;

    bool Connect(std::string_view clientId, HANDLE stopEvent = nullptr);
    bool ConnectToPipe(std::wstring_view pipeName, std::string_view clientId, HANDLE stopEvent = nullptr);
    void Disconnect() noexcept;
    bool IsConnected() const noexcept { return pipe_ != INVALID_HANDLE_VALUE; }

    // 排空 Discord 管道回包并响应 PING；若对端关闭则返回 false。
    // Drain pending Discord frames and answer PING; returns false if the peer closed the connection.
    bool PumpIncoming(HANDLE stopEvent = nullptr);

    bool SetActivity(const ActivityPayload& activity, HANDLE stopEvent = nullptr);
    bool ClearActivity(HANDLE stopEvent = nullptr);

private:
    bool TryPipe(std::wstring_view pipeName, std::string_view clientId, HANDLE stopEvent, const char*& reason);
    bool ReportConnection(bool connected, const char* reason, HANDLE stopEvent, int slot = -1) noexcept;
    bool SendFrame(IpcOpcode opcode, std::string_view payload, HANDLE stopEvent);
    bool ReadFrame(IpcOpcode& opcode, std::string& payload, HANDLE stopEvent, DWORD timeoutMs);
    bool WriteAll(const void* data, DWORD length, HANDLE stopEvent, DWORD timeoutMs);
    bool ReadExact(void* data, DWORD length, HANDLE stopEvent, DWORD timeoutMs);
    bool WaitForIo(OVERLAPPED& overlapped, DWORD& transferred, HANDLE stopEvent, DWORD timeoutMs);
    std::string NextNonce();

    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE ioEvent_ = nullptr;
    bool unavailable_ = false;
    bool connectedBefore_ = false;
    std::uint64_t nonceCounter_ = 0;
};

}
