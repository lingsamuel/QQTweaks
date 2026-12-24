#pragma once
#include <windows.h>
#include <MinHook.h>
#include <string_view>

// 私有接口只在对应的 QQ x86 模块上核实过。
static_assert(sizeof(void *) == 4);
bool prepareWebP(HMODULE ark, HMODULE ximage);
bool prepareReplacement(HMODULE af);
void prepareRichPictures(HMODULE af);
// 仅当 PNG 透明且与 QQ 将使用的位图对应时，才创建新的粘贴临时文件。
bool saveTransparentPng(HGLOBAL png, const STGMEDIUM &bitmap, const wchar_t *path);
void prepareScroll(HMODULE af, HMODULE graphics);
void prepareChatLinks(HMODULE af, HMODULE common);
// 目标地址来自 BSTR 或以零结尾的 wstring。保留长度以检查内嵌空字符。
std::wstring_view webLinkHost(std::wstring_view url);
bool openWebLink(const wchar_t *url, UINT length);
bool prepareArkShares(HMODULE chat, HMODULE gf, HMODULE graphics, HMODULE json);

enum class InstallProgress {
    Waiting,
    WaitingForChat,
    Installed,
    Mismatch,
};

bool matchesModule(HMODULE module, DWORD timestamp, DWORD size);
InstallProgress tryInstallAvailableImages();
