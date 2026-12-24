#include "images.h"

namespace {
SRWLOCK installLock = SRWLOCK_INIT;
bool mhInitialized = false;
bool pinned = false;
bool webpInstalled = false;
bool replacementInstalled = false;
bool arkChecked = false;
bool installFailed = false;

bool ensureMinHook() {
    if (mhInitialized)
        return true;
    if (MH_Initialize() != MH_OK)
        return false;
    mhInitialized = true;
    return true;
}

bool ensurePinned() {
    if (pinned)
        return true;
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(&ensurePinned), &self))
        return false;
    pinned = true;
    return true;
}

void markFailed() {
    installFailed = true;
    if (!webpInstalled && !replacementInstalled && mhInitialized) {
        MH_Uninitialize();
        mhInitialized = false;
    }
}
} // namespace

bool matchesModule(HMODULE module, DWORD timestamp, DWORD size) {
    if (!module)
        return false;
    auto base = reinterpret_cast<const BYTE *>(module);
    auto pe = reinterpret_cast<const IMAGE_NT_HEADERS *>(
        base + reinterpret_cast<const IMAGE_DOS_HEADER *>(base)->e_lfanew);
    return pe->FileHeader.TimeDateStamp == timestamp && pe->OptionalHeader.SizeOfImage == size;
}

// 按已就绪的目标模块分阶段安装并启用钩子。任一目标模块版本不匹配时立即停止。
InstallProgress tryInstallAvailableImages() {
    AcquireSRWLockExclusive(&installLock);
    struct Unlock {
        ~Unlock() {
            ReleaseSRWLockExclusive(&installLock);
        }
    } unlock;

    if (installFailed)
        return InstallProgress::Mismatch;
    if (webpInstalled && replacementInstalled && arkChecked)
        return InstallProgress::Installed;

    auto af = GetModuleHandleW(L"AFCtrl.dll");
    auto ark = GetModuleHandleW(L"arkImage.dll");
    auto ximage = GetModuleHandleW(L"xImage.dll");
    if ((af && !matchesModule(af, 0x678f6b2a, 0x48f000)) ||
        (ark && !matchesModule(ark, 0x678f6b2a, 0x12000)) ||
        (ximage && !matchesModule(ximage, 0x678f6b31, 0x3b000))) {
        markFailed();
        return InstallProgress::Mismatch;
    }

    bool addWebp = false;
    if (!webpInstalled && ark && ximage) {
        if (!ensureMinHook() || !ensurePinned() || !prepareWebP(ark, ximage)) {
            markFailed();
            return InstallProgress::Mismatch;
        }
        addWebp = true;
    }

    bool addReplacement = false;
    auto graphics = GetModuleHandleW(L"xGraphic32.dll");
    auto common = GetModuleHandleW(L"Common.dll");
    if (!replacementInstalled && af && common && GetModuleHandleW(L"GF.dll") && graphics) {
        if (!ensureMinHook() || !ensurePinned() || !prepareReplacement(af)) {
            markFailed();
            return InstallProgress::Mismatch;
        }
        // 独立的控件改动与图片替换一起启用，匹配失败不影响其他功能。
        prepareRichPictures(af);
        prepareScroll(af, graphics);
        prepareChatLinks(af, common);
        addReplacement = true;
    }

    // ChatFrameApp 常晚于 AFCtrl 加载。图片控件不依赖聊天模块，先独立生效。
    bool addArk = false;
    if (!arkChecked && (addReplacement || replacementInstalled)) {
        auto chat = GetModuleHandleW(L"ChatFrameApp.dll");
        auto json = GetModuleHandleW(L"jsonc.dll");
        if (chat && json) {
            addArk = prepareArkShares(chat, GetModuleHandleW(L"GF.dll"), graphics, json);
            arkChecked = true;
        }
    }
    if ((addWebp || addReplacement || addArk) && MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        markFailed();
        return InstallProgress::Mismatch;
    }
    if (addWebp)
        webpInstalled = true;
    if (addReplacement)
        replacementInstalled = true;
    if (!webpInstalled || !replacementInstalled)
        return InstallProgress::Waiting;
    return arkChecked ? InstallProgress::Installed : InstallProgress::WaitingForChat;
}

#ifndef QQTWEAKS_PROXY
// 进程内显式接入。要求全部目标图片模块均已加载，避免半初始化状态。
extern "C" __declspec(dllexport) BOOL __cdecl InitializeImages() {
    if (!GetModuleHandleW(L"AFCtrl.dll") || !GetModuleHandleW(L"arkImage.dll") ||
        !GetModuleHandleW(L"xImage.dll"))
        return FALSE;
    // 独立图片宿主可以不加载聊天模块。后续调用仍可补装 Ark。
    auto progress = tryInstallAvailableImages();
    return progress == InstallProgress::Installed || progress == InstallProgress::WaitingForChat;
}
#endif
