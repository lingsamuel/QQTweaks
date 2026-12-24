#include "ark_share.h"

namespace ark {
namespace {
using Object = ComPtr<IUnknown>;
BYTE *module;
int (*createData)(IUnknown **);
int (*copyField)(void *, void *, const char *, const char *);
void(__thiscall *construct)(void *, const char *, int);
void(__thiscall *releaseString)(void *);
HRESULT (*parse)(void *, IUnknown **);
BOOL (*createFrame)(IUnknown **, void *);
BOOL (*findFrame)(void *, const wchar_t *, IUnknown **);

// 与 ChatFrameApp 内 IStructMsgInfo、ITXData 和 IGFFrame 的 stdcall 槽位一致。
template <class... Args> HRESULT invoke(void *object, unsigned slot, Args... args) {
    using Method = HRESULT(WINAPI *)(void *, Args...);
    auto table = *static_cast<void ***>(object);
    return reinterpret_cast<Method>(table[slot / 4])(object, args...);
}

std::wstring escaped(const std::wstring &s) {
    std::wstring out;
    for (auto c : s) {
        switch (c) {
        case L'&':
            out += L"&amp;";
            break;
        case L'<':
            out += L"&lt;";
            break;
        case L'>':
            out += L"&gt;";
            break;
        case L'"':
            out += L"&quot;";
            break;
        case L'\'':
            out += L"&apos;";
            break;
        default:
            out += c;
            break;
        }
    }
    return out;
}

// 仅生成展示字段。不给 QQ 的图片下载器传远程地址，封面仍由已有缓存处理。
// 临时 xmlInfo 不含可用于发送的 bufXml，也不传递来自消息的操作指令。
Object makeInfo(const Share &s) {
    auto xml =
        utf8(L"<msg serviceID=\"1\" templateID=\"123\" action=\"web\" flag=\"1\" url=\"" +
             escaped(s.target) + L"\"><item layout=\"2\"><picture/><title>" + escaped(s.title) +
             L"</title><summary>" + escaped(s.description) + L"</summary></item><source name=\"" +
             escaped(s.source.empty() ? s.host : s.source) + L"\"/></msg>");
    if (xml.empty())
        return {};
    void *str = nullptr;
    Object info;
    construct(&str, xml.data(), xml.size());
    auto hr = parse(&str, info.GetAddressOf());
    releaseString(&str);
    return SUCCEEDED(hr) ? info : Object{};
}

// StructMsg 从 pInfoData.xmlData.xmlInfo 读取布局。创建独立的数据树，
// 避免给原 Ark 消息或其右键菜单写入 bIsStructMsg、xmlData 等字段。
Object presentation(Frame frame, const Share &s) {
    Object data, info, xml;
    auto node = makeInfo(s);
    if (!node || !createData(data.GetAddressOf()) || !data || !createData(info.GetAddressOf()) ||
        !info || !createData(xml.GetAddressOf()) || !xml)
        return {};

    auto guid = reinterpret_cast<const GUID *>(module + 0x1dd874);
    if (FAILED(invoke(xml.Get(), 0x158, "xmlInfo", guid, node.Get())) ||
        FAILED(invoke(xml.Get(), 0x118, "dwServiceID", 1)) ||
        FAILED(invoke(xml.Get(), 0xf0, "bShowOpePanel", TRUE)) ||
        FAILED(invoke(info.Get(), 0x170, "xmlData", xml.Get())) ||
        FAILED(invoke(data.Get(), 0x170, "pInfoData", info.Get())) ||
        FAILED(invoke(data.Get(), 0xf0, "bIsStructMsg", TRUE)))
        return {};
    for (auto key : {"nChatFrameType", "dwChatFrameID", "dwSenderUin", "nAIOFrameType", "u64MsgUID",
                     "nMaxWidth", "nSource", "bMergeForward", "bLeaveMessage"})
        copyField(frame[0x2c / 4], data.Get(), key, key);
    return data;
}

Object child(const Object &parent, const wchar_t *name) {
    Object result;
    if (parent)
        findFrame(parent.Get(), name, result.GetAddressOf());
    return result;
}

bool sizeOf(void *frame, SIZE &size) {
    return SUCCEEDED(invoke(frame, 0x1f0, &size)) && size.cx > 0 && size.cy > 0;
}
} // namespace

bool bindStructShare(HMODULE chat) {
    module = reinterpret_cast<BYTE *>(chat);
    auto app = GetModuleHandleW(L"AppUtil.dll");
    auto common = GetModuleHandleW(L"Common.dll");
    if (!app || !common || memcmp(module + 0xc8388, "\x55\x8b\xec\x51\x83\x65\xfc\x00", 8) ||
        memcmp(module + 0x2177a, "\x55\x8b\xec\x51\x8b\x4d\x08", 7))
        return false;

    createFrame = reinterpret_cast<decltype(createFrame)>(module + 0xc8388);
    findFrame = reinterpret_cast<decltype(findFrame)>(module + 0x2177a);
    createData = reinterpret_cast<decltype(createData)>(
        GetProcAddress(common, "?CreateTXData@Data@Util@@YAHPAPAUITXData@@@Z"));
    copyField = reinterpret_cast<decltype(copyField)>(GetProcAddress(
        common, "?CopyTXDataField@Data@Util@@YAHPAUITXDataRead@@PAUITXData@@PBD2@Z"));
    construct =
        reinterpret_cast<decltype(construct)>(GetProcAddress(common, "??0CTXStringA@@QAE@PBDH@Z"));
    releaseString =
        reinterpret_cast<decltype(releaseString)>(GetProcAddress(common, "??1CTXStringA@@QAE@XZ"));
    parse = reinterpret_cast<decltype(parse)>(GetProcAddress(
        app, "?Convert2StructMsg@StructMsg@Util@@YAJAAVCTXStringA@@PAPAUIStructMsgInfo@@@Z"));
    return createData && copyField && construct && releaseString && parse;
}

// 与原生 Ark 菜单共用收藏资格检查和处理器。它读取原帧的 iMsgPack。
static bool canCollect(Frame frame) {
    return reinterpret_cast<int(__thiscall *)(Frame)>(module + 0xda88)(frame) != 0;
}

void collectOriginal(Frame frame) {
    reinterpret_cast<void(__thiscall *)(Frame, void *)>(module + 0xdaa6)(frame, nullptr);
}

bool StructShare::create(Frame frame, const Share &s) {
    if (!frame[0x2c / 4] || !frame[0x78 / 4] || s.target.empty())
        return false;
    auto data = presentation(frame, s);
    auto host = frame[0x34 / 4];
    if (!data || !sizeOf(host, original) || !createFrame(root.GetAddressOf(), nullptr) || !root ||
        !reinterpret_cast<Frame>(root.Get())[2])
        return false;
    // 与原生结构化消息相同的初始化调用。QQ 保留 data 并在 UI 线程依次
    // 加载 RichObj、按 item.layout 加载正文、装配操作栏并完成二次排版。
    attached = SUCCEEDED(invoke(root.Get(), 0x1c, host, data.Get()));
    return attached;
}

bool StructShare::show(Frame frame) {
    if (!attached)
        return false;
    auto layout = child(root, L"TemplateShowLayout2");
    auto footer = child(root, L"TemplateShow_OpePanel");
    auto stack = child(root, L"RichObjStackPanel");
    body = child(layout, L"ClickPanel");
    bar = child(footer, L"ClickPanel");
    picture = child(layout, L"picture");
    open = child(footer, L"_DetailOpe_View");
    logo = child(footer, L"SourceLogo");
    if (!stack || !body || !bar || !open || !child(layout, L"title"))
        return false;

    // 0x15C 设置隐藏状态。原版转发使用临时 XML，不能让它代替原始 Ark。
    auto forward = child(footer, L"_DetailOpe_Forwarding");
    if (forward)
        invoke(forward.Get(), 0x15c, TRUE);
    collect = child(footer, L"_DetailOpe_Collect");
    if (collect) {
        bool supported = canCollect(frame);
        invoke(collect.Get(), 0x15c, supported ? FALSE : TRUE);
        if (!supported)
            collect.Reset();
    }
    invoke(open.Get(), 0x15c, FALSE);
    if (picture)
        invoke(picture.Get(), 0x15c, FALSE);
    invoke(root.Get(), 0x130);
    SIZE extent{};
    if (!sizeOf(stack.Get(), extent))
        return false;
    // 获取和设置均通过 GF 逻辑尺寸，避免用现场 DPI 下的固定像素强行拉伸。
    auto host = frame[0x34 / 4];
    if (FAILED(invoke(host, 0x1f4, extent.cx, extent.cy)))
        return false;
    invoke(frame[0x78 / 4], 0x15c, TRUE);
    visible = true;
    invoke(host, 0x130);
    invoke(host, 0xc4, nullptr);
    return true;
}

bool StructShare::showIcon() {
    auto image = icon.lock();
    if (!visible || !logo || !image || !image->done.load() || image->pixels.empty())
        return false;
    invoke(logo.Get(), 0x15c, FALSE);
    invoke(root.Get(), 0x130);
    return true;
}

void StructShare::hide(Frame frame) {
    if (attached) {
        attached = false;
        invoke(root.Get(), 0x15c, TRUE);
        // 与 QQ 移除加载提示相同，解除父子关系，避免重查时残留旧卡片。
        invoke(frame[0x34 / 4], 0xd4, root.Get());
    }
    if (visible) {
        visible = false;
        invoke(frame[0x78 / 4], 0x15c, FALSE);
        invoke(frame[0x34 / 4], 0x1f4, original.cx, original.cy);
    }
}
} // namespace ark
