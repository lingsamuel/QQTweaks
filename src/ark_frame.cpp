#include "ark_share.h"
#include "images.h"
#include <list>

namespace {
using namespace ark;
using Frame = void **;
HRESULT(__thiscall *query)(Frame, int, void *, void *, void *);
void(__thiscall *destroy)(Frame);
HRESULT(__thiscall *click)(Frame, void *, void *, void *, void *, void *);
void(__thiscall *paint)(void *, Frame, DWORD, void *, DWORD, void *);
HDC (*canvasDC)(void *);
void *controlTable;

// 查询、控件绘制和销毁均在所属聊天 UI 线程。后台任务永远不回调这些裸指针。
struct Card {
    Frame frame;
    void *message;
    Frame control;
    Share share;

    bool current() const {
        return frame[0x30 / 4] == message && frame[0x34 / 4] == control;
    }
};
thread_local std::list<Card> cards;
thread_local UINT_PTR timer;

void forget(Frame frame) {
    cards.remove_if([frame](const Card &c) { return c.frame == frame; });
    if (cards.empty() && timer) {
        KillTimer(nullptr, timer);
        timer = 0;
    }
}

// 当且仅当本线程还有可见卡片等图时短暂轮询。先结束遍历再通知 GF，
// 避免重绘或窗口切换重入修改迭代中的容器。
void CALLBACK ready(HWND, UINT, UINT_PTR id, DWORD) {
    if (id != timer)
        return;
    bool waiting = false;
    std::vector<Frame> redraw;
    for (auto &card : cards) {
        auto &s = card.share;
        if (!s.waiting)
            continue;
        auto cover = s.cover.lock();
        if (cover && !cover->done.load(std::memory_order_acquire)) {
            waiting = true;
            continue;
        }
        s.waiting = false;
        if (cover && !cover->pixels.empty())
            redraw.push_back(card.frame);
    }
    if (!waiting) {
        KillTimer(nullptr, id);
        timer = 0;
    }
    for (auto frame : redraw) {
        for (auto &card : cards) {
            if (card.frame == frame && card.current()) {
                using Invalidate = HRESULT(WINAPI *)(Frame, const RECT *);
                auto fn = static_cast<void **>(*card.control)[0xc4 / 4];
                reinterpret_cast<Invalidate>(fn)(card.control, nullptr);
                break;
            }
        }
    }
}

// 保留原查询回调，沿用 QQ 的布局、事件注册和菜单。只为本次 SDK 过低
// 的可读分享保留旁路显示数据，不改写消息对象及成功加载路径。
HRESULT __thiscall onQuery(Frame frame, int result, void *reason, void *app, void *cookie) {
    forget(frame);
    if (result == 6) {
        auto control = static_cast<Frame>(frame[0x34 / 4]);
        auto message = frame[0x30 / 4];
        Share s;
        if (control && *control == controlTable && message && readShare(message, s))
            cards.push_back({frame, message, control, std::move(s)});
    }
    return query(frame, result, reason, app, cookie);
}

void __thiscall onDestroy(Frame frame) {
    forget(frame);
    destroy(frame);
}

// GF 已在父画布中设置好子控件的原点与裁剪。只替代 ArkAppControl
// 对应的子树（包括加载警告），其余子控件不分配状态，照常绘制。
void __thiscall onPaint(void *view, Frame control, DWORD opacity, void *canvas, DWORD flags,
                        void *result) {
    if (control && *control == controlTable && (opacity & 255) && (flags & 4)) {
        for (auto &card : cards) {
            if (card.control != control || !card.current())
                continue;
            auto &s = card.share;
            if (!s.preview.empty() && s.cover.expired()) {
                auto image = requestCover(s.preview);
                s.cover = image;
                s.waiting = image && !image->done.load();
                if (s.waiting && !timer)
                    timer = SetTimer(nullptr, 0, 60, ready);
            }
            // GF 原始布局矩形是物理像素，避免 GetSize 按当前线程再次换算 DPI。
            auto box = reinterpret_cast<const RECT *>(reinterpret_cast<BYTE *>(control) + 0x68);
            s.painted = drawShare(canvasDC(canvas), box->right - box->left,
                                  box->bottom - box->top, s);
            if (s.painted)
                return;
        }
    }
    paint(view, control, opacity, canvas, flags, result);
}

// QQ 在 0x6D（单击）上注册该函数。0x6E 的菜单和成功卡片的打开行为不变。
HRESULT __thiscall onClick(Frame frame, void *a, void *b, void *c, void *d, void *e) {
    for (auto &card : cards) {
        if (card.frame == frame && card.current() && card.share.painted) {
            auto target = card.share.target;
            if (!target.empty())
                openWebLink(target.c_str(), target.size());
            return S_OK;
        }
    }
    return click(frame, a, b, c, d, e);
}
} // namespace

bool prepareArkShares(HMODULE chat, HMODULE gf, HMODULE graphics, HMODULE json) {
    if (!matchesModule(chat, 0x678f6b2b, 0x28f000) || !matchesModule(gf, 0x678f6b2c, 0x232000) ||
        !bindJson(json))
        return false;
    auto base = reinterpret_cast<BYTE *>(chat);
    auto ui = reinterpret_cast<BYTE *>(gf);
    controlTable = ui + 0x1b4aa4;
    canvasDC = reinterpret_cast<decltype(canvasDC)>(GetProcAddress(graphics, "GetCanvasHandle"));
    if (!canvasDC || memcmp(base + 0xf7ba, "\x55\x8b\xec\x83\xec\x38", 6) ||
        memcmp(base + 0xd794, "\x55\x8b\xec\x51\x53\x56", 6) ||
        memcmp(base + 0xfdd1, "\x55\x8b\xec\x81\xec\xe8\x00\x00\x00", 9) ||
        memcmp(ui + 0x168130, "\x55\x8b\xec\x83\xe4\xf8\x51\x53\x56", 9))
        return false;
    BYTE *targets[] = {base + 0xd794, base + 0xfdd1, ui + 0x168130, base + 0xf7ba};
    void *handlers[] = {reinterpret_cast<void *>(onDestroy), reinterpret_cast<void *>(onClick),
                        reinterpret_cast<void *>(onPaint), reinterpret_cast<void *>(onQuery)};
    void **originals[] = {reinterpret_cast<void **>(&destroy), reinterpret_cast<void **>(&click),
                          reinterpret_cast<void **>(&paint), reinterpret_cast<void **>(&query)};
    for (size_t i = 0; i < std::size(targets); ++i) {
        if (MH_CreateHook(targets[i], handlers[i], originals[i]) != MH_OK) {
            while (i)
                MH_RemoveHook(targets[--i]);
            return false;
        }
    }
    return true;
}
