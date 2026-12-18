#include "images.h"

namespace {
BOOL (*setViewport)(void *, int, int, POINT *);
const BYTE *noopDecoration;
using Paint = HRESULT(WINAPI *)(void *, void *, RECT, void *);
} // namespace

extern "C" {
void limitFrame();
void paintThree();
void paintTwo();
void positionBorder();
void *limitFrameOriginal, *paintThreeResume, *paintTwoResume, *positionBorderOriginal;
const BYTE *roundBorder;

// AFCtrl 9.7.23.29400，16EDCB。使用父 DC 的逻辑裁剪，已包含滚动、
// 祖先窗口原点和各级可见区。只缩小本次绘制的局部副本，保留原始入参。
void clipFrame(BYTE *stack, const BYTE *frame) {
    // 展开的记录也会挂装饰接口。内置边框的前两个回调直接返回 S_OK，
    // 只有三画布分支还会调用第三个回调。其他装饰和选中圆角仍使用整图。
    const bool three = *reinterpret_cast<const int *>(frame + 0x74) != 0;
    if (three && *reinterpret_cast<const int *>(frame + 0x78))
        return;
    auto effect = *reinterpret_cast<const void *const *>(frame + 0x194);
    if (effect) {
        auto methods = *static_cast<const BYTE *const *const *>(effect);
        if (methods[3] != noopDecoration || methods[4] != noopDecoration ||
            (three && methods[5] != roundBorder))
            return;
    }

    HDC dc = *reinterpret_cast<HDC *>(stack - 0x8c);
    RECT clip;
    if (GetMapMode(dc) != MM_TEXT || GetGraphicsMode(dc) != GM_COMPATIBLE ||
        (GetLayout(dc) & LAYOUT_RTL) || GetClipBox(dc, &clip) <= NULLREGION)
        return;

    auto &outer = *reinterpret_cast<RECT *>(stack - 0x34);
    const int inset = *reinterpret_cast<const int *>(frame + 0x168);
    RECT inner = outer;
    InflateRect(&inner, -inset, -inset);
    RECT visible;
    if (!IntersectRect(&visible, &inner, &clip) || EqualRect(&visible, &inner))
        return;

    // QQ 在背景和回写阶段均按相同内边距定位内容。保留这一圈像素，
    // 让两条路径仍使用原有 BitBlt、AlphaBlend、反色及画布释放逻辑。
    outer = visible;
    InflateRect(&outer, inset, inset);
    *reinterpret_cast<RECT *>(stack - 0xb0) = outer;
    *reinterpret_cast<RECT *>(stack - 0x14) = visible;
    *reinterpret_cast<LONG *>(stack - 0x98) = visible.right;
    *reinterpret_cast<LONG *>(stack - 0x90) = visible.bottom;
}

// 视口只在 GF 绘制子树期间偏移。嵌套调用各自使用 QQ 的独立画布和栈帧，
// 不移动窗口原点，避免改变下一层 GetWindowOrgEx 读到的布局位置。
HRESULT paintVisible(const RECT *full, const RECT *part, void *view, void *canvas,
                     RECT bounds, void *result) {
    auto draw = reinterpret_cast<Paint>((*static_cast<void ***>(view))[0x158 / 4]);
    if (EqualRect(full, part))
        return draw(view, canvas, bounds, result);

    int x = full->left - part->left;
    int y = full->top - part->top;
    bounds.right += full->right - part->right - x;
    bounds.bottom += full->bottom - part->bottom - y;
    POINT old{};
    setViewport(canvas, x, y, &old);
    HRESULT hr = draw(view, canvas, bounds, result);
    setViewport(canvas, old.x, old.y, nullptr);
    return hr;
}
}

// 先准备两处分派和边框坐标，再准备裁剪。仅当四处都匹配时才整组启用，
// 与已有图片钩子共享一次 MinHook 启用操作。
void prepareScroll(HMODULE af, HMODULE graphics) {
    auto base = reinterpret_cast<BYTE *>(af);
    auto limit = base + 0x16edcb;
    auto three = base + 0x16ef59;
    auto two = base + 0x16f1f1;
    auto border = base + 0x16f0c2;
    constexpr char callPaint[] = "\xff\x90\x58\x01\x00\x00\x8b\xb5\x6c\xff\xff\xff";
    constexpr char callBorder[] = "\x8d\x55\xec\x52\xff\xb5\x4c\xff\xff\xff\x51\xff\x50\x14";
    if (!matchesModule(graphics, 0x678f6b31, 0x9c000) ||
        memcmp(limit, "\x8b\x85\x58\xff\xff\xff\x33\xd2\x2b\x85\x50\xff\xff\xff", 14) ||
        memcmp(border, callBorder, sizeof(callBorder) - 1) ||
        memcmp(base + 0x1dda9, "\x33\xc0\xc2\x0c\x00", 5) ||
        memcmp(three, callPaint, sizeof(callPaint) - 1) ||
        memcmp(two, callPaint, sizeof(callPaint) - 1))
        return;

    setViewport = reinterpret_cast<decltype(setViewport)>(GetProcAddress(graphics, "SetViewportOrg"));
    noopDecoration = base + 0x1dda9;
    roundBorder = base + 0xc70c6;
    paintThreeResume = three + 6;
    paintTwoResume = two + 6;
    if (!setViewport || MH_CreateHook(three, reinterpret_cast<void *>(paintThree), nullptr) != MH_OK)
        return;
    if (MH_CreateHook(two, reinterpret_cast<void *>(paintTwo), nullptr) != MH_OK)
        goto removeThree;
    if (MH_CreateHook(border, reinterpret_cast<void *>(positionBorder), &positionBorderOriginal) != MH_OK)
        goto removeTwo;
    if (MH_CreateHook(limit, reinterpret_cast<void *>(limitFrame), &limitFrameOriginal) == MH_OK)
        return;
    MH_RemoveHook(border);
removeTwo:
    MH_RemoveHook(two);
removeThree:
    MH_RemoveHook(three);
}
