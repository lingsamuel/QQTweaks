#pragma once
#include <MinHook.h>
#include <shellapi.h>

namespace links {
static int dispatched, opened, hidden, copied;
static bool shellSucceeds;
static wstring target;

// 一边记录交给 Windows 的完整目标，一边在 QQ 路由进入实际扩展之前截停。
// 测试宿主有自己的 MinHook 实例，不修改被测 DLL 的钩子。
static BOOL WINAPI recordOpen(SHELLEXECUTEINFOW *info) {
    check(info->cbSize == sizeof(*info) && info->lpVerb && !wcscmp(info->lpVerb, L"open") &&
              info->lpFile && !info->lpParameters && !info->lpClass,
          "system browser association");
    ++opened;
    target = info->lpFile;
    return shellSucceeds;
}

static int __thiscall recordDispatch(void *, IUnknown *, IUnknown *, IUnknown *) {
    ++dispatched;
    return 1;
}

static HRESULT WINAPI hidePanel(void *, BOOL visible) {
    check(!visible, "dismiss link tip");
    ++hidden;
    return S_OK;
}

static void __thiscall recordCopy(void *, DWORD) {
    ++copied;
}

static void route(const wchar_t *url, bool web, bool httpType = true,
                  const wchar_t *name = L"strLinkRouteName") {
    using SetGuid = HRESULT(WINAPI *)(IUnknown *, const char *, const GUID *);
    using SetData = HRESULT(WINAPI *)(IUnknown *, const char *, IUnknown *);
    using GetBool = HRESULT(WINAPI *)(IUnknown *, const char *, BOOL *);
    using Start = HRESULT (*)(BSTR, IUnknown *, IUnknown *, IUnknown *);
    auto start = entry<Start>(
        "Common", "?StartRoute@DataRouteCenter@Util@@YAJPA_WPAUITXData@@1PAUITXDataRouteSink@@@Z");
    auto event = newData(), info = newData(), result = newData();
    GUID id{0x4d26df00, 0x33a5, 0x4855, {0xb3, 0x12, 0x76, 0x3c, 0x7a, 0xc5, 0x69, 0x8f}};
    if (!httpType)
        ++id.Data1;
    auto methods = *reinterpret_cast<void ***>(event);
    check(SUCCEEDED(reinterpret_cast<SetGuid>(methods[0x160 / 4])(event, "guidLink", &id)),
          "guidLink");
    setNumber(event, 0x118, "dwMsg", WM_LBUTTONUP);
    setText(info, "strLinkText", L"https://label.invalid/");
    if (url)
        setText(info, "strLinkHttp", url);
    check(SUCCEEDED(reinterpret_cast<SetData>(methods[0x170 / 4])(event, "pIDataInfo", info)),
          "pIDataInfo");
    setNumber(result, 0xf0, "bClickLinkProc", FALSE);
    opened = dispatched = 0;
    auto routeName = SysAllocString(name);
    check(start(routeName, event, result, nullptr) == S_OK, "start link route");
    SysFreeString(routeName);
    BOOL consumed = FALSE;
    methods = *reinterpret_cast<void ***>(result);
    check(SUCCEEDED(reinterpret_cast<GetBool>(methods[0x20 / 4])(result, "bClickLinkProc", &consumed)),
          "read link result");
    check(consumed == web && opened == web && dispatched == !web && (!web || target == url),
          "link target and exclusive dispatch");
    result->Release();
    info->Release();
    event->Release();
}

// 走提示面板的原生命令分派。只替换复制动作，避免触碰系统剪贴板。
static void tip(const wchar_t *url) {
    void *methods[0xc0 / 4 + 1]{};
    methods[0xc0 / 4] = reinterpret_cast<void *>(hidePanel);
    void **panel = methods;
    void *control[0x50 / 4]{};
    control[0x30 / 4] = &panel;
    control[0x48 / 4] = txString(url);
    auto action = reinterpret_cast<void(__thiscall *)(void *, DWORD, BSTR)>(
        reinterpret_cast<BYTE *>(af) + 0x247204);
    opened = hidden = copied = 0;
    // 普通打开及 QQ 选择其他浏览器的两个打开命令，都应只调用系统一次。
    int count = 0;
    for (DWORD command : {1, 6, 7}) {
        action(control, command, nullptr);
        ++count;
        check(opened == count && target == url && hidden == count && !copied, "tip open");
    }
    action(control, 2, nullptr);
    check(opened == count && hidden == count && copied == 1, "tip copy");
    destroyString(control + 0x48 / 4);
}
} // namespace links

static void testChatLinks(bool fixed) {
    using namespace links;
    auto common = reinterpret_cast<BYTE *>(GetModuleHandleW(L"Common.dll"));
    auto base = reinterpret_cast<BYTE *>(af);
    check(!memcmp(common + 0x17b030, "\x55\x8b\xec\x83\xec\x48\x53\x56\x57", 9),
          "Common route layout");
    check(MH_Initialize() == MH_OK &&
              MH_CreateHookApi(L"shell32.dll", "ShellExecuteExW", reinterpret_cast<void *>(recordOpen),
                               nullptr) == MH_OK &&
              MH_CreateHook(common + 0x17b030, reinterpret_cast<void *>(recordDispatch), nullptr) == MH_OK &&
              MH_CreateHook(base + 0x247fae, reinterpret_cast<void *>(recordCopy), nullptr) == MH_OK &&
              MH_EnableHook(MH_ALL_HOOKS) == MH_OK,
          "isolated link observers");
    const wchar_t *url = L"https://example.invalid/路径?a=1%26x&b=2#片段";
    shellSucceeds = true;
    route(url, fixed);
    if (fixed) {
        route(L"HTTP://127.0.0.1:8080/test?x=%2B#f", true);
        route(L"https://example.invalid/?url=https%3A%2F%2Finner.invalid%2F&v=1&v=2", true);
        route(L"https://[::1]:8080/a%20b#位置", true);
        route(L"file:///C:/example.txt", false);
        route(L"tencent://example", false);
        route(L"mailto:user@example.invalid", false);
        route(L"https://example.invalid/\"extra", false);
        route(L"https://example.invalid/\r\n", false);
        route(L"https://", false);
        route(nullptr, false);
        route(url, false, false);
        route(url, false, true, L"otherRoute");
        tip(url);
        shellSucceeds = false;
        route(url, true);
        tip(url);
    }
    check(MH_Uninitialize() == MH_OK, "remove link observers");
    printf("Chat links: %s\n", fixed ? "direct open and failure handled" : "original route");
}
