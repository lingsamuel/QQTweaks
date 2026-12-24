#include "ark_share.h"
#include <algorithm>

namespace ark {
namespace {
BITMAPINFO bitmapInfo(int w, int h) {
    BITMAPINFO info{};
    auto &b = info.bmiHeader;
    b.biSize = sizeof(b);
    b.biWidth = w;
    b.biHeight = -h;
    b.biPlanes = 1;
    b.biBitCount = 32;
    return info;
}

// 每一行独立省略，来源由消息提供，目标域名始终单独排版。
int line(HDC dc, const std::wstring &text, RECT box, int size, COLORREF color, int weight) {
    if (text.empty() || box.right <= box.left)
        return 0;
    auto font = CreateFontW(-size, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                            DEFAULT_PITCH, L"Microsoft YaHei UI");
    auto old = SelectObject(dc, font);
    SetTextColor(dc, color);
    SIZE extent{};
    GetTextExtentPoint32W(dc, text.data(), text.size(), &extent);
    DrawTextW(dc, text.data(), text.size(), &box,
              DT_NOPREFIX | DT_SINGLELINE | DT_END_ELLIPSIS | DT_VCENTER);
    SelectObject(dc, old);
    DeleteObject(font);
    return extent.cx;
}

void content(HDC dc, int w, int h, const Share &s) {
    const int pad = std::max(3, h / 11);
    const int side = h - 2 * pad;
    int x = pad + 2;
    auto cover = s.cover.lock();
    if (cover && cover->done.load(std::memory_order_acquire) && !cover->pixels.empty() &&
        w >= 2 * h) {
        auto info = bitmapInfo(Cover::side, Cover::side);
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchDIBits(dc, x, pad, side, side, 0, 0, Cover::side, Cover::side, cover->pixels.data(),
                      &info, DIB_RGB_COLORS, SRCCOPY);
        x += side + pad + pad / 2;
    }
    int right = w - pad - 2;
    bool footer = !s.host.empty() || !s.source.empty();
    bool summary = !s.description.empty() && s.description != s.title && (!footer || h >= 50);
    int small = std::max(10, h * 15 / 87);
    int title = std::max(12, h * 19 / 87);
    int last = footer ? h - pad - std::max(14, h / 4) : h - pad;
    int split = summary ? (pad + last) / 2 : last;
    SetBkMode(dc, TRANSPARENT);
    line(dc, s.title, {x, pad - 1, right, split}, title, RGB(29, 39, 55), FW_SEMIBOLD);
    if (summary)
        line(dc, s.description, {x, split, right, last}, small, RGB(87, 99, 117), FW_NORMAL);
    if (footer) {
        int bottom = h - pad + 1;
        int used = line(dc, s.host, {x, last, right, bottom}, small, RGB(15, 102, 172), FW_NORMAL);
        if (used)
            x += used + pad;
        if (!s.source.empty() && right - x > small * 2 && s.source != s.host)
            line(dc, s.source, {x, last, right, bottom}, small, RGB(103, 115, 133), FW_NORMAL);
    }
}
} // namespace

// GF 在进入子控件时已经调整好原点和裁剪。GDI 画字会清除目标的 alpha，
// 在独立的顶向下 DIB 中补齐不透明度，再让 QQ 处理外层选中效果和合成。
bool drawShare(HDC dc, int width, int height, const Share &share) {
    if (!dc || width < 50 || height < 30 || width > 4096 || height > 1024)
        return false;
    auto info = bitmapInfo(width, height);
    void *bits = nullptr;
    auto bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    auto buffer = CreateCompatibleDC(dc);
    bool ok = false;
    if (bitmap && buffer) {
        auto old = SelectObject(buffer, bitmap);
        RECT box{0, 0, width, height};
        FillRect(buffer, &box, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        content(buffer, width, height, share);
        GdiFlush();
        auto pixels = static_cast<DWORD *>(bits);
        for (int i = 0; i < width * height; ++i)
            pixels[i] |= 0xff000000;
        ok = BitBlt(dc, 0, 0, width, height, buffer, 0, 0, SRCCOPY);
        SelectObject(buffer, old);
    }
    DeleteDC(buffer);
    DeleteObject(bitmap);
    return ok;
}
} // namespace ark
