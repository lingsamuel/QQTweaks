#include "images.h"
#include <cwchar>

namespace {
BYTE *control;
int (*fileExists)(const wchar_t *);
void *(__thiscall *makeString)(void *, const wchar_t *);
void(__thiscall *freeString)(void *);
void *(*createBitmap)(void **, bool, bool);
void (*deleteBitmap)(void *);

// 用与 QQ 相同的虚拟文件系统和像素解码器做替换前检查。
// 仅查文件存在或读出尺寸无法发现写入尚未完成的图片。
bool decodes(const wchar_t *path) {
    void *name;
    makeString(&name, path);
    void *bitmap = createBitmap(&name, false, false);
    freeString(&name);
    if (!bitmap)
        return false;
    deleteBitmap(bitmap);
    return true;
}

// 只识别 QQ 在同名大图后缀前插入 _tmb 的关系。不同名称不推测质量。
bool isThumbnailOf(const wchar_t *candidate, const wchar_t *current) {
    auto dot = wcsrchr(current, L'.');
    if (!dot)
        return false;
    size_t n = dot - current;
    return !_wcsnicmp(candidate, current, n) && !_wcsnicmp(candidate + n, L"_tmb", 4) &&
           !_wcsicmp(candidate + n + 4, dot);
}
} // namespace

extern "C" {
void richGuard();
void msgGuard();
void requestGuard();
void receiveGuard();
void *richGuardOriginal, *richGuardCleanup, *msgGuardOriginal, *msgGuardCleanup;
void *requestGuardOriginal, *requestGuardCleanup, *receiveGuardOriginal, *receiveGuardCleanup;

// 两套容器及图片自身的失败处理共用此判断。控件可能在换成系统提示图后
// 仍保留可用标志，且提示图本身也有非零尺寸。
const wchar_t *previewPath(void **picture) {
    if (!picture || static_cast<void **>(picture[0])[4] != control + 0x1724de)
        return nullptr;
    const auto fields = reinterpret_cast<const BYTE *>(picture);
    if (*reinterpret_cast<const int *>(fields + 0xd4) != 1 ||
        !*reinterpret_cast<const int *>(fields + 0x100) ||
        *reinterpret_cast<const int *>(fields + 0x114) <= 0 ||
        *reinterpret_cast<const int *>(fields + 0x118) <= 0)
        return nullptr;
    auto current = static_cast<const wchar_t *>(picture[0x94 / 4]);
    if (!current || !*current || !_wcsnicmp(current, L"sysres:", 7))
        return nullptr;
    return current;
}

int keepPreview(const wchar_t *failure, void **picture, const GUID *guid, const wchar_t *candidate,
                int exists) {
    auto current = previewPath(picture);
    if (!current)
        return 0;
    GUID displayed;
    memcpy(&displayed, picture + 0xa8 / 4, sizeof(displayed));
    if (displayed == GUID_NULL || !guid || *guid == GUID_NULL)
        return 0;
    if (displayed != *guid || !exists || !candidate || !*candidate)
        return 1;
    // 错误资源本身也可能是能完整解码的 PNG。以本次事件指定的资源为准。
    if (failure && !_wcsicmp(candidate, failure))
        return 1;
    // 若原文件已经移走，仍需允许可读的缩略图恢复点击路径。
    if (isThumbnailOf(candidate, current) && fileExists(current))
        return 1;
    return !decodes(candidate);
}
}

// 两套容器在 GUID 查找及缩略图回查后判断。图片自身的两处失败分支
// 在更新重试状态后、构造 GroupPicGet.png 路径之前判断。
bool prepareReplacement(HMODULE af) {
    control = reinterpret_cast<BYTE *>(af);
    auto common = GetModuleHandleW(L"Common.dll");
    fileExists =
        reinterpret_cast<decltype(fileExists)>(GetProcAddress(common, "?IsFileExist@FS@@YAHPB_W@Z"));
    makeString =
        reinterpret_cast<decltype(makeString)>(GetProcAddress(common, "??0CTXStringW@@QAE@PB_W@Z"));
    freeString = reinterpret_cast<decltype(freeString)>(GetProcAddress(common, "??1CTXStringW@@QAE@XZ"));
    createBitmap = reinterpret_cast<decltype(createBitmap)>(
        GetProcAddress(GetModuleHandleW(L"GF.dll"),
                       "?CreateBitmapFromFile@GF@Util@@YAPAUHGBITMAP__@@ABVCTXStringW@@_N1@Z"));
    deleteBitmap = reinterpret_cast<decltype(deleteBitmap)>(
        GetProcAddress(GetModuleHandleW(L"xGraphic32.dll"), "DeleteBitmap"));
    BYTE *rich = control + 0x11fda1;
    BYTE *msg = control + 0x6e4f2;
    BYTE *request = control + 0x1779e8;
    BYTE *receive = control + 0x177fee;
    auto placeholder = control + 0x2cdaac;
    richGuardCleanup = control + 0x120606;
    msgGuardCleanup = control + 0x6ed54;
    requestGuardCleanup = control + 0x177a43;
    receiveGuardCleanup = control + 0x178052;
    if (!fileExists || !makeString || !freeString || !createBitmap || !deleteBitmap ||
        memcmp(rich - 1, "\x59\x85\xc0\x0f\x84\x17\x05\x00\x00", 9) ||
        memcmp(msg - 1, "\x59\x85\xc0\x0f\x84\xfd\x04\x00\x00", 9) ||
        memcmp(richGuardCleanup, "\x8d\x8d\xc4\xfe\xff\xff", 6) ||
        memcmp(msgGuardCleanup, "\x8d\x8d\x10\xff\xff\xff\xff\xd7", 8) ||
        memcmp(request - 3, "\x8d\x4d\xfc\x68", 4) || memcmp(request + 1, &placeholder, 4) ||
        memcmp(receive - 5, "\x39\x7d\xdc\x74\x64\x68", 6) || memcmp(receive + 1, &placeholder, 4) ||
        memcmp(requestGuardCleanup, "\x8b\x75\xf8\x8b\xc6", 5) ||
        memcmp(receiveGuardCleanup, "\x8d\x4d\xe0\xe8", 4))
        return false;
    return MH_CreateHook(rich, reinterpret_cast<void *>(richGuard), &richGuardOriginal) == MH_OK &&
           MH_CreateHook(msg, reinterpret_cast<void *>(msgGuard), &msgGuardOriginal) == MH_OK &&
           MH_CreateHook(request, reinterpret_cast<void *>(requestGuard), &requestGuardOriginal) == MH_OK &&
           MH_CreateHook(receive, reinterpret_cast<void *>(receiveGuard), &receiveGuardOriginal) == MH_OK;
}
