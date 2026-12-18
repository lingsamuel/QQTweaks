#pragma once
#include <deque>

// 独立进程没有会话。宿主只提供 GUID 查找和图片对象，选择新路径、
// 构造更新字段和发起刷新均由原版 AFCtrl 执行。
struct Picture {
    // IAFRichPicObj 从控件 +0xc 开始。沿用真实属性读写、原图 URL、
    // 状态和备用资源选择，仅接管宿主生命周期和无窗口的刷新通知。
    void *control[3]{};
    void *object[0x200 / 4]{};
    void *empty = &empty;
    GUID guid;
    int refreshes = 0;
    wstring displayed() const {
        return static_cast<wchar_t *>(object[0x94 / 4]);
    }
    SIZE size() const {
        return {reinterpret_cast<LONG>(object[(0x120 - 0xc) / 4]),
                reinterpret_cast<LONG>(object[(0x124 - 0xc) / 4])};
    }

    static HRESULT WINAPI query(void *p, const GUID *, void **out) {
        *out = p;
        return S_OK;
    }
    static ULONG WINAPI ref(void *) {
        return 1;
    }
    static void __thiscall invalidate(Picture *p) {
        ++p->refreshes;
    }
    static HRESULT WINAPI resize(void *, int, int) {
        return S_OK;
    }
    static HRESULT WINAPI scale(void *, int) {
        return S_OK;
    }

    Picture(GUID id) : guid(id) {
        static void *methods[23]{};
        auto base = reinterpret_cast<uintptr_t>(af);
        memcpy(methods, reinterpret_cast<void *>(base + 0x2e5c0c), sizeof(methods));
        methods[0] = reinterpret_cast<void *>(query);
        methods[1] = methods[2] = reinterpret_cast<void *>(ref);
        static void *controlMethods[0x94 / 4]{};
        controlMethods[0x90 / 4] = reinterpret_cast<void *>(invalidate);
        control[0] = controlMethods;
        object[(0x34 - 0xc) / 4] = &empty;
        object[(0x5c - 0xc) / 4] = reinterpret_cast<void *>(1);
        methods[7] = reinterpret_cast<void *>(resize);
        methods[22] = reinterpret_cast<void *>(scale);
        object[0] = methods;
        for (int off : {0x94, 0x98, 0xc8, 0xd0, 0x10c, 0x1c8})
            object[off / 4] = txString(L"");
        // +0x30 检查该计数是否小于 5。用达到阈值和未达到阈值作对照。
        object[0x108 / 4] = reinterpret_cast<void *>(5);
    }

    // 直接执行聊天图片的加载入口，对比其返回值与实际布局尺寸。
    SIZE loadPreview(const wchar_t *path) {
        entry<void(__thiscall *)(void *, const wchar_t *)>("Common", "??4CTXBSTR@@QAEAAV0@PB_W@Z")(
            object + 0x94 / 4, path);
        auto load =
            reinterpret_cast<int(__thiscall *)(void *)>(reinterpret_cast<uintptr_t>(af) + 0x176c2e);
        check(load(this) && refreshes == 1, "LoadImage");
        return size();
    }
    Picture(const Picture &) = delete;
    ~Picture() {
        for (int off : {0x94, 0x98, 0xc8, 0xd0, 0x10c, 0x1c8})
            destroyString(object + off / 4);
        if (object[0x124 / 4])
            static_cast<IUnknown *>(object[0x124 / 4])->Release();
    }
    bool available() const {
        return object[0x100 / 4] != nullptr;
    }
    wstring originalUrl() const {
        return static_cast<wchar_t *>(object[0x10c / 4]);
    }

    // ShowImageViewer 以 0x40d 读取当前路径和 GUID。
    wstring viewerPath() {
        uintptr_t info[0x68 / 4]{};
        auto base = reinterpret_cast<uintptr_t>(af);
        reinterpret_cast<void(__thiscall *)(void *)>(base + 0x2b304)(info);
        info[0] = 0x40d;
        using Read = HRESULT(WINAPI *)(void *, void *);
        auto read = reinterpret_cast<Read>(static_cast<void **>(object[0])[4]);
        check(SUCCEEDED(read(object, info)), "viewer data");
        wstring path(reinterpret_cast<wchar_t *>(info[1]));
        GUID id{};
        memcpy(&id, &info[4], sizeof(id));
        check(id == guid, "viewer GUID");
        reinterpret_cast<void(__thiscall *)(void *)>(base + 0x2b5ec)(info);
        return path;
    }
};

static_assert(offsetof(Picture, object) == 0xc);

struct Chat {
    void **vtable;
    std::deque<Picture> pictures;

    static HRESULT WINAPI lookup(Chat *self, const GUID *id, void **info) {
        for (auto &p : self->pictures) {
            if (p.guid != *id)
                continue;
            memcpy(info + 2, id, sizeof(GUID));
            info[6] = p.object;
            entry<void(__thiscall *)(void *, const wchar_t *)>("Common", "??4CTXBSTR@@QAEAAV0@PB_W@Z")(
                info + 7, p.displayed().c_str());
            return S_OK;
        }
        return E_FAIL;
    }
    static HRESULT WINAPI noSite(Chat *, void **) {
        return E_FAIL;
    }
    static HRESULT WINAPI resize(Chat *, Picture *, int, int) {
        return S_OK;
    }

    Chat() {
        static void *methods[0x600 / 4]{};
        vtable = methods;
        methods[0x5fc / 4] = reinterpret_cast<void *>(lookup);
        methods[0x594 / 4] = reinterpret_cast<void *>(noSite);
        methods[0x598 / 4] = reinterpret_cast<void *>(resize);
    }
};

// MsgCtrl 的调用点已取到 GUID 对应条目，ChatRichEdit 自行调用 GetOleInfo。
static void replace(Chat &chat, Picture &p, bool rich, const wstring &path, const wstring &failure,
                    int status, bool isOriginal = true, const wchar_t *url = nullptr) {
    auto target = path.empty() ? nullptr : SysAllocString(path.c_str());
    // 模拟包含原图 URL 的预览事件。后续回调可以没有该字段。
    IUnknown *data = nullptr;
    if (url) {
        entry<int (*)(IUnknown **)>("Common", "?CreateTXData@Data@Util@@YAHPAPAUITXData@@@Z")(&data);
        check(data != nullptr, "CreateTXData");
        auto methods = *reinterpret_cast<void ***>(data);
        auto value = SysAllocString(url);
        using Set = HRESULT(WINAPI *)(IUnknown *, const char *, BSTR);
        check(SUCCEEDED(reinterpret_cast<Set>(methods[0x140 / 4])(data, "strOriginalUrl", value)),
              "strOriginalUrl");
        SysFreeString(value);
    }
    auto error = SysAllocString(failure.c_str());
    auto base = reinterpret_cast<uintptr_t>(af);
    if (rich) {
        using Replace = HRESULT(WINAPI *)(Chat *, GUID, BSTR, int, BSTR, int, void *);
        reinterpret_cast<Replace>(base + 0x11fa2e)(&chat, p.guid, target, status, error, isOriginal,
                                                   data);
    } else {
        using Replace =
            HRESULT(__thiscall *)(void *, GUID *, BSTR, int, BSTR, int, void *, void **, void *);
        void *info[14]{};
        memcpy(info, &p.guid, sizeof(GUID));
        for (int i : {4, 5, 6})
            info[i] = txString(i == 4 ? p.displayed().c_str() : L"");
        info[13] = p.object;
        reinterpret_cast<Replace>(base + 0x6e376)(&chat, &p.guid, target, status, error, isOriginal, data,
                                                  info, nullptr);
        for (int i : {4, 5, 6})
            destroyString(info + i);
    }
    if (data)
        data->Release();
    SysFreeString(error);
    SysFreeString(target);
}

// 以每条消息的到达批次决定何时提交预览。回调时只传图片 GUID，
// 同一聊天里连续六条单图消息的消息内下标均为零。
static void sequence(const wstring &dir, bool rich, int perMessage, int start, int total, bool reverse) {
    Chat chat;
    auto stem = [&](int i) { return dir + L"\\" + std::to_wstring(i); };
    const wstring failure = dir + L"\\errorBmp.png";
    printf("%s %dx%d%s ", rich ? "ChatRichEdit" : "MsgCtrl", total / perMessage, perMessage,
           reverse      ? " reverse"
           : total == 1 ? (start ? " missing" : " present")
                        : "");
    for (int batch = start; batch < start + total; batch += perMessage) {
        for (int slot = 0; slot < perMessage; ++slot) {
            int i = batch + slot;
            auto &p = chat.pictures.emplace_back(GUID{static_cast<DWORD>(i + 1), 0, 0, {}});
            wstring thumb = stem(i) + L"_tmb.jpg";
            auto url = L"https://example.invalid/" + std::to_wstring(i);
            replace(chat, p, rich, thumb, failure, 1, false, url.c_str());
            check(p.originalUrl() == url, "initial original URL");
            check(p.displayed() == thumb && p.available() && p.refreshes == 1 && p.size().cx == 1280 &&
                      p.size().cy == 720,
                  "initial preview");
        }
        for (int j = 0; j < perMessage; ++j) {
            int i = batch + (reverse ? perMessage - 1 - j : j);
            auto &p = chat.pictures[i - start];
            replace(chat, p, rich, stem(i) + L".jpg", failure, i ? 7 : 8);
        }
    }
    for (int i = start; i < start + total; ++i) {
        auto &p = chat.pictures[i - start];
        const bool lost = rich && i != 0;
        const auto expected = lost ? failure : stem(i) + (i ? L"_tmb.jpg" : L".jpg");
        const SIZE expectedSize = lost ? SIZE{16, 16} : i ? SIZE{1280, 720} : SIZE{3840, 2160};
        check(p.viewerPath() == expected && p.available() == !lost && p.refreshes == 2, "replacement");
        check(p.size().cx == expectedSize.cx && p.size().cy == expectedSize.cy, "replacement size");
        check(p.originalUrl() == L"https://example.invalid/" + std::to_wstring(i),
              "original URL after replacement");
        printf("%c", p.displayed() == failure ? 'E' : p.displayed() == stem(i) + L".jpg" ? 'F' : 'T');
    }
    puts("");
}

static void boundaryCases(const wstring &dir, bool rich) {
    Chat chat;
    auto &p = chat.pictures.emplace_back(GUID{9, 0, 0, {}});
    const auto failure = dir + L"\\errorBmp.png";
    const auto missing = dir + L"\\missing.jpg";
    const auto full = dir + L"\\0.jpg";
    const auto bad = dir + L"\\bad.jpg";
    replace(chat, p, rich, missing, failure, 7);
    check(p.viewerPath() == failure && !p.available(), "no preview");
    replace(chat, p, rich, full, failure, 8);
    check(p.viewerPath() == full && p.available(), "retry after error");
    replace(chat, p, rich, missing, failure, 7);
    check(p.viewerPath() == failure && !p.available(), "late failure");
    replace(chat, p, rich, missing, failure, 7);
    check(p.viewerPath() == failure && !p.available(), "duplicate failure");
    replace(chat, p, rich, full, failure, 8);
    check(p.viewerPath() == full && p.available(), "retry after late failure");
    replace(chat, p, rich, L"", failure, 7);
    check(p.viewerPath() == full && p.available(), "no explicit target");
    replace(chat, p, rich, missing, failure, 8, false);
    check(p.viewerPath() == L"sysres:Misc\\GroupPicGet.png" && !p.available(), "non-original fallback");
    replace(chat, p, rich, full, failure, 8);
    p.object[0x108 / 4] = nullptr;
    replace(chat, p, rich, missing, failure, 7);
    check(p.viewerPath() == L"sysres:Misc\\GroupPicGet.png" && !p.available(), "retry fallback");
    replace(chat, p, rich, full, failure, 8);
    replace(chat, p, rich, bad, failure, 8);
    check(p.viewerPath() == bad && p.available() && !p.size().cx && !p.size().cy,
          "existing but incomplete file");
    printf("%s no-preview, retry, late, duplicate, incomplete\n", rich ? "ChatRichEdit" : "MsgCtrl");
}
