#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <shlwapi.h>
#include <xmllite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <taglib/fileref.h>
#include <taglib/tfilestream.h>
#include <taglib/tvariant.h>

#include "Cover.h"
#include "Logger.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>

// 封面处理流水线：
// 在线曲目：扫描 VirtualDJ database.xml 直接提取公开封面 URL。
// 本地曲目：TagLib 内嵌标签 / Cache/Covers -> WIC 缩放为 512x512 JPEG -> SHA-256 缓存查询 -> sxcu.net 上传，失败自动回退 pomf.lain.la。
// Artwork pipeline:
// Online tracks: scan VirtualDJ database.xml for a public cover URL.
// Local tracks: TagLib embedded tags / Cache/Covers -> WIC resize to 512x512 JPEG -> SHA-256 cache lookup -> upload to sxcu.net with pomf.lain.la fallback.
namespace drpc {
namespace {
using Clock = std::chrono::steady_clock;
using Microsoft::WRL::ComPtr;
struct HttpCloser { void operator()(void* value) const { if (value) WinHttpCloseHandle(value); } };
using Http = std::unique_ptr<void, HttpCloser>;

constexpr std::string_view kMultipartBoundary = "----VirtualDJDiscordRPCBoundary7MA4YWxkTrZu0gW";

// ---------- 文本工具 / String utilities ----------

bool SamePath(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

std::wstring Attribute(IXmlReader* reader, const wchar_t* name) {
    if (reader->MoveToAttributeByName(name, nullptr) != S_OK) return {};
    const wchar_t* value{};
    UINT size{};
    std::wstring result;
    if (reader->GetValue(&value, &size) == S_OK && value && size <= 32768) result.assign(value, size);
    reader->MoveToElement();
    return result;
}

// ---------- WIC JPEG 压缩 / WIC JPEG compression ----------

ImageBytes EncodeJpegFrame(IWICImagingFactory* factory, IWICBitmapSource* source,
    UINT width, UINT height, float quality, const Cancelled& cancelled) {
    if (cancelled()) return {};
    ComPtr<IWICBitmapSource> scaledSource = source;
    UINT srcW{}, srcH{};
    if (FAILED(source->GetSize(&srcW, &srcH))) return {};
    if (srcW != width || srcH != height) {
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(factory->CreateBitmapScaler(scaler.GetAddressOf())) ||
            FAILED(scaler->Initialize(source, width, height, WICBitmapInterpolationModeFant))) return {};
        scaledSource = scaler;
    }
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(converter.GetAddressOf())) ||
        FAILED(converter->Initialize(scaledSource.Get(), GUID_WICPixelFormat24bppBGR,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) return {};
    ComPtr<IStream> output;
    output.Attach(SHCreateMemStream(nullptr, 0));
    if (!output) return {};
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> encodedFrame;
    ComPtr<IPropertyBag2> options;
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, encoder.GetAddressOf())) ||
        FAILED(encoder->Initialize(output.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(encodedFrame.GetAddressOf(), options.GetAddressOf()))) return {};
    if (options) {
        PROPBAG2 option{};
        option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT value{};
        VariantInit(&value);
        value.vt = VT_R4;
        value.fltVal = quality;
        options->Write(1, &option, &value);
    }
    if (FAILED(encodedFrame->Initialize(options.Get())) ||
        FAILED(encodedFrame->SetSize(width, height))) return {};
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (FAILED(encodedFrame->SetPixelFormat(&format)) || format != GUID_WICPixelFormat24bppBGR ||
        FAILED(encodedFrame->WriteSource(converter.Get(), nullptr)) || cancelled() ||
        FAILED(encodedFrame->Commit()) || FAILED(encoder->Commit())) return {};
    STATSTG stat{};
    if (FAILED(output->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart <= 0 ||
        stat.cbSize.QuadPart > static_cast<ULONGLONG>(MaxUploadBytes)) return {};
    LARGE_INTEGER start{};
    if (FAILED(output->Seek(start, STREAM_SEEK_SET, nullptr))) return {};
    ImageBytes result(static_cast<std::size_t>(stat.cbSize.QuadPart));
    ULONG read{};
    if (FAILED(output->Read(result.data(), static_cast<ULONG>(result.size()), &read)) || read != result.size()) return {};
    return result;
}

ImageBytes ReadCachedArtwork(const std::wstring& home, const std::wstring& path,
    const std::wstring& cacheKey, const Cancelled& cancelled) {
    const auto directory = std::filesystem::path(home) / L"Cache" / L"Covers";
    const auto filename = std::filesystem::path(path).filename();
    std::vector<std::pair<std::wstring, std::string>> failures;
    std::vector<std::wstring> candidates;
    if (!cacheKey.empty()) {
        for (const auto* prefix : {L"BI-", L"IT-", L"DC-", L"URL-"})
            candidates.emplace_back(prefix + cacheKey);
    }
    candidates.push_back(filename.stem().wstring());
    candidates.push_back(filename.wstring());
    for (const auto& key : candidates) {
        if (cancelled()) return {};
        if (key.empty()) continue;
        const auto candidate = key + L".jpg";
        if (key.find_first_of(L"<>:\"/\\|?*") != std::wstring::npos) {
            failures.emplace_back(candidate, "invalid filename characters");
            continue;
        }
        const auto file = directory / candidate;
        std::ifstream image(file, std::ios::binary | std::ios::ate);
        if (!image) {
            std::error_code error;
            const auto status = std::filesystem::status(file, error);
            if (status.type() == std::filesystem::file_type::not_found)
                failures.emplace_back(candidate, "file not found");
            else
                failures.emplace_back(candidate, error ? "could not open or inspect file; error=" +
                    std::to_string(error.value()) : "could not open file");
            continue;
        }
        const auto size = image.tellg();
        if (size <= 0 || size > static_cast<std::streamoff>(MaxArtworkInputBytes)) {
            failures.emplace_back(candidate, size < 0 ? "could not read file size" :
                size == 0 ? "empty file" : "file exceeds 20 MB input limit");
            continue;
        }
        ImageBytes bytes(static_cast<std::size_t>(size));
        image.seekg(0);
        if (!image.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
            failures.emplace_back(candidate, "could not read file");
            continue;
        }
        if (cancelled()) return {};
        if (auto jpeg = EncodeJpegForUpload(std::move(bytes), cancelled); !jpeg.empty()) return jpeg;
        failures.emplace_back(candidate, "image rejected by format or dimension validation");
    }
    if (cancelled()) return {};
    if (cacheKey.empty()) LogEvent(LogLevel::Debug, "Artwork",
        "VirtualDJ cache miss; artist/title filename was unavailable");
    for (const auto& [candidate, reason] : failures)
        LogEvent(LogLevel::Debug, "Artwork", "VirtualDJ cache miss; filename=\"%s\"; reason=%s",
            WideToUtf8(candidate).c_str(), reason.c_str());
    return {};
}

// ---------- WinHTTP 异步临期图床上传 / Async WinHTTP temporary-host upload ----------

std::string BuildMultipartBody(const std::vector<std::pair<std::string, std::string>>& fields,
    std::string_view fileField, const ImageBytes& jpeg) {
    std::string body;
    body.reserve(jpeg.size() + 512);
    for (const auto& [name, value] : fields) {
        body.append("--").append(kMultipartBoundary).append("\r\n");
        body.append("Content-Disposition: form-data; name=\"").append(name).append("\"\r\n\r\n");
        body.append(value).append("\r\n");
    }
    body.append("--").append(kMultipartBoundary).append("\r\n");
    body.append("Content-Disposition: form-data; name=\"").append(fileField)
        .append("\"; filename=\"cover.jpg\"\r\nContent-Type: image/jpeg\r\n\r\n");
    body.append(reinterpret_cast<const char*>(jpeg.data()), jpeg.size());
    body.append("\r\n--").append(kMultipartBoundary).append("--\r\n");
    return body;
}

std::string PostMultipart(const wchar_t* host, const wchar_t* target,
    const std::string& body, const Cancelled& cancelled, std::chrono::milliseconds timeout) {
    if (body.empty() || cancelled()) return {};
    Http session(WinHttpOpen(L"VirtualDJ-DiscordRPC/0.2.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
    if (!session) return {};
    WinHttpSetTimeouts(session.get(), 3000, 3000, 5000, 5000);
    DWORD redirects = 1;
    WinHttpSetOption(session.get(), WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, &redirects, sizeof(redirects));
    Http connection(WinHttpConnect(session.get(), host, INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection || cancelled()) return {};
    const wchar_t* accept[] = {L"*/*", nullptr};
    Http request(WinHttpOpenRequest(connection.get(), L"POST", target, nullptr,
        WINHTTP_NO_REFERER, accept, WINHTTP_FLAG_SECURE));
    if (!request) return {};
    DWORD disabled = WINHTTP_DISABLE_COOKIES;
    WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled));
    DWORD auth = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
    WinHttpSetOption(request.get(), WINHTTP_OPTION_AUTOLOGON_POLICY, &auth, sizeof(auth));

    const std::wstring contentTypeHeader = L"Content-Type: multipart/form-data; boundary=" +
        Utf8ToWide(kMultipartBoundary) + L"\r\n";

    struct AsyncState {
        std::atomic<unsigned> refs{1};
        HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        std::atomic<DWORD> status{0}, length{0};
        std::array<char, 4096> buffer{};
        void Release() { if (refs.fetch_sub(1) == 1) delete this; }
        ~AsyncState() { if (done) CloseHandle(done); }
        static void CALLBACK Callback(HINTERNET, DWORD_PTR context, DWORD event, void* statusInfo, DWORD bytes) {
            auto* state = reinterpret_cast<AsyncState*>(context);
            if (!state) return;
            if (event == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) { state->Release(); return; }
            if (event == WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE) {
                const DWORD written = (statusInfo && bytes >= sizeof(DWORD))
                    ? *static_cast<const DWORD*>(statusInfo) : 0;
                state->length.store(written);
                state->status.store(event);
                SetEvent(state->done);
                return;
            }
            if (event == WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE ||
                event == WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE ||
                event == WINHTTP_CALLBACK_STATUS_READ_COMPLETE ||
                event == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) {
                state->length.store(bytes);
                state->status.store(event);
                SetEvent(state->done);
            }
        }
    };
    auto* state = new AsyncState;
    struct StateOwner { AsyncState* state; ~StateOwner() { state->Release(); } } owner{state};
    if (!state->done) return {};
    DWORD_PTR context = reinterpret_cast<DWORD_PTR>(state);
    if (!WinHttpSetOption(request.get(), WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context))) return {};
    if (WinHttpSetStatusCallback(request.get(), AsyncState::Callback,
        WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0) == WINHTTP_INVALID_STATUS_CALLBACK)
        return {};
    state->refs.fetch_add(1);
    Http active(request.release());
    const auto started = Clock::now();
    const auto wait = [&](DWORD expected) {
        while (!cancelled() && Clock::now() - started < timeout) {
            const DWORD result = WaitForSingleObject(state->done, 25);
            if (result == WAIT_OBJECT_0) return state->status.load() == expected && !cancelled();
            if (result != WAIT_TIMEOUT) break;
        }
        return false;
    };

    const DWORD totalBytes = static_cast<DWORD>(body.size());
    if (!WinHttpSendRequest(active.get(), contentTypeHeader.c_str(), static_cast<DWORD>(contentTypeHeader.size()),
        WINHTTP_NO_REQUEST_DATA, 0, totalBytes, context) ||
        !wait(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE))
        return {};

    // 分块写入上传正文，取消时可迅速中止。
    // Write upload chunks incrementally so cancellation aborts promptly.
    std::size_t offset = 0;
    while (offset < body.size()) {
        if (cancelled()) return {};
        const DWORD chunk = static_cast<DWORD>((std::min)(body.size() - offset, static_cast<std::size_t>(32768)));
        if (!WinHttpWriteData(active.get(), body.data() + offset, chunk, nullptr) ||
            !wait(WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE))
            return {};
        const DWORD written = state->length.load();
        if (!written) return {};
        offset += written;
    }

    if (!WinHttpReceiveResponse(active.get(), nullptr) || !wait(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE))
        return {};
    DWORD statusCode{}, size = sizeof(statusCode);
    if (!WinHttpQueryHeaders(active.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &size, WINHTTP_NO_HEADER_INDEX) ||
        statusCode < 200 || statusCode >= 300) {
        LogEvent(LogLevel::Warning, "Artwork", "Cover upload HTTP request rejected; status=%lu",
            static_cast<unsigned long>(statusCode));
        return {};
    }

    std::string response;
    for (;;) {
        if (cancelled() ||
            !WinHttpReadData(active.get(), state->buffer.data(), static_cast<DWORD>(state->buffer.size()), nullptr) ||
            !wait(WINHTTP_CALLBACK_STATUS_READ_COMPLETE))
            return {};
        const DWORD read = state->length.load();
        if (!read) return response;
        if (response.size() + read > 65536) return {};
        response.append(state->buffer.data(), read);
    }
}

std::string ExtractJsonStringField(std::string_view body, std::string_view keyName) {
    const std::string needle = "\"" + std::string(keyName) + "\"";
    const auto keyPos = body.find(needle);
    if (keyPos == std::string_view::npos) return {};
    const auto colon = body.find(':', keyPos + needle.size());
    if (colon == std::string_view::npos) return {};
    const auto quoteStart = body.find('"', colon + 1);
    if (quoteStart == std::string_view::npos) return {};
    std::string raw;
    for (std::size_t i = quoteStart + 1; i < body.size(); ++i) {
        if (body[i] == '\\' && i + 1 < body.size()) {
            const char next = body[++i];
            if (next == '/' || next == '"' || next == '\\') raw.push_back(next);
            else return {};
        } else if (body[i] == '"') {
            break;
        } else {
            raw.push_back(body[i]);
        }
    }
    return raw;
}

std::string UploadLocalCover(const ImageBytes& jpeg, const Cancelled& cancelled) {
    if (jpeg.empty() || cancelled()) return {};
    // 主选：sxcu.net（Cloudflare 节点，返回直接可用的 HTTPS JPEG 直链）。
    // Primary: sxcu.net (Cloudflare-backed direct HTTPS image/jpeg URL).
    {
        const auto body = BuildMultipartBody({}, "file", jpeg);
        const auto response = PostMultipart(L"sxcu.net", L"/api/files/create",
            body, cancelled, std::chrono::milliseconds(8000));
        if (auto url = ParseSxcuResponse(response); !url.empty()) {
            LogEvent(LogLevel::Info, "Artwork", "Local cover uploaded to primary host; bytes=%zu", jpeg.size());
            return url;
        }
        if (cancelled()) return {};
        LogEvent(LogLevel::Warning, "Artwork", "Primary cover host failed; trying fallback host");
    }
    // 备选：pomf.lain.la。 / Fallback: pomf.lain.la.
    {
        const auto body = BuildMultipartBody({}, "files[]", jpeg);
        const auto response = PostMultipart(L"pomf.lain.la", L"/upload.php",
            body, cancelled, std::chrono::milliseconds(10000));
        if (auto url = ParsePomfResponse(response); !url.empty()) {
            LogEvent(LogLevel::Info, "Artwork", "Local cover uploaded to fallback host; bytes=%zu", jpeg.size());
            return url;
        }
    }
    if (!cancelled())
        LogEvent(LogLevel::Warning, "Artwork", "Cover upload failed on all hosts; using default asset");
    return {};
}
}

// ---------- 可复用工具与解析接口 / Reusable helpers and parsers ----------

std::wstring Utf8ToWide(std::string_view text) {
    if (text.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring result(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), needed);
    return result;
}

std::string WideToUtf8(std::wstring_view text) {
    if (text.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
        nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string result(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
        result.data(), needed, nullptr, nullptr);
    return result;
}

bool IsNetSearchPath(std::string_view path) noexcept {
    constexpr std::string_view prefix = "netsearch://";
    if (path.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        const char value = path[i];
        const char expected = prefix[i];
        if ((value >= 'A' && value <= 'Z' ? value + ('a' - 'A') : value) != expected) return false;
    }
    return true;
}

bool IsNetSearchPath(std::wstring_view path) noexcept {
    constexpr std::wstring_view prefix = L"netsearch://";
    return path.size() >= prefix.size() &&
        CompareStringOrdinal(path.data(), static_cast<int>(prefix.size()), prefix.data(),
            static_cast<int>(prefix.size()), TRUE) == CSTR_EQUAL;
}

bool IsValidDiscordImageUrl(std::string_view url) noexcept {
    if (url.empty() || url.size() > MaxDiscordImageUrlLength) return false;
    std::size_t schemeLen = 0;
    if (url.starts_with("https://")) schemeLen = 8;
    else if (url.starts_with("http://")) schemeLen = 7;
    else return false;
    for (unsigned char ch : url) {
        if (ch <= 0x20 || ch >= 0x7f) return false;
    }
    const auto rest = url.substr(schemeLen);
    const auto slash = rest.find('/');
    const auto authority = slash == std::string_view::npos ? rest : rest.substr(0, slash);
    if (authority.empty() || authority.find('@') != std::string_view::npos) return false;
    return authority.find('.') != std::string_view::npos;
}

ImageBytes ReadEmbeddedArtwork(const std::wstring& path) {
    if (path.empty() || IsNetSearchPath(path)) return {};
    TagLib::FileStream stream(path.c_str(), true);
    if (!stream.isOpen()) return {};
    TagLib::FileRef file(&stream, false);
    if (file.isNull()) return {};
    ImageBytes fallback;
    for (const auto& picture : file.complexProperties("PICTURE")) {
        const auto data = picture.value("data").toByteVector();
        if (data.isEmpty() || data.size() > MaxArtworkInputBytes) continue;
        ImageBytes bytes(data.begin(), data.end());
        if (picture.value("pictureType").toString() == "Front Cover") return bytes;
        if (fallback.empty()) fallback = std::move(bytes);
    }
    return fallback;
}

std::wstring FindCoverLink(const std::wstring& database, const std::wstring& track,
    const Cancelled& cancelled) {
    ComPtr<IStream> input;
    if (FAILED(SHCreateStreamOnFileEx(database.c_str(), STGM_READ | STGM_SHARE_DENY_NONE,
        FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, input.GetAddressOf()))) return {};
    STATSTG stat{};
    if (FAILED(input->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart > 512ull * 1024 * 1024) return {};
    ComPtr<IXmlReader> reader;
    if (FAILED(CreateXmlReader(__uuidof(IXmlReader), reinterpret_cast<void**>(reader.GetAddressOf()), nullptr)))
        return {};
    if (FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit)) ||
        FAILED(reader->SetProperty(XmlReaderProperty_MaxElementDepth, 64)) ||
        FAILED(reader->SetInput(input.Get()))) return {};
    const auto started = Clock::now();
    const std::wstring id = IsNetSearchPath(track) ? track.substr(12) : L"";
    bool inSong = false, selected = false;
    XmlNodeType node{};
    while (!cancelled() && Clock::now() - started < std::chrono::seconds(4) && reader->Read(&node) == S_OK) {
        const wchar_t* name{};
        if (FAILED(reader->GetLocalName(&name, nullptr)) || !name) continue;
        if (node == XmlNodeType_Element && wcscmp(name, L"Song") == 0) {
            const bool empty = reader->IsEmptyElement() != FALSE;
            selected = SamePath(Attribute(reader.Get(), L"FilePath"), track);
            inSong = !empty;
        } else if (node == XmlNodeType_EndElement && wcscmp(name, L"Song") == 0) {
            inSong = false; selected = false;
        } else if (node == XmlNodeType_Element && inSong && wcscmp(name, L"Link") == 0) {
            const bool matches = selected || (!id.empty() && Attribute(reader.Get(), L"NetSearch") == id);
            if (matches) return Attribute(reader.Get(), L"Cover");
        }
    }
    return {};
}

ImageBytes EncodeJpegForUpload(ImageBytes bytes, const Cancelled& cancelled) {
    if (bytes.empty() || bytes.size() > MaxArtworkInputBytes || cancelled()) return {};
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(factory.GetAddressOf())))) return {};
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(factory->CreateStream(stream.GetAddressOf())) ||
        FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()))) ||
        FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf())) ||
        FAILED(decoder->GetFrame(0, frame.GetAddressOf()))) return {};
    UINT width{}, height{};
    if (FAILED(frame->GetSize(&width, &height)) || !width || !height) return {};
    if (static_cast<unsigned long long>(width) * height > 100000000ull) return {};
    const double scale = (std::min)({1.0,
        static_cast<double>(MaxUploadDimension) / width,
        static_cast<double>(MaxUploadDimension) / height});
    const UINT targetWidth = (std::max)(1u, static_cast<UINT>(std::lround(width * scale)));
    const UINT targetHeight = (std::max)(1u, static_cast<UINT>(std::lround(height * scale)));
    auto encoded = EncodeJpegFrame(factory.Get(), frame.Get(), targetWidth, targetHeight, 0.85f, cancelled);
    if (!encoded.empty()) {
        LogEvent(LogLevel::Debug, "Artwork",
            "Artwork encoded for upload; source=%ux%u bytes=%zu; output=%ux%u bytes=%zu",
            width, height, bytes.size(), targetWidth, targetHeight, encoded.size());
    }
    return encoded;
}

std::string Sha256Hex(const std::uint8_t* data, std::size_t size) {
    static constexpr std::uint32_t k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
    };
    std::uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    const auto rotr = [](std::uint32_t x, unsigned n) noexcept { return (x >> n) | (x << (32u - n)); };
    const auto processBlock = [&](const std::uint8_t* block) {
        std::uint32_t w[64]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
                (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
                (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
                static_cast<std::uint32_t>(block[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        std::uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 = hh + s1 + ch + k[i] + w[i];
            const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = s0 + maj;
            hh = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    };

    std::size_t offset = 0;
    while (size - offset >= 64) {
        processBlock(data + offset);
        offset += 64;
    }
    std::uint8_t tail[128]{};
    const std::size_t rem = size - offset;
    if (rem > 0) std::memcpy(tail, data + offset, rem);
    tail[rem] = 0x80u;
    const std::size_t paddedLen = rem < 56 ? 64 : 128;
    const std::uint64_t bitLen = static_cast<std::uint64_t>(size) * 8ull;
    for (int i = 0; i < 8; ++i)
        tail[paddedLen - 1 - i] = static_cast<std::uint8_t>((bitLen >> (i * 8)) & 0xffu);
    processBlock(tail);
    if (paddedLen == 128) processBlock(tail + 64);

    char hex[65]{};
    for (int i = 0; i < 8; ++i) sprintf_s(hex + i * 8, 9, "%08x", h[i]);
    return std::string(hex, 64);
}

std::string ParseSxcuResponse(std::string_view body) {
    auto raw = ExtractJsonStringField(body, "url");
    if (!raw.starts_with("https://sxcu.net/")) return {};
    if (!raw.ends_with(".jpeg") && !raw.ends_with(".jpg") && !raw.ends_with(".png") && !raw.ends_with(".webp"))
        raw.append(".jpeg");
    return IsValidDiscordImageUrl(raw) ? raw : std::string{};
}

std::string ParsePomfResponse(std::string_view body) {
    const auto raw = ExtractJsonStringField(body, "url");
    if (!raw.starts_with("https://")) return {};
    return IsValidDiscordImageUrl(raw) ? raw : std::string{};
}

// ---------- 会话级哈希缓存 / Session-scoped hash cache ----------

std::optional<std::string> CoverUrlCache::Find(const std::string& key, Clock::time_point now) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(key);
    if (it == entries_.end()) return std::nullopt;
    if (now >= it->second.expiresAt) {
        entries_.erase(it);
        return std::nullopt;
    }
    it->second.touched = ++clockTick_;
    return it->second.url;
}

void CoverUrlCache::Store(const std::string& key, std::string url, Clock::time_point now) {
    if (key.empty() || url.empty() || maxEntries_ == 0) return;
    std::lock_guard lock(mutex_);
    for (auto it = entries_.begin(); it != entries_.end(); ) {
        if (now >= it->second.expiresAt) it = entries_.erase(it);
        else ++it;
    }
    if (entries_.size() >= maxEntries_ && entries_.find(key) == entries_.end()) {
        auto oldest = std::min_element(entries_.begin(), entries_.end(),
            [](const auto& a, const auto& b) { return a.second.touched < b.second.touched; });
        if (oldest != entries_.end()) entries_.erase(oldest);
    }
    entries_[key] = Entry{std::move(url), now + ttl_, ++clockTick_};
}

void CoverUrlCache::Clear() {
    std::lock_guard lock(mutex_);
    entries_.clear();
}

// ---------- 单任务封面工作线程 / Single-job artwork worker ----------

ArtworkWorker::ArtworkWorker(std::function<void()> ready) : ready_(std::move(ready)), thread_([this] { Run(); }) {}

ArtworkWorker::~ArtworkWorker() {
    stopped_.store(true);
    Cancel();
    wake_.notify_one();
    if (thread_.joinable()) thread_.join();
}

std::uint64_t ArtworkWorker::Request(std::string path, std::string home, std::string cacheKey) {
    std::lock_guard lifecycle(lifecycleMutex_);
    if (!running_.load()) {
        if (thread_.joinable()) thread_.join();
        LogEvent(LogLevel::Info, "Artwork", "New artwork request; restarting exited worker");
        running_.store(true);
        try { thread_ = std::thread([this] { Run(); }); }
        catch (...) { running_.store(false); throw; }
    }
    std::lock_guard lock(mutex_);
    const auto ticket = ++generation_;
    pending_ = Job{ticket, std::move(path), std::move(home), std::move(cacheKey)};
    result_.reset();
    wake_.notify_one();
    return ticket;
}

void ArtworkWorker::Cancel() {
    std::lock_guard lock(mutex_);
    ++generation_;
    pending_.reset();
    result_.reset();
}

std::optional<ArtworkWorker::Result> ArtworkWorker::Take() {
    std::lock_guard lock(mutex_);
    auto result = std::move(result_);
    result_.reset();
    return result;
}

std::string ArtworkWorker::Resolve(const std::string& path, const std::string& home,
    const std::string& cacheKey, const Cancelled& cancelled) {
    const std::wstring widePath = Utf8ToWide(path);
    if (IsNetSearchPath(widePath)) {
        if (cancelled()) return {};
        if (home.empty()) {
            LogEvent(LogLevel::Warning, "Artwork", "Online cover lookup skipped: VirtualDJ data folder is unavailable");
            return {};
        }
        const auto database = std::filesystem::path(Utf8ToWide(home)) / L"database.xml";
        const auto wideUrl = FindCoverLink(database.wstring(), widePath, cancelled);
        if (cancelled()) return {};
        std::string url = WideToUtf8(wideUrl);
        if (IsValidDiscordImageUrl(url)) {
            LogEvent(LogLevel::Info, "Artwork", "Main database online cover URL found");
            return url;
        }
        LogEvent(LogLevel::Info, "Artwork", "No usable online cover URL obtained from the main database");
        return {};
    }

    ImageBytes jpeg;
    if (auto embedded = ReadEmbeddedArtwork(widePath); !embedded.empty() && !cancelled()) {
        jpeg = EncodeJpegForUpload(std::move(embedded), cancelled);
        if (!jpeg.empty())
            LogEvent(LogLevel::Info, "Artwork", "Embedded tag image prepared for upload; bytes=%zu", jpeg.size());
    }
    if (jpeg.empty() && !cancelled() && !home.empty()) {
        jpeg = ReadCachedArtwork(Utf8ToWide(home), widePath, Utf8ToWide(cacheKey), cancelled);
        if (!jpeg.empty())
            LogEvent(LogLevel::Info, "Artwork", "VirtualDJ cached image prepared for upload; bytes=%zu", jpeg.size());
    }
    if (jpeg.empty() || cancelled()) return {};

    const auto hash = Sha256Hex(jpeg.data(), jpeg.size());
    if (auto cachedUrl = uploadCache_.Find(hash)) {
        LogEvent(LogLevel::Info, "Artwork", "Reusing cached temporary cover URL");
        return *cachedUrl;
    }
    auto uploadedUrl = UploadLocalCover(jpeg, cancelled);
    if (!uploadedUrl.empty() && !cancelled()) uploadCache_.Store(hash, uploadedUrl);
    return uploadedUrl;
}

void ArtworkWorker::Run() noexcept {
    bool comInitialized = false;
    try {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        comInitialized = SUCCEEDED(hr);
        while (!stopped_.load()) {
            Job job;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return stopped_.load() || pending_.has_value(); });
                if (stopped_.load()) break;
                job = std::move(*pending_);
                pending_.reset();
            }
            const auto cancelled = [&] { return stopped_.load() || generation_.load() != job.ticket; };
            LogEvent(LogLevel::Debug, "Artwork", "Artwork lookup started; request=%llu", static_cast<unsigned long long>(job.ticket));
            std::string url;
            try { url = Resolve(job.path, job.home, job.cacheKey, cancelled); }
            catch (...) { LogEvent(LogLevel::Error, "Artwork", "Artwork lookup threw an unexpected exception"); }
            bool notify = false;
            {
                std::lock_guard lock(mutex_);
                if (!cancelled()) { result_ = Result{job.ticket, std::move(url)}; notify = true; }
                else LogEvent(LogLevel::Debug, "Artwork", "Artwork result ignored because the track changed or plugin stopped; request=%llu",
                    static_cast<unsigned long long>(job.ticket));
            }
            if (notify && ready_) ready_();
        }
    } catch (...) { LogEvent(LogLevel::Error, "Artwork", "Artwork worker failed unexpectedly"); }
    if (comInitialized) CoUninitialize();
    running_.store(false);
}
}
