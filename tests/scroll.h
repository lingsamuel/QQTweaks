#pragma once
#include <algorithm>
#include <vector>

// 调用 QQ 原版 CRichFrameObj::Draw，替身只接收布局和 GF 子绘制回调。
// 以不受裁剪的全图为参考，逐行校验同一内容在不同可见区的实际输出。
namespace scroll {
using Canvas = void *;
static Canvas (*create)(int, int, Canvas);
static void (*destroy)(Canvas);
static HDC (*handle)(Canvas);
static int (*fill)(Canvas, unsigned, const RECT *);
static int (*viewport)(Canvas, int, int, POINT *);
static int (*window)(Canvas, int, int, POINT *);
static int (*clip)(Canvas, RECT *);
static int (*grid)(Canvas, const RECT *, void *, const RECT *, const RECT *, int, int, int, int,
                   float, int);
static void *texture;

static BITMAP bitmap(HDC dc) {
    BITMAP info{};
    check(GetObjectW(GetCurrentObject(dc, OBJ_BITMAP), sizeof(info), &info) &&
              info.bmBits && info.bmBitsPixel == 32,
          "scroll DIB");
    return info;
}

struct Embedded {
    void **vtable;
    void *object[0x198 / 4]{};
    RECT bounds;
    Embedded *child;
    int draws = 0, layouts = 0, effects = 0;
    RECT layout{}, visible{};
    SIZE size{};
    void *decoration = nullptr;
    bool backgroundOnly = false;

    // 这两组原生回调只使用画布和矩形。使用实际虚表，避免用空替身
    // 漏掉画在合成画布上的圆角描边，或把另一组四角处理误判为可裁剪。
    void decorate(DWORD vtableRva) {
        decoration = reinterpret_cast<BYTE *>(af) + vtableRva;
        object[0x194 / 4] = &decoration;
    }

    static HRESULT WINAPI notify(Embedded *) { return S_OK; }
    static HRESULT WINAPI position(Embedded *self, RECT r) {
        self->layout = r;
        ++self->layouts;
        return S_OK;
    }
    static HRESULT WINAPI effect(Embedded *self, Canvas, const RECT *) {
        ++self->effects;
        return S_OK;
    }

    static HRESULT WINAPI paint(Embedded *self, Canvas canvas, RECT r, void *) {
        ++self->draws;
        HDC dc = handle(canvas);
        BITMAP info = bitmap(dc);
        self->size = {info.bmWidth, info.bmHeight};
        check(clip(canvas, &self->visible), "child clip");
        auto area = self->bounds;
        check(!r.left && !r.top && r.right == area.right - area.left - 12 &&
                  r.bottom == area.bottom - area.top - 12,
              "original content extent");

        // 深度对照增加的两层只合成父背景，固定纹理、色条和可见像素。
        if (!self->backgroundOnly)
            pattern(canvas, dc, r);
        if (self->child)
            self->child->render(dc);
        return S_OK;
    }

    static void pattern(Canvas canvas, HDC dc, RECT r) {
        // 非均匀纹理能暴露把可见段拉伸到整图，以及 xGraphic 与 GDI 原点不一致。
        RECT source{0, 0, 48, 48}, edges{6, 6, 6, 6};
        check(grid(canvas, &r, texture, &source, &edges, 0, 0, 255, 0, 1.5f, 0), "grid draw");
        for (int y = 0; y < r.bottom; y += 83) {
            RECT bar{17, y + 6, r.right - 12, y + 18};
            fill(canvas, 0x80305092, &bar);
            PatBlt(dc, 42, y + 22, 23, 9, WHITENESS);
        }
    }

    Embedded(RECT box, bool triple, Embedded *nested = nullptr) : bounds(box), child(nested) {
        static void *methods[0x1f0 / 4]{};
        methods[0x40 / 4] = methods[0x44 / 4] = reinterpret_cast<void *>(notify);
        methods[0x1ec / 4] = reinterpret_cast<void *>(position);
        methods[0x158 / 4] = reinterpret_cast<void *>(paint);
        methods[3] = methods[4] = methods[5] = reinterpret_cast<void *>(effect);
        vtable = methods;
        object[0x114 / 4] = object[0x9c / 4] = this;
        object[0x14c / 4] = reinterpret_cast<void *>(1);
        object[0x74 / 4] = reinterpret_cast<void *>(triple);
        object[0x168 / 4] = reinterpret_cast<void *>(6);
    }

    void render(HDC dc) {
        draws = layouts = effects = 0;
        POINT origin;
        check(GetWindowOrgEx(dc, &origin), "window origin");
        RECT expected = bounds;
        InflateRect(&expected, -6, -6);
        // 宿主标志置位时 QQ 从容器取偏移。这里没有提供容器，偏移为零。
        if (!object[0x4c / 4])
            OffsetRect(&expected, -origin.x, -origin.y);
        entry<void (*)(RECT *)>("GF", "?UnscaleRECT@DPI@GF@Util@@YAXPAUtagRECT@@@Z")(&expected);
        auto draw = reinterpret_cast<HRESULT(__thiscall *)(void *, HDC, const RECT *)>(
            reinterpret_cast<BYTE *>(af) + 0x16ebca);
        check(draw(object, dc, &bounds) == S_OK && !object[0x160 / 4], "embedded draw lifecycle");
        check(draws == 1 && layouts == 1 && EqualRect(&layout, &expected), "embedded layout and calls");
        check(effects == (object[0x194 / 4] == this ? 3 : 0), "decoration callbacks");
    }
};

// 使用实际 HDC 的窗口和视口原点模拟滚动。只在本进程读回合成 DIB。
static std::vector<DWORD> render(Embedded &frame, RECT region, const RECT *dirty = nullptr,
                                 double *elapsed = nullptr) {
    int w = region.right - region.left, h = region.bottom - region.top;
    auto screen = create(w, h, nullptr);
    RECT background{0, 0, w, h};
    check(screen && fill(screen, 0xfff1e5c4, &background), "background");
    check(viewport(screen, 3, 5, nullptr) &&
              window(screen, region.left + 3, region.top + 5, nullptr),
          "parent transform");
    HDC dc = handle(screen);
    if (dirty) {
        // IntersectClipRect 可能返回 COMPLEXREGION。核对最终有效的逻辑裁剪边界。
        RECT effective;
        check(IntersectClipRect(dc, dirty->left, dirty->top, dirty->right, dirty->bottom) > NULLREGION &&
                  GetClipBox(dc, &effective) > NULLREGION && EqualRect(&effective, dirty),
              "partial invalidation");
    }
    LARGE_INTEGER start, end, freq;
    if (elapsed) {
        check(GdiFlush() && QueryPerformanceFrequency(&freq), "measure draw");
        QueryPerformanceCounter(&start);
    }
    frame.render(dc);
    check(GdiFlush(), "GDI completion");
    if (elapsed) {
        QueryPerformanceCounter(&end);
        *elapsed = 1000.0 * (end.QuadPart - start.QuadPart) / freq.QuadPart;
    }
    RECT after;
    check(clip(screen, &after) && EqualRect(&after, dirty ? dirty : &region), "parent clip preserved");
    auto dib = bitmap(dc);
    check(dib.bmWidthBytes == w * 4 && dib.bmHeight == h, "root dimensions");
    auto first = static_cast<const DWORD *>(dib.bmBits);
    std::vector<DWORD> pixels(first, first + w * h);
    destroy(screen);
    return pixels;
}

static RECT expectedClip(RECT parent, const RECT &box, bool cropped) {
    RECT inner = box;
    InflateRect(&inner, -6, -6);
    RECT result = inner;
    if (cropped)
        check(IntersectRect(&result, &parent, &inner), "visible child");
    OffsetRect(&result, -inner.left, -inner.top);
    return result;
}

static void verifyExtent(const Embedded &frame, RECT region, bool cropped) {
    RECT expected = expectedClip(region, frame.bounds, cropped);
    if (frame.size.cx != expected.right - expected.left || frame.size.cy != expected.bottom - expected.top)
        fprintf(stderr, "child expected %ldx%ld, got %ldx%ld\n", expected.right - expected.left,
                expected.bottom - expected.top, frame.size.cx, frame.size.cy);
    check(EqualRect(&expected, &frame.visible) &&
              frame.size.cx == expected.right - expected.left &&
              frame.size.cy == expected.bottom - expected.top,
          "visible canvas dimensions");
    if (frame.child)
        verifyExtent(*frame.child, expected, cropped);
}

static void compare(Embedded &frame, bool cropped, std::initializer_list<RECT> views,
                    const RECT *dirty = nullptr) {
    auto full = render(frame, frame.bounds);
    verifyExtent(frame, frame.bounds, false);
    auto stride = frame.bounds.right;
    check(full[0] != full[50 * stride + 50], "visible reference pattern");
    for (RECT area : views) {
        auto actual = render(frame, area, dirty);
        verifyExtent(frame, dirty ? *dirty : area, cropped);
        int width = area.right - area.left;
        for (int y = area.top; y < area.bottom; ++y) {
            auto expected = full.data() + y * stride + area.left;
            auto row = actual.data() + (y - area.top) * width;
            if (dirty) {
                for (int x = area.left; x < area.right; ++x) {
                    DWORD pixel = PtInRect(dirty, {x, y}) ? expected[x - area.left] : 0xfff1e5c4;
                    check(row[x - area.left] == pixel, "partial invalidation pixels");
                }
                continue;
            }
            if (memcmp(row, expected, width * sizeof(DWORD))) {
                fprintf(stderr, "scroll mismatch at row %d, viewport (%ld,%ld)-(%ld,%ld)\n",
                        y, area.left, area.top, area.right, area.bottom);
                check(false, "scroll pixels");
            }
        }
    }
}

constexpr int deepOffsets[] = {8799, 8682};

// 采用研究回放的位置或深层窗口实测的两次可见交集，统计原生入口到回写完成的耗时。
// 不对机器速度作断言，性能回归由实际子画布范围和像素检查捕获。
static void measureTall(Embedded &frame, bool fixed, bool deep = false) {
    double times[10];
    DWORD before = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    constexpr int offsets[] = {437, 453, 468, 495, 506, 525, 533, 545, 552, 554};
    for (int i = 0; i < 10; ++i) {
        int top = deep ? deepOffsets[i % 2] : offsets[i];
        RECT region{0, top, 791, top + (deep ? 1129 : 1200)};
        render(frame, region, nullptr, &times[i]);
        verifyExtent(frame, region, fixed);
    }
    check(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) == before, "GDI object count");
    std::sort(times, times + 10);
    const char *name = deep ? (frame.child ? "border+2" : "border") : "tall";
    printf("scroll %s content %ldx%ld, 10 updates median %.3f ms\n",
           name, frame.size.cx, frame.size.cy, (times[4] + times[5]) / 2);
}

// 让两张嵌套内框都覆盖同一纵向视口。位置和深度为实验构造，不重放聊天内容。
static void compareDepth(Embedded &deep, bool fixed) {
    Embedded inner({76, 500, 516, 4732}, false);
    Embedded middle({76, 7200, 690, 12443}, false, &inner);
    middle.backgroundOnly = inner.backgroundOnly = true;
    middle.decorate(0x2c94bc);
    inner.decorate(0x2c94bc);
    for (int top : deepOffsets) {
        RECT region{0, top, 791, top + 1129};
        auto baseline = render(deep, region);
        deep.child = &middle;
        check(baseline == render(deep, region), "depth control pixels");
        verifyExtent(deep, region, fixed);
        deep.child = nullptr;
    }
    deep.child = &middle;
    measureTall(deep, fixed, true);
    deep.child = nullptr;
}
} // namespace scroll

static void testScroll(bool fixed) {
    using namespace scroll;
    create = entry<decltype(create)>("xGraphic32", "CreateSystemCanvas");
    destroy = entry<decltype(destroy)>("xGraphic32", "DeleteCanvas");
    handle = entry<decltype(handle)>("xGraphic32", "GetCanvasHandle");
    fill = entry<decltype(fill)>("xGraphic32", "FillSolidRect");
    viewport = entry<decltype(viewport)>("xGraphic32", "SetViewportOrg");
    window = entry<decltype(window)>("xGraphic32", "SetWindowOrg");
    clip = entry<decltype(clip)>("xGraphic32", "GetCanvasClipRect");
    grid = entry<decltype(grid)>("xGraphic32",
        "?DrawTexture9Grid@@YAHTHGCANVAS@@PBUtagRECT@@THGTEXTURE@@11KHEKMH@Z");
    auto tile = create(48, 48, nullptr);
    RECT base{0, 0, 48, 48}, stripe{8, 8, 40, 26};
    check(tile && fill(tile, 0xa04080a0, &base) && fill(tile, 0xffef1739, &stripe), "texture source");
    texture = entry<void *(*)(Canvas)>("xGraphic32", "GetTexture")(tile);
    check(texture != nullptr, "embedded texture");

    Embedded nested({76, 102, 690, 2009}, false);
    Embedded parent({0, 0, 791, 2384}, true, &nested);
    compare(parent, fixed, {{0, 0, 791, 1200}, {100, 402, 621, 1195}, {0, 1184, 791, 2384}});
    Embedded tall({0, 0, 791, 11762}, true);
    compare(tall, fixed, {{0, 5200, 791, 6400}});
    measureTall(tall, fixed);
    Embedded small({0, 0, 285, 391}, true);
    small.object[0x154 / 4] = reinterpret_cast<void *>(1);
    compare(small, fixed, {{0, 0, 285, 391}, {0, 154, 285, 355}});
    RECT dirty{23, 117, 210, 135};
    compare(small, fixed, {{0, 91, 285, 281}}, &dirty);
    small.object[0x78 / 4] = reinterpret_cast<void *>(1);
    compare(small, false, {{0, 91, 285, 281}});
    small.object[0x78 / 4] = nullptr;
    small.object[0x194 / 4] = &small;
    compare(small, false, {{0, 91, 285, 281}});
    small.decorate(0x2c9514);
    compare(small, false, {{0, 91, 285, 281}});

    Embedded deep({0, 0, 791, 20939}, true);
    deep.object[0x4c / 4] = deep.object[0x154 / 4] = reinterpret_cast<void *>(1);
    deep.decorate(0x2c94bc);
    measureTall(deep, fixed, true);
    compare(deep, fixed, {{0, 8799, 791, 9928}, {0, 8682, 791, 9811},
                          {0, 0, 791, 1129}, {0, 19810, 791, 20939}});
    compareDepth(deep, fixed);
    Embedded third({76, 604, 516, 891}, true);
    third.decorate(0x2c94bc);
    nested.child = &third;
    nested.decorate(0x2c94bc);
    parent.decorate(0x2c94bc);
    compare(parent, fixed, {{0, 0, 791, 1200}, {198, 806, 521, 943}, {0, 918, 791, 2118}});
    small.object[0x194 / 4] = nullptr;
    auto plain = render(small, small.bounds);
    small.decorate(0x2c94bc);
    check(plain != render(small, small.bounds), "native border draws pixels");
    compare(small, fixed, {{0, 91, 285, 281}}, &dirty);
    small.object[0x78 / 4] = reinterpret_cast<void *>(1);
    compare(small, false, {{0, 91, 285, 281}});
    entry<void (*)(void *)>("xGraphic32", "ReleaseTexture")(texture);
    destroy(tile);
    puts("scroll pixels, clipping, layout and callbacks passed");
}
