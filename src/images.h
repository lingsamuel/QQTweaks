#pragma once
#include <windows.h>
#include <MinHook.h>

// 私有接口只在对应的 QQ x86 模块上核实过。
static_assert(sizeof(void *) == 4);
bool prepareWebP(HMODULE ark, HMODULE ximage);
bool prepareReplacement(HMODULE af);
void prepareRichPictures(HMODULE af);
// 仅当 PNG 透明且与 QQ 将使用的位图对应时，才创建新的粘贴临时文件。
bool saveTransparentPng(HGLOBAL png, const STGMEDIUM &bitmap, const wchar_t *path);
void prepareScroll(HMODULE af, HMODULE graphics);
void prepareChatLinks(HMODULE af, HMODULE common);

enum class InstallProgress {
    Waiting,
    Installed,
    Mismatch,
};

bool matchesModule(HMODULE module, DWORD timestamp, DWORD size);
InstallProgress tryInstallAvailableImages();
