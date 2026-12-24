#include "images.h"
#include <shellapi.h>
#include <wininet.h>
#include <wrl/client.h>
#include <cwchar>

namespace {
// 与 CTXHttpLink 识别的 guidLink 一致。其他 QQ 操作即使带有网页字段也不能接管。
constexpr GUID httpLink{0x4d26df00, 0x33a5, 0x4855, {0xb3, 0x12, 0x76, 0x3c, 0x7a, 0xc5, 0x69, 0x8f}};
HRESULT(__thiscall *originalRoute)(void *, BSTR, IUnknown *, IUnknown *, IUnknown *);
void(__thiscall *originalTipOpen)(void *, DWORD, DWORD);
BSTR(__thiscall *getBstr)(void *);
} // namespace

// 卡片标签与实际打开操作共用同一份协议、主机和字符检查，不访问网络。
std::wstring_view webLinkHost(std::wstring_view url) {
    if ((url.size() < 7 || _wcsnicmp(url.data(), L"http://", 7)) &&
        (url.size() < 8 || _wcsnicmp(url.data(), L"https://", 8)))
        return {};
    // Shell 接收以零结尾的单个目标，不能让嵌入的空字符截短网址。
    for (auto ch : url) {
        if (ch < L' ' || ch == L'"')
            return {};
    }
    URL_COMPONENTSW parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = 1;
    if (!InternetCrackUrlW(url.data(), url.size(), 0, &parts) || !parts.dwHostNameLength)
        return {};
    return {parts.lpszHostName, parts.dwHostNameLength};
}

// 交给 Shell 的是未重新编码的原字符串。系统打开失败也不再分发给 QQ。
bool openWebLink(const wchar_t *url, UINT length) {
    if (!url || webLinkHost({url, length}).empty())
        return false;

    SHELLEXECUTEINFOW open{};
    open.cbSize = sizeof(open);
    open.lpVerb = L"open";
    open.lpFile = url;
    open.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&open);
    return true;
}

namespace {
// 两种聊天窗口都把链接 GUID 放在事件上，实际地址保存在内层 ITXData。
bool openChatLink(IUnknown *event) {
    auto methods = *reinterpret_cast<void ***>(event);
    using GetGuid = HRESULT(WINAPI *)(IUnknown *, const char *, GUID *);
    using GetData = HRESULT(WINAPI *)(IUnknown *, const char *, IUnknown **);
    using GetText = HRESULT(WINAPI *)(IUnknown *, const char *, BSTR *);
    GUID id{};
    if (FAILED(reinterpret_cast<GetGuid>(methods[0x90 / 4])(event, "guidLink", &id)) ||
        !IsEqualGUID(id, httpLink))
        return false;

    Microsoft::WRL::ComPtr<IUnknown> info;
    if (FAILED(reinterpret_cast<GetData>(methods[0xe0 / 4])(event, "pIDataInfo", &info)) || !info)
        return false;
    methods = *reinterpret_cast<void ***>(info.Get());
    BSTR url = nullptr;
    HRESULT hr = reinterpret_cast<GetText>(methods[0x70 / 4])(info.Get(), "strLinkHttp", &url);
    bool handled = SUCCEEDED(hr) && openWebLink(url, SysStringLen(url));
    SysFreeString(url);
    return handled;
}

// 早于自动登录扩展和 CTXHttpLink 的 0x42B 检查。只有明确的链接点击才读取事件。
HRESULT __thiscall startRoute(void *self, BSTR name, IUnknown *event, IUnknown *result,
                              IUnknown *sink) {
    if (!name || wcscmp(name, L"strLinkRouteName") || !event || !openChatLink(event))
        return originalRoute(self, name, event, result, sink);
    if (result) {
        using SetBool = HRESULT(WINAPI *)(IUnknown *, const char *, BOOL);
        auto methods = *reinterpret_cast<void ***>(result);
        reinterpret_cast<SetBool>(methods[0xf0 / 4])(result, "bClickLinkProc", TRUE);
    }
    return S_OK;
}

// 提示控件的打开命令独立于聊天路由。沿用原例程末尾的面板收起动作。
void __thiscall openFromTip(void *self, DWORD browser, DWORD flags) {
    auto tip = static_cast<BYTE *>(self);
    // GetBSTR 借用控件的 CTXStringW 缓冲区，所有权仍在 QQ。
    auto url = getBstr(tip + 0x48);
    if (!openWebLink(url, SysStringLen(url)))
        return originalTipOpen(self, browser, flags);

    if (auto panel = *reinterpret_cast<void **>(tip + 0x30)) {
        using Show = HRESULT(WINAPI *)(void *, BOOL);
        auto methods = *static_cast<void ***>(panel);
        reinterpret_cast<Show>(methods[0xc0 / 4])(panel, FALSE);
    }
}
} // namespace

// 两个入口共用现有的 MinHook 安装阶段。布局不匹配时不启用链接功能。
void prepareChatLinks(HMODULE af, HMODULE common) {
    auto route = reinterpret_cast<BYTE *>(common) + 0x17d160;
    auto tip = reinterpret_cast<BYTE *>(af) + 0x24816e;
    if (!matchesModule(common, 0x678f6b2b, 0x2ef000) ||
        memcmp(route, "\x55\x8b\xec\x83\xe4\xf8\x83\xec\x14\x53\x56\x57", 12) ||
        memcmp(tip, "\x55\x8b\xec\x81\xec\x54\x04\x00\x00", 9))
        return;
    getBstr = reinterpret_cast<decltype(getBstr)>(
        GetProcAddress(common, "?GetBSTR@CTXStringW@@QBEPA_WXZ"));
    if (!getBstr ||
        MH_CreateHook(route, reinterpret_cast<void *>(startRoute),
                      reinterpret_cast<void **>(&originalRoute)) != MH_OK)
        return;
    if (MH_CreateHook(tip, reinterpret_cast<void *>(openFromTip),
                      reinterpret_cast<void **>(&originalTipOpen)) != MH_OK)
        MH_RemoveHook(route);
}
