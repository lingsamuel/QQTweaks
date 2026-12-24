#pragma once
#include <windows.h>
#include <wrl/client.h>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace ark {
using Frame = void **;
using Microsoft::WRL::ComPtr;
// 后台只写像素，完成后由 UI 线程读取。缓存和任务均不持有 QQ 对象。
struct Cover {
    static constexpr int side = 192;
    std::wstring url;
    std::vector<DWORD> pixels;
    std::atomic<bool> done{false};
};

struct Share {
    std::wstring title, description, source, target, host, preview, sourceIcon;
    std::weak_ptr<Cover> cover;
    bool waiting = false;
    bool painted = false;
};

bool bindJson(HMODULE json);
std::string utf8(const std::wstring &s);
bool readShare(void *message, Share &share);
std::shared_ptr<Cover> requestCover(const std::wstring &url);
// 指定图片时仅在原生图片位绘制它，否则绘制回退卡片。
bool drawShare(HDC dc, int width, int height, const Share &share,
               const std::weak_ptr<Cover> *picture);

// 原生卡片由 QQ 的两个异步回调装配。仅保留当前帧实际使用的控件。
struct StructShare {
    ComPtr<IUnknown> root, body, bar, picture, open, collect, logo;
    std::weak_ptr<Cover> icon;
    SIZE original{};
    bool attached = false, visible = false, iconWaiting = false;

    bool create(Frame arkFrame, const Share &share);
    bool show(Frame arkFrame);
    bool showIcon();
    void hide(Frame arkFrame);
};

bool bindStructShare(HMODULE chat);
void collectOriginal(Frame frame);
} // namespace ark
