#include "images.h"

static bool matches(HMODULE module, DWORD timestamp, DWORD size) {
    if (!module)
        return false;
    auto base = reinterpret_cast<const BYTE *>(module);
    auto pe = reinterpret_cast<const IMAGE_NT_HEADERS *>(
        base + reinterpret_cast<const IMAGE_DOS_HEADER *>(base)->e_lfanew);
    return pe->FileHeader.TimeDateStamp == timestamp && pe->OptionalHeader.SizeOfImage == size;
}

static BOOL CALLBACK initialize(PINIT_ONCE, void *, void **) {
    auto af = GetModuleHandleW(L"AFCtrl.dll");
    auto ark = GetModuleHandleW(L"arkImage.dll");
    auto ximage = GetModuleHandleW(L"xImage.dll");
    if (!matches(af, 0x678f6b2a, 0x48f000) || !matches(ark, 0x678f6b2a, 0x12000) ||
        !matches(ximage, 0x678f6b31, 0x3b000))
        return FALSE;
    if (MH_Initialize() != MH_OK)
        return FALSE;

    // MinHook 静态链接，只操作本 DLL 创建的入口。宿主在加载图片前调用。
    HMODULE self;
    if (!prepareWebP(ark, ximage) || !prepareReplacement(af) ||
        !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(&initialize), &self) ||
        MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        MH_Uninitialize();
        return FALSE;
    }
    return TRUE;
}

// 进程内显式接入。入口生效后保持模块驻留，避免解码中的回调悬空。
extern "C" __declspec(dllexport) BOOL __cdecl InitializeImages() {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    return InitOnceExecuteOnce(&once, initialize, nullptr, nullptr);
}
