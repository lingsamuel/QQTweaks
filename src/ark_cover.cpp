#include "ark_share.h"
#include "images.h"
#include <wininet.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <list>

namespace ark {
namespace {
using Microsoft::WRL::ComPtr;
using Bytes = std::vector<BYTE>;
constexpr DWORD maxDownload = 4 * 1024 * 1024;
constexpr UINT maxPixels = 16 * 1024 * 1024;

// 只按原始 URL 读取 WinINet 缓存，不把消息内的字符串当成本地文件路径。
bool cached(const std::wstring &url, Bytes &data) {
    DWORD size = 0;
    RetrieveUrlCacheEntryStreamW(url.c_str(), nullptr, &size, FALSE, 0);
    if (!size)
        return false;
    Bytes storage(size);
    auto entry = reinterpret_cast<INTERNET_CACHE_ENTRY_INFOW *>(storage.data());
    auto stream = RetrieveUrlCacheEntryStreamW(url.c_str(), entry, &size, FALSE, 0);
    if (!stream)
        return false;
    DWORD n = entry->dwSizeLow;
    bool ok = false;
    if (!entry->dwSizeHigh && n && n <= maxDownload) {
        data.resize(n);
        ok = ReadUrlCacheEntryStream(stream, 0, data.data(), &n, 0) && n == data.size();
    }
    UnlockUrlCacheEntryStream(stream, 0);
    return ok;
}

// 自动取图只允许已知图片服务，拒绝凭据、非默认端口和主机名后缀伪装。
// 对其他网站仍可从缓存显示图片，不发送请求。
bool qqImage(const std::wstring &url) {
    auto host = webLinkHost(url);
    if (host.empty() || _wcsnicmp(url.c_str(), L"https://", 8) ||
        host.data() != url.data() + 8 || url[8 + host.size()] != L'/' ||
        host.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")
            != host.npos)
        return false;
    const std::wstring name(host);
    constexpr std::wstring_view suffix = L".qpic.cn";
    return !_wcsicmp(name.c_str(), L"qq.ugcimg.cn") || !_wcsicmp(name.c_str(), L"pic.ugcimg.cn") ||
           (name.size() > suffix.size() &&
            !_wcsicmp(name.c_str() + name.size() - suffix.size(), suffix.data()));
}

bool download(const std::wstring &url, Bytes &data) {
    if (!qqImage(url))
        return false;
    using Handle = std::unique_ptr<void, decltype(&InternetCloseHandle)>;
    Handle session(InternetOpenW(L"QQTweaks", INTERNET_OPEN_TYPE_DIRECT, nullptr, nullptr, 0),
                   InternetCloseHandle);
    if (!session)
        return false;
    DWORD timeout = 6000;
    InternetSetOptionW(session.get(), INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
    InternetSetOptionW(session.get(), INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
    constexpr DWORD flags = INTERNET_FLAG_NO_COOKIES | INTERNET_FLAG_NO_AUTH | INTERNET_FLAG_NO_UI |
                            INTERNET_FLAG_NO_AUTO_REDIRECT | INTERNET_FLAG_NO_CACHE_WRITE |
                            INTERNET_FLAG_RELOAD | INTERNET_FLAG_SECURE;
    Handle req(InternetOpenUrlW(session.get(), url.c_str(), nullptr, 0, flags, 0),
               InternetCloseHandle);
    DWORD status = 0, len = sizeof(status);
    if (!req || !HttpQueryInfoW(req.get(), HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER,
                                &status, &len, nullptr) || status != 200)
        return false;
    data.clear();
    BYTE block[16384];
    DWORD n;
    DWORD start = GetTickCount();
    while (GetTickCount() - start < 15000 &&
           InternetReadFile(req.get(), block, sizeof(block), &n)) {
        if (!n)
            return !data.empty();
        if (data.size() + n > maxDownload)
            return false;
        data.insert(data.end(), block, block + n);
    }
    return false;
}

// WIC 只取首帧。按短边居中裁切，预乘 BGRA 在后台合成到卡片的白底。
bool decode(Bytes &data, Cover &cover) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapClipper> clip;
    ComPtr<IWICBitmapScaler> scale;
    ComPtr<IWICFormatConverter> convert;
    UINT w, h;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(data.data(), data.size())) ||
        FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
                                                &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) ||
        !w || !h || w > maxPixels / h)
        return false;
    int d = std::min(w, h);
    WICRect crop{(int(w) - d) / 2, (int(h) - d) / 2, d, d};
    constexpr int side = Cover::side;
    if (FAILED(factory->CreateBitmapClipper(&clip)) || FAILED(clip->Initialize(frame.Get(), &crop)) ||
        FAILED(factory->CreateBitmapScaler(&scale)) ||
        FAILED(scale->Initialize(clip.Get(), side, side, WICBitmapInterpolationModeFant)) ||
        FAILED(factory->CreateFormatConverter(&convert)) ||
        FAILED(convert->Initialize(scale.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                   nullptr, 0, WICBitmapPaletteTypeCustom)))
        return false;
    std::vector<DWORD> pixels(side * side);
    if (FAILED(convert->CopyPixels(nullptr, side * 4, side * side * 4,
                                   reinterpret_cast<BYTE *>(pixels.data()))))
        return false;
    for (auto &pixel : pixels) {
        auto white = 255 - (pixel >> 24);
        pixel = (pixel + white * 0x010101) | 0xff000000;
    }
    cover.pixels.swap(pixels);
    return true;
}

void CALLBACK load(PTP_CALLBACK_INSTANCE, void *arg) {
    std::unique_ptr<std::shared_ptr<Cover>> owner(static_cast<std::shared_ptr<Cover> *>(arg));
    auto &cover = **owner;
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        Bytes data;
        if (!(cached(cover.url, data) && decode(data, cover)) && download(cover.url, data))
            decode(data, cover);
        CoUninitialize();
    }
    cover.done.store(true, std::memory_order_release);
}
} // namespace

std::shared_ptr<Cover> requestCover(const std::wstring &url) {
    // DLL 已固定至进程结束。限制并行解码数，避免打开长记录时耗尽 32 位地址空间。
    static auto pool = [] {
        auto p = CreateThreadpool(nullptr);
        if (p)
            SetThreadpoolThreadMaximum(p, 2);
        return p;
    }();
    if (!pool)
        return {};
    static thread_local std::list<std::shared_ptr<Cover>> cache;
    for (auto it = cache.begin(); it != cache.end(); ++it) {
        if ((*it)->url == url) {
            cache.splice(cache.begin(), cache, it);
            return cache.front();
        }
    }
    // 每个 UI 线程最多缓存 48 张（约 7 MiB），卡片本身只保留弱引用。
    if (cache.size() >= 48) {
        auto old = std::find_if(cache.rbegin(), cache.rend(), [](auto &c) { return c->done.load(); });
        if (old == cache.rend())
            return {};
        cache.erase(std::prev(old.base()));
    }
    auto cover = std::make_shared<Cover>();
    cover->url = url;
    TP_CALLBACK_ENVIRON env;
    InitializeThreadpoolEnvironment(&env);
    SetThreadpoolCallbackPool(&env, pool);
    auto task = std::make_unique<std::shared_ptr<Cover>>(cover);
    bool queued = TrySubmitThreadpoolCallback(load, task.get(), &env);
    DestroyThreadpoolEnvironment(&env);
    if (!queued)
        return {};
    task.release();
    cache.push_front(cover);
    return cover;
}
} // namespace ark
