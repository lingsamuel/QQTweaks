#include <windows.h>
#include <cstdio>
#include <string>

using std::wstring;
static_assert(sizeof(void *) == 4);

static void check(bool ok, const char *stage) {
    if (!ok) {
        fprintf(stderr, "Unexpected result: %s\n", stage);
        exit(1);
    }
}

// 只在独立的 x86 测试进程中调用研究记录对应的 QQ 接口。
template <class T> T entry(const char *dll, const char *name) {
    auto fn = GetProcAddress(GetModuleHandleA(dll), name);
    if (!fn) {
        fprintf(stderr, "Missing %s!%s\n", dll, name);
        exit(2);
    }
    return reinterpret_cast<T>(fn);
}

static HMODULE af;
static void loadLibraries(const wstring &bin) {
    af = LoadLibraryExW((bin + L"\\AFCtrl.dll").c_str(), nullptr,
                        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!af) {
        fprintf(stderr, "AFCtrl: %lu\n", GetLastError());
        exit(2);
    }
    entry<HRESULT (*)(int, const wchar_t *, const wchar_t *, int, int, int)>(
        "Common", "?AddFileSystem@FS@@YAJW4FILESYSTEM_TYPE@@PB_W1HHH@Z")(1, L"", L"OSRoot:", 0, 0, 1);
}

using Construct = void(__thiscall *)(void *, const wchar_t *);
using Destroy = void(__thiscall *)(void *);
static void *txString(const wchar_t *path) {
    void *value;
    entry<Construct>("Common", "??0CTXStringW@@QAE@PB_W@Z")(&value, path);
    return value;
}

static void destroyString(void *value) {
    entry<Destroy>("Common", "??1CTXStringW@@QAE@XZ")(value);
}

static bool viewerAccepts(const wchar_t *path) {
    // ShowImageViewer 的格式检查按值接收并销毁 CTXStringW。
    return entry<int (*)(void *)>("AFUtil", "?IsPicFormat@Misc@Util@@YAHVCTXStringW@@@Z")(txString(path));
}

// GF 的位图和绘制纹理都要能实际锁定并读回像素，避免仅凭尺寸判断成功。
static unsigned firstPixel(const wchar_t *path, bool texture) {
    auto name = txString(path);
    auto create = entry<void *(*)(void **, bool, bool)>(
        "GF", texture ? "?CreateTextureFromFile@GF@Util@@YAPAUHGTEXTURE__@@ABVCTXStringW@@_N1@Z"
                      : "?CreateBitmapFromFile@GF@Util@@YAPAUHGBITMAP__@@ABVCTXStringW@@_N1@Z");
    auto image = create(&name, false, false);
    destroyString(&name);
    if (!image)
        return 0;
    uintptr_t bits[8]{};
    auto lock = entry<int (*)(void *, void *, void *)>("xGraphic32", texture ? "LockTextureBitsEx"
                                                                             : "LockBitmapBitsEx");
    check(lock(image, bits, nullptr) && bits[1] == 16 && bits[2] == 16 && bits[5], "GF lock");
    unsigned pixel = 0;
    memcpy(&pixel, reinterpret_cast<void *>(bits[5]), bits[3] == 64 ? 4 : 3);
    if (texture)
        entry<void (*)(void *, int)>("xGraphic32", "UnlockTextureBits")(image, 0);
    else
        entry<void (*)(void *)>("xGraphic32", "UnlockBitmapBits")(image);
    entry<void (*)(void *)>("xGraphic32", texture ? "DeleteTexture" : "DeleteBitmap")(image);
    return pixel;
}

// AFCtrl 的另一套图片加载器使用自己的 CxFile 和 xImage 解码。
static SIZE cxPreview(const wstring &path) {
    auto base = reinterpret_cast<uintptr_t>(af);
    uintptr_t image[6]{};
    auto name = txString(path.c_str());
    reinterpret_cast<void(__thiscall *)(void *)>(base + 0x17b472)(image);
    reinterpret_cast<bool(__thiscall *)(void *, void **)>(base + 0x17b5ca)(image, &name);
    SIZE size{static_cast<LONG>(image[3]), static_cast<LONG>(image[4])};
    reinterpret_cast<void(__thiscall *)(void *)>(base + 0x17b488)(image);
    destroyString(&name);
    return size;
}

#include "replacement.h"

int wmain(int argc, wchar_t **argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc != 3 && argc != 4)
        return 2;
    check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "COM");
    loadLibraries(argv[1]);
    const bool fixed = argc == 4;
    if (fixed) {
        auto dll = LoadLibraryExW(argv[3], nullptr,
                                  LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        check(dll != nullptr, "load DLL");
        auto initialize = reinterpret_cast<BOOL (*)()>(GetProcAddress(dll, "InitializeImages"));
        check(initialize && initialize() && initialize(), "initialize DLL");
    }
    const wstring dir = argv[2];
    const wstring root = L"OSRoot:" + dir;
    unsigned png = 0;
    for (const wstring name : {L"sample.jpg", L"sample.png", L"png.jpg", L"sample.gif", L"sample.webp",
                               L"alpha.jpg", L"anim.webp", L"broken.webp"}) {
        auto path = dir + L"\\" + name;
        Picture picture(GUID{});
        auto size = picture.loadPreview((L"OSRoot:" + path).c_str());
        check(picture.viewerPath() == L"OSRoot:" + path, "click target");
        bool viewer = viewerAccepts(path.c_str());
        unsigned pixel = firstPixel(path.c_str(), false);
        unsigned texture = firstPixel(path.c_str(), true);
        auto cx = cxPreview(L"OSRoot:" + path);
        printf("%ls preview=%ldx%ld viewer=%d pixel=%08x texture=%08x cx=%ldx%ld\n", name.c_str(),
               size.cx, size.cy, viewer, pixel, texture, cx.cx, cx.cy);
        check(cx.cx == size.cx && cx.cy == size.cy, "AFCtrl CxFile");
        if (name == L"anim.webp" || name == L"broken.webp" ||
            (!fixed && (name == L"sample.webp" || name == L"alpha.jpg"))) {
            check(!size.cx && !size.cy && !viewer && !pixel && !texture, "original WebP failure");
        } else {
            check(size.cx == 16 && size.cy == 16 && viewer, "readable sample");
            if (name != L"sample.gif")
                check(pixel != 0 && texture == pixel, "static bitmap and texture");
            if (name == L"alpha.jpg")
                check(pixel == 0x7fad0ed1, "VP8L alpha");
            if (name == L"sample.png")
                png = pixel;
            if (name == L"png.jpg" || name == L"sample.webp")
                check((pixel & 0xffffff) == (png & 0xffffff), "same pixels as PNG");
        }
    }
    for (bool rich : {true, false}) {
        sequence(root, rich, fixed, 6, 0, 6, false);
        sequence(root, rich, fixed, 1, 0, 6, false);
        sequence(root, rich, fixed, 1, 0, 1, false);
        sequence(root, rich, fixed, 1, 1, 1, false);
        sequence(root, rich, fixed, 6, 0, 6, true);
        boundaryCases(root, rich, fixed);
    }
    CoUninitialize();
    return 0;
}
