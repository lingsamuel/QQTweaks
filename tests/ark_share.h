#pragma once
#include <wininet.h>

// 走原版 CArkAppMsgFrame 的构造、查询失败和释放路径。宿主没有聊天窗口，
// 拦截警告控件更新、事件绑定、外部 IO 及默认浏览器，使用 GF 的真实画布。
namespace shares {
using Frame = void **;
static BYTE *chat, *gf;
static int refreshes, nativeDraws;
static LONG volatile lookups, downloads, finished;
static HANDLE allowRead;
static std::vector<BYTE> sample;

static void loadChat(const wstring &bin) {
    if (chat)
        return;
    chat = reinterpret_cast<BYTE *>(LoadLibraryExW((bin + L"\\ChatFrameApp.dll").c_str(), nullptr,
                                      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32));
    check(chat != nullptr, "load ChatFrameApp");
    gf = reinterpret_cast<BYTE *>(GetModuleHandleW(L"GF.dll"));
}

static HRESULT WINAPI redraw(void *, const RECT *) {
    ++refreshes;
    return S_OK;
}
static void __thiscall warning(void *, void *, int) {}
static HRESULT __thiscall subscribe(void *, void *) { return S_OK; }
static void __thiscall nativePaint(void *, Frame, DWORD, void *, DWORD, void *) {
    ++nativeDraws;
}

// 只允许合成缓存。等待信号模拟封面到达，网络路径在发出请求之前截停。
static HANDLE WINAPI lookup(LPCWSTR url, INTERNET_CACHE_ENTRY_INFOW *info, DWORD *size, BOOL, DWORD) {
    if (!info) {
        InterlockedIncrement(&lookups);
        *size = sizeof(*info);
        return nullptr;
    }
    if (wcsstr(url, L"/broken")) {
        info->dwSizeLow = 8;
        return reinterpret_cast<HANDLE>(2);
    }
    if (!wcsstr(url, L"/local"))
        return nullptr;
    info->dwSizeLow = sample.size();
    return reinterpret_cast<HANDLE>(1);
}
static BOOL WINAPI readCache(HANDLE stream, DWORD, void *data, DWORD *length, DWORD) {
    if (stream == reinterpret_cast<HANDLE>(2)) {
        memset(data, 0, *length);
        return TRUE;
    }
    check(WaitForSingleObject(allowRead, 5000) == WAIT_OBJECT_0, "unblock cover read");
    check(*length == sample.size(), "cover size");
    memcpy(data, sample.data(), sample.size());
    return TRUE;
}
static BOOL WINAPI unlockCache(HANDLE, DWORD) {
    InterlockedIncrement(&finished);
    return TRUE;
}
static HINTERNET WINAPI download(HINTERNET, LPCWSTR url, LPCWSTR, DWORD, DWORD flags, DWORD_PTR) {
    check(!wcscmp(url, L"https://qq.ugcimg.cn/missing"), "only QQ image request");
    constexpr auto required = INTERNET_FLAG_NO_AUTO_REDIRECT | INTERNET_FLAG_NO_COOKIES |
                              INTERNET_FLAG_NO_AUTH | INTERNET_FLAG_NO_CACHE_WRITE;
    check((flags & required) == required, "no credentials, redirects or cache writes");
    InterlockedIncrement(&downloads);
    return nullptr;
}

struct Message {
    Frame table = methods;
    void *methods[0x60 / 4]{};
    wstring app = L"com.tencent.tuwen.lua", view = L"news", meta, prompt;
    static HRESULT WINAPI get(Frame self, BSTR *out, const wstring Message::*which) {
        auto message = reinterpret_cast<Message *>(self);
        *out = SysAllocString((message->*which).c_str());
        return S_OK;
    }
    static HRESULT WINAPI empty(Frame, BSTR *out) {
        *out = SysAllocString(L"");
        return S_OK;
    }
    static HRESULT WINAPI getView(Frame p, BSTR *o) { return get(p, o, &Message::view); }
    static HRESULT WINAPI getApp(Frame p, BSTR *o) { return get(p, o, &Message::app); }
    static HRESULT WINAPI getMeta(Frame p, BSTR *o) { return get(p, o, &Message::meta); }
    static HRESULT WINAPI getPrompt(Frame p, BSTR *o) { return get(p, o, &Message::prompt); }
    Message() {
        methods[0x34 / 4] = reinterpret_cast<void *>(getApp);
        methods[0x44 / 4] = reinterpret_cast<void *>(empty);
        methods[0x3c / 4] = reinterpret_cast<void *>(getView);
        methods[0x4c / 4] = reinterpret_cast<void *>(getPrompt);
        methods[0x5c / 4] = reinterpret_cast<void *>(getMeta);
    }
};

struct Fixture {
    Message msg;
    void *frame[0x140 / 4]{}, *control[0x100 / 4]{};
    Fixture() {
        reinterpret_cast<void(__thiscall *)(Frame)>(chat + 0xd52f)(frame);
        frame[0x30 / 4] = &msg.table;
        frame[0x34 / 4] = control;
        control[0] = gf + 0x1b4aa4;
        control[2] = gf + 0x1b40a8;
        reinterpret_cast<BYTE *>(control)[0xae] = 255;
    }
    ~Fixture() {
        frame[0x30 / 4] = frame[0x34 / 4] = nullptr;
        reinterpret_cast<void(__thiscall *)(Frame)>(chat + 0xd794)(frame);
    }
    void query(const wstring &meta, int status = 6) {
        msg.meta = meta;
        auto reason = txString(L"unsupported");
        using Query = HRESULT(__thiscall *)(Frame, int, void *, void *, void *);
        check(reinterpret_cast<Query>(chat + 0xf7ba)(frame, status, &reason, nullptr, nullptr) == S_OK,
              "native Ark failure callback");
        destroyString(&reason);
    }
    void click() {
        using Click = HRESULT(__thiscall *)(Frame, void *, void *, void *, void *, void *);
        check(reinterpret_cast<Click>(chat + 0xfdd1)(frame, nullptr, nullptr, nullptr, nullptr,
                                                    nullptr) == S_OK, "Ark click consumed");
    }
    std::vector<DWORD> render(int w = 425, int h = 87, bool expect = true) {
        // 从原版 GF 的父画布分派入口开始，检查非零原点、子裁剪和最终像素。
        int x = 11, y = 7;
        auto canvas = scroll::create(w + 30, h + 20, nullptr);
        auto dc = scroll::handle(canvas);
        PatBlt(dc, 0, 0, w + 30, h + 20, BLACKNESS);
        RECT bounds{x, y, x + w, y + h};
        *reinterpret_cast<RECT *>(control + 0x68 / 4) = bounds;
        *reinterpret_cast<RECT *>(control + 0x78 / 4) = {x, y, w, h};
        int before = nativeDraws;
        using Paint = void(__thiscall *)(void *, Frame, DWORD, void *, DWORD, void *, RECT);
        auto draw = reinterpret_cast<Paint>(gf + 0x169140);
        draw(nullptr, control, 255, canvas, 4, nullptr, {0, 0, w, h});
        check(nativeDraws == before + !expect, "only unsupported shares replace GF drawing");
        GdiFlush();
        auto info = scroll::bitmap(dc);
        auto pixels = static_cast<DWORD *>(info.bmBits);
        int stride = info.bmWidthBytes / 4;
        check(!pixels[0] && !pixels[(y + h) * stride + x + w], "card clip");
        std::vector<DWORD> out;
        for (int row = y; row < y + h; ++row) {
            auto p = pixels + row * stride + x;
            out.insert(out.end(), p, p + w);
        }
        scroll::destroy(canvas);
        if (expect) {
            check(std::all_of(out.begin(), out.end(), [](DWORD v) { return v >= 0xff000000; }),
                  "opaque composite");
            check(std::count_if(out.begin(), out.end(), [](DWORD v) { return v < 0xffaaaaaa; }) > 20,
                  "visible text");
        }
        return out;
    }
};

} // namespace shares

#include "struct_share.h"

namespace shares {
template<class Condition>
static void pump(Condition ready) {
    DWORD start = GetTickCount();
    while (!ready() && GetTickCount() - start < 3000) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, WM_TIMER, WM_TIMER, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(5);
    }
    check(ready(), "cover task completion");
}

static void test(const wstring &bin, const wstring &dir) {
    loadChat(bin);
    check(waitForPatch(chat + 0xf7ba, 3000, "Ark"), "Ark hook");
    check(MH_Initialize() == MH_OK, "share observers");
    auto observe = [](BYTE *at, auto fn) {
        check(MH_CreateHook(at, reinterpret_cast<void *>(fn), nullptr) == MH_OK, "observe Ark");
    };
    observe(chat + 0x113a1, warning);
    observe(chat + 0x1133a, subscribe);
    observe(gf + 0x4b860, redraw);
    observe(gf + 0x167d10, nativePaint);
    observe(entry<BYTE *>("shell32", "ShellExecuteExW"), links::recordOpen);
    observe(entry<BYTE *>("wininet", "RetrieveUrlCacheEntryStreamW"), lookup);
    observe(entry<BYTE *>("wininet", "ReadUrlCacheEntryStream"), readCache);
    observe(entry<BYTE *>("wininet", "UnlockUrlCacheEntryStream"), unlockCache);
    observe(entry<BYTE *>("wininet", "InternetOpenUrlW"), download);
    native::install(observe);
    check(MH_EnableHook(MH_ALL_HOOKS) == MH_OK, "enable share observers");
    auto file = _wfopen((dir + L"\\0_tmb.jpg").c_str(), L"rb");
    check(file != nullptr, "local PNG");
    sample.resize(65536);
    sample.resize(fread(sample.data(), 1, sample.size(), file));
    fclose(file);
    allowRead = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    links::opened = 0;
    links::shellSucceeds = true;
    const wstring target = L"https://post.invalid/a?one=1%26two&b=2#路径";
    auto data = [&](const wstring &image) {
        return LR"({"news":{"title":"林间漫步 · 周末路线","desc":"地图与沿途风景","tag":"远足社区","jumpUrl":")" +
               target + LR"(","preview":")" + image + L"\"}}";
    };
    {
        Fixture one, two;
        auto local = data(L"https://other.invalid/local");
        one.render(425, 87, false);
        one.query(local);
        one.query(local);
        two.query(local);
        auto plain = one.render();
        check(plain == two.render() && !links::opened, "text before image");
        pump([] { return lookups == 1; });
        SetEvent(allowRead);
        pump([] { return refreshes == 2; });
        auto image = one.render();
        check(image != plain && image[43 * 425 + 30] == 0xff0a0055 && image == two.render() &&
              lookups == 1 && !downloads, "one shared cached cover");
        one.click();
        check(links::opened == 1 && links::target == target, "open exact URL once");
        one.frame[0x30 / 4] = &two.msg.table;
        one.render(425, 87, false);
        one.frame[0x30 / 4] = &one.msg.table;
        one.query(local, 5);
        one.render(425, 87, false);
        one.query(local, 7);
        one.render(425, 87, false);
        one.query(LR"({"news":{"title":"无封面","jumpUrl":"file:///local"}})");
        one.render(280, 58);
        one.click();
        check(links::opened == 1, "no action for non-web targets");
        one.query(LR"({"payment":{"title":"pay"}})");
        one.render(425, 87, false);
        one.query(L"invalid");
        one.render(425, 87, false);
        one.msg.view = L"article";
        one.msg.prompt = L"来自其他站点的分享" + wstring(90, L'文');
        one.query(LR"({"article":{"jumpUrl":"https://different.invalid/"},)"
                  LR"("news":{"title":"unused","jumpUrl":"https://wrong.invalid/"}})");
        one.render(560, 116);
        one.click();
        check(links::opened == 2 && links::target == L"https://different.invalid/", "view and prompt");
        one.query(LR"({"article":{"jumpUrl":"tencent://internal","title":"internal"}})");
        one.render(425, 87, false);
        one.msg.view = L"news";
        one.query(data(L"https://other.invalid/broken"));
        check(one.render() == plain, "broken preview initially text");
        pump([] { return finished == 2; });
        for (auto url : {L"https://qq.ugcimg.cn.other.invalid/p", L"https://qq.ugcimg.cn@other.invalid/p",
                         L"http://qq.ugcimg.cn/p", L"https://qq.ugcimg.cn/missing"}) {
            one.query(data(url));
            check(one.render() == plain, "uncached text fallback");
        }
        pump([] { return downloads == 1 && lookups == 6; });
        check(refreshes == 2 && one.render() == plain, "failed cover preserves text");
        ResetEvent(allowRead);
        one.query(data(L"https://other.invalid/local-late"));
        one.render();
        pump([] { return lookups == 7; });
    }
    SetEvent(allowRead);
    {
        Fixture next;
        next.query(data(L"https://other.invalid/local-new"));
        next.render();
        pump([] { return refreshes >= 3 && finished == 4; });
        check(refreshes == 3 && downloads == 1, "no callbacks to destroyed frames");
    }
    {
        Fixture card;
        auto meta = data(L"https://other.invalid/local");
        meta.insert(meta.find(L"\"preview\""), LR"("tagIcon":"https://other.invalid/local",)");
        native::test(card, meta, target);
    }
    CloseHandle(allowRead);
    check(MH_Uninitialize() == MH_OK, "remove share observers");
    printf("Ark: fields, drawing, click, local cache, download policy and teardown passed\n");
}
} // namespace shares
