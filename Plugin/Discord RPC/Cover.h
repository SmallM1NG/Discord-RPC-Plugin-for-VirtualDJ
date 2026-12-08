#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

// 封面子系统：在线曲目从主数据库提取公开封面链接，本地曲目读取标签/缓存、WIC 压缩并上传至 1 小时临期图床。
// Artwork subsystem: online tracks read cover URLs from database.xml; local tracks read tags/cache, compress with WIC and upload to a 1h temporary host.
namespace drpc {
using ImageBytes = std::vector<std::uint8_t>;
using Cancelled = std::function<bool()>;

constexpr std::size_t MaxArtworkInputBytes = 20 * 1000 * 1000;
constexpr std::size_t MaxUploadBytes = 2 * 1000 * 1000;
constexpr unsigned MaxUploadDimension = 512;
constexpr std::size_t MaxDiscordImageUrlLength = 256;
constexpr auto CoverUrlCacheTtl = std::chrono::minutes(45);

std::wstring Utf8ToWide(std::string_view text);
std::string WideToUtf8(std::wstring_view text);

bool IsNetSearchPath(std::string_view path) noexcept;
bool IsNetSearchPath(std::wstring_view path) noexcept;
bool IsValidDiscordImageUrl(std::string_view url) noexcept;

ImageBytes ReadEmbeddedArtwork(const std::wstring& path);
std::wstring FindCoverLink(const std::wstring& database, const std::wstring& track,
    const Cancelled& cancelled = [] { return false; });
ImageBytes EncodeJpegForUpload(ImageBytes bytes, const Cancelled& cancelled = [] { return false; });

std::string Sha256Hex(const std::uint8_t* data, std::size_t size);
std::string ParseSxcuResponse(std::string_view body);
std::string ParsePomfResponse(std::string_view body);

// 会话级内存封面链接缓存（按压缩后图片的 SHA-256 去重，45 分钟过期，避免同封面重复上传）。
// Session-scoped in-memory cover URL cache keyed by resized-image SHA-256 (45-minute TTL) to avoid duplicate uploads.
class CoverUrlCache {
public:
    using Clock = std::chrono::steady_clock;
    explicit CoverUrlCache(std::size_t maxEntries = 128,
        std::chrono::seconds ttl = std::chrono::duration_cast<std::chrono::seconds>(CoverUrlCacheTtl))
        : maxEntries_(maxEntries), ttl_(ttl) {}

    std::optional<std::string> Find(const std::string& key, Clock::time_point now = Clock::now());
    void Store(const std::string& key, std::string url, Clock::time_point now = Clock::now());
    void Clear();

private:
    struct Entry {
        std::string url;
        Clock::time_point expiresAt{};
        std::uint64_t touched = 0;
    };
    std::mutex mutex_;
    std::size_t maxEntries_;
    std::chrono::seconds ttl_;
    std::uint64_t clockTick_ = 0;
    std::unordered_map<std::string, Entry> entries_;
};

class ArtworkWorker {
    // 只保留最新任务与结果；generation 变化即取消旧任务，上传 URL 缓存按图片哈希去重。
    // Keep only the latest task and result; generation changes cancel old tasks while uploaded URLs are deduplicated by image hash.
public:
    struct Result { std::uint64_t ticket; std::string url; };
    explicit ArtworkWorker(std::function<void()> ready = {});
    ~ArtworkWorker();
    std::uint64_t Request(std::string path, std::string home, std::string cacheKey = {});
    void Cancel();
    std::optional<Result> Take();
    bool Running() const noexcept { return running_.load(); }
private:
    struct Job { std::uint64_t ticket = 0; std::string path, home, cacheKey; };
    void Run() noexcept;
    std::string Resolve(const std::string& path, const std::string& home, const std::string& cacheKey,
        const Cancelled& cancelled);

    std::mutex mutex_;
    std::condition_variable wake_;
    std::atomic<bool> stopped_{false};
    std::atomic<bool> running_{true};
    std::atomic<std::uint64_t> generation_{0};
    std::optional<Job> pending_;
    std::optional<Result> result_;
    std::function<void()> ready_;
    CoverUrlCache uploadCache_;
    std::mutex lifecycleMutex_;
    std::thread thread_;
};
}
