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

    // 点击调用真正的 ShowImageViewer。宿主没有平台查看服务，记录服务查询前
    // 它通过图片接口读取的文件和 GUID，格式检查在另一项测试中单独执行。
    wstring clicked;
    static HRESULT WINAPI observeRead(void **picture, uintptr_t *info) {
        auto self =
            reinterpret_cast<Picture *>(reinterpret_cast<BYTE *>(picture) - offsetof(Picture, object));
        using Read = HRESULT(WINAPI *)(void *, void *);
        auto read = reinterpret_cast<Read>(reinterpret_cast<uintptr_t>(af) + 0x1724de);
        HRESULT hr = read(picture, info);
        check(SUCCEEDED(hr) && info[0] == 0x40d, "ShowImageViewer request");
        self->clicked = reinterpret_cast<wchar_t *>(info[1]);
        GUID id{};
        memcpy(&id, &info[4], sizeof(id));
        check(id == self->guid, "viewer GUID");
        return hr;
    }
    wstring viewerPath() {
        void *observed[23];
        auto original = object[0];
        memcpy(observed, original, sizeof(observed));
        observed[4] = reinterpret_cast<void *>(observeRead);
        clicked.clear();
        object[0] = observed;
        auto click =
            reinterpret_cast<HRESULT(WINAPI *)(void *)>(reinterpret_cast<uintptr_t>(af) + 0x172fec);
        click(object + (0x70 - 0xc) / 4);
        object[0] = original;
        check(!clicked.empty(), "viewer click");
        return clicked;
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

static IUnknown *newData() {
    IUnknown *data = nullptr;
    entry<int (*)(IUnknown **)>("Common", "?CreateTXData@Data@Util@@YAHPAPAUITXData@@@Z")(&data);
    check(data != nullptr, "CreateTXData");
    return data;
}

static void setText(IUnknown *data, const char *key, const wchar_t *text) {
    auto methods = *reinterpret_cast<void ***>(data);
    auto value = SysAllocString(text);
    using Set = HRESULT(WINAPI *)(IUnknown *, const char *, BSTR);
    check(SUCCEEDED(reinterpret_cast<Set>(methods[0x140 / 4])(data, key, value)), key);
    SysFreeString(value);
}

static void setNumber(IUnknown *data, int offset, const char *key, int value) {
    using Set = HRESULT(WINAPI *)(IUnknown *, const char *, int);
    auto methods = *reinterpret_cast<void ***>(data);
    check(SUCCEEDED(reinterpret_cast<Set>(methods[offset / 4])(data, key, value)), key);
}

// MsgCtrl 的调用点已取到 GUID 对应条目，ChatRichEdit 自行调用 GetOleInfo。
static void replace(Chat &chat, Picture &p, bool rich, const wstring &path, const wstring &failure,
                    int status, bool isOriginal = true, const wchar_t *url = nullptr) {
    auto target = path.empty() ? nullptr : SysAllocString(path.c_str());
    // 模拟包含原图 URL 的预览事件。后续回调可以没有该字段。
    IUnknown *data = nullptr;
    if (url) {
        data = newData();
        setText(data, "strOriginalUrl", url);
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

// 宿主没有 QQ 接收服务，让请求在提交阶段同步失败。检查原返回值与计数仍然生效。
static void requestFailure(bool fixed) {
    Chat chat;
    auto &p = chat.pictures.emplace_back(GUID{18, 0, 0, {}});
    const wstring thumb = L"UserDataImage:1_tmb.jpg";
    replace(chat, p, true, thumb, L"", 1, false);
    auto data = newData();
    setNumber(data, 0x118, "dwChartType_IMG", 1);
    setNumber(data, 0x118, "dwUIN_IMG", 0);
    p.object[0xf0 / 4] = data;
    p.object[0x108 / 4] = nullptr;
    auto request =
        reinterpret_cast<int(__thiscall *)(Picture *)>(reinterpret_cast<uintptr_t>(af) + 0x177762);
    check(request(&p) == 1 && !p.object[0xfc / 4] && reinterpret_cast<uintptr_t>(p.object[0x108 / 4]) == 1,
          "failed request state");
    const wstring placeholder = L"sysres:Misc\\GroupPicGet.png";
    check(p.viewerPath() == (fixed ? thumb : placeholder), "failed request click target");
    if (fixed)
        check(p.refreshes == 1 && p.size().cx == 1280 && p.size().cy == 720, "failed request layout");
    p.object[0xf0 / 4] = nullptr;

    // 现场的系统图已加载、可用位仍为真。即便如此也要让 QQ 正常更新失败提示。
    auto &icon = chat.pictures.emplace_back(GUID{20, 0, 0, {}});
    replace(chat, icon, true, L"sysres:errorBmp.png", L"", 1, false);
    check(icon.available() && icon.size().cx == 16, "loaded system resource");
    icon.object[0xf0 / 4] = data;
    check(request(&icon) == 1 && icon.viewerPath() == placeholder, "failed request without preview");
    icon.object[0xf0 / 4] = nullptr;
    data->Release();
}

// CAFRichPicObj 自己订阅接收结果。失败时它能绕过两套容器的替换例程直接改图。
static void receiveResult(bool fixed) {
    Chat chat;
    auto &p = chat.pictures.emplace_back(GUID{17, 0, 0, {}});
    const wstring thumb = L"UserDataImage:0_tmb.jpg";
    const wstring placeholder = L"sysres:Misc\\GroupPicGet.png";
    const auto url = L"https://example.invalid/receive";
    replace(chat, p, true, thumb, L"", 1, false, url);
    check(p.viewerPath() == thumb && p.available() && p.size().cx == 1280, "receive initial preview");
    auto info = newData();
    setNumber(info, 0xf0, "bIsInCombineMsg", 1);
    p.object[0xec / 4] = info;
    p.object[0xfc / 4] = reinterpret_cast<void *>(1);
    p.object[0x108 / 4] = reinterpret_cast<void *>(1);
    using Receive = HRESULT(__thiscall *)(Picture *, GUID, int, IUnknown *);
    auto receive = reinterpret_cast<Receive>(reinterpret_cast<uintptr_t>(af) + 0x177d15);
    check(SUCCEEDED(receive(&p, GUID{21, 0, 0, {}}, 0, nullptr)) && p.viewerPath() == thumb &&
              p.object[0xfc / 4],
          "unrelated receive result");
    check(SUCCEEDED(receive(&p, p.guid, 0, nullptr)), "native receive failure");
    check(!p.object[0xfc / 4] && p.available(), "receive retry state");
    check(p.viewerPath() == (fixed ? thumb : placeholder), "receive failure click target");
    if (fixed)
        check(p.size().cx == 1280 && p.size().cy == 720 && p.refreshes == 1,
              "receive failure retained preview");
    const wstring full = L"UserDataImage:0.jpg";
    auto result = newData();
    setText(result, "bsFileName", full.c_str());
    check(SUCCEEDED(receive(&p, p.guid, 1, result)) && p.viewerPath() == full &&
              p.size().cx == 3840 && p.size().cy == 2160 && p.originalUrl() == url,
          "receive retry upgrade");
    result->Release();
    p.object[0x108 / 4] = reinterpret_cast<void *>(5);
    check(SUCCEEDED(receive(&p, p.guid, 0, nullptr)) && p.viewerPath() == (fixed ? full : placeholder),
          "late receive failure");
    p.object[0xec / 4] = nullptr;

    auto &empty = chat.pictures.emplace_back(GUID{19, 0, 0, {}});
    replace(chat, empty, true, L"UserDataImage:missing.jpg", L"UserDataImage:errorBmp.png", 7);
    check(!empty.available() && empty.size().cx == 16, "error bitmap without preview");
    empty.object[0xec / 4] = info;
    check(SUCCEEDED(receive(&empty, empty.guid, 0, nullptr)) && empty.viewerPath() == placeholder,
          "receive failure without preview");
    empty.object[0xec / 4] = nullptr;
    info->Release();
    printf("Direct picture request and result: %s, retry and no-preview passed\n",
           fixed ? "preview retained" : "placeholder");
}

// 直接加载以及两套原生替换流程最终都要将同一个可播放文件交给正文和查看器。
static void gifDisplay(const wstring &dir, bool fixed) {
    const wstring root = L"UserDataImage:Group2\\";
    const wstring thumb = root + L"pair_tmb.jpg";
    const wstring expected = fixed ? root + L"pair.gif" : thumb;
    auto verify = [&](Picture &p) {
        unsigned frames;
        cxPreview(p.displayed(), &frames);
        check(p.displayed() == expected && p.viewerPath() == expected, "GIF preview and click path");
        check(frames == (fixed ? 3u : 1u) && p.size().cx == 16 && p.size().cy == 16,
              "GIF selected frames and layout");
    };
    Picture initial(GUID{});
    initial.loadPreview(thumb.c_str());
    verify(initial);
    for (bool rich : {true, false}) {
        Chat chat;
        auto &p = chat.pictures.emplace_back(GUID{16, 0, 0, {}});
        // MsgCtrl 自行从缺失的 .jpg 回查 _tmb.jpg。另一条路径直接收到缩略图。
        replace(chat, p, rich, rich ? thumb : root + L"pair.jpg", L"", 1, false,
                L"https://example.invalid/gif");
        verify(p);
        replace(chat, p, rich, thumb, L"", 1, false);
        verify(p);
        check(p.originalUrl() == L"https://example.invalid/gif", "GIF original URL");
    }
    // 同名不足以判定对应关系。也不干预用户直接打开的同名本地文件。
    for (const auto &path : {root + L"absent_tmb.jpg", root + L"still_tmb.jpg",
                             root + L"different_tmb.jpg", root + L"partial_tmb.jpg",
                             root + L"animated_tmb.jpg", root + L"pair.gif",
                             L"OSRoot:" + dir + L"\\Group2\\pair_tmb.jpg"}) {
        Picture p(GUID{});
        auto size = p.loadPreview(path.c_str());
        auto clicked = p.viewerPath();
        if (size.cx != 16 || size.cy != 16 || p.displayed() != path || clicked != path) {
            fprintf(stderr, "GIF fallback: %ls -> %ls, click %ls, %ldx%ld\n", path.c_str(),
                    p.displayed().c_str(), clicked.c_str(), size.cx, size.cy);
            check(false, "unrelated or unusable GIF must not replace current image");
        }
    }
    printf("GIF cache: preview and click %d frames, fallback cases passed\n", fixed ? 3 : 1);
}

// 以每条消息的到达批次决定何时提交预览。回调时只传图片 GUID，
// 同一聊天里连续六条单图消息的消息内下标均为零。
static void sequence(const wstring &dir, bool rich, bool fixed, int perMessage, int start, int total,
                     bool reverse) {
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
        const bool lost = !fixed && rich && i != 0;
        const auto expected = lost ? failure : stem(i) + (i ? L"_tmb.jpg" : L".jpg");
        const SIZE expectedSize = lost ? SIZE{16, 16} : i ? SIZE{1280, 720} : SIZE{3840, 2160};
        check(p.viewerPath() == expected && p.available() == !lost &&
                  p.refreshes == (fixed && rich && i ? 1 : 2),
              "replacement");
        check(p.size().cx == expectedSize.cx && p.size().cy == expectedSize.cy, "replacement size");
        check(p.originalUrl() == L"https://example.invalid/" + std::to_wstring(i),
              "original URL after replacement");
        printf("%c", p.displayed() == failure ? 'E' : p.displayed() == stem(i) + L".jpg" ? 'F' : 'T');
    }
    puts("");
}

static void boundaryCases(const wstring &dir, bool rich, bool fixed) {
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
    auto afterFailure = [&](const wstring &placeholder, const char *stage) {
        check(p.viewerPath() == (fixed ? full : placeholder) && p.available() == fixed, stage);
        if (fixed)
            check(p.size().cx == 3840 && p.size().cy == 2160, "full size retained");
    };
    replace(chat, p, rich, missing, failure, 7);
    afterFailure(failure, "late failure");
    replace(chat, p, rich, missing, failure, 7);
    afterFailure(failure, "duplicate failure");
    replace(chat, p, rich, full, failure, 8);
    check(p.viewerPath() == full && p.available(), "retry after late failure");
    replace(chat, p, rich, L"", failure, 7);
    check(p.viewerPath() == full && p.available(), "no explicit target");
    replace(chat, p, rich, missing, failure, 8, false);
    afterFailure(L"sysres:Misc\\GroupPicGet.png", "non-original fallback");
    replace(chat, p, rich, full, failure, 8);
    p.object[0x108 / 4] = nullptr;
    replace(chat, p, rich, missing, failure, 7);
    afterFailure(L"sysres:Misc\\GroupPicGet.png", "retry fallback");
    replace(chat, p, rich, full, failure, 8);
    replace(chat, p, rich, bad, failure, 8);
    check(p.viewerPath() == (fixed ? full : bad) && p.available() && p.size().cx == (fixed ? 3840 : 0),
          "existing but incomplete file");
    replace(chat, p, rich, full, failure, 8);
    replace(chat, p, rich, failure, failure, 7);
    check(p.viewerPath() == (fixed ? full : failure), "explicit failure resource");
    replace(chat, p, rich, full, failure, 8);
    auto thumb = dir + L"\\0_tmb.jpg";
    replace(chat, p, rich, thumb, failure, 1, false);
    check(p.viewerPath() == (fixed ? full : thumb), "late thumbnail");

    auto &q = chat.pictures.emplace_back(GUID{10, 0, 0, {}});
    replace(chat, q, rich, thumb, failure, 1, false);
    replace(chat, q, rich, missing, failure, 7);
    check(q.viewerPath() == (fixed ? thumb : failure), "failed upgrade");
    replace(chat, q, rich, full, failure, 8);
    check(q.viewerPath() == full && q.available() && q.size().cx == 3840, "retry upgrade");
    // 模拟查表后对象已复用，事件 GUID 与仍然显示的图片 GUID 不一致。
    auto id = q.guid;
    ++q.guid.Data1;
    replace(chat, q, rich, dir + L"\\1_tmb.jpg", failure, 8);
    if (fixed)
        q.guid = id;
    check(q.viewerPath() == (fixed ? full : dir + L"\\1_tmb.jpg"), "stale GUID");
    for (const wchar_t *name : {L"sample.gif", L"sample.jpg", L"sample.png", L"sample.webp"}) {
        if (!fixed && !wcscmp(name, L"sample.webp"))
            continue;
        auto next = dir + L"\\" + name;
        replace(chat, q, rich, next, failure, 8);
        check(q.viewerPath() == next && q.size().cx == 16 && q.available(), "supported replacement");
    }
    // 同一路径缺失、重试成功、随后文件移走。只对本次测试新建的副本操作。
    auto &r = chat.pictures.emplace_back(GUID{12, 0, 0, {}});
    const auto retry = dir + L"\\1.jpg";
    const auto preview = dir + L"\\1_tmb.jpg";
    replace(chat, r, rich, preview, failure, 1, false);
    replace(chat, r, rich, retry, failure, 7);
    check(r.viewerPath() == (rich && !fixed ? failure : preview), "missing before retry");
    const auto native = retry.substr(wcslen(L"OSRoot:"));
    check(CopyFileW(full.c_str() + wcslen(L"OSRoot:"), native.c_str(), TRUE), "create retry image");
    replace(chat, r, rich, retry, failure, 8);
    check(r.viewerPath() == retry && r.size().cx == 3840, "same path retry");
    // LoadImage 的文件流由 8 秒定时器批量释放。独立宿主无消息循环，显式执行回调。
    reinterpret_cast<TIMERPROC>(reinterpret_cast<uintptr_t>(af) + 0x179148)(nullptr, WM_TIMER, 0, 0);
    check(DeleteFileW(native.c_str()), "remove retry image");
    replace(chat, r, rich, preview, failure, 1, false);
    check(r.viewerPath() == preview && r.size().cx == 1280, "thumbnail after full file removed");
    printf("%s no-preview, retry, late, duplicate, incomplete, downgrade\n",
           rich ? "ChatRichEdit" : "MsgCtrl");
}
