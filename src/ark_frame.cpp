#include "ark_share.h"
#include "images.h"
#include <algorithm>
#include <list>

namespace {
using namespace ark;
HRESULT(__thiscall *query)(Frame, int, void *, void *, void *);
void(__thiscall *destroy)(Frame);
HRESULT(__thiscall *click)(Frame, void *, void *, void *, void *, void *);
void(__thiscall *paint)(void *, Frame, DWORD, void *, DWORD, void *);
void(__thiscall *finishLayout)(Frame);
using PanelEvent = HRESULT(WINAPI *)(Frame, void *, const DWORD *, void *, void *, void *);
PanelEvent panelEvent;
bool nativeEnabled;
HDC (*canvasDC)(void *);
void *controlTable;
void *pictureTable, *imageTable;

// 查询、控件绘制和销毁均在所属聊天 UI 线程。后台任务永远不回调这些裸指针。
struct Card {
    Frame frame;
    void *message;
    Frame control;
    Share share;
    StructShare native;

    bool current() const {
        return frame[0x30 / 4] == message && frame[0x34 / 4] == control;
    }
};
thread_local std::list<Card> cards;
thread_local UINT_PTR timer;

void forget(Frame frame, bool restore) {
    auto old = std::find_if(cards.begin(), cards.end(),
                            [frame](const Card &c) { return c.frame == frame; });
    if (old != cards.end()) {
        auto native = std::move(old->native);
        bool sameHost = frame[0x34 / 4] == old->control;
        cards.erase(old);
        if (restore && sameHost)
            native.hide(frame);
    }
    if (cards.empty() && timer) {
        KillTimer(nullptr, timer);
        timer = 0;
    }
}

// 同一窗口里的封面和来源图标共用缓存与定时器。
bool completed(const std::weak_ptr<Cover> &slot, bool &pending) {
    if (!pending)
        return false;
    auto image = slot.lock();
    pending = image && !image->done.load(std::memory_order_acquire);
    return !pending && image && !image->pixels.empty();
}

// 当且仅当本线程还有卡片等图时短暂轮询。先结束遍历再通知 GF，
// 避免重绘或窗口切换重入修改迭代中的容器。
void CALLBACK ready(HWND, UINT, UINT_PTR id, DWORD) {
    if (id != timer)
        return;
    bool waiting = false;
    std::vector<std::pair<Frame, bool>> redraw;
    for (auto &card : cards) {
        auto &s = card.share;
        bool icon = completed(card.native.icon, card.native.iconWaiting);
        if (completed(s.cover, s.waiting) || icon)
            redraw.emplace_back(card.frame, icon);
        waiting |= s.waiting || card.native.iconWaiting;
    }
    if (!waiting) {
        KillTimer(nullptr, id);
        timer = 0;
    }
    for (auto [frame, icon] : redraw) {
        for (auto &card : cards) {
            if (card.frame == frame && card.current()) {
                if (icon)
                    card.native.showIcon();
                using Invalidate = HRESULT(WINAPI *)(Frame, const RECT *);
                auto fn = static_cast<void **>(*card.control)[0xc4 / 4];
                reinterpret_cast<Invalidate>(fn)(card.control, nullptr);
                break;
            }
        }
    }
}

void request(const std::wstring &url, std::weak_ptr<Cover> &slot, bool &pending) {
    auto image = requestCover(url);
    slot = image;
    pending = image && !image->done.load();
    if (pending && !timer)
        timer = SetTimer(nullptr, 0, 60, ready);
}

// 保留原查询回调，沿用 QQ 的布局、事件注册和菜单。只为本次 SDK 过低
// 的可读分享保留旁路显示数据，不改写消息对象及成功加载路径。
HRESULT __thiscall onQuery(Frame frame, int result, void *reason, void *app, void *cookie) {
    forget(frame, true);
    if (result == 6) {
        auto control = static_cast<Frame>(frame[0x34 / 4]);
        auto message = frame[0x30 / 4];
        Share s;
        if (control && *control == controlTable && message && readShare(message, s))
            cards.push_back({frame, message, control, std::move(s), {}});
    }
    auto hr = query(frame, result, reason, app, cookie);
    // 原生查询回调先安装 Ark 的菜单和事件。StructMsg 在这些步骤后才占用同一宿主。
    if (nativeEnabled && result == 6 && SUCCEEDED(hr)) {
        for (auto &card : cards) {
            if (card.frame == frame && card.current()) {
                if (!card.native.create(frame, card.share))
                    card.native = {};
                break;
            }
        }
    }
    return hr;
}

void __thiscall onDestroy(Frame frame) {
    forget(frame, false);
    destroy(frame);
}

// 原生布局第二次回调已结束，这时才能取得完整模板和底栏尺寸。
void __thiscall onLayout(Frame root) {
    finishLayout(root);
    for (auto &card : cards) {
        auto &native = card.native;
        if (static_cast<void *>(native.root.Get()) != root || !card.current())
            continue;
        if (!native.show(card.frame)) {
            native.hide(card.frame);
        } else if (native.logo && !card.share.sourceIcon.empty()) {
            request(card.share.sourceIcon, native.icon, native.iconWaiting);
            if (!native.iconWaiting)
                native.showIcon();
        }
        break;
    }
}

// ClickPanel 的事件接口位于控件 +0x10。仅截取当前兼容卡片的单击。
// 右键留给外层 Ark 的原消息菜单，禁止在临时 XML 上触发转发等命令。
HRESULT WINAPI onPanelEvent(Frame sink, void *sender, const DWORD *event, void *a, void *b, void *c) {
    if (event && (*event == 0x6d || *event == 0x6e)) {
        for (auto &card : cards) {
            auto &native = card.native;
            void *panel = sink - 0x10 / 4;
            if (!native.visible || (panel != native.body.Get() && panel != native.bar.Get()) ||
                !card.current())
                continue;
            if (*event == 0x6d) {
                if (native.collect && sender == native.collect.Get()) {
                    collectOriginal(card.frame);
                } else if (panel == native.body.Get() || sender == native.open.Get()) {
                    auto target = card.share.target;
                    openWebLink(target.c_str(), target.size());
                }
            }
            return S_OK;
        }
    }
    return panelEvent(sink, sender, event, a, b, c);
}

// 原生布局只替换本卡片的图片位。模板尚未就绪或失败时才绘制整卡。
void __thiscall onPaint(void *view, Frame control, DWORD opacity, void *canvas, DWORD flags,
                        void *result) {
    if (control && (opacity & 255) && (flags & 4) &&
        (*control == controlTable || *control == pictureTable || *control == imageTable)) {
        for (auto &card : cards) {
            bool cover = card.native.visible &&
                         static_cast<void *>(card.native.picture.Get()) == control;
            bool logo = card.native.visible && static_cast<void *>(card.native.logo.Get()) == control;
            if ((!cover && !logo && card.control != control) || !card.current())
                continue;
            auto &s = card.share;
            if (!s.preview.empty() && s.cover.expired())
                request(s.preview, s.cover, s.waiting);
            if (card.native.visible && !cover && !logo)
                break;
            // StructPicture 委托给 +8 的 GF 图片控件。两种布局均按物理像素绘制。
            auto gf = control;
            if (cover && *control == pictureTable) {
                if (!control[2])
                    break;
                gf = static_cast<Frame>(control[2]);
                if (*gf != imageTable)
                    break;
            }
            auto box = reinterpret_cast<const RECT *>(gf + 0x68 / 4);
            auto image = cover ? &s.cover : logo ? &card.native.icon : nullptr;
            bool drawn = drawShare(canvasDC(canvas), box->right - box->left,
                                   box->bottom - box->top, s, image);
            if (!image)
                s.painted = drawn;
            if (drawn)
                return;
            break;
        }
    }
    paint(view, control, opacity, canvas, flags, result);
}

// QQ 在 0x6D（单击）上注册该函数。0x6E 的菜单和成功卡片的打开行为不变。
HRESULT __thiscall onClick(Frame frame, void *a, void *b, void *c, void *d, void *e) {
    for (auto &card : cards) {
        if (card.frame == frame && card.current() && card.native.visible)
            return S_OK;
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
    pictureTable = base + 0x1ea8c8;
    imageTable = ui + 0x1c7774;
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
    // 原生扩展两处入口一起启用。任一不可用则继续使用已准备好的自绘回退。
    if (bindStructShare(chat) && !memcmp(base + 0xe0341, "\x55\x8b\xec\x83\xec\x1c", 6) &&
        !memcmp(base + 0xd4b24, "\x55\x8b\xec\xff\x75\x1c", 6) &&
        MH_CreateHook(base + 0xe0341, reinterpret_cast<void *>(onLayout),
                      reinterpret_cast<void **>(&finishLayout)) == MH_OK) {
        nativeEnabled = MH_CreateHook(base + 0xd4b24, reinterpret_cast<void *>(onPanelEvent),
                                      reinterpret_cast<void **>(&panelEvent)) == MH_OK;
        if (!nativeEnabled)
            MH_RemoveHook(base + 0xe0341);
    }
    return true;
}
