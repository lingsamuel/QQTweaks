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
static void loadLibraries(const wstring &bin, const wstring &dir) {
    af = LoadLibraryExW((bin + L"\\AFCtrl.dll").c_str(), nullptr,
                        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!af) {
        fprintf(stderr, "AFCtrl: %lu\n", GetLastError());
        exit(2);
    }
    auto mount = entry<HRESULT (*)(int, const wchar_t *, const wchar_t *, int, int, int)>(
        "Common", "?AddFileSystem@FS@@YAJW4FILESYSTEM_TYPE@@PB_W1HHH@Z");
    mount(1, L"", L"OSRoot:", 0, 0, 1);
    mount(1, (dir + L"\\").c_str(), L"UserDataImage:", 0, 0, 1);
    // 用同一份合成错误图模拟有实际布局尺寸的系统提示资源。
    mount(1, (dir + L"\\").c_str(), L"sysres:", 0, 0, 1);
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
static SIZE cxPreview(const wstring &path, unsigned *frames = nullptr) {
    auto base = reinterpret_cast<uintptr_t>(af);
    uintptr_t image[6]{};
    auto name = txString(path.c_str());
    reinterpret_cast<void(__thiscall *)(void *)>(base + 0x17b472)(image);
    reinterpret_cast<bool(__thiscall *)(void *, void **)>(base + 0x17b5ca)(image, &name);
    SIZE size{static_cast<LONG>(image[3]), static_cast<LONG>(image[4])};
    if (frames)
        *frames = image[2];
    reinterpret_cast<void(__thiscall *)(void *)>(base + 0x17b488)(image);
    destroyString(&name);
    return size;
}

#include "replacement.h"
#include "scroll.h"
#include "chat_links.h"

static wstring testProxyPath() {
    wchar_t exe[MAX_PATH];
    DWORD len = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    check(len && len < MAX_PATH, "test executable path");
    wstring path(exe);
    return path.substr(0, path.rfind(L'\\') + 1) + L"version.dll";
}

// 系统策略可能强制测试宿主优先命中 System32。仍先按短名检查实际结果，
// 仅在确认该策略和系统模块同时命中时，单独用测试目录路径验证代理行为。
static HMODULE loadTestProxy(const wstring &name) {
    HMODULE module = LoadLibraryW(name.c_str());
    PROCESS_MITIGATION_IMAGE_LOAD_POLICY policy{};
    if (!module || !GetProcessMitigationPolicy(GetCurrentProcess(), ProcessImageLoadPolicy,
                                               &policy, sizeof(policy)) ||
        !policy.PreferSystem32Images)
        return module;
    wchar_t system[MAX_PATH];
    UINT n = GetSystemDirectoryW(system, MAX_PATH);
    check(n && n < MAX_PATH, "system directory");
    if (module != GetModuleHandleW((wstring(system) + L"\\version.dll").c_str()))
        return module;
    check(FreeLibrary(module), "release system probe reference");
    puts("PreferSystem32Images: short name selected System32, testing proxy by full path");
    return LoadLibraryW(testProxyPath().c_str());
}

// 验证代理 version.dll 能透传全部常用版本接口，并从系统目录独立加载原库。
static void verifyVersionForwarding(HMODULE proxy, const wstring &qqExe) {
    using GetSizeW = DWORD(WINAPI *)(LPCWSTR, LPDWORD);
    using GetInfoW = BOOL(WINAPI *)(LPCWSTR, DWORD, DWORD, LPVOID);
    using GetSizeExW = DWORD(WINAPI *)(DWORD, LPCWSTR, LPDWORD);
    using GetInfoExW = BOOL(WINAPI *)(DWORD, LPCWSTR, DWORD, DWORD, LPVOID);
    using GetSizeA = DWORD(WINAPI *)(LPCSTR, LPDWORD);
    using GetInfoA = BOOL(WINAPI *)(LPCSTR, DWORD, DWORD, LPVOID);
    using QueryW = BOOL(WINAPI *)(LPCVOID, LPCWSTR, LPVOID *, PUINT);
    using QueryA = BOOL(WINAPI *)(LPCVOID, LPCSTR, LPVOID *, PUINT);
    using LangW = DWORD(WINAPI *)(DWORD, LPWSTR, DWORD);
    using LangA = DWORD(WINAPI *)(DWORD, LPSTR, DWORD);

    auto getSizeW = reinterpret_cast<GetSizeW>(GetProcAddress(proxy, "GetFileVersionInfoSizeW"));
    auto getInfoW = reinterpret_cast<GetInfoW>(GetProcAddress(proxy, "GetFileVersionInfoW"));
    auto getSizeExW = reinterpret_cast<GetSizeExW>(GetProcAddress(proxy, "GetFileVersionInfoSizeExW"));
    auto getInfoExW = reinterpret_cast<GetInfoExW>(GetProcAddress(proxy, "GetFileVersionInfoExW"));
    auto getSizeA = reinterpret_cast<GetSizeA>(GetProcAddress(proxy, "GetFileVersionInfoSizeA"));
    auto getInfoA = reinterpret_cast<GetInfoA>(GetProcAddress(proxy, "GetFileVersionInfoA"));
    auto queryW = reinterpret_cast<QueryW>(GetProcAddress(proxy, "VerQueryValueW"));
    auto queryA = reinterpret_cast<QueryA>(GetProcAddress(proxy, "VerQueryValueA"));
    auto langW = reinterpret_cast<LangW>(GetProcAddress(proxy, "VerLanguageNameW"));
    auto langA = reinterpret_cast<LangA>(GetProcAddress(proxy, "VerLanguageNameA"));
    check(getSizeW && getInfoW && getSizeExW && getInfoExW && getSizeA && getInfoA && queryW &&
              queryA && langW && langA,
          "proxy version exports");

    DWORD handle = 0x12345678;
    DWORD size = getSizeW(qqExe.c_str(), &handle);
    check(size > 0 && handle == 0, "GetFileVersionInfoSizeW");
    std::string buf(size, '\0');
    check(getInfoW(qqExe.c_str(), 0, size, buf.data()), "GetFileVersionInfoW");
    VS_FIXEDFILEINFO *info = nullptr;
    UINT len = 0;
    check(queryW(buf.data(), L"\\", reinterpret_cast<LPVOID *>(&info), &len) && info &&
              len == sizeof(VS_FIXEDFILEINFO),
          "VerQueryValueW");
    check(HIWORD(info->dwFileVersionMS) == 9 && LOWORD(info->dwFileVersionMS) == 7 &&
              HIWORD(info->dwFileVersionLS) == 23 && LOWORD(info->dwFileVersionLS) == 29400,
          "QQ.exe fixed version");

    DWORD sizeEx = getSizeExW(FILE_VER_GET_NEUTRAL, qqExe.c_str(), &handle);
    check(sizeEx > 0, "GetFileVersionInfoSizeExW");
    std::string bufEx(sizeEx, '\0');
    check(getInfoExW(FILE_VER_GET_NEUTRAL, qqExe.c_str(), 0, sizeEx, bufEx.data()),
          "GetFileVersionInfoExW");

    std::string qqExeA(qqExe.begin(), qqExe.end());
    DWORD sizeA = getSizeA(qqExeA.c_str(), &handle);
    check(sizeA > 0, "GetFileVersionInfoSizeA");
    std::string bufA(sizeA, '\0');
    check(getInfoA(qqExeA.c_str(), 0, sizeA, bufA.data()), "GetFileVersionInfoA");
    VS_FIXEDFILEINFO *infoA = nullptr;
    UINT lenA = 0;
    check(queryA(bufA.data(), "\\", reinterpret_cast<LPVOID *>(&infoA), &lenA) && infoA &&
              infoA->dwFileVersionMS == info->dwFileVersionMS &&
              infoA->dwFileVersionLS == info->dwFileVersionLS,
          "VerQueryValueA");

    wchar_t langBufW[64]{};
    char langBufA[64]{};
    check(langW(0x0804, langBufW, 64) > 0 && langBufW[0] != 0, "VerLanguageNameW");
    check(langA(0x0409, langBufA, 64) > 0 && langBufA[0] != 0, "VerLanguageNameA");

    SetLastError(0);
    check(getSizeW(L"Z:\\nonexistent_qqtweaks_probe.exe", &handle) == 0 && GetLastError() != 0,
          "GetFileVersionInfoSizeW error propagation");

    // 确认代理自身来自测试目录，且真实系统 version.dll 已独立加载，未递归回代理自身。
    wchar_t proxyPath[MAX_PATH], sysPath[MAX_PATH];
    DWORD pn = GetModuleFileNameW(proxy, proxyPath, MAX_PATH);
    UINT sn = GetSystemDirectoryW(sysPath, MAX_PATH);
    check(pn > 0 && pn < MAX_PATH && sn > 0 && sn + 13 < MAX_PATH, "module paths");
    wstring realPath = wstring(sysPath) + L"\\version.dll";
    check(_wcsicmp(proxyPath, testProxyPath().c_str()) == 0, "proxy loaded from app dir");
    HMODULE realMod = GetModuleHandleW(realPath.c_str());
    check(realMod != nullptr && realMod != proxy, "distinct system version.dll");
}

static bool waitForPatch(const BYTE *address, DWORD timeoutMs, const char *label) {
    DWORD start = GetTickCount();
    while (GetTickCount() - start <= timeoutMs) {
        if (*address == 0xe9) {
            printf("%s ready in %lu ms\n", label,
                   static_cast<unsigned long>(GetTickCount() - start));
            return true;
        }
        Sleep(1);
    }
    return false;
}

#include "ark_share.h"

int wmain(int argc, wchar_t **argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc != 3 && argc != 4)
        return 2;
    check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "COM");
    const wstring bin = argv[1];
    const wstring dir = argv[2];
    const wstring arg3 = argc == 4 ? argv[3] : L"";

    bool fixed = false;
    if (arg3.rfind(L"proxy-early:", 0) == 0) {
        // 模拟 QQ.exe 启动顺序：先由应用目录加载 version.dll，再分阶段加载图片模块。
        wstring proxySpec = arg3.substr(12);
        HMODULE proxy = loadTestProxy(proxySpec);
        check(proxy != nullptr, "load proxy early");
        verifyVersionForwarding(proxy, bin + L"\\QQ.exe");
        HMODULE ark = LoadLibraryExW((bin + L"\\arkImage.dll").c_str(), nullptr,
                                     LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        HMODULE ximg = LoadLibraryExW((bin + L"\\xImage.dll").c_str(), nullptr,
                                      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        check(ark && ximg, "staged load arkImage/xImage");
        auto arkRead = reinterpret_cast<const BYTE *>(GetProcAddress(ark, "arkReadImageInfo"));
        check(arkRead && waitForPatch(arkRead, 2000, "proxy-early webp"), "proxy-early webp hook");
        loadLibraries(bin, dir);
        auto afBase = reinterpret_cast<const BYTE *>(af);
        check(waitForPatch(afBase + 0x11fda1, 2000, "proxy-early replacement"),
              "proxy-early replacement hook");
        fixed = true;
    } else if (arg3.rfind(L"proxy-late:", 0) == 0) {
        loadLibraries(bin, dir);
        shares::loadChat(bin);
        wstring proxySpec = arg3.substr(11);
        HMODULE proxy = LoadLibraryW(proxySpec.c_str());
        check(proxy != nullptr, "load proxy late");
        verifyVersionForwarding(proxy, bin + L"\\QQ.exe");
        auto afBase = reinterpret_cast<const BYTE *>(af);
        check(waitForPatch(afBase + 0x11fda1, 2000, "proxy-late replacement"),
              "proxy-late replacement hook");
        fixed = true;
    } else if (arg3.rfind(L"proxy-guard:", 0) == 0) {
        // 非 QQ.exe 进程且未设置测试环境变量：应只透传 version.dll，不安装任何钩子。
        wstring proxySpec = arg3.substr(12);
        HMODULE proxy = loadTestProxy(proxySpec);
        check(proxy != nullptr, "load proxy guard");
        verifyVersionForwarding(proxy, bin + L"\\QQ.exe");
        loadLibraries(bin, dir);
        Sleep(100);
        check(!viewerAccepts((dir + L"\\sample.webp").c_str()), "proxy-guard must not hook");
        fixed = false;
    } else {
        loadLibraries(bin, dir);
        fixed = argc == 4;
        if (fixed) {
            shares::loadChat(bin);
            auto dll = LoadLibraryExW(arg3.c_str(), nullptr,
                                      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
            check(dll != nullptr, "load DLL");
            auto initialize = reinterpret_cast<BOOL (*)()>(GetProcAddress(dll, "InitializeImages"));
            check(initialize && initialize() && initialize(), "initialize DLL");
        }
    }
    if (fixed)
        check(waitForPatch(reinterpret_cast<const BYTE *>(af) + 0x16edcb, 2000, "scroll"),
              "scroll hook");
    testChatLinks(fixed);
    requestFailure(fixed);
    receiveResult(fixed);
    gifDisplay(dir, fixed);
    testScroll(fixed);
    if (fixed)
        shares::test(bin, dir);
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
