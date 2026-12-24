#include "images.h"
#include <cwchar>

extern "C" FARPROC volatile versionProcs[17];

namespace {
constexpr unsigned kExportCount = 17;
constexpr const char *kExportNames[kExportCount] = {
    "GetFileVersionInfoA",        "GetFileVersionInfoByHandle", "GetFileVersionInfoExA",
    "GetFileVersionInfoExW",      "GetFileVersionInfoSizeA",    "GetFileVersionInfoSizeExA",
    "GetFileVersionInfoSizeExW",  "GetFileVersionInfoSizeW",    "GetFileVersionInfoW",
    "VerFindFileA",               "VerFindFileW",               "VerInstallFileA",
    "VerInstallFileW",            "VerLanguageNameA",           "VerLanguageNameW",
    "VerQueryValueA",             "VerQueryValueW",
};

struct LdrUnicodeString {
    USHORT length;
    USHORT maximumLength;
    PWSTR buffer;
};

struct LdrDllNotificationInfo {
    ULONG flags;
    const LdrUnicodeString *fullDllName;
    const LdrUnicodeString *baseDllName;
    PVOID dllBase;
    ULONG sizeOfImage;
};

union LdrDllNotificationData {
    LdrDllNotificationInfo loaded;
    LdrDllNotificationInfo unloaded;
};

constexpr ULONG kLdrDllNotificationLoaded = 1;
using LdrDllNotificationCallback = void(CALLBACK *)(ULONG, const LdrDllNotificationData *, PVOID);
using LdrRegisterDllNotificationFn = LONG(NTAPI *)(ULONG, LdrDllNotificationCallback, PVOID, PVOID *);
using LdrUnregisterDllNotificationFn = LONG(NTAPI *)(PVOID);

HMODULE selfModule = nullptr;
HMODULE realVersion = nullptr;
HANDLE wakeEvent = nullptr;
HANDLE stopEvent = nullptr;

bool matchesExportedName(const LdrUnicodeString *name, const wchar_t *target) {
    if (!name || !name->buffer)
        return false;
    size_t count = name->length / sizeof(wchar_t);
    size_t targetLen = wcslen(target);
    return count == targetLen && _wcsnicmp(name->buffer, target, count) == 0;
}

bool isTargetImageModule(const LdrUnicodeString *name) {
    static constexpr const wchar_t *kModules[] = {
        L"AFCtrl.dll", L"arkImage.dll", L"xImage.dll",
        L"Common.dll", L"GF.dll",       L"xGraphic32.dll",
        L"ChatFrameApp.dll", L"jsonc.dll",
    };
    for (auto target : kModules) {
        if (matchesExportedName(name, target))
            return true;
    }
    return false;
}

// 仅在目标 QQ.exe（或隔离测试显式声明的宿主）中启动监听线程；
// 同目录其它辅助进程只透传系统 version.dll，不安装任何钩子。
bool shouldAutoInitialize() {
    auto host = GetModuleHandleW(nullptr);
    wchar_t path[MAX_PATH];
    DWORD len = GetModuleFileNameW(host, path, MAX_PATH);
    if (len && len < MAX_PATH) {
        const wchar_t *base = wcsrchr(path, L'\\');
        base = base ? base + 1 : path;
        if (!_wcsicmp(base, L"QQ.exe") && matchesModule(host, 0x678f6791, 0x12000))
            return true;
    }
    wchar_t testFlag[8];
    DWORD n = GetEnvironmentVariableW(L"QQTWEAKS_PROXY_TEST", testFlag, 8);
    return n == 1 && testFlag[0] == L'1';
}

// 回调运行在加载器锁内，只做字符串比对和 SetEvent，绝不直接调用 MinHook。
void CALLBACK onDllNotification(ULONG reason, const LdrDllNotificationData *data, PVOID) {
    if (reason == kLdrDllNotificationLoaded && data && isTargetImageModule(data->loaded.baseDllName) &&
        wakeEvent) {
        SetEvent(wakeEvent);
    }
}

DWORD WINAPI watcherThread(void *param) {
    auto selfRef = static_cast<HMODULE>(param);
    PVOID cookie = nullptr;
    LdrUnregisterDllNotificationFn unregisterFn = nullptr;
    if (auto ntdll = GetModuleHandleW(L"ntdll.dll")) {
        auto registerFn = reinterpret_cast<LdrRegisterDllNotificationFn>(
            GetProcAddress(ntdll, "LdrRegisterDllNotification"));
        unregisterFn = reinterpret_cast<LdrUnregisterDllNotificationFn>(
            GetProcAddress(ntdll, "LdrUnregisterDllNotification"));
        if (registerFn && unregisterFn)
            registerFn(0, onDllNotification, nullptr, &cookie);
    }

    HANDLE waits[2] = {stopEvent, wakeEvent};
    for (;;) {
        auto progress = tryInstallAvailableImages();
        if (progress == InstallProgress::Installed || progress == InstallProgress::Mismatch)
            break;
        // 即使注册通知失败也保留低频兜底轮询，否则完全事件驱动零唤醒开销。
        DWORD timeout = cookie ? INFINITE : 50;
        DWORD signaled = WaitForMultipleObjects(2, waits, FALSE, timeout);
        if (signaled == WAIT_OBJECT_0 || signaled == WAIT_FAILED)
            break;
    }

    if (cookie && unregisterFn)
        unregisterFn(cookie);
    FreeLibraryAndExitThread(selfRef, 0);
}

BOOL CALLBACK loadRealVersion(PINIT_ONCE, void *, void **) {
    wchar_t path[MAX_PATH];
    UINT n = GetSystemDirectoryW(path, MAX_PATH);
    if (!n || n + 13 >= MAX_PATH)
        return FALSE;
    if (path[n - 1] != L'\\')
        path[n++] = L'\\';
    wcscpy(path + n, L"version.dll");

    // 传入系统目录绝对路径，避免命中应用目录中的代理 DLL 自身。
    HMODULE mod = LoadLibraryW(path);
    if (!mod || mod == selfModule)
        return FALSE;
    realVersion = mod;
    for (unsigned i = 0; i < kExportCount; ++i) {
        FARPROC proc = GetProcAddress(mod, kExportNames[i]);
        InterlockedExchangePointer(reinterpret_cast<void *volatile *>(&versionProcs[i]),
                                   reinterpret_cast<void *>(proc));
    }
    return TRUE;
}
} // namespace

extern "C" {
FARPROC volatile versionProcs[kExportCount]{};

FARPROC __cdecl resolveVersionProc(unsigned index) {
    if (index >= kExportCount)
        return nullptr;
    DWORD savedError = GetLastError();
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, loadRealVersion, nullptr, nullptr);
    SetLastError(savedError);
    return versionProcs[index];
}
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        selfModule = module;
        DisableThreadLibraryCalls(module);
        if (shouldAutoInitialize()) {
            wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            HMODULE selfRef = nullptr;
            if (wakeEvent && stopEvent &&
                GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                   reinterpret_cast<LPCWSTR>(&watcherThread), &selfRef)) {
                HANDLE thread = CreateThread(nullptr, 0, watcherThread, selfRef, 0, nullptr);
                if (thread) {
                    CloseHandle(thread);
                } else {
                    // CreateThread 失败时保留句柄不阻塞 DllMain；不在此处调用 FreeLibrary。
                    CloseHandle(wakeEvent);
                    CloseHandle(stopEvent);
                    wakeEvent = nullptr;
                    stopEvent = nullptr;
                }
            }
        }
    } else if (reason == DLL_PROCESS_DETACH && !reserved && stopEvent) {
        SetEvent(stopEvent);
    }
    return TRUE;
}
