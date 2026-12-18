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
void *richGuardOriginal, *richGuardCleanup, *msgGuardOriginal, *msgGuardCleanup;

// IAFRichPicObj 的实际实现由 getter 确认。仅保护已加载成功、有显示尺寸的
// 本地图片。无图片、待下载提示、已有错误图仍交给 QQ 自己处理。
int keepPreview(const wchar_t *failure, void **picture, const GUID *guid, const wchar_t *candidate,
                int exists) {
    if (!picture || static_cast<void **>(picture[0])[4] != control + 0x1724de)
        return 0;
    const auto fields = reinterpret_cast<const BYTE *>(picture);
    if (*reinterpret_cast<const int *>(fields + 0xd4) != 1 ||
        !*reinterpret_cast<const int *>(fields + 0x100) ||
        *reinterpret_cast<const int *>(fields + 0x114) <= 0 ||
        *reinterpret_cast<const int *>(fields + 0x118) <= 0)
        return 0;
    auto current = static_cast<const wchar_t *>(picture[0x94 / 4]);
    if (!current || !*current)
        return 0;
    GUID displayed;
    memcpy(&displayed, fields + 0xa8, sizeof(displayed));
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

// 在原生 GUID 查找（包括遍历兜底）以及 MsgCtrl 的缩略图查找之后判断。
// 此时尚未修改路径、原图状态或查看目标，跳过更新不需要回滚对象。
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
    richGuardCleanup = control + 0x120606;
    msgGuardCleanup = control + 0x6ed54;
    if (!fileExists || !makeString || !freeString || !createBitmap || !deleteBitmap ||
        memcmp(rich - 1, "\x59\x85\xc0\x0f\x84\x17\x05\x00\x00", 9) ||
        memcmp(msg - 1, "\x59\x85\xc0\x0f\x84\xfd\x04\x00\x00", 9) ||
        memcmp(richGuardCleanup, "\x8d\x8d\xc4\xfe\xff\xff", 6) ||
        memcmp(msgGuardCleanup, "\x8d\x8d\x10\xff\xff\xff\xff\xd7", 8))
        return false;
    return MH_CreateHook(rich, reinterpret_cast<void *>(richGuard), &richGuardOriginal) == MH_OK &&
           MH_CreateHook(msg, reinterpret_cast<void *>(msgGuard), &msgGuardOriginal) == MH_OK;
}
