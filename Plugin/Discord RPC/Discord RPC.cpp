#define WIN32_LEAN_AND_MEAN
#include "vdjPlugin8.h"
#include "BridgeCore.h"
#include "Cover.h"
#include "DiscordRPCClient.h"
#include "Logger.h"
#include "resource.h"

#include <shellapi.h>

#include <atomic>
#include <chrono>
#include <climits>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>

// 主桥接单元。
// VirtualDJ 主线程只处理插件生命周期和参数；bridge worker 独占宿主轮询、Discord IPC 会话与发布状态。
// 封面解析、压缩与图床上传交给 ArtworkWorker 异步完成。
// Main bridge unit.
// The VirtualDJ thread handles lifecycle and parameters; the bridge worker owns polling, Discord IPC and publication state.
// Artwork resolution, compression and cover uploads run asynchronously on ArtworkWorker.
namespace {
HMODULE g_module{};
namespace fs = std::filesystem;

// ---------- 进程级配置与辅助函数 / Process-wide configuration and helpers ----------

fs::path ModuleDirectory() {
    std::wstring path(32768, L'\0');
    const auto length = GetModuleFileNameW(g_module, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return {};
    path.resize(length);
    return fs::path(path).parent_path();
}

const fs::path& HistoryDirectory() {
    static const auto directory = []() -> fs::path {
        const auto dir = ModuleDirectory();
        return dir.empty() ? fs::path{} : dir / L"Discord RPC Target History";
    }();
    return directory;
}

void CleanTargetHistory(const fs::path& directory, const SYSTEMTIME& now) {
    using namespace std::chrono;
    if (directory.empty()) return;
    fs::create_directories(directory);
    const auto cutoff = sys_days{year{now.wYear} / now.wMonth / now.wDay} - days{7};
    for (const auto& entry : fs::directory_iterator(directory)) {
        if (!fs::is_regular_file(entry.symlink_status())) continue;
        const auto name = entry.path().filename().wstring();
        if (name.size() != 14 || name[4] != L'-' || name[7] != L'-' || name.substr(10) != L".txt" ||
            name.find_first_not_of(L"0123456789", 0) != 4 ||
            name.find_first_not_of(L"0123456789", 5) != 7 ||
            name.find_first_not_of(L"0123456789", 8) != 10) continue;
        const auto date = year{std::stoi(name.substr(0, 4))} /
            std::stoi(name.substr(5, 2)) / std::stoi(name.substr(8, 2));
        if (date.ok() && sys_days{date} < cutoff) fs::remove(entry.path());
    }
}

constexpr char kDefaultAppId[] = "1579470657920704582";
constexpr char kDefaultMainAssetKey[] = "virtualdj_icon_main";
constexpr char kDefaultSmallAssetKey[] = "virtualdj_icon_small";

std::int64_t NowEpochMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

std::atomic<bool> g_owned{false};
constexpr char kVersion[] = "0.2.1";
const std::string kVersionTag = std::string("v") + kVersion;
const std::string kVersionLabel = std::string("Version ") + kVersionTag;
const std::string kProjectUrl = "https://github.com/SmallM1NG/Discord-RPC-Plugin-for-VirtualDJ";
const std::string kReleaseUrl = kProjectUrl + "/releases/tag/" + kVersionTag;
constexpr char kSourceLabel[] = "Source";
constexpr char kDeveloperLabel[] = "Developed by 小小小小铭 (aka DJM1NG)";
constexpr char kAuthor[] = "小小小小铭 (aka DJM1NG)";
constexpr char kDescription[] = "Share track information, artwork, and playback progress with Discord Rich Presence";

constexpr auto kPublishTogetherTimeout = std::chrono::seconds(5);
constexpr auto kMetadataRetryInterval = std::chrono::seconds(1);
constexpr auto kHistoryMetadataTimeout = std::chrono::seconds(2);
constexpr auto kHistoryWriteRetryInterval = std::chrono::seconds(5);
constexpr auto kIpcReconnectCooldown = std::chrono::seconds(5);
constexpr auto kProgressCorrectionCooldown = std::chrono::seconds(3);
constexpr std::size_t kMaxHistoryWriteQueue = 1024;

enum ParameterId : int {
    EnableParameter = 1,
    CoverParameter,
    TextParameter,
    ProgressParameter,
    ShowPausedParameter,
    CoverCacheParameter,
    PublishTogetherParameter,
    SourceParameter,
    PollingParameter,
    VolumeThresholdParameter,
    DisplayModeParameter,
    DeveloperParameter,
    VersionParameter
};

// 日志按百分之一秒显示, 原始毫秒值另行保留. / Show centiseconds alongside the raw millisecond values.
void FormatClockMs(char (&text)[32], std::int64_t ms) noexcept {
    const auto cs = (ms + 5) / 10;
    const auto seconds = cs / 100;
    const auto minutes = seconds / 60;
    if (minutes >= 60)
        sprintf_s(text, "%lld:%02lld:%02lld.%02lld", minutes / 60, minutes % 60, seconds % 60, cs % 100);
    else sprintf_s(text, "%02lld:%02lld.%02lld", minutes, seconds % 60, cs % 100);
}

void Log(const char* message, HRESULT hr = S_OK) noexcept {
    if (hr == S_OK) drpc::LogEvent(drpc::LogLevel::Info, "Bridge", "%s", message);
    else drpc::LogEvent(FAILED(hr) ? drpc::LogLevel::Error : drpc::LogLevel::Warning,
        "Bridge", "%s; Windows error code=0x%08lX", message, static_cast<unsigned long>(hr));
}

const char* SourceName(int deck) noexcept {
    switch (deck) {
    case 1: return "Deck 1";
    case 2: return "Deck 2";
    case 3: return "Deck 3";
    case 4: return "Deck 4";
    case 5: return "Left";
    case 6: return "Right";
    case drpc::CurrentSource: return "Current";
    default: return "Master";
    }
}

// ---------- VirtualDJ 插件实例 / VirtualDJ plugin instance ----------

class Plugin final : public IVdjPlugin8 {
#ifdef DRPC_TESTING
    friend void PluginLifecycleTests();
    fs::path historyDirectoryOverride_;
    std::wstring ipcPipeOverride_;
#endif
public:
    Plugin() { cb = nullptr; hInstance = nullptr; }
    ~Plugin() override { Shutdown(); }

    HRESULT VDJ_API OnGetPluginInfo(TVdjPluginInfo8* info) override {
        if (!info) return E_POINTER;
        info->PluginName = "Discord RPC";
        info->Author = kAuthor;
        info->Description = kDescription;
        info->Version = kVersion;
        info->Bitmap = nullptr;
        info->Flags = 0;
        return S_OK;
    }

    HRESULT VDJ_API OnLoad() override {
        if (!cb) { Log("Load rejected: host callback is missing", E_POINTER); return E_POINTER; }
        if (owns_) return S_FALSE;
        bool expected = false;
        if (!g_owned.compare_exchange_strong(expected, true)) {
            drpc::LogEvent(drpc::LogLevel::Warning, "Lifecycle", "Duplicate plugin instance rejected");
            return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        }
        owns_ = true;
        HRESULT hr = S_OK;
        const auto declare = [&](HRESULT result) {
            if (FAILED(result)) hr = result;
            return SUCCEEDED(result);
        };
        const bool ok =
            declare(DeclareParameterSwitch(&enabled_, EnableParameter, "Enable Discord RPC", "Enable Discord RPC", true)) &&
            declare(DeclareParameterSwitch(&shareCover_, CoverParameter, "Share Cover", "Share Cover", true)) &&
            declare(DeclareParameterSwitch(&shareInfo_, TextParameter, "Share Text", "Share Text", true)) &&
            declare(DeclareParameterSwitch(&shareProgress_, ProgressParameter, "Share Progress", "Share Progress", true)) &&
            declare(DeclareParameterSwitch(&showWhenPaused_, ShowPausedParameter, "Show When Paused", "Show When Paused", false)) &&
            declare(DeclareParameterSwitch(&coverCache_, CoverCacheParameter, "Use Cover Cache", "Use Cover Cache", false)) &&
            declare(DeclareParameterSwitch(&publishTogether_, PublishTogetherParameter, "Publish Together", "Publish Together", true)) &&
            declare(DeclareParameterSlider(&deck_, SourceParameter, kSourceLabel, kSourceLabel, 1.f)) &&
            declare(DeclareParameterSlider(&polling_, PollingParameter, "Polling Interval", "Polling Interval", drpc::DefaultPollingValue)) &&
            declare(DeclareParameterSlider(&volumeThreshold_, VolumeThresholdParameter, "Volume Threshold", "Volume Threshold", .8f)) &&
            declare(DeclareParameterSlider(&displayMode_, DisplayModeParameter, "Display Mode", "Display Mode", 0.f)) &&
            declare(DeclareParameterButton(&developerButton_, DeveloperParameter, kDeveloperLabel, kDeveloperLabel)) &&
            declare(DeclareParameterButton(&versionButton_, VersionParameter, kVersionLabel.c_str(), kVersionTag.c_str()));
        if (!ok) {
            Log("OnLoad failed while declaring parameters", hr);
            Shutdown();
            return hr;
        }
        PublishSettings();
        UpdateDeckIndicator(0);
        drpc::LogEvent(drpc::LogLevel::Info, "Bridge", "Plugin loaded v%s; controlled by Enable Discord RPC", kVersion);
        if (enabled_) {
            hr = StartRuntime();
            if (FAILED(hr)) {
                Shutdown();
                return hr;
            }
        }
        return S_OK;
    }

    HRESULT StartRuntime() {
        std::lock_guard lock(runtimeMutex_);
        if (!owns_ || !cb) return E_UNEXPECTED;
        if (worker_.joinable()) {
            if (workerRunning_.load()) return S_FALSE;
            Log("Re-enabling Discord RPC after worker exit; reclaiming stopped worker");
            StopRuntime();
        }
        try {
            failedQueries_.clear();
            current_ = {};
            currentRevision_.reset();
            metadataRetryPath_.clear();
            metadataRetryRevision_ = 0;
            metadataRetryAt_ = {};
            historyPending_.reset();
            historyRecorded_.reset();
            historyDeadline_ = {};
            historySharedAt_ = {};
            historyWriteQueue_.clear();
            historyWriteRetryAt_ = {};
            sandboxActive_ = false;
            frozenProgress_.reset();
            frozenProgressTrack_ = {};
            frozenProgressAt_ = {};
            presence_ = {};
            PublishSettings();

            stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            wakeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!stopEvent_ || !wakeEvent_) {
                const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
                StopRuntime();
                return error;
            }

            drpc::LogEvent(drpc::LogLevel::Info, "Lifecycle",
                "=== Session started: Discord RPC v%s (x64, UTC) ===", kVersion);
            drpc::LogEvent(drpc::LogLevel::Info, "Lifecycle",
                "Config: source=%s polling=%ums volume_threshold=%d%% display_mode=%s features=[cover=%s text=%s progress=%s show_paused=%s cache=%s together=%s]",
                SourceName(drpc::DeckFromSlider(deck_)), pollingMs_.load(), thresholdPercent_.load(),
                drpc::DisplayModeName(displayModeValue_.load()), shareCover_ ? "on" : "off", shareInfo_ ? "on" : "off",
                shareProgress_ ? "on" : "off", showWhenPaused_ ? "on" : "off",
                coverCache_ ? "on" : "off", publishTogether_ ? "on" : "off");
            workerRunning_.store(true);
            worker_ = std::thread([this] { Run(); });
            return S_OK;
        } catch (...) {
            Log("Discord RPC startup failed", E_FAIL);
            StopRuntime();
            return E_FAIL;
        }
    }

    ULONG VDJ_API Release() override { delete this; return 0; }

    HRESULT VDJ_API OnGetUserInterface(TVdjPluginInterface8* pluginInterface) override {
        if (!pluginInterface) return E_POINTER;
        *pluginInterface = {};

        const HRSRC xmlResource = FindResourceW(g_module, MAKEINTRESOURCEW(IDR_DRPC_UI_XML), L"XML");
        const HRSRC imageResource = FindResourceW(g_module, MAKEINTRESOURCEW(IDR_DRPC_UI_PNG), L"PNG");
        if (!xmlResource || !imageResource) return HRESULT_FROM_WIN32(ERROR_RESOURCE_DATA_NOT_FOUND);

        const HGLOBAL xmlHandle = LoadResource(g_module, xmlResource);
        const HGLOBAL imageHandle = LoadResource(g_module, imageResource);
        if (!xmlHandle || !imageHandle) return HRESULT_FROM_WIN32(ERROR_RESOURCE_DATA_NOT_FOUND);
        const DWORD imageSize = SizeofResource(g_module, imageResource);
        const auto* xml = static_cast<const char*>(LockResource(xmlHandle));
        void* image = LockResource(imageHandle);
        if (!xml || !image || imageSize == 0 || imageSize > INT_MAX)
            return HRESULT_FROM_WIN32(ERROR_RESOURCE_DATA_NOT_FOUND);

        pluginInterface->Type = VDJINTERFACE_SKIN;
        pluginInterface->Xml = xml;
        pluginInterface->ImageBuffer = image;
        pluginInterface->ImageSize = static_cast<int>(imageSize);
        return S_OK;
    }

    HRESULT VDJ_API OnParameter(int id) override {
        if (id == EnableParameter) {
            enabled_ = enabled_ != 0;
            PublishSettings();
            if (enabled_) return StartRuntime();
            std::lock_guard lock(runtimeMutex_);
            StopRuntime();
            UpdateDeckIndicator(0);
            Log("Discord RPC disabled; polling stopped, artwork tasks cancelled, Discord session closed");
            return S_OK;
        }
        if (id == DisplayModeParameter) displayMode_ = std::isfinite(displayMode_) ? std::clamp(displayMode_, 0.f, 1.f) : 0.f;
        if (id == VolumeThresholdParameter) volumeThreshold_ = std::isfinite(volumeThreshold_) ? std::clamp(volumeThreshold_, 0.f, 1.f) : .8f;
        if (id == CoverParameter) shareCover_ = shareCover_ != 0;
        if (id == TextParameter) shareInfo_ = shareInfo_ != 0;
        if (id == ProgressParameter) shareProgress_ = shareProgress_ != 0;
        if (id == ShowPausedParameter) showWhenPaused_ = showWhenPaused_ != 0;
        if (id == CoverCacheParameter) coverCache_ = coverCache_ != 0;
        if (id == PublishTogetherParameter) publishTogether_ = publishTogether_ != 0;
        if (id == DeveloperParameter) {
            if (developerButton_ && !developerHeld_)
                OpenProjectPage(kProjectUrl.c_str(), "Project repository");
            developerHeld_ = developerButton_ != 0;
        }
        if (id == VersionParameter) {
            if (versionButton_ && !versionHeld_)
                OpenProjectPage(kReleaseUrl.c_str(), "Version release");
            versionHeld_ = versionButton_ != 0;
        }
        if (id == SourceParameter) {
            deck_ = std::isfinite(deck_) ? std::clamp(deck_, 0.f, 1.f) : drpc::MasterPosition;
        }
        if (id == PollingParameter) {
            polling_ = std::isfinite(polling_) ? std::clamp(polling_, 0.f, 1.f) : drpc::DefaultPollingValue;
        }
        if (PublishSettings()) Wake();
        return S_OK;
    }

    HRESULT VDJ_API OnGetParameterString(int id, char* text, int size) override {
        if (!text || size <= 0) return E_INVALIDARG;
        if (id == EnableParameter) {
            _snprintf_s(text, size, _TRUNCATE, "%s", !enabled_ ? "Disabled" :
                workerRunning_.load() ? "Enabled" : "Worker stopped; re-enable Discord RPC");
            return S_OK;
        }
        if (id == DeveloperParameter) {
            _snprintf_s(text, size, _TRUNCATE, "%s", kDeveloperLabel);
            return S_OK;
        }
        if (id == PollingParameter) {
            _snprintf_s(text, size, _TRUNCATE, "%u ms", drpc::PollingMilliseconds(polling_));
            return S_OK;
        }
        if (id == DisplayModeParameter) {
            _snprintf_s(text, size, _TRUNCATE, "%s", drpc::DisplayModeName(drpc::DisplayModeFromSlider(displayMode_)));
            return S_OK;
        }
        if (id == VolumeThresholdParameter) {
            const int percent = thresholdPercent_.load();
            if (percent) _snprintf_s(text, size, _TRUNCATE, "%d%%", percent);
            else _snprintf_s(text, size, _TRUNCATE, "Off (0%%)");
            return S_OK;
        }
        if (id == CoverParameter || id == TextParameter || id == ProgressParameter ||
            id == ShowPausedParameter || id == CoverCacheParameter || id == PublishTogetherParameter) {
            const int value = id == CoverParameter ? shareCover_ :
                id == TextParameter ? shareInfo_ :
                id == ProgressParameter ? shareProgress_ :
                id == ShowPausedParameter ? showWhenPaused_ :
                id == CoverCacheParameter ? coverCache_ : publishTogether_;
            _snprintf_s(text, size, _TRUNCATE, "%s", value ? "Enabled" : "Disabled");
            return S_OK;
        }
        if (id == VersionParameter) {
            _snprintf_s(text, size, _TRUNCATE, "%s", kVersionLabel.c_str());
            return S_OK;
        }
        if (id != SourceParameter) return E_NOTIMPL;
        _snprintf_s(text, size, _TRUNCATE, "%s", SourceName(drpc::DeckFromSlider(deck_)));
        return S_OK;
    }

private:
    int enabled_ = 1;
    int shareCover_ = 1, shareInfo_ = 1;
    int shareProgress_ = 1, showWhenPaused_ = 0;
    int coverCache_ = 0, publishTogether_ = 1;
    std::atomic<unsigned> sharingFlags_{3};
    std::atomic<unsigned> coverRevision_{0};
    std::atomic<bool> progressEnabled_{true};
    std::atomic<bool> showPausedEnabled_{false};
    std::atomic<bool> coverCacheEnabled_{false};
    std::atomic<bool> publishTogetherEnabled_{true};

    float deck_ = 1.f, polling_ = drpc::DefaultPollingValue;
    float volumeThreshold_ = .8f, displayMode_ = 0.f;
    std::atomic<unsigned> pollingMs_{100};
    std::atomic<int> thresholdPercent_{80};
    std::atomic<drpc::DisplayMode> displayModeValue_{drpc::DisplayMode::VirtualDJ};
    std::atomic<unsigned> settings_{1};

    int developerButton_ = 0, versionButton_ = 0;
    bool developerHeld_ = false, versionHeld_ = false;
    int indicatedDeck_ = -1;

    bool owns_ = false;
    std::mutex runtimeMutex_;
    std::thread worker_;
    std::atomic<bool> workerRunning_{false};
    HANDLE stopEvent_ = nullptr;
    HANDLE wakeEvent_ = nullptr;

    drpc::CurrentSelector current_;
    std::optional<unsigned> currentRevision_;
    bool sandboxActive_ = false;
    std::set<std::string> failedQueries_;
    std::string metadataRetryPath_;
    unsigned metadataRetryRevision_ = 0;
    std::chrono::steady_clock::time_point metadataRetryAt_{};

    std::optional<drpc::ProgressTiming> frozenProgress_;
    drpc::Track frozenProgressTrack_;
    std::chrono::steady_clock::time_point frozenProgressAt_{};

    struct PublishedPresenceState {
        bool active = false;
        bool playing = false;
        int statusDisplayType = 0;
        std::string name, details, state, largeImage, largeText, smallImage, smallText;
        bool hasTimestamps = false;
        std::optional<std::int64_t> lastSentEndMs;
        std::optional<std::int64_t> lastPausedElapsedMs;
        std::chrono::steady_clock::time_point nextProgressSyncAt{};
        std::chrono::steady_clock::time_point lastProgressAt{};
        unsigned progressSamples = 0;
    } presence_;

    std::optional<drpc::Track> historyPending_;
    std::optional<drpc::Track> historyRecorded_;
    std::chrono::steady_clock::time_point historyDeadline_{};
    SYSTEMTIME historySharedAt_{};
    struct TargetHistoryRecord {
        drpc::Track track;
        SYSTEMTIME sharedAt{};
    };
    std::deque<TargetHistoryRecord> historyWriteQueue_;
    std::chrono::steady_clock::time_point historyWriteRetryAt_{};

    void RecordQuery(const std::string& query, HRESULT result) {
        if (result != S_OK) {
            if (result == S_FALSE) {
                if (failedQueries_.insert(query).second)
                    drpc::LogEvent(drpc::LogLevel::Debug, "Host",
                        "VirtualDJ returned no value for %s; repeated messages omitted", query.c_str());
                return;
            }
            if (failedQueries_.insert(query).second)
                drpc::LogEvent(drpc::LogLevel::Warning, "Host",
                    "Could not read VirtualDJ value: %s; error code=0x%08lX; repeated messages omitted until recovery",
                    query.c_str(), static_cast<unsigned long>(result));
        } else if (failedQueries_.erase(query)) {
            drpc::LogEvent(drpc::LogLevel::Info, "Host", "VirtualDJ value is available again: %s", query.c_str());
        }
    }

    bool PublishSettings() noexcept {
        const int threshold = std::isfinite(volumeThreshold_) ?
            static_cast<int>(std::lround(std::clamp(volumeThreshold_, 0.f, 1.f) * 100.f)) : 80;
        const bool thresholdChanged = thresholdPercent_.exchange(threshold) != threshold;
        if (thresholdChanged) drpc::LogEvent(drpc::LogLevel::Info, "Settings",
            "Volume Threshold changed; percent=%d; zero_disables=true", threshold);

        const unsigned selection = (enabled_ ? 1u : 0u) | (static_cast<unsigned>(drpc::DeckFromSlider(deck_)) << 8);
        const unsigned previous = settings_.load();
        if ((previous & 0xffffu) != selection) {
            settings_.store(((previous + 0x10000u) & 0xffff0000u) | selection);
            drpc::LogEvent(drpc::LogLevel::Info, "Settings",
                "Enable Discord RPC or Source changed; Enable=%s; Source=%s",
                enabled_ ? "Enabled" : "Disabled", SourceName(drpc::DeckFromSlider(deck_)));
        }

        const unsigned flags = (shareCover_ ? 1u : 0u) | (shareInfo_ ? 2u : 0u);
        const unsigned oldFlags = sharingFlags_.exchange(flags);
        const bool useCoverCache = coverCache_ != 0;
        const bool coverCacheChanged = coverCacheEnabled_.exchange(useCoverCache) != useCoverCache;
        if (coverCacheChanged) drpc::LogEvent(drpc::LogLevel::Info, "Settings",
            "Use Cover Cache changed; state=%s", useCoverCache ? "Enabled" : "Disabled");
        if (((oldFlags ^ flags) & 1u) || coverCacheChanged) coverRevision_.fetch_add(1);

        const bool publishTogether = publishTogether_ != 0;
        const bool publishTogetherChanged = publishTogetherEnabled_.exchange(publishTogether) != publishTogether;
        if (publishTogetherChanged) drpc::LogEvent(drpc::LogLevel::Info, "Settings",
            "Publish Together changed; state=%s", publishTogether ? "Enabled" : "Disabled");
        if (oldFlags != flags) drpc::LogEvent(drpc::LogLevel::Info, "Settings",
            "Features changed; Share Cover=%s; Share Text=%s",
            shareCover_ ? "Enabled" : "Disabled", shareInfo_ ? "Enabled" : "Disabled");

        const unsigned interval = drpc::PollingMilliseconds(polling_);
        const bool intervalChanged = pollingMs_.exchange(interval) != interval;
        if (intervalChanged) drpc::LogEvent(drpc::LogLevel::Info, "Settings",
            "Polling Interval changed; milliseconds=%u", interval);
        const bool progressChanged = progressEnabled_.exchange(shareProgress_ != 0) != (shareProgress_ != 0);
        if (progressChanged) drpc::LogEvent(drpc::LogLevel::Info, "Settings",
            "Share Progress changed; state=%s", shareProgress_ ? "Enabled" : "Disabled");
        const bool showPausedChanged = showPausedEnabled_.exchange(showWhenPaused_ != 0) != (showWhenPaused_ != 0);
        if (showPausedChanged) drpc::LogEvent(drpc::LogLevel::Info, "Settings",
            "Show When Paused changed; state=%s", showWhenPaused_ ? "Enabled" : "Disabled");
        const auto mode = drpc::DisplayModeFromSlider(displayMode_);
        const bool modeChanged = displayModeValue_.exchange(mode) != mode;
        if (modeChanged) drpc::LogEvent(drpc::LogLevel::Info, "Settings",
            "Display Mode changed; mode=%s", drpc::DisplayModeName(mode));

        return (previous & 0xffffu) != selection || intervalChanged || progressChanged ||
            showPausedChanged || oldFlags != flags || modeChanged || publishTogetherChanged ||
            coverCacheChanged || thresholdChanged;
    }

    void Wake() noexcept {
        std::lock_guard lock(runtimeMutex_);
        if (wakeEvent_) SetEvent(wakeEvent_);
    }

    bool StopRequested() const noexcept {
        return stopEvent_ && WaitForSingleObject(stopEvent_, 0) == WAIT_OBJECT_0;
    }

    void UpdateDeckIndicator(int deck) noexcept {
        if (indicatedDeck_ == deck || !cb || StopRequested()) return;
        char command[64]{};
        _snprintf_s(command, sizeof(command), _TRUNCATE, "set '$DiscordRPC_PublishedDeck' %d", deck);
        try {
            if (SendCommand(command) == S_OK) indicatedDeck_ = deck;
        } catch (...) {}
    }

    void OpenProjectPage(const char* url, const char* pageName) {
        const auto wideUrl = drpc::Utf8ToWide(url);
        SHELLEXECUTEINFOW open{sizeof(open)};
        open.fMask = SEE_MASK_ASYNCOK | SEE_MASK_FLAG_NO_UI;
        open.lpVerb = L"open";
        open.lpFile = wideUrl.c_str();
        open.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&open))
            drpc::LogEvent(drpc::LogLevel::Warning, "UI", "%s page launch failed; Windows error code=0x%08lX",
                pageName, GetLastError());
        else drpc::LogEvent(drpc::LogLevel::Info, "UI", "%s page launch requested", pageName);
    }

    void StopRuntime() noexcept {
        if (stopEvent_) SetEvent(stopEvent_);
        if (wakeEvent_) SetEvent(wakeEvent_);
        if (worker_.joinable()) worker_.join();
        workerRunning_.store(false);
        if (stopEvent_) { CloseHandle(stopEvent_); stopEvent_ = nullptr; }
        if (wakeEvent_) { CloseHandle(wakeEvent_); wakeEvent_ = nullptr; }
    }

    void Shutdown() noexcept {
        std::lock_guard lock(runtimeMutex_);
        if (owns_) Log("Plugin shutdown requested");
        StopRuntime();
        if (owns_) {
            owns_ = false;
            g_owned.store(false);
            Log("Plugin released; worker stopped");
            drpc::CloseLog();
        }
    }

    bool Number(const std::string& query, double& value) {
        value = 0;
        const HRESULT result = GetInfo(query.c_str(), &value);
        RecordQuery(query, result == S_OK && !std::isfinite(value) ? E_INVALIDARG : result);
        if (result == S_OK && std::isfinite(value)) return true;
        value = 0;
        return false;
    }

    HRESULT ReadText(const std::string& query, std::string& output) {
        char value[8192]{};
        const HRESULT result = GetStringInfo(query.c_str(), value, sizeof(value));
        RecordQuery(query, result);
        if (result != S_OK) { output.clear(); return result; }
        value[sizeof(value) - 1] = 0;
        output = value;
        return S_OK;
    }

    bool TryText(const std::string& query, std::string& output) {
        return ReadText(query, output) == S_OK;
    }

    std::string Text(const std::string& query) {
        std::string result;
        TryText(query, result);
        return result;
    }

    int SelectCurrent(unsigned revision) {
        if (currentRevision_ != revision) {
            current_ = {};
            currentRevision_ = revision;
        }
        double value{};
        const int threshold = thresholdPercent_.load();
        for (int deck = 1; deck <= 4; ++deck) {
            auto& sample = current_.samples[deck - 1];
            const auto prefix = "deck " + std::to_string(deck) + " ";
            if (Number(prefix + "is_audible", value)) sample.audible = value != 0;
            if (!sample.audible) continue;
            std::string path;
            if (TryText(prefix + "get_filepath", path)) {
                if (path.starts_with("error:")) path.clear();
                if (path != sample.path) {
                    sample.path = std::move(path);
                    sample.volume = 0;
                }
            }
            if (threshold && !sample.path.empty() && !current_.Contains(deck, sample.path) &&
                Number(prefix + "get_volume", value))
                sample.volume = static_cast<int>(std::lround(std::clamp(value, 0., 1.) * 100.));
        }
        return current_.Select(threshold);
    }

    drpc::Track CheckCurrentSlots(int knownEmpty, unsigned revision, const drpc::Track* displayed) {
        drpc::Track result;
        result.deck = 0;
        result.revision = revision;
        bool allEmpty = true;
        for (int deck = 1; deck <= 4; ++deck) {
            if (deck == knownEmpty) continue;
            double loaded{};
            if (!Number("deck " + std::to_string(deck) + " loaded", loaded)) return result;
            if (loaded != 0) allEmpty = false;
        }
        if (allEmpty) {
            result.empty = true;
            current_ = {};
        } else if (knownEmpty && displayed && knownEmpty == displayed->deck) {
            result = *displayed;
            result.detached = true;
            result.playing = false;
        }
        return result;
    }

    drpc::Track ReadTrack(unsigned settings, const drpc::Track& previous, const drpc::Track* displayed = nullptr) {
        drpc::Track track;
        track.deck = static_cast<int>((settings >> 8) & 0xff);
        track.revision = settings >> 16;
        const bool automatic = track.deck == drpc::CurrentSource;
        std::string expectedPath;
        if (automatic) {
            track.deck = SelectCurrent(track.revision);
            if (track.deck) expectedPath = current_.samples[track.deck - 1].path;
            else {
                if (!displayed || !displayed->loaded || displayed->revision != track.revision)
                    return CheckCurrentSlots(0, track.revision, displayed);
                track.deck = displayed->deck;
                expectedPath = displayed->path;
            }
        } else if (track.deck == 0 || track.deck == 5 || track.deck == 6) {
            double master{};
            const char* query = track.deck == 5 ? "deck left get_deck" :
                track.deck == 6 ? "deck right get_deck" : "get_activedeck";
            if (!Number(query, master) || master < 1 || master > 99 || std::floor(master) != master) {
                track.deck = 0;
                return track;
            }
            track.deck = static_cast<int>(master);
        }
        const auto prefix = "deck " + std::to_string(track.deck) + " ";
        double loaded{}, playing{};
        if (!Number(prefix + "loaded", loaded)) return track;
        if (loaded == 0) {
            if (automatic) return CheckCurrentSlots(track.deck, track.revision, displayed);
            track.empty = true;
            return track;
        }
        if (!Number(prefix + "play", playing)) return track;
        track.loaded = true;
        track.playing = playing != 0;
        track.path = Text(prefix + "get_filepath");
        if (track.path.empty() || track.path.starts_with("error:")) { track.loaded = false; return track; }
        if (automatic && track.path != expectedPath) {
            if (current_.queue.empty() && displayed) {
                track = *displayed;
                track.detached = true;
                track.playing = false;
            } else track.loaded = false;
            return track;
        }
        if (!(sharingFlags_.load() & 2u)) {
        } else if ((track.SameIdentity(previous) || (automatic && track.SameMedia(previous))) && previous.metadataRead) {
            track.metadataRead = true;
            track.title = previous.title; track.artist = previous.artist; track.album = previous.album;
        } else if ((track.SameIdentity(previous) || (automatic && track.SameMedia(previous))) &&
            metadataRetryPath_ == track.path && metadataRetryRevision_ == track.revision &&
            std::chrono::steady_clock::now() < metadataRetryAt_) {
            track.title = previous.title; track.artist = previous.artist; track.album = previous.album;
        } else {
            const bool sameMetadataTrack = track.SameIdentity(previous) || (automatic && track.SameMedia(previous));
            if (sameMetadataTrack) {
                track.title = previous.title;
                track.artist = previous.artist;
                track.album = previous.album;
            }
            const auto stableTextResult = [](HRESULT result) {
                return SUCCEEDED(result) || result == E_NOTIMPL;
            };
            std::string title;
            const HRESULT titleResult = ReadText(prefix + "get_title_remix", title);
            bool metadataReady = stableTextResult(titleResult);
            if (titleResult == S_OK) track.title = title;
            if (titleResult != S_OK || title.empty()) {
                std::string baseTitle;
                const HRESULT baseTitleResult = ReadText(prefix + "get_title", baseTitle);
                metadataReady = stableTextResult(baseTitleResult) && metadataReady;
                if (baseTitleResult == S_OK) track.title = std::move(baseTitle);
            }
            std::string artist;
            const HRESULT artistResult = ReadText(prefix + "get_artist", artist);
            metadataReady = stableTextResult(artistResult) && metadataReady;
            if (artistResult == S_OK) track.artist = std::move(artist);
            std::string album;
            const HRESULT albumResult = ReadText(prefix + "get_album", album);
            metadataReady = stableTextResult(albumResult) && metadataReady;
            if (albumResult == S_OK) track.album = std::move(album);
            if (track.title.empty()) {
                std::string filename;
                const HRESULT filenameResult = ReadText(prefix + "get_filename", filename);
                metadataReady = stableTextResult(filenameResult) && metadataReady;
                if (filenameResult == S_OK) track.title = std::move(filename);
            }
            if (track.title.empty()) track.title = "VirtualDJ - Deck " + std::to_string(track.deck);
            track.metadataRead = metadataReady;
            if (metadataReady) {
                metadataRetryPath_.clear();
                metadataRetryRevision_ = 0;
                metadataRetryAt_ = {};
            } else {
                metadataRetryPath_ = track.path;
                metadataRetryRevision_ = track.revision;
                metadataRetryAt_ = std::chrono::steady_clock::now() + kMetadataRetryInterval;
            }
        }

        double stillLoaded{};
        if (!Number(prefix + "loaded", stillLoaded) || !stillLoaded ||
            Text(prefix + "get_filepath") != track.path) track.loaded = false;
        return track;
    }

    struct ProgressSample {
        std::optional<drpc::ProgressTiming> timing;
        const char* missingReason;
    };

    ProgressSample FrozenProgress() const {
        if (!progressEnabled_.load()) return {{}, "disabled"};
        return {frozenProgress_, "no_snapshot"};
    }

    ProgressSample ReadAdjustedProgress(const drpc::Track& track) {
        if (!progressEnabled_.load()) return {{}, "disabled"};
        if (!track.loaded) return {{}, "unloaded"};
        if (track.detached) {
            if (frozenProgressTrack_.SameIdentity(track)) return {frozenProgress_, "no_snapshot"};
            return {{}, "detached"};
        }
        const auto prefix = "deck " + std::to_string(track.deck) + " ";
        double elapsed{}, total{}, reverse{};
        if (!Number(prefix + "get_time 'elapsed'", elapsed) ||
            !Number(prefix + "get_time 'total'", total) ||
            !Number(prefix + "reverse", reverse))
            return {{}, "query_failed"};
        double loaded{};
        if (!Number(prefix + "loaded", loaded) || !loaded ||
            Text(prefix + "get_filepath") != track.path)
            return {{}, "validation_changed"};
        auto timing = drpc::MakeAdjustedProgress(elapsed, total, reverse != 0);
        if (timing) {
            frozenProgress_ = timing;
            frozenProgressTrack_ = track;
            frozenProgressAt_ = std::chrono::steady_clock::now();
        }
        return {timing, reverse != 0 ? "reverse" : "invalid_time"};
    }

    struct ArtworkState {
        explicit ArtworkState(std::function<void()> ready) : worker(std::move(ready)) {}
        using Clock = std::chrono::steady_clock;
        drpc::ArtworkWorker worker;
        std::uint64_t ticket = 0;
        bool pending = false;
        bool waitExpired = false;
        bool active = true;
        unsigned revision = 0;
        Clock::time_point deadline{};
        std::optional<drpc::Track> waitingTrack;
        std::string preparedUrl;
        std::optional<drpc::Track> preparedTrack;
        std::string activeUrl;

        void CancelRequest() {
            if (ticket) worker.Cancel();
            ticket = 0;
            pending = false;
            waitExpired = false;
        }
        void DiscardPrepared() {
            preparedUrl.clear();
            preparedTrack.reset();
        }
        void Cancel() {
            CancelRequest();
            DiscardPrepared();
        }
    };

    bool SandboxReported() {
        double value{};
        return Number("sandbox", value) ? value != 0 : sandboxActive_;
    }

    bool InSandbox(ArtworkState& artwork) {
        const bool active = SandboxReported();
        if (active == sandboxActive_) return active;
        sandboxActive_ = active;
        if (sandboxActive_) {
            if (artwork.waitingTrack) {
                artwork.Cancel();
                artwork.waitingTrack.reset();
            }
            Log("Sandbox entered; keeping the published Discord status");
        } else {
            Log("Sandbox exited; refreshing the selected source and progress");
        }
        return sandboxActive_;
    }

    std::string PrepareArtwork(const drpc::Track& track, bool changed, ArtworkState& artwork,
        unsigned settings, bool limitWait) {
        if (!(sharingFlags_.load() & 1u)) return {};
        const unsigned revision = coverRevision_.load();
        if (changed || !artwork.active || artwork.revision != revision) {
            artwork.active = true;
            artwork.revision = revision;
            artwork.waitExpired = false;
            if (changed || !artwork.waitingTrack)
                artwork.deadline = ArtworkState::Clock::now() + kPublishTogetherTimeout;
            const bool online = drpc::IsNetSearchPath(track.path);
            const bool searchCache = !online && coverCacheEnabled_.load();
            const auto home = online || searchCache ? Text("get_vdj_folder") : std::string{};
            if (searchCache && home.empty())
                Log("VirtualDJ cover cache lookup skipped: VirtualDJ data folder is unavailable");
            std::string cacheKey;
            if (searchCache && !home.empty()) {
                const auto prefix = "deck " + std::to_string(track.deck) + " ";
                const auto artist = Text(prefix + "get_artist");
                const auto title = Text(prefix + "get_title");
                if (!title.empty() && Text(prefix + "get_filepath") == track.path)
                    cacheKey = artist + " - " + title;
            }
            artwork.ticket = artwork.worker.Request(track.path, home, std::move(cacheKey));
            artwork.pending = true;
        }
        if (!artwork.pending) return {};
        if (limitWait && ArtworkState::Clock::now() >= artwork.deadline) {
            artwork.waitExpired = true;
            Log("Publish Together timed out after five seconds; publishing now and continuing artwork upload in background");
            return {};
        }
        auto result = artwork.worker.Take();
        if (!result || result->ticket != artwork.ticket) {
            if (!artwork.worker.Running()) {
                artwork.pending = false;
                Log("Artwork worker exited; no retry for this track; next track or re-enable will restart artwork");
            }
            return {};
        }
        artwork.pending = false;
        if (settings_.load() != settings || !(sharingFlags_.load() & 1u) ||
            coverRevision_.load() != revision || (limitWait && ArtworkState::Clock::now() >= artwork.deadline))
            return {};
        if (result->url.empty()) {
            Log("No cover URL available; falling back to default asset for this track");
            return {};
        }
        return std::move(result->url);
    }

    bool RecordTarget(const TargetHistoryRecord& record) noexcept {
#ifdef DRPC_TESTING
        if (!g_module && historyDirectoryOverride_.empty()) return false;
#else
        if (!g_module) return false;
#endif
        try {
            fs::path directory = HistoryDirectory();
#ifdef DRPC_TESTING
            if (!historyDirectoryOverride_.empty()) directory = historyDirectoryOverride_;
#endif
            if (directory.empty()) return false;
            fs::create_directories(directory);
            const auto& now = record.sharedAt;
            wchar_t filename[16]{};
            swprintf_s(filename, L"%04u-%02u-%02u.txt", now.wYear, now.wMonth, now.wDay);
            char time[12]{};
            sprintf_s(time, "%02u:%02u:%02u", now.wHour, now.wMinute, now.wSecond);
            auto artist = record.track.artist;
            auto title = record.track.title;
            if (title.empty()) title = drpc::WideToUtf8(fs::path(drpc::Utf8ToWide(record.track.path)).stem().wstring());
            for (auto* value : {&artist, &title})
                for (auto& ch : *value) if (ch == '\r' || ch == '\n') ch = ' ';
            std::ofstream file(directory / filename, std::ios::app | std::ios::binary);
            file << time << ' ' << artist << " - " << title << "\r\n" << record.track.path << "\r\n";
            file.close();
            if (!file) {
                Log("Could not append Discord RPC target history", E_FAIL);
                return false;
            }
            return true;
        } catch (...) {
            Log("Could not record Discord RPC target history", E_FAIL);
            return false;
        }
    }

    static bool SameHistoryTarget(const drpc::Track& a, const drpc::Track& b) noexcept {
        return a.loaded && b.loaded && a.path == b.path && a.revision == b.revision;
    }

    void RetryTargetHistory() noexcept {
        if (historyWriteQueue_.empty()) return;
        const auto now = std::chrono::steady_clock::now();
        if (now < historyWriteRetryAt_) return;
        while (!historyWriteQueue_.empty()) {
            if (!RecordTarget(historyWriteQueue_.front())) {
                historyWriteRetryAt_ = now + kHistoryWriteRetryInterval;
                return;
            }
            historyWriteQueue_.pop_front();
        }
        historyWriteRetryAt_ = {};
    }

    void FlushTargetHistory() noexcept {
        if (historyPending_) {
            if (historyWriteQueue_.size() >= kMaxHistoryWriteQueue) {
                historyWriteQueue_.pop_front();
                Log("Target history retry queue was full; oldest pending record discarded", E_OUTOFMEMORY);
            }
            TargetHistoryRecord record{*historyPending_, historySharedAt_};
            if (!record.sharedAt.wYear) GetLocalTime(&record.sharedAt);
            historyWriteQueue_.push_back(std::move(record));
            historyRecorded_ = *historyPending_;
            historyPending_.reset();
            historyDeadline_ = {};
            historySharedAt_ = {};
        }
        RetryTargetHistory();
    }

    // 历史跟随已验证的选曲, 不跟随仍在等待封面的 Discord 卡片.
    // Track visits independently of the card that may still be waiting for artwork.
    void UpdateTargetHistory(const drpc::Track& track, bool shareInfo, bool selected, const char* source) noexcept {
        if (selected) {
            if (historyPending_) FlushTargetHistory();
            GetLocalTime(&historySharedAt_);
            historyDeadline_ = std::chrono::steady_clock::now() + kHistoryMetadataTimeout;
            drpc::LogEvent(drpc::LogLevel::Info, "Session",
                "Track selected; deck=%d source=%s state=%s text=%s metadata=%s",
                track.deck, source, track.playing ? "Playing" : "Paused", shareInfo ? "on" : "off",
                shareInfo ? (track.metadataRead ? "complete" : "partial") : "skipped");
        } else if (!historyPending_ || !SameHistoryTarget(*historyPending_, track)) return;
        historyPending_ = track;
        if (!shareInfo || track.metadataRead || std::chrono::steady_clock::now() >= historyDeadline_)
            FlushTargetHistory();
    }

    bool EnsureConnected(drpc::DiscordRPCClient& ipc, std::chrono::steady_clock::time_point& nextConnectAt) {
        if (ipc.IsConnected()) {
            if (ipc.PumpIncoming(stopEvent_)) return true;
            if (!StopRequested()) drpc::LogEvent(drpc::LogLevel::Warning, "IPC",
                "Discord IPC connection lost; retrying in 5 seconds");
            presence_ = {};
            nextConnectAt = std::chrono::steady_clock::now() + kIpcReconnectCooldown;
            return false;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now < nextConnectAt) return false;
        bool connected = false;
#ifdef DRPC_TESTING
        if (!ipcPipeOverride_.empty())
            connected = ipc.ConnectToPipe(ipcPipeOverride_, kDefaultAppId, stopEvent_);
        else
#endif
            connected = ipc.Connect(kDefaultAppId, stopEvent_);
        if (connected) {
            presence_ = {};
            return true;
        }
        nextConnectAt = now + kIpcReconnectCooldown;
        return false;
    }

    void LogActivityCleared(const char* reason) const noexcept {
        drpc::LogEvent(drpc::LogLevel::Info, "Session", "Activity clear sent; reason=%s", reason);
        if (presence_.hasTimestamps)
            drpc::LogEvent(drpc::LogLevel::Debug, "Progress", "Timeline cleared; reason=%s", reason);
    }

    void ClearDiscordPresence(drpc::DiscordRPCClient& ipc, std::chrono::steady_clock::time_point& nextConnectAt,
        const char* reason) {
        if (!presence_.active) return;
        if (ipc.IsConnected()) {
            if (ipc.ClearActivity(stopEvent_)) LogActivityCleared(reason);
            else {
                drpc::LogEvent(drpc::LogLevel::Warning, "IPC", "Activity clear failed; reason=%s", reason);
                ipc.Disconnect();
                nextConnectAt = std::chrono::steady_clock::now() + kIpcReconnectCooldown;
            }
        }
        presence_ = {};
    }

    // 仅在 IPC 发送成功后记录, 不额外查询宿主. / Log successful sends only, without extra host queries.
    void LogProgressSent(const drpc::Track& track, const ProgressSample& sample,
        const drpc::ActivityPayload& payload, bool newTrack, bool correction,
        std::chrono::steady_clock::time_point now) noexcept {
        if (!sample.timing) {
            if (presence_.hasTimestamps)
                drpc::LogEvent(drpc::LogLevel::Debug, "Progress", "Timeline cleared; reason=%s", sample.missingReason);
            presence_.progressSamples = 0;
            return;
        }
        const auto& timing = *sample.timing;
        const bool stateChanged = presence_.playing != track.playing;
        const char* reason = !presence_.active ? "initial" : newTrack ? "identity" :
            stateChanged ? "state" : !presence_.hasTimestamps ? "restored" : correction ? "drift" :
            presence_.largeImage != payload.largeImage ? "artwork" : "activity";
        // 正值表示新位置更靠前. / Positive drift means the new position is further ahead.
        std::int64_t drift = 0;
        if (!newTrack && !stateChanged && presence_.hasTimestamps) {
            if (track.playing && presence_.lastSentEndMs && payload.endMs)
                drift = *presence_.lastSentEndMs - *payload.endMs;
            else if (!track.playing && presence_.lastPausedElapsedMs)
                drift = timing.elapsedMs - *presence_.lastPausedElapsedMs;
        }
        const double interval = presence_.hasTimestamps ?
            std::chrono::duration<double>(now - presence_.lastProgressAt).count() : 0.0;
        char position[32]{}, duration[32]{};
        FormatClockMs(position, timing.elapsedMs);
        FormatClockMs(duration, timing.totalMs);
        drpc::LogEvent(drpc::LogLevel::Debug, "Progress",
            "Timeline sent; deck=%d state=%s reason=%s pos=%s/%s (%lld/%lldms) drift=%+lldms mode=Adjusted samples=%u dt=%.2fs",
            track.deck, track.playing ? "Playing" : "Paused", reason, position, duration,
            timing.elapsedMs, timing.totalMs, drift, presence_.progressSamples, interval);
        presence_.lastProgressAt = now;
        presence_.progressSamples = 0;
    }

    void SyncPresence(drpc::DiscordRPCClient& ipc, std::chrono::steady_clock::time_point& nextConnectAt,
        const drpc::Track& track, const std::string& coverUrl, const ProgressSample& sample, bool newTrack = false) {
        if (!EnsureConnected(ipc, nextConnectAt)) return;
        const bool showPaused = showPausedEnabled_.load();
        if (!track.loaded || (!track.playing && !showPaused)) {
            ClearDiscordPresence(ipc, nextConnectAt, !track.loaded ? "unloaded" : track.detached ? "detached" : "paused");
            return;
        }

        const bool shareInfo = (sharingFlags_.load() & 2u) != 0;
        const bool shareCover = (sharingFlags_.load() & 1u) != 0;
        const auto mode = displayModeValue_.load();

        drpc::ActivityPayload payload;
        payload.type = 2; // Listening
        payload.statusDisplayType = drpc::DiscordStatusDisplayType(mode);
        if (shareInfo) {
            payload.details = drpc::FormatDiscordField(track.title);
            payload.state = drpc::FormatDiscordField(track.artist);
            payload.largeText = drpc::FormatDiscordField(track.album);
        }
        if (mode == drpc::DisplayMode::VirtualDJDeck && !track.detached && track.deck > 0)
            payload.name = "VirtualDJ Deck " + std::to_string(track.deck);
        else if (mode == drpc::DisplayMode::Title && !payload.details.empty())
            payload.name = payload.details;
        else if (mode == drpc::DisplayMode::Artist && !payload.state.empty())
            payload.name = payload.state;
        else if (mode == drpc::DisplayMode::Album && !payload.largeText.empty())
            payload.name = payload.largeText;
        payload.largeImage = (shareCover && !coverUrl.empty()) ? coverUrl : kDefaultMainAssetKey;
        payload.smallImage = kDefaultSmallAssetKey;
        payload.smallText = track.playing ? "VirtualDJ" : "Paused";

        std::optional<std::int64_t> nextEndMs;
        std::optional<std::int64_t> nextPausedElapsedMs;
        const auto& progress = sample.timing;
        const bool hasTimestamps = progress.has_value();
        if (hasTimestamps) {
            ++presence_.progressSamples;
            const auto nowEpoch = NowEpochMs();
            if (track.playing) {
                const auto ts = drpc::CalcPlayingTimestamps(nowEpoch, *progress);
                payload.startMs = ts.startMs;
                payload.endMs = ts.endMs;
                nextEndMs = ts.endMs;
            } else {
                const auto ts = drpc::CalcPausedTimestamps(nowEpoch, *progress);
                payload.startMs = ts.startMs;
                payload.endMs = ts.endMs;
                nextPausedElapsedMs = progress->elapsedMs;
            }
        }

        const bool staticChanged = !presence_.active ||
            presence_.playing != track.playing ||
            presence_.statusDisplayType != payload.statusDisplayType ||
            presence_.name != payload.name ||
            presence_.details != payload.details ||
            presence_.state != payload.state ||
            presence_.largeImage != payload.largeImage ||
            presence_.largeText != payload.largeText ||
            presence_.smallImage != payload.smallImage ||
            presence_.smallText != payload.smallText ||
            presence_.hasTimestamps != hasTimestamps;

        bool progressChanged = false;
        const auto nowSteady = std::chrono::steady_clock::now();
        if (!staticChanged && hasTimestamps && nowSteady >= presence_.nextProgressSyncAt) {
            if (track.playing && nextEndMs) {
                progressChanged = drpc::ShouldUpdateEndTimestamp(presence_.lastSentEndMs, *nextEndMs);
            } else if (!track.playing && nextPausedElapsedMs) {
                progressChanged = drpc::ShouldUpdateEndTimestamp(presence_.lastPausedElapsedMs, *nextPausedElapsedMs);
            }
        }

        if (!staticChanged && !progressChanged) return;

        if (!ipc.SetActivity(payload, stopEvent_)) {
            drpc::LogEvent(drpc::LogLevel::Warning, "IPC", "Failed to publish Discord activity; will reconnect");
            ipc.Disconnect();
            presence_ = {};
            nextConnectAt = std::chrono::steady_clock::now() + kIpcReconnectCooldown;
            return;
        }

        if (!presence_.active || newTrack || presence_.details != payload.details ||
            presence_.state != payload.state || presence_.largeText != payload.largeText) {
            drpc::LogEvent(drpc::LogLevel::Info, "Session",
                "Publishing track; deck=%d source=%s state=%s text=%s metadata=%s artwork=%s",
                track.deck, SourceName(static_cast<int>((settings_.load() >> 8) & 0xff)),
                track.playing ? "Playing" : "Paused", shareInfo ? "on" : "off",
                shareInfo ? (track.metadataRead ? "complete" : "partial") : "skipped",
                shareCover && !coverUrl.empty() ? "included" : "none");
        }
        LogProgressSent(track, sample, payload, newTrack, progressChanged, nowSteady);
        presence_.active = true;
        presence_.playing = track.playing;
        presence_.statusDisplayType = payload.statusDisplayType;
        presence_.name = std::move(payload.name);
        presence_.details = std::move(payload.details);
        presence_.state = std::move(payload.state);
        presence_.largeImage = std::move(payload.largeImage);
        presence_.largeText = std::move(payload.largeText);
        presence_.smallImage = std::move(payload.smallImage);
        presence_.smallText = std::move(payload.smallText);
        presence_.hasTimestamps = hasTimestamps;
        presence_.lastSentEndMs = nextEndMs;
        presence_.lastPausedElapsedMs = nextPausedElapsedMs;
        if (progressChanged) presence_.nextProgressSyncAt = nowSteady + kProgressCorrectionCooldown;
        else if (staticChanged) presence_.nextProgressSyncAt = {};
    }

    void Poll(drpc::DiscordRPCClient& ipc, std::chrono::steady_clock::time_point& nextConnectAt,
        drpc::Track& previous, bool& published, ArtworkState& artwork) {
        RetryTargetHistory();
        // 即使封面候选被取消或进入预听, 也按时写入已确认的曲目.
        // Honor the metadata deadline even after artwork cancellation or entry into Sandbox.
        if (historyPending_ && (std::chrono::steady_clock::now() >= historyDeadline_ || !(sharingFlags_.load() & 2u)))
            FlushTargetHistory();
        const unsigned settings = settings_.load();
        const bool enabled = (settings & 1u) != 0;

        if (!(sharingFlags_.load() & 1u) || artwork.revision != coverRevision_.load()) {
            artwork.Cancel();
            artwork.activeUrl.clear();
            artwork.active = false;
        }

        if (enabled && InSandbox(artwork)) {
            if (published) SyncPresence(ipc, nextConnectAt, previous, artwork.activeUrl, FrozenProgress());
            return;
        }

        const bool automatic = ((settings >> 8) & 0xff) == drpc::CurrentSource;
        const auto sameCard = [automatic](const drpc::Track& a, const drpc::Track& b) {
            return automatic ? a.SameMedia(b) : a.SameIdentity(b);
        };
        const auto& lastRead = artwork.waitingTrack ? *artwork.waitingTrack : previous;
        const auto read = [&](const drpc::Track& cached) {
            return ReadTrack(settings, cached, published ? &previous : nullptr);
        };
        auto track = enabled ? read(lastRead) : drpc::Track{};

        const bool available = enabled && track.loaded;
        if (!available && published && enabled && InSandbox(artwork)) return;
        if (enabled && !available && !track.empty) {
            if (!artwork.preparedUrl.empty()) artwork.CancelRequest();
            else {
                artwork.Cancel();
                artwork.waitingTrack.reset();
            }
            if (published) SyncPresence(ipc, nextConnectAt, previous, artwork.activeUrl, FrozenProgress());
            return;
        }

        const bool changed = available && (!published || !sameCard(track, previous));
        const auto source = SourceName(static_cast<int>((settings >> 8) & 0xff));
        if (available && !track.detached) {
            // 空队列只保留旧卡片, 不能把它误记为新的访问. / A retained card is not a new visit.
            const auto& lastTarget = historyPending_ ? historyPending_ : historyRecorded_;
            const bool selected = (!automatic || !current_.queue.empty()) &&
                (!lastTarget || !SameHistoryTarget(*lastTarget, track));
            if (selected && (StopRequested() || settings_.load() != settings || InSandbox(artwork))) return;
            UpdateTargetHistory(track, (sharingFlags_.load() & 2u) != 0, selected, source);
        }
        if (artwork.waitingTrack && !changed && !sameCard(track, *artwork.waitingTrack)) {
            artwork.Cancel();
            artwork.waitingTrack.reset();
        }
        const bool newVisit = artwork.waitingTrack ? !sameCard(track, *artwork.waitingTrack) : changed;
        const bool together = changed && publishTogetherEnabled_.load() && (sharingFlags_.load() & 1u);

        std::string readyUrl;
        if (!artwork.preparedUrl.empty()) {
            if (artwork.preparedTrack && sameCard(track, *artwork.preparedTrack))
                readyUrl = artwork.preparedUrl;
            else artwork.DiscardPrepared();
        }
        if (together) {
            if (readyUrl.empty()) {
                readyUrl = PrepareArtwork(track, newVisit, artwork, settings, true);
                if (!readyUrl.empty()) {
                    artwork.preparedUrl = readyUrl;
                    artwork.preparedTrack = track;
                }
            }
            if (!readyUrl.empty()) {
                auto latest = read(track);
                if (!sameCard(latest, track)) {
                    if (latest.loaded || latest.empty) artwork.DiscardPrepared();
                    artwork.waitingTrack = std::move(track);
                    return;
                }
                track = std::move(latest);
            }
            if (settings_.load() != settings || StopRequested()) return;
            if (artwork.pending && !artwork.waitExpired && publishTogetherEnabled_.load() && (sharingFlags_.load() & 1u)) {
                artwork.waitingTrack = std::move(track);
                if (published) SyncPresence(ipc, nextConnectAt, previous, artwork.activeUrl, FrozenProgress());
                return;
            }
            if (!(sharingFlags_.load() & 1u) || coverRevision_.load() != artwork.revision) {
                readyUrl.clear();
                artwork.Cancel();
            }
        }

        if ((changed || track.playing != previous.playing || available != published) && InSandbox(artwork)) {
            if (together) artwork.Cancel();
            return;
        }

        if (!enabled || !track.loaded) {
            FlushTargetHistory();
            historyRecorded_.reset();
            if (published && enabled) drpc::LogEvent(drpc::LogLevel::Info, "Session",
                "Deck empty; source=%s; previous_deck=%d", source, previous.deck);
            ClearDiscordPresence(ipc, nextConnectAt, enabled ? "unloaded" : "disabled");
            published = false;
            artwork.Cancel();
            artwork.activeUrl.clear();
            frozenProgress_.reset();
        } else {
            if (published && !previous.detached && track.detached)
                drpc::LogEvent(drpc::LogLevel::Info, "Session", "Track detached from deck=%d; source=%s; %s",
                    track.deck, source, showPausedEnabled_.load() ? "retaining card as paused" : "hiding paused card");
            if (changed) {
                artwork.activeUrl = together ? readyUrl : std::string{};
                if (together && !readyUrl.empty()) artwork.DiscardPrepared();
            }
            if (!published || track.playing != previous.playing) {
                drpc::LogEvent(drpc::LogLevel::Info, "Session",
                    "Playback state changed; deck=%d state=%s", track.deck, track.playing ? "Playing" : "Paused");
            }
            if (!together) {
                auto separateUrl = !readyUrl.empty() ? readyUrl : PrepareArtwork(track, newVisit, artwork, settings, false);
                if (!separateUrl.empty()) {
                    artwork.activeUrl = std::move(separateUrl);
                    drpc::LogEvent(drpc::LogLevel::Info, "Artwork", "Cover URL ready; deck=%d", track.deck);
                }
                if (!readyUrl.empty()) artwork.DiscardPrepared();
            }
            const auto progress = ReadAdjustedProgress(track);
            SyncPresence(ipc, nextConnectAt, track, artwork.activeUrl, progress, changed);
            published = true;
        }

        artwork.waitingTrack.reset();
        previous = track;
        UpdateDeckIndicator(available && !track.detached ? track.deck : 0);
    }

    void Run() noexcept {
        drpc::DiscordRPCClient ipc;
        try {
            Log("Discord RPC worker initialized");
            drpc::Track previous;
            bool published = false;
            ArtworkState artwork([wake = wakeEvent_] { if (wake) SetEvent(wake); });
            const HANDLE events[] = {stopEvent_, wakeEvent_};
            unsigned historyDay = 0;
            auto historyRetryAt = std::chrono::steady_clock::time_point{};
            auto nextConnectAt = std::chrono::steady_clock::time_point{};

            while (!StopRequested()) {
                SYSTEMTIME now{};
                GetLocalTime(&now);
                const unsigned day = now.wYear * 10000u + now.wMonth * 100u + now.wDay;
                if (day != historyDay && std::chrono::steady_clock::now() >= historyRetryAt) {
                    try {
                        fs::path dir = HistoryDirectory();
#ifdef DRPC_TESTING
                        if (!historyDirectoryOverride_.empty()) dir = historyDirectoryOverride_;
#endif
                        CleanTargetHistory(dir, now);
                        historyDay = day;
                    } catch (...) {
                        Log("Could not maintain Discord RPC target history; retrying in one minute", E_FAIL);
                        historyRetryAt = std::chrono::steady_clock::now() + std::chrono::minutes(1);
                    }
                }

                try {
                    Poll(ipc, nextConnectAt, previous, published, artwork);
                } catch (...) {
                    Log("Discord RPC update failed unexpectedly", E_FAIL);
                    published = false;
                    previous = {};
                    artwork.Cancel();
                    artwork.activeUrl.clear();
                    artwork.waitingTrack.reset();
                    ClearDiscordPresence(ipc, nextConnectAt, "update_error");
                    UpdateDeckIndicator(0);
                }

                DWORD delay = (settings_.load() & 1u) ? pollingMs_.load() : INFINITE;
                if (artwork.waitingTrack && artwork.pending) {
                    const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(
                        artwork.deadline - ArtworkState::Clock::now());
                    delay = (std::min)(delay, static_cast<DWORD>(
                        (std::max)(remaining, std::chrono::milliseconds::zero()).count()));
                }
                const DWORD wait = WaitForMultipleObjects(2, events, FALSE, delay);
                if (wait == WAIT_OBJECT_0) break;
                if (wait == WAIT_FAILED) break;
            }
        } catch (...) {
            Log("Discord RPC worker exited after an error; re-enable Discord RPC to restart", E_FAIL);
            UpdateDeckIndicator(0);
        }
        FlushTargetHistory();
        if (ipc.IsConnected()) {
            if (!ipc.ClearActivity(nullptr))
                drpc::LogEvent(drpc::LogLevel::Warning, "IPC", "Activity clear failed; reason=shutdown");
            else if (presence_.active) LogActivityCleared("shutdown");
            ipc.Disconnect();
        }
        workerRunning_.store(false);
    }
};
}

#ifndef DRPC_TESTING
HRESULT VDJ_API DllGetClassObject(const GUID& clsid, const GUID& iid, void** object) {
    if (!object) return E_POINTER;
    *object = nullptr;
    if (clsid != CLSID_VdjPlugin8 || iid != IID_IVdjPluginBasic8) return CLASS_E_CLASSNOTAVAILABLE;
    try { *object = static_cast<IVdjPlugin8*>(new Plugin); return S_OK; }
    catch (...) { return E_OUTOFMEMORY; }
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) g_module = instance;
    return TRUE;
}
#endif
