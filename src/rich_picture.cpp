#include "images.h"
#include <shellapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <cwchar>
#include <string>
#include <string_view>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;

// AFCtrl 的原图插入参数。其余字段和字符串资源由 QQ 自己构造、释放。
struct Picture {
    DWORD mask;
    BSTR path;
    DWORD type;
    DWORD source;
    GUID id;
    BYTE other[0x48];
};
static_assert(sizeof(Picture) == 0x68);
void(__thiscall *initPicture)(Picture *);
void(__thiscall *freePicture)(Picture *);
void *(__thiscall *setPath)(BSTR *, const wchar_t *);
void *(*toLocalFile)(void **, const wchar_t *);
void(__thiscall *freeString)(void *);
int (*fileExists)(const wchar_t *);
int(__thiscall *originalLoad)(void *);
int(__thiscall *originalPaste)(void *, void **, IDataObject *, DWORD);
CLIPFORMAT screenshot, cloudFile, png;

bool offers(IDataObject *data, CLIPFORMAT id) {
    FORMATETC format{id, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return data->QueryGetData(&format) == S_OK;
}

// OLE 数据在整个读取期间归 STGMEDIUM 管理，可能由源程序负责释放。
struct Medium {
    STGMEDIUM value{};
    ~Medium() { ReleaseStgMedium(&value); }

    bool get(IDataObject *data, CLIPFORMAT id) {
        DWORD type = id == CF_BITMAP ? TYMED_GDI : TYMED_HGLOBAL;
        FORMATETC format{id, nullptr, DVASPECT_CONTENT, -1, type};
        STGMEDIUM result{};
        if (data->GetData(&format, &result) != S_OK)
            return false;
        if (result.tymed != type) {
            ReleaseStgMedium(&result);
            return false;
        }
        value = result;
        return true;
    }
};

// 输入文件和缓存缩略图的扩展名都不保证与实际格式一致。
ComPtr<IWICBitmapDecoder> openGif(IWICImagingFactory *factory, const wchar_t *path,
                                 bool requireTrailer = false) {
    ComPtr<IWICStream> stream;
    if (!path || FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromFilename(path, GENERIC_READ)))
        return nullptr;
    // WIC 能从写到一半的 GIF 中读出多帧。升级缓存前在同一个流上检查 GIF 结束符。
    if (requireTrailer) {
        LARGE_INTEGER end;
        end.QuadPart = -1;
        BYTE trailer;
        ULONG read;
        if (FAILED(stream->Seek(end, STREAM_SEEK_END, nullptr)) ||
            FAILED(stream->Read(&trailer, 1, &read)) || read != 1 || trailer != 0x3b ||
            FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr)))
            return nullptr;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    GUID format;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
                                               &decoder)) ||
        FAILED(decoder->GetContainerFormat(&format)) || format != GUID_ContainerFormatGif)
        return nullptr;
    return decoder;
}

// 仅检查格式及可读的首帧信息。保留原 GIF 的全部帧，不对文件重新编码。
bool readableGif(IWICImagingFactory *factory, const wchar_t *path) {
    auto decoder = openGif(factory, path);
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width, height;
    return decoder && SUCCEEDED(decoder->GetFrame(0, &frame)) &&
           SUCCEEDED(frame->GetSize(&width, &height)) && width && height;
}

// 只在 QQ 已挂载的当前账号目录中读写。隐藏的 CTXStringW 返回值由原库释放。
struct LocalFile {
    void *name;
    explicit LocalFile(const wchar_t *path) { toLocalFile(&name, path); }
    ~LocalFile() { freeString(&name); }
    const wchar_t *path() const { return static_cast<const wchar_t *>(name); }
};

ComPtr<IWICBitmapDecoder> cachedGif(IWICImagingFactory *factory, const wchar_t *path) {
    return openGif(factory, LocalFile(path).path(), true);
}

// 不同 GIF 的调色板及透明像素的 RGB 可以不同，比较预乘后的实际首帧。
bool sameFirstFrame(IWICBitmapDecoder *still, IWICBitmapDecoder *animated) {
    ComPtr<IWICBitmapFrameDecode> a, b;
    UINT w, h, otherWidth, otherHeight;
    if (FAILED(still->GetFrame(0, &a)) || FAILED(animated->GetFrame(0, &b)) ||
        FAILED(a->GetSize(&w, &h)) || FAILED(b->GetSize(&otherWidth, &otherHeight)) ||
        !w || !h || w != otherWidth || h != otherHeight)
        return false;
    ComPtr<IWICBitmapSource> first, second;
    if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, a.Get(), &first)) ||
        FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, b.Get(), &second)))
        return false;
    // GIF 的宽高各为 16 位。逐行比较，避免在 x86 进程里再分配两张整图。
    const UINT stride = w * 4;
    std::vector<BYTE> left(stride), right(stride);
    WICRect row{0, 0, static_cast<INT>(w), 1};
    for (; row.Y < static_cast<INT>(h); ++row.Y) {
        if (FAILED(first->CopyPixels(&row, stride, stride, left.data())) ||
            FAILED(second->CopyPixels(&row, stride, stride, right.data())) || left != right)
            return false;
    }
    return true;
}

// 原生回查只会给原后缀前加 _tmb。只在 QQ 图片缓存中寻找同目录、同主名的动图。
void preferAnimation(BSTR *path) {
    constexpr std::wstring_view prefix = L"UserDataImage:";
    if (!*path || _wcsnicmp(*path, prefix.data(), prefix.size()))
        return;
    std::wstring_view name(*path);
    auto dot = name.find_last_of(L".\\/");
    if (dot == name.npos || name[dot] != L'.' || dot < 4 || _wcsnicmp(*path + dot - 4, L"_tmb", 4))
        return;
    std::wstring full(name.substr(0, dot - 4));
    full += L".gif";
    if (!fileExists(full.c_str()))
        return;
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))))
        return;
    auto still = cachedGif(factory.Get(), *path);
    UINT count;
    if (!still || FAILED(still->GetFrameCount(&count)) || count != 1)
        return;
    auto animated = cachedGif(factory.Get(), full.c_str());
    if (animated && SUCCEEDED(animated->GetFrameCount(&count)) && count > 1 &&
        sameFirstFrame(still.Get(), animated.Get()))
        setPath(path, full.c_str());
}

// 初次加载和后续按 GUID 替换都会经过这里。播放器和点击入口共用 +0xA0。
int __thiscall loadImage(void *picture) {
    auto path = reinterpret_cast<BSTR *>(static_cast<BYTE *>(picture) + 0xa0);
    try {
        preferAnimation(path);
    } catch (...) {
        // 无法分配比对缓冲区时仍由 QQ 加载原预览。
    }
    return originalLoad(picture);
}

enum class Action { Original, Files, Pictures };

// 先取完整列表，避免已插入几张图片后才遇到其他文件，又把整批当作附件提交。
Action classifyFiles(IDataObject *data, std::vector<std::wstring> &paths) {
    Medium medium;
    if (!medium.get(data, CF_HDROP))
        return Action::Original;
    auto drop = static_cast<HDROP>(medium.value.hGlobal);
    UINT count = DragQueryFileW(drop, UINT_MAX, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
        UINT size = DragQueryFileW(drop, i, nullptr, 0);
        std::wstring path(size, L'\0');
        if (!size || DragQueryFileW(drop, i, path.data(), size + 1) != size)
            return Action::Files;
        auto dot = wcsrchr(path.c_str(), L'.');
        if (dot && !_wcsicmp(dot, L".gif"))
            paths.push_back(std::move(path));
    }
    if (paths.empty())
        return Action::Original;
    // 有些文件源也提供一张位图预览。原位图处理器会在第一项后停止，
    // 混合列表必须跳过它，让后面的文件处理器拿到原始的完整列表。
    if (paths.size() != count)
        return Action::Files;

    // 输入框的 OLE 回调在线程已有的 COM 单元中执行。
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))))
        return Action::Files;
    for (auto &path : paths) {
        if (!readableGif(factory.Get(), path.c_str()))
            return Action::Files;
        path.insert(0, L"OSRoot:");
    }
    return Action::Pictures;
}

// 使用 QQ 在“文件路径 + 位图”分支调用的 AddPicture 和插入后的编辑器操作。
bool insertPicture(void **editor, const wchar_t *path) {
    using AddPicture = HRESULT(WINAPI *)(void **, Picture *, DWORD, DWORD);
    using Update = HRESULT(WINAPI *)(void **, int);
    auto methods = static_cast<void **>(*editor);
    Picture picture{};
    initPicture(&picture);
    picture.mask = 0xf;
    picture.type = 1;
    setPath(&picture.path, path);
    bool inserted = picture.path && SUCCEEDED(CoCreateGuid(&picture.id)) &&
                    SUCCEEDED(reinterpret_cast<AddPicture>(methods[0x568 / 4])(editor, &picture, 0, 0));
    if (inserted)
        reinterpret_cast<Update>(methods[0x47c / 4])(editor, -2);
    freePicture(&picture);
    return inserted;
}

// 与原生处理器按同一优先级取位图，只从这一次粘贴的对象读取 PNG。
bool pastePng(void **editor, IDataObject *data) {
    Medium source, bitmap;
    if (!source.get(data, png) || (!bitmap.get(data, CF_BITMAP) && !bitmap.get(data, CF_DIB)))
        return false;

    GUID id;
    wchar_t name[39];
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, 39))
        return false;
    std::wstring path = L"UserSysWinTemp:RichOle\\";
    path += name;
    path += L".png";
    LocalFile local(path.c_str());
    if (!local.path() || !saveTransparentPng(source.value.hGlobal, bitmap.value, local.path()))
        return false;

    // 成功后由 QQ 管理临时图片。编辑器拒绝时只清理本次新文件，不再次粘贴。
    if (!insertPicture(editor, path.c_str()))
        DeleteFileW(local.path());
    return true;
}

// 聊天输入框的图片处理器排在 QQ 消息富文本之后、文件上传之前。
// 返回 0 继续分派给 QQ 文件处理器，返回 1 表示本次输入已消费。
int __thiscall paste(void *self, void **editor, IDataObject *data, DWORD operation) {
    std::vector<std::wstring> paths;
    Action action = Action::Original;
    try {
        bool files = data && offers(data, CF_HDROP);
        bool image = data && !files && operation == 0 && png && offers(data, png);
        if ((files || image) && !offers(data, screenshot) && !offers(data, cloudFile)) {
            if (files)
                action = classifyFiles(data, paths);
            else if (pastePng(editor, data))
                return 1;
        }
    } catch (...) {
        action = Action::Original;
    }
    if (action == Action::Original)
        return originalPaste(self, editor, data, operation);
    if (action == Action::Files)
        return 0;
    for (const auto &path : paths)
        insertPicture(editor, path.c_str());
    return 1;
}
} // namespace

void prepareRichPictures(HMODULE af) {
    auto base = reinterpret_cast<BYTE *>(af);
    auto common = GetModuleHandleW(L"Common.dll");
    setPath = reinterpret_cast<decltype(setPath)>(GetProcAddress(common, "??4CTXBSTR@@QAEAAV0@PB_W@Z"));
    if (!setPath)
        return;

    toLocalFile = reinterpret_cast<decltype(toLocalFile)>(
        GetProcAddress(common, "?ConvertToPureFile@FS@@YA?AVCTXStringW@@PB_W@Z"));
    freeString = reinterpret_cast<decltype(freeString)>(GetProcAddress(common, "??1CTXStringW@@QAE@XZ"));
    fileExists =
        reinterpret_cast<decltype(fileExists)>(GetProcAddress(common, "?IsFileExist@FS@@YAHPB_W@Z"));
    auto load = base + 0x176c2e;
    if (toLocalFile && freeString && fileExists &&
        !memcmp(load, "\x55\x8b\xec\x81\xec\xa0\x00\x00\x00", 9))
        MH_CreateHook(load, reinterpret_cast<void *>(loadImage), reinterpret_cast<void **>(&originalLoad));

    auto entry = base + 0x16683e;
    initPicture = reinterpret_cast<decltype(initPicture)>(base + 0x2b304);
    freePicture = reinterpret_cast<decltype(freePicture)>(base + 0x2b5ec);
    screenshot = RegisterClipboardFormatW(L"QQCapture_CLIPBOARDFORMAT");
    cloudFile = RegisterClipboardFormatW(L"QQ_CloudFile_Clipboard_Format");
    if (toLocalFile && freeString)
        png = RegisterClipboardFormatW(L"PNG");
    if (!screenshot || !cloudFile ||
        memcmp(entry, "\x55\x8b\xec\x81\xec\xc8\x02\x00\x00", 9) ||
        *reinterpret_cast<BYTE **>(base + 0x336434) != entry)
        return;
    MH_CreateHook(entry, reinterpret_cast<void *>(paste), reinterpret_cast<void **>(&originalPaste));
}
