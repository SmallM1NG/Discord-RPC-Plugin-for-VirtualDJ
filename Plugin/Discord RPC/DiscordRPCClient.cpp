#define WIN32_LEAN_AND_MEAN
#include "DiscordRPCClient.h"
#include "Logger.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

namespace drpc {
namespace {
constexpr DWORD kIoTimeoutMs = 1500;
constexpr DWORD kHandshakeTimeoutMs = 2000;
constexpr std::uint32_t kMaxFrameBytes = 256u * 1024u;

void AppendJsonString(std::string& out, std::string_view value) {
    out.push_back('"');
    out.append(EscapeJson(value));
    out.push_back('"');
}

void AppendField(std::string& out, bool& first, std::string_view key, std::string_view rawJsonValue) {
    if (!first) out.push_back(',');
    first = false;
    AppendJsonString(out, key);
    out.push_back(':');
    out.append(rawJsonValue);
}

void AppendStringField(std::string& out, bool& first, std::string_view key, std::string_view value) {
    if (value.empty()) return;
    if (!first) out.push_back(',');
    first = false;
    AppendJsonString(out, key);
    out.push_back(':');
    AppendJsonString(out, value);
}

bool StopSignaled(HANDLE stopEvent) noexcept {
    return stopEvent && WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0;
}
}

std::string EscapeJson(std::string_view value) {
    std::string out;
    out.reserve(value.size() + 8);
    for (unsigned char ch : value) {
        switch (ch) {
        case '"': out.append("\\\""); break;
        case '\\': out.append("\\\\"); break;
        case '\b': out.append("\\b"); break;
        case '\f': out.append("\\f"); break;
        case '\n': out.append("\\n"); break;
        case '\r': out.append("\\r"); break;
        case '\t': out.append("\\t"); break;
        default:
            if (ch < 0x20) {
                char buf[8]{};
                sprintf_s(buf, "\\u%04x", static_cast<unsigned>(ch));
                out.append(buf);
            } else {
                out.push_back(static_cast<char>(ch));
            }
            break;
        }
    }
    return out;
}

std::string BuildHandshakeJson(std::string_view clientId) {
    std::string json = "{\"v\":1,\"client_id\":";
    AppendJsonString(json, clientId);
    json.push_back('}');
    return json;
}

std::string BuildSetActivityJson(std::uint32_t pid, std::string_view nonce, const ActivityPayload& activity) {
    std::string json = "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":";
    json.append(std::to_string(pid));
    json.append(",\"activity\":{");

    bool first = true;
    AppendField(json, first, "type", std::to_string(activity.type));
    AppendField(json, first, "status_display_type", std::to_string(activity.statusDisplayType));
    AppendStringField(json, first, "name", activity.name);
    AppendStringField(json, first, "details", activity.details);
    AppendStringField(json, first, "state", activity.state);

    if (activity.startMs.has_value() || activity.endMs.has_value()) {
        std::string ts = "{";
        bool tsFirst = true;
        if (activity.startMs.has_value())
            AppendField(ts, tsFirst, "start", std::to_string(*activity.startMs));
        if (activity.endMs.has_value())
            AppendField(ts, tsFirst, "end", std::to_string(*activity.endMs));
        ts.push_back('}');
        AppendField(json, first, "timestamps", ts);
    }

    if (!activity.largeImage.empty() || !activity.largeText.empty() ||
        !activity.smallImage.empty() || !activity.smallText.empty()) {
        std::string assets = "{";
        bool assetFirst = true;
        AppendStringField(assets, assetFirst, "large_image", activity.largeImage);
        AppendStringField(assets, assetFirst, "large_text", activity.largeText);
        AppendStringField(assets, assetFirst, "small_image", activity.smallImage);
        AppendStringField(assets, assetFirst, "small_text", activity.smallText);
        assets.push_back('}');
        AppendField(json, first, "assets", assets);
    }

    json.append("}},\"nonce\":");
    AppendJsonString(json, nonce);
    json.push_back('}');
    return json;
}

std::string BuildClearActivityJson(std::uint32_t pid, std::string_view nonce) {
    std::string json = "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":";
    json.append(std::to_string(pid));
    json.append(",\"activity\":null},\"nonce\":");
    AppendJsonString(json, nonce);
    json.push_back('}');
    return json;
}

DiscordRPCClient::~DiscordRPCClient() {
    Disconnect();
    if (ioEvent_) {
        CloseHandle(ioEvent_);
        ioEvent_ = nullptr;
    }
}

void DiscordRPCClient::Disconnect() noexcept {
    if (pipe_ != INVALID_HANDLE_VALUE) {
        CancelIoEx(pipe_, nullptr);
        CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
    }
}

std::string DiscordRPCClient::NextNonce() {
    char buf[48]{};
    sprintf_s(buf, "%lu-%llu", GetCurrentProcessId(), static_cast<unsigned long long>(++nonceCounter_));
    return buf;
}

bool DiscordRPCClient::WaitForIo(OVERLAPPED& overlapped, DWORD& transferred, HANDLE stopEvent, DWORD timeoutMs) {
    const HANDLE waitHandles[2] = {ioEvent_, stopEvent};
    const DWORD handleCount = stopEvent ? 2u : 1u;
    const DWORD waitResult = WaitForMultipleObjects(handleCount, waitHandles, FALSE, timeoutMs);
    if (waitResult == WAIT_OBJECT_0) {
        return GetOverlappedResult(pipe_, &overlapped, &transferred, FALSE) != FALSE;
    }
    CancelIoEx(pipe_, &overlapped);
    DWORD ignored{};
    GetOverlappedResult(pipe_, &overlapped, &ignored, TRUE);
    return false;
}

bool DiscordRPCClient::WriteAll(const void* data, DWORD length, HANDLE stopEvent, DWORD timeoutMs) {
    if (pipe_ == INVALID_HANDLE_VALUE || !ioEvent_) return false;
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    DWORD writtenTotal = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (writtenTotal < length) {
        if (StopSignaled(stopEvent)) return false;
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return false;
        const DWORD remainingMs = static_cast<DWORD>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        ResetEvent(ioEvent_);
        OVERLAPPED overlapped{};
        overlapped.hEvent = ioEvent_;
        DWORD written{};
        const BOOL ok = WriteFile(pipe_, bytes + writtenTotal, length - writtenTotal, &written, &overlapped);
        if (!ok) {
            const DWORD error = GetLastError();
            if (error != ERROR_IO_PENDING) return false;
            if (!WaitForIo(overlapped, written, stopEvent, (std::max)(1ul, remainingMs))) return false;
        }
        if (written == 0) return false;
        writtenTotal += written;
    }
    return true;
}

bool DiscordRPCClient::ReadExact(void* data, DWORD length, HANDLE stopEvent, DWORD timeoutMs) {
    if (pipe_ == INVALID_HANDLE_VALUE || !ioEvent_) return false;
    auto* bytes = static_cast<std::uint8_t*>(data);
    DWORD readTotal = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (readTotal < length) {
        if (StopSignaled(stopEvent)) return false;
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return false;
        const DWORD remainingMs = static_cast<DWORD>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        ResetEvent(ioEvent_);
        OVERLAPPED overlapped{};
        overlapped.hEvent = ioEvent_;
        DWORD bytesRead{};
        const BOOL ok = ReadFile(pipe_, bytes + readTotal, length - readTotal, &bytesRead, &overlapped);
        if (!ok) {
            const DWORD error = GetLastError();
            if (error != ERROR_IO_PENDING) return false;
            if (!WaitForIo(overlapped, bytesRead, stopEvent, (std::max)(1ul, remainingMs))) return false;
        }
        if (bytesRead == 0) return false;
        readTotal += bytesRead;
    }
    return true;
}

bool DiscordRPCClient::SendFrame(IpcOpcode opcode, std::string_view payload, HANDLE stopEvent) {
    if (pipe_ == INVALID_HANDLE_VALUE || payload.size() > kMaxFrameBytes) return false;
    std::uint32_t header[2] = {
        static_cast<std::uint32_t>(opcode),
        static_cast<std::uint32_t>(payload.size())
    };
    if (!WriteAll(header, sizeof(header), stopEvent, kIoTimeoutMs)) return false;
    if (!payload.empty() && !WriteAll(payload.data(), static_cast<DWORD>(payload.size()), stopEvent, kIoTimeoutMs))
        return false;
    return true;
}

bool DiscordRPCClient::ReadFrame(IpcOpcode& opcode, std::string& payload, HANDLE stopEvent, DWORD timeoutMs) {
    payload.clear();
    std::uint32_t header[2]{};
    if (!ReadExact(header, sizeof(header), stopEvent, timeoutMs)) return false;
    if (header[1] > kMaxFrameBytes) return false;
    opcode = static_cast<IpcOpcode>(header[0]);
    payload.resize(header[1]);
    if (header[1] > 0 && !ReadExact(payload.data(), header[1], stopEvent, timeoutMs)) {
        payload.clear();
        return false;
    }
    return true;
}

bool DiscordRPCClient::TryPipe(std::wstring_view pipeName, std::string_view clientId, HANDLE stopEvent, const char*& reason) {
    Disconnect();
    if (StopSignaled(stopEvent)) return false;
    if (clientId.empty()) { reason = "missing_application_id"; return false; }
    if (!ioEvent_) {
        ioEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ioEvent_) { reason = "event_creation_failed"; return false; }
    }
    const std::wstring name(pipeName);
    HANDLE handle = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
        OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (handle == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY) {
        if (!WaitNamedPipeW(name.c_str(), 200)) { reason = "pipe_busy"; return false; }
        handle = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
            OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    }
    if (handle == INVALID_HANDLE_VALUE) {
        // 空槽不覆盖前面已有的具体错误. / Empty slots must not hide a previous handshake or access error.
        switch (GetLastError()) {
        case ERROR_FILE_NOT_FOUND: break;
        case ERROR_ACCESS_DENIED: reason = "access_denied"; break;
        case ERROR_PIPE_BUSY: reason = "pipe_busy"; break;
        default: reason = "pipe_open_failed"; break;
        }
        return false;
    }
    pipe_ = handle;

    const auto handshake = BuildHandshakeJson(clientId);
    if (!SendFrame(IpcOpcode::Handshake, handshake, stopEvent)) {
        reason = "handshake_write_failed";
        Disconnect();
        return false;
    }
    IpcOpcode replyOpcode{};
    std::string replyBody;
    const bool received = ReadFrame(replyOpcode, replyBody, stopEvent, kHandshakeTimeoutMs);
    if (!received || replyOpcode != IpcOpcode::Frame || replyBody.find("\"evt\":\"ERROR\"") != std::string::npos) {
        reason = !received ? "handshake_read_failed" : "handshake_rejected";
        Disconnect();
        return false;
    }
    return true;
}

bool DiscordRPCClient::ReportConnection(bool connected, const char* reason, HANDLE stopEvent, int slot) noexcept {
    if (connected) {
        const char* message = unavailable_ || connectedBefore_ ? "Discord IPC connection restored" : "Connected to Discord IPC";
        if (slot >= 0) LogEvent(LogLevel::Info, "IPC", "%s; pipe slot=%d", message, slot);
        else LogEvent(LogLevel::Info, "IPC", "%s", message);
        unavailable_ = false;
        connectedBefore_ = true;
    } else if (!unavailable_ && !StopSignaled(stopEvent)) {
        LogEvent(LogLevel::Warning, "IPC", "Discord IPC unavailable; reason=%s; repeated messages omitted until recovery", reason);
        unavailable_ = true;
    }
    return connected;
}

bool DiscordRPCClient::ConnectToPipe(std::wstring_view pipeName, std::string_view clientId, HANDLE stopEvent) {
    const char* reason = "pipe_not_found";
    const bool connected = TryPipe(pipeName, clientId, stopEvent, reason);
    return ReportConnection(connected, reason, stopEvent);
}

bool DiscordRPCClient::Connect(std::string_view clientId, HANDLE stopEvent) {
    const char* reason = "pipe_not_found";
    for (int slot = 0; slot < 10; ++slot) {
        if (StopSignaled(stopEvent)) return false;
        const std::wstring pipeName = L"\\\\.\\pipe\\discord-ipc-" + std::to_wstring(slot);
        if (TryPipe(pipeName, clientId, stopEvent, reason)) return ReportConnection(true, reason, stopEvent, slot);
    }
    return ReportConnection(false, reason, stopEvent);
}

bool DiscordRPCClient::PumpIncoming(HANDLE stopEvent) {
    if (pipe_ == INVALID_HANDLE_VALUE) return false;
    for (int i = 0; i < 32; ++i) {
        if (StopSignaled(stopEvent)) return false;
        DWORD available = 0;
        if (!PeekNamedPipe(pipe_, nullptr, 0, nullptr, &available, nullptr)) {
            Disconnect();
            return false;
        }
        if (available < 8) return true;
        IpcOpcode opcode{};
        std::string payload;
        if (!ReadFrame(opcode, payload, stopEvent, kIoTimeoutMs)) {
            Disconnect();
            return false;
        }
        if (opcode == IpcOpcode::Close) {
            LogEvent(LogLevel::Warning, "IPC", "Discord closed IPC connection");
            Disconnect();
            return false;
        }
        if (opcode == IpcOpcode::Ping) {
            if (!SendFrame(IpcOpcode::Pong, payload, stopEvent)) {
                Disconnect();
                return false;
            }
        } else if (opcode == IpcOpcode::Frame && payload.find("\"evt\":\"ERROR\"") != std::string::npos) {
            LogEvent(LogLevel::Warning, "IPC", "Discord IPC returned an error response");
        }
    }
    return true;
}

bool DiscordRPCClient::SetActivity(const ActivityPayload& activity, HANDLE stopEvent) {
    if (!IsConnected()) return false;
    if (!PumpIncoming(stopEvent)) return false;
    const auto json = BuildSetActivityJson(GetCurrentProcessId(), NextNonce(), activity);
    if (!SendFrame(IpcOpcode::Frame, json, stopEvent)) {
        Disconnect();
        return false;
    }
    // 尝试及时读取本次应答，避免管道堆积；不强制阻塞过久。
    // Drain any immediate response to keep the pipe clear without blocking for long.
    PumpIncoming(stopEvent);
    return IsConnected();
}

bool DiscordRPCClient::ClearActivity(HANDLE stopEvent) {
    if (!IsConnected()) return false;
    if (!PumpIncoming(stopEvent)) return false;
    const auto json = BuildClearActivityJson(GetCurrentProcessId(), NextNonce());
    if (!SendFrame(IpcOpcode::Frame, json, stopEvent)) {
        Disconnect();
        return false;
    }
    PumpIncoming(stopEvent);
    return IsConnected();
}

}
