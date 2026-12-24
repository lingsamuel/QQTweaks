#include "ark_share.h"
#include "images.h"

namespace ark {
namespace {
// ChatFrameApp 已加载的 jsonc.dll，成员由根对象持有。
void *(*parse)(const char *);
int (*release)(void *);
int (*type)(void *);
void *(*member)(void *, const char *);
const char *(*text)(void *);
constexpr int objectType = 4, stringType = 6;

// ITXMsgArkApp 的 getter 返回调用方负责释放的 BSTR。
std::wstring field(void *message, size_t slot) {
    auto methods = *static_cast<void ***>(message);
    using Get = HRESULT(WINAPI *)(void *, BSTR *);
    BSTR value = nullptr;
    std::wstring result;
    if (SUCCEEDED(reinterpret_cast<Get>(methods[slot / 4])(message, &value)) && value)
        result.assign(value, SysStringLen(value));
    SysFreeString(value);
    return result;
}

} // namespace

std::string utf8(const std::wstring &s) {
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), s.size(), nullptr, 0,
                                nullptr, nullptr);
    std::string result(n, 0);
    if (n)
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), s.size(), result.data(), n,
                            nullptr, nullptr);
    return result;
}

namespace {
std::wstring value(void *obj, const char *key) {
    auto node = member(obj, key);
    if (!node || type(node) != stringType)
        return {};
    const char *s = text(node);
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, nullptr, 0);
    if (!n)
        return {};
    std::wstring result(n, 0);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, result.data(), n);
    result.pop_back();
    return result;
}

void singleLine(std::wstring &s) {
    for (auto &ch : s)
        if (ch < L' ' || (ch >= 0x202a && ch <= 0x202e) || (ch >= 0x2066 && ch <= 0x2069))
            ch = L' ';
    s.erase(0, s.find_first_not_of(L' '));
    s.erase(s.find_last_not_of(L' ') + 1);
}
} // namespace

bool bindJson(HMODULE json) {
    parse = reinterpret_cast<decltype(parse)>(GetProcAddress(json, "json_tokener_parse"));
    release = reinterpret_cast<decltype(release)>(GetProcAddress(json, "json_object_put"));
    type = reinterpret_cast<decltype(type)>(GetProcAddress(json, "json_object_get_type"));
    member = reinterpret_cast<decltype(member)>(GetProcAddress(json, "json_object_object_get"));
    text = reinterpret_cast<decltype(text)>(GetProcAddress(json, "json_object_get_string"));
    return parse && release && type && member && text;
}

bool readShare(void *message, Share &s) {
    auto meta = field(message, 0x5c);
    auto view = utf8(field(message, 0x3c));
    // 该版 json-c 只提供以零结尾的字符串，不能让地址在转换时被截短。
    if (meta.empty() || meta.find(L'\0') != meta.npos || meta.find(L"\\u0000") != meta.npos ||
        view.find('\0') != view.npos)
        return false;
    std::unique_ptr<void, decltype(release)> root(parse(utf8(meta).c_str()), release);
    if (!root || type(root.get()) != objectType)
        return false;

    // 只取同一个对象中的内容和目标。非 news 视图需要有明确的网页分享字段。
    auto item = member(root.get(), view.c_str());
    bool news = view == "news";
    if (!item) {
        item = member(root.get(), "news");
        news = true;
    }
    if (!item || type(item) != objectType)
        return false;
    s.target = value(item, "jumpUrl");
    s.host = webLinkHost(s.target);
    if (s.host.empty() || s.target.find(L'\\') != s.target.npos) {
        if (!news)
            return false;
        s.host.clear();
        s.target.clear();
    }
    s.title = value(item, "title");
    singleLine(s.title);
    if (s.title.empty()) {
        s.title = field(message, 0x4c);
        singleLine(s.title);
        if (s.title.empty() || s.title == L"[分享]")
            return false;
    }
    s.description = value(item, "desc");
    s.source = value(item, "tag");
    singleLine(s.description);
    singleLine(s.source);
    s.preview = value(item, "preview");
    if (webLinkHost(s.preview).empty())
        s.preview.clear();
    s.sourceIcon = value(item, "tagIcon");
    if (webLinkHost(s.sourceIcon).empty())
        s.sourceIcon.clear();
    return true;
}
} // namespace ark
