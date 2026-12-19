#include "images.h"
#include <shellapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <cwchar>
#include <string>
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
int(__thiscall *originalPaste)(void *, void **, IDataObject *, DWORD);
CLIPFORMAT screenshot, cloudFile;

bool offers(IDataObject *data, CLIPFORMAT id) {
    FORMATETC format{id, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    return data->QueryGetData(&format) == S_OK;
}

// 仅检查格式及可读的首帧信息。保留原 GIF 的全部帧，不对文件重新编码。
bool readableGif(IWICImagingFactory *factory, const wchar_t *path) {
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    GUID format;
    UINT width, height;
    return SUCCEEDED(factory->CreateDecoderFromFilename(path, nullptr, GENERIC_READ,
                                                        WICDecodeMetadataCacheOnDemand, &decoder)) &&
           SUCCEEDED(decoder->GetContainerFormat(&format)) && format == GUID_ContainerFormatGif &&
           SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&width, &height)) &&
           width && height;
}

enum class Action { Original, Files, Pictures };

// 先取完整列表，避免已插入几张图片后才遇到其他文件，又把整批当作附件提交。
Action classify(IDataObject *data, std::vector<std::wstring> &paths) {
    FORMATETC format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    if (!data || data->QueryGetData(&format) != S_OK || offers(data, screenshot) || offers(data, cloudFile))
        return Action::Original;
    STGMEDIUM medium{};
    if (data->GetData(&format, &medium) != S_OK)
        return Action::Original;
    struct Release {
        STGMEDIUM *value;
        ~Release() { ReleaseStgMedium(value); }
    } release{&medium};
    auto drop = static_cast<HDROP>(medium.hGlobal);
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
void insertGif(void **editor, const wchar_t *path) {
    using AddPicture = HRESULT(WINAPI *)(void **, Picture *, DWORD, DWORD);
    using Update = HRESULT(WINAPI *)(void **, int);
    auto methods = static_cast<void **>(*editor);
    Picture picture{};
    initPicture(&picture);
    picture.mask = 0xf;
    picture.type = 1;
    setPath(&picture.path, path);
    if (picture.path && SUCCEEDED(CoCreateGuid(&picture.id)) &&
        SUCCEEDED(reinterpret_cast<AddPicture>(methods[0x568 / 4])(editor, &picture, 0, 0)))
        reinterpret_cast<Update>(methods[0x47c / 4])(editor, -2);
    freePicture(&picture);
}

// 聊天输入框的图片处理器排在 QQ 消息富文本之后、文件上传之前。
// 返回 0 继续分派给 QQ 文件处理器，返回 1 表示本次输入已消费。
int __thiscall paste(void *self, void **editor, IDataObject *data, DWORD operation) {
    std::vector<std::wstring> paths;
    Action action;
    try {
        action = classify(data, paths);
    } catch (...) {
        action = Action::Original;
    }
    if (action == Action::Original)
        return originalPaste(self, editor, data, operation);
    if (action == Action::Files)
        return 0;
    for (const auto &path : paths)
        insertGif(editor, path.c_str());
    return 1;
}
} // namespace

void prepareGifInput(HMODULE af) {
    auto base = reinterpret_cast<BYTE *>(af);
    auto entry = base + 0x16683e;
    initPicture = reinterpret_cast<decltype(initPicture)>(base + 0x2b304);
    freePicture = reinterpret_cast<decltype(freePicture)>(base + 0x2b5ec);
    setPath = reinterpret_cast<decltype(setPath)>(
        GetProcAddress(GetModuleHandleW(L"Common.dll"), "??4CTXBSTR@@QAEAAV0@PB_W@Z"));
    screenshot = RegisterClipboardFormatW(L"QQCapture_CLIPBOARDFORMAT");
    cloudFile = RegisterClipboardFormatW(L"QQ_CloudFile_Clipboard_Format");
    if (!setPath || !screenshot || !cloudFile ||
        memcmp(entry, "\x55\x8b\xec\x81\xec\xc8\x02\x00\x00", 9) ||
        *reinterpret_cast<BYTE **>(base + 0x336434) != entry)
        return;
    MH_CreateHook(entry, reinterpret_cast<void *>(paste), reinterpret_cast<void **>(&originalPaste));
}
