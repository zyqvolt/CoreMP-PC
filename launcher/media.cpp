#include "http.h"
#include "media.h"

#include "sha256.h"
#include <shlobj.h>
#include <wincodec.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <vector>

namespace saol {
namespace {

namespace fs = std::filesystem;
constexpr size_t maxImageBytes = 2 * 1024 * 1024;
constexpr size_t maxCacheBytes = 32 * 1024 * 1024;

std::wstring utf16(std::string_view value)
{
    if (value.empty() || value.size() > 2048)
        return {};
    const auto bytes = static_cast<int>(value.size());
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), bytes, nullptr, 0);
    if (!length)
        return {};
    std::wstring result(length, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), bytes, result.data(), length);
    return result;
}

template<class T>
class ComPtr {
public:
    ~ComPtr() { if (ptr_) ptr_->Release(); }
    T** out() { return &ptr_; }
    T* get() const { return ptr_; }
    T* operator->() const { return ptr_; }

private:
    T* ptr_ = nullptr;
};

class ComApartment {
public:
    ComApartment() : status(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComApartment() { if (SUCCEEDED(status)) CoUninitialize(); }
    HRESULT status;
};

std::string decodeImage(std::string& bytes, bool banner)
{
    const std::string_view data(bytes);
    if (data.substr(0, 8) != "\x89PNG\r\n\x1a\n" && data.substr(0, 3) != "\xff\xd8\xff" &&
        data.substr(0, 6) != "GIF87a" && data.substr(0, 6) != "GIF89a")
        return {};

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IWICImagingFactory, reinterpret_cast<void**>(factory.out()))))
        return {};
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(factory->CreateStream(stream.out())) ||
        FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()))) ||
        FAILED(factory->CreateDecoderFromStream(stream.get(), &GUID_VendorMicrosoft, WICDecodeMetadataCacheOnDemand,
                                                decoder.out())) ||
        FAILED(decoder->GetFrame(0, frame.out())))
        return {};

    UINT width = 0, height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || !width || !height || width > 4096 || height > 4096 ||
        width * height > 12 * 1024 * 1024)
        return {};

    const UINT maxWidth = banner ? 512 : 48;
    const UINT maxHeight = banner ? 240 : 48;
    ComPtr<IWICBitmapScaler> scaler;
    IWICBitmapSource* source = frame.get();
    if (width > maxWidth || height > maxHeight) {
        const double scale = std::min(double(maxWidth) / width, double(maxHeight) / height);
        width = std::max(1u, static_cast<UINT>(width * scale));
        height = std::max(1u, static_cast<UINT>(height * scale));
        if (FAILED(factory->CreateBitmapScaler(scaler.out())) ||
            FAILED(scaler->Initialize(source, width, height, WICBitmapInterpolationModeFant)))
            return {};
        source = scaler.get();
    }
    ComPtr<IStream> output;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> encoded;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, output.out())) ||
        FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.out())) ||
        FAILED(encoder->Initialize(output.get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(encoded.out(), nullptr)) ||
        FAILED(encoded->Initialize(nullptr)) ||
        FAILED(encoded->SetSize(width, height)) ||
        FAILED(encoded->SetPixelFormat(&format)) ||
        FAILED(encoded->WriteSource(source, nullptr)) ||
        FAILED(encoded->Commit()) || FAILED(encoder->Commit()))
        return {};
    HGLOBAL buffer = nullptr;
    STATSTG stat{};
    if (FAILED(output->Stat(&stat, STATFLAG_NONAME)) ||
        FAILED(GetHGlobalFromStream(output.get(), &buffer)) ||
        stat.cbSize.QuadPart > maxImageBytes)
        return {};
    const auto dataBytes = static_cast<const char*>(GlobalLock(buffer));
    if (!dataBytes)
        return {};
    std::string png(dataBytes, static_cast<size_t>(stat.cbSize.QuadPart));
    GlobalUnlock(buffer);
    return png;
}

class CacheLock {
public:
    CacheLock()
    {
        mutex_ = CreateMutexW(nullptr, FALSE, L"Local\\CoreMultiplayerImageCache");
        if (mutex_) {
            const DWORD wait = WaitForSingleObject(mutex_, 400);
            locked = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
        }
    }

    ~CacheLock()
    {
        if (locked)
            ReleaseMutex(mutex_);
        if (mutex_)
            CloseHandle(mutex_);
    }

    bool locked = false;

private:
    HANDLE mutex_ = nullptr;
};

fs::path cacheFile(const std::string& url)
{
    Sha256 hash;
    if (!hash.add(url.data(), static_cast<DWORD>(url.size())))
        return {};
    const auto digest = hash.finish();
    if (!digest)
        return {};

    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)))
        return {};
    const fs::path folder = fs::path(local) / L"CoreMP" / L"cache";
    CoTaskMemFree(local);
    return folder / (hexDigest(*digest) + ".img");
}

std::string readCache(const fs::path& file)
{
    if (file.empty())
        return {};
    CacheLock lock;
    if (!lock.locked)
        return {};
    std::error_code error;
    const auto size = fs::file_size(file, error);
    if (error || !size || size > maxImageBytes)
        return {};
    const auto modified = fs::last_write_time(file, error);
    if (error || fs::file_time_type::clock::now() - modified > std::chrono::hours(24 * 7))
        return {};
    std::string bytes(static_cast<size_t>(size), '\0');
    std::ifstream input(file, std::ios::binary);
    return input.read(bytes.data(), bytes.size()) ? std::move(bytes) : std::string();
}

void writeCache(const fs::path& file, const std::string& bytes)
{
    if (file.empty())
        return;
    CacheLock lock;
    if (!lock.locked)
        return;
    const auto folder = file.parent_path();
    fs::create_directories(folder);
    struct Entry {
        fs::path path;
        uintmax_t size;
        fs::file_time_type modified;
    };
    std::vector<Entry> entries;
    uintmax_t total = bytes.size();
    for (const auto& item : fs::directory_iterator(folder)) {
        if (item.path() != file && item.path().extension() == L".img" && item.is_regular_file()) {
            const auto size = item.file_size();
            entries.push_back({item.path(), size, item.last_write_time()});
            total += size;
        }
    }
    if (total > maxCacheBytes) {
        std::sort(entries.begin(), entries.end(), [](const Entry& left, const Entry& right) {
            return left.modified < right.modified;
        });
        for (const auto& entry : entries) {
            std::error_code error;
            if (fs::remove(entry.path, error))
                total -= entry.size;
            if (total <= maxCacheBytes)
                break;
        }
        if (total > maxCacheBytes)
            return;
    }
    const auto temporary = folder / L"image.tmp";
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), bytes.size());
    output.close();
    if (!output || !MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING))
        DeleteFileW(temporary.c_str());
}

}

std::wstring serverLink(std::string_view value, bool discord)
{
    auto link = utf16(value);
    if (link.empty())
        return {};
    if (link.find(L"://") == std::wstring::npos) {
        const bool invite = discord && std::all_of(link.begin(), link.end(), [](wchar_t c) {
            return (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') ||
                   c == L'-' || c == L'_';
        });
        link.insert(0, invite ? L"https://discord.gg/" : L"https://");
    }
    return parseHttpUrl(link).host.empty() ? std::wstring() : link;
}

std::string loadImage(const std::string& url, bool banner, const std::atomic_bool& cancel)
{
    const auto parts = parseHttpUrl(utf16(url));
    if (!parts.secure || cancel.load())
        return {};
    const ComApartment com;
    if (FAILED(com.status))
        return {};

    fs::path file;
    try {
        file = cacheFile(url);
        auto bytes = readCache(file);
        if (auto image = decodeImage(bytes, banner); !image.empty())
            return image;
    } catch (const fs::filesystem_error&) {
    }

    auto bytes = getHttps(parts.host.c_str(), parts.port, parts.path.c_str(), maxImageBytes, cancel);
    if (cancel.load())
        return {};
    auto image = decodeImage(bytes, banner);
    if (!image.empty()) {
        try {
            writeCache(file, bytes);
        } catch (const fs::filesystem_error&) {
        }
    }
    return image;
}

}
