#pragma once
#include <windows.h>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace ark {
// 后台只写像素，完成后由 UI 线程读取。缓存和任务均不持有 QQ 对象。
struct Cover {
    static constexpr int side = 192;
    std::wstring url;
    std::vector<DWORD> pixels;
    std::atomic<bool> done{false};
};

struct Share {
    std::wstring title, description, source, target, host, preview;
    std::weak_ptr<Cover> cover;
    bool waiting = false;
    bool painted = false;
};

bool bindJson(HMODULE json);
bool readShare(void *message, Share &share);
std::shared_ptr<Cover> requestCover(const std::wstring &url);
bool drawShare(HDC dc, int width, int height, const Share &share);
} // namespace ark
