#pragma once
// 独立宿主没有平台 UI 服务。由原版 ChatFrameApp 创建 StructMsg、读取
// ITXData 并选择模板；替身只提供 GF 控件树、布局测量和定时器队列。
namespace shares::native {
static Frame root, host;
static int phase, loads;
static SIZE size;
static bool incomplete;
static int mounted, removed;
static Frame collected;
static void unexpected() {
    auto pc = static_cast<BYTE *>(__builtin_return_address(0));
    printf("unhandled GF call: chat %lx af %lx phase %d, loads %d\n", long(pc - chat),
           long(pc - (BYTE *)af), phase, loads);
    check(false, "unhandled GF call");
}

struct Node {
    Frame table = slots;
    void *reserved = nullptr, *image = nullptr;
    void *slots[0x450 / 4]{};
    bool hidden = false;
    static ULONG WINAPI keep(Node *) { return 2; }
    static HRESULT WINAPI query(Node *self, const GUID *id, Node **out) {
        *out = nullptr;
        if (memcmp(id, chat + 0x191d90, 16))
            return E_NOINTERFACE;
        *out = self;
        return S_OK;
    }
    static HRESULT WINAPI parent(Node *self, Node **out) {
        *out = self;
        return S_OK;
    }
    static HRESULT WINAPI zero(Node *, int *out) {
        *out = 0;
        return S_OK;
    }
    static HRESULT WINAPI noop(Node *) { return S_OK; }
    static HRESULT WINAPI set(Node *, void *) { return S_OK; }
    static HRESULT WINAPI owner(Node *, Frame frame) {
        root = frame;
        return S_OK;
    }
    static HRESULT WINAPI init(Node *, Frame control, IUnknown *data) {
        check(control == host && data, "StructMsg parent and display data");
        ++mounted;
        return S_OK;
    }
    static HRESULT WINAPI measure(Node *, SIZE *out) {
        *out = {286, 127};
        return S_OK;
    }
    static HRESULT WINAPI visibility(Node *n, BOOL hidden) {
        n->hidden = hidden;
        return S_OK;
    }
    static HRESULT WINAPI padding(Node *, RECT) { return S_OK; }
    static HRESULT WINAPI resize(Node *, int, int) { return S_OK; }
    static HRESULT WINAPI find(Node *, const wchar_t *, Node **);
    Node() {
        for (auto &slot : slots)
            slot = reinterpret_cast<void *>(unexpected);
        slots[0] = reinterpret_cast<void *>(query);
        slots[1] = slots[2] = reinterpret_cast<void *>(keep);
        slots[0x30 / 4] = reinterpret_cast<void *>(owner);
        slots[0x34 / 4] = reinterpret_cast<void *>(parent);
        slots[0x1c / 4] = reinterpret_cast<void *>(init);
        slots[0x58 / 4] = reinterpret_cast<void *>(find);
        for (int i : {0x40, 0x44, 0x130, 0x12c})
            slots[i / 4] = reinterpret_cast<void *>(noop);
        for (int i : {0x60, 0xdc, 0xf4, 0x158})
            slots[i / 4] = reinterpret_cast<void *>(zero);
        slots[0x15c / 4] = reinterpret_cast<void *>(visibility);
        slots[0x1f0 / 4] = reinterpret_cast<void *>(measure);
        slots[0x1f4 / 4] = reinterpret_cast<void *>(resize);
        slots[0x214 / 4] = reinterpret_cast<void *>(padding);
        slots[0x378 / 4] = reinterpret_cast<void *>(set);
    }
};
static Node wrapper, stack, display, controls, layout, footer, contents, buttons, loading, source,
    picture, title, open, forward, collect, logo;

HRESULT WINAPI Node::find(Node *self, const wchar_t *name, Node **out) {
    *out = nullptr;
    if (!wcscmp(name, L"ExhibitionPanel"))
        *out = &display;
    if (!wcscmp(name, L"ControlPanel"))
        *out = &controls;
    if (!wcscmp(name, L"RichObjStackPanel"))
        *out = &stack;
    if (!wcscmp(name, L"TemplateShowLayout2") && (loads & 1))
        *out = &layout;
    if (!wcscmp(name, L"TemplateShow_OpePanel") && (loads & 2))
        *out = &footer;
    if (!wcscmp(name, L"ClickPanel"))
        *out = self == &layout ? &contents : &buttons;
    if (!wcscmp(name, L"title") && !incomplete)
        *out = &title;
    if (!wcscmp(name, L"picture"))
        *out = &picture;
    if (!wcscmp(name, L"_DetailOpe_View"))
        *out = &open;
    if (!wcscmp(name, L"_DetailOpe_Collect"))
        *out = &collect;
    if (!wcscmp(name, L"_DetailOpe_Forwarding"))
        *out = &forward;
    if (!wcscmp(name, L"OPCTContent"))
        *out = &source;
    if (!wcscmp(name, L"SourceLogo"))
        *out = &logo;
    return *out ? S_OK : E_FAIL;
}

static BOOL make(const GUID &id, const GUID &, void **out) {
    if (memcmp(&id, chat + 0x1967ec, 16))
        return FALSE;
    *out = &wrapper;
    return TRUE;
}

static HRESULT xtml(BSTR path, Node **out, Node *parent, void *, int) {
    *out = nullptr;
    if (wcsstr(path, L"StructMsg.xml|TemplateShowLayout2") && parent == &display) {
        loads |= 1;
        *out = &layout;
    } else if (wcsstr(path, L"StructMsg.xml|TemplateShow_OpePanel") && parent == &controls) {
        loads |= 2;
        *out = &footer;
    } else if (wcsstr(path, L"StructMsg.xml|Template_Control_source") && parent == &source) {
        loads |= 4;
        *out = &source;
    }
    return *out ? S_OK : E_FAIL;
}

static BOOL schedule(void *, unsigned n) {
    phase = n;
    return TRUE;
}
static BOOL clear(void *, unsigned) {
    return TRUE;
}
static void __thiscall noAnimation(Frame) {}
static void __thiscall recordCollect(Frame frame, void *) {
    collected = frame;
}
static HRESULT WINAPI detach(Frame p, Frame child) {
    check(p == host && child == root, "detach only this StructMsg card");
    ++removed;
    return S_OK;
}
static HRESULT WINAPI setSize(Frame p, int x, int y) {
    check(p == host, "resize only Ark host");
    size = {x, y};
    return S_OK;
}
static HRESULT WINAPI getSize(Frame p, SIZE *out) {
    check(p == host, "size only Ark host");
    *out = size;
    return S_OK;
}
static HRESULT WINAPI update(Frame p) {
    check(p == host, "layout only Ark host");
    return S_OK;
}

static IUnknown *nested(IUnknown *data, const char *key) {
    using Read = HRESULT(WINAPI *)(IUnknown *, const char *, IUnknown **);
    IUnknown *out = nullptr;
    check(SUCCEEDED(reinterpret_cast<Read>((*reinterpret_cast<Frame *>(data))[0xe0 / 4])(data, key,
                                                                                         &out)) &&
              out,
          key);
    return out;
}

static void verifyCover() {
    // 模板图片位委托到 GF 的实际图片接口。检查首版封面缓存被原生路径复用。
    void *image[0x90 / 4]{};
    image[0] = gf + 0x1c7774;
    *reinterpret_cast<RECT *>(image + 0x68 / 4) = {0, 0, 105, 105};
    picture.table = reinterpret_cast<Frame>(chat + 0x1ea8c8);
    picture.image = image;
    auto canvas = scroll::create(105, 105, nullptr);
    using Paint = void(__thiscall *)(void *, void *, DWORD, void *, DWORD, void *);
    reinterpret_cast<Paint>(gf + 0x168130)(nullptr, &picture, 255, canvas, 4, nullptr);
    GdiFlush();
    auto bits = static_cast<DWORD *>(scroll::bitmap(scroll::handle(canvas)).bmBits);
    check(bits[52 * 105 + 52] == 0xff0a0055, "cover in native picture slot");
    PatBlt(scroll::handle(canvas), 0, 0, 105, 105, BLACKNESS);
    logo.table = reinterpret_cast<Frame>(gf + 0x1c7774);
    *reinterpret_cast<RECT *>(reinterpret_cast<BYTE *>(&logo) + 0x68) = {0, 0, 24, 24};
    reinterpret_cast<Paint>(gf + 0x168130)(nullptr, &logo, 255, canvas, 4, nullptr);
    GdiFlush();
    check(bits[12 * 105 + 12] == 0xff0a0055 && !bits[52 * 105 + 52],
          "source icon painted in its own bounds");
    logo.table = logo.slots;
    scroll::destroy(canvas);
    picture.table = picture.slots;
    picture.image = nullptr;
}

static void test(Fixture &item, const wstring &meta, const wstring &target) {
    using Factory = BOOL (*)(const GUID &, const GUID &, void **);
    auto factory = entry<void (*)(Factory)>(
        "GF", "?SetCustomObjectFactory@GF@Util@@YAXP6AHABU_GUID@@0PAPAX@Z@Z");
    factory(make);
    auto data = newData();
    setNumber(data, 0x118, "dwChatFrameID", 354);
    item.frame[0x2c / 4] = data;
    item.frame[0x78 / 4] = &loading;
    host = item.control;
    size = {283, 58};
    check(chat[0xe0341] == 0xe9, "native layout hook");
    item.query(meta);
    check(root && phase == 1 && mounted == 1, "native StructMsg frame mounted");
    auto context = static_cast<IUnknown *>(root[0x74 / 4]);
    check(context && context != data, "independent StructMsg context");
    DWORD id = 0;
    using ReadId = HRESULT(WINAPI *)(IUnknown *, const char *, DWORD *);
    auto readId = reinterpret_cast<ReadId>((*reinterpret_cast<Frame *>(context))[0x48 / 4]);
    check(SUCCEEDED(readId(context, "dwChatFrameID", &id)) && id == 354, "conversation preserved");
    auto info = nested(context, "pInfoData");
    auto xml = nested(info, "xmlData");
    IUnknown *node = nullptr;
    using Get = HRESULT(WINAPI *)(IUnknown *, const char *, const GUID *, IUnknown **);
    auto get = reinterpret_cast<Get>((*reinterpret_cast<Frame *>(xml))[0x88 / 4]);
    check(SUCCEEDED(get(xml, "xmlInfo", reinterpret_cast<GUID *>(chat + 0x1dd874), &node)) && node,
          "original StructMsg parser");
    BSTR value = nullptr;
    using Attribute = HRESULT(WINAPI *)(IUnknown *, const wchar_t *, BSTR *);
    auto attr = reinterpret_cast<Attribute>((*reinterpret_cast<Frame *>(node))[0x24 / 4]);
    check(SUCCEEDED(attr(node, L"url", &value)) && value && value == target,
          "escaped target recovered");
    SysFreeString(value);
    using Child = HRESULT(WINAPI *)(IUnknown *, int, IUnknown **);
    auto child = reinterpret_cast<Child>((*reinterpret_cast<Frame *>(node))[0x2c / 4]);
    IUnknown *row = nullptr, *pic = nullptr;
    check(SUCCEEDED(child(node, 0, &row)) && row && SUCCEEDED(child(row, 0, &pic)) && pic,
          "layout item and picture");
    value = nullptr;
    attr(pic, L"cover", &value);
    check(!SysStringLen(value), "no remote address in native picture");
    SysFreeString(value);
    pic->Release();
    row->Release();
    node->Release();
    xml->Release();
    info->Release();
    auto callback = reinterpret_cast<int(__thiscall *)(Frame, unsigned)>(chat + 0xe13b0);
    callback(root, 1);
    check(phase == 2 && loads == 7, "QQ selected layout 2, source and operation panel");
    callback(root, 2);
    check(size.cx == 286 && size.cy == 127 && loading.hidden && forward.hidden && collect.hidden &&
              !open.hidden,
          "native size and safe toolbar");
    item.render(429, 191, false);
    verifyCover();
    auto before = links::opened;
    using Event = HRESULT(WINAPI *)(void *, void *, DWORD *, void *, void *, void *);
    auto event = reinterpret_cast<Event>(chat + 0xd4b24);
    DWORD click = 0x6d;
    event(reinterpret_cast<BYTE *>(&buttons) + 0x10, &open, &click, nullptr, nullptr, nullptr);
    item.click();
    check(links::opened == before + 1 && links::target == target, "one native open");
    event(reinterpret_cast<BYTE *>(&contents) + 0x10, &title, &click, nullptr, nullptr, nullptr);
    check(links::opened == before + 2 && links::target == target, "click original template body");
    ++before;
    item.query(meta, 5);
    check(!loading.hidden && size.cy == 58 && removed == 1, "restore host on reuse");
    item.msg.app = L"com.tencent.structmsg";
    item.query(meta);
    callback(root, 1);
    callback(root, 2);
    check(!collect.hidden, "original Ark supports collection");
    event(reinterpret_cast<BYTE *>(&buttons) + 0x10, &collect, &click, nullptr, nullptr, nullptr);
    check(collected == item.frame && links::opened == before + 1,
          "collection receives original Ark, never temporary XML");
    item.query(meta);
    callback(root, 1);
    incomplete = true;
    callback(root, 2);
    check(!loading.hidden && removed == 3 && size.cy == 58, "rollback incomplete template");
    auto pixels = item.render();
    check(pixels[43 * 425 + 30] == 0xff0a0055, "self-drawn cover retained after rollback");
    item.click();
    check(links::opened == before + 2 && links::target == target, "fallback still clickable");
    item.frame[0x2c / 4] = item.frame[0x78 / 4] = nullptr;
    data->Release();
    factory(nullptr);
    printf("StructMsg: parser, native frame, templates, size and open passed\n");
}

template <class Observe> static void install(Observe observe) {
    observe(chat + 0xe08d0, noAnimation);
    observe(chat + 0xdaa6, recordCollect);
    observe(gf + 0x4b6c0, detach);
    observe(gf + 0x4c860, setSize);
    observe(gf + 0x4c810, getSize);
    observe(gf + 0x4b430, update);
    observe(gf + 0x3a850, xtml);
    observe(entry<BYTE *>("Common", "?SetAsyncCallback@TXTimer@@YAHPAUITXAsyncCallback@@I@Z"),
            schedule);
    observe(entry<BYTE *>("Common", "?EraseAsyncCallback@TXTimer@@YAHPAUITXAsyncCallback@@I@Z"),
            clear);
}
} // namespace shares::native
