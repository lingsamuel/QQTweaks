# 透明图片粘贴到传统 QQ 后变成黑底

2026-12-24，Windows 11，传统 QQ 9.7.23.29400 x86，ClipboardManager 0.2.2。用户确认 Firefox 复制同一张透明图后，Telegram 预览已恢复正常，QQ 在聊天输入框中就显示黑底。本文记录修复前的行为，后续实现及验证见[透明 PNG 粘贴](../../image-fixes.md#透明-png-粘贴)。

**QQ 保存粘贴临时图时把 32 位位图复制到了 24 位表面。** 交给输入框的 PNG 已经没有 Alpha。仅修复剪贴板位图或调整预览背景都无法保住这一步丢掉的透明度。

## 从同一次复制到输入框

在 Firefox 对[测试图片](https://storage.ghost.io/c/eb/aa/ebaa2665-01a8-4415-8825-69d1f0e8fd19/content/images/2025/05/works-on-my-machine-v2-2025-jon-galloway-2-1.png)使用「复制图像」。在 32 位独立进程中用 `OleGetClipboard` 只读取得数据对象，期间检查剪贴板序列号没有变化。以本次复制提供的 PNG 为基准，图像为 400×399，含 49,486 个全透明、26,850 个半透明和 83,264 个不透明像素。

| 阶段 | 本次实测 |
| --- | --- |
| 注册格式 `PNG` 与修复后的 `CF_DIBV5` | 32 位 DIBV5 与 PNG 解码后的 RGBA 逐像素相同 |
| `CF_BITMAP` | 对返回的 HBITMAP 用 `GetBitmapBits` 读取，638,400 字节的 BGRA 与 DIBV5 像素区完全相同 |
| `CF_DIB` | 24 位，RGB 与 PNG 按 Alpha 预乘后的结果一致。与直接去掉 Alpha 的结果有 20,978 个像素不同 |
| 日用 QQ 的 `WinTemp\RichOle` 临时图 | 四份匹配样本均为 96,449 字节的 RGB PNG。全部 RGB 与剪贴板 PNG 直接去掉 Alpha 一致，49,486 个全透明黑色像素全部变成不透明黑色 |

[Windows 可在几种位图格式之间自动转换](https://learn.microsoft.com/en-us/windows/win32/dataxchg/clipboard-formats#synthesized-clipboard-formats)。这里实际测量了每份数据，不能仅凭格式列表判断位图的来源或透明度。32 位位图的第四个字节也不能一概当成可信 Alpha。

## 原生回放与反例

复用 [GIF 粘贴回放](../../../tools/Test-QQGifPaste.ps1) 的分派器、编辑器回调和隔离临时目录。以下为本次研究中扩展的实验，常规 GIF 脚本不读取系统剪贴板。

1. 将上述 PNG、DIBV5、DIB 及用 `CreateDIBSection` 还原的 32 位 HBITMAP 放入同一个 `SHCreateDataObject`。另对只含位图的对象调用 QQ 的 `AFUtil!_GetDataGlobleData`，读回的位图仍与输入的 638,400 字节逐字节相同。
2. 执行原生 `QueryAcceptData`，在编辑器的 `AddPicture` 回调记录路径。提供全部四种格式、只提供 HBITMAP 或同时提供 PNG 文件路径与 HBITMAP，均得到与日用 QQ 四份样本完全相同的临时 PNG。原版和修复前的 QQTweaks 代理结果一致。保留 PNG、DIBV5 和 DIB，去掉 HBITMAP，得到 20,774 字节的 JPEG。
3. 分别把粘贴临时图和剪贴板 PNG 放在隔离目录内，通过 QQ Unicode 富文本中的本地文件路径交给分派器。两次均收到一次原路径插图调用。用 [原生纹理读取方法](../../../tests/image-probe.cpp) 对这两个文件执行 `GF::CreateTextureFromFile` 和 `xGraphic32!LockTextureBitsEx`。前者每行 1,200 字节，后者每行 1,600 字节，后者的全部 159,600 个像素与剪贴板 PNG 的 RGBA 一致。

未跟踪登录实例当时的调用栈。现场文件、格式对照和原生回放相互吻合。纹理实验验证了 QQ 加载透明 PNG 的能力，未覆盖真实窗口合成、发送时的转码或接收端。

## 丢失透明度的位置

以下为 [AFCtrl.dll 基线](../2026-12-19/modules.sha256)的 RVA。

- 图片处理器 `0x16683E` 在 `0x166D66` 取 `CF_BITMAP`，失败才到 `0x16724D` 取 `CF_DIB`。前者在 `0x166EE5` 调用保存函数 `0x16772E`。
- 保存函数在 `0x1678AD` 至 `0x1678B4` 固定设置 `biBitCount = 24`，在 `0x1678D7` 调用 `CreateDIBSection`，在 `0x1679A8` 用 `BitBlt(SRCCOPY)` 复制。目标只容纳 RGB，原来全透明像素的 RGB 正好为黑色。
- 写入成功后，`0x1671E0` 调用编辑器的 `AddPicture`（虚表 `+0x568`）。此时传入的已是没有透明度的 `UserSysWinTemp:RichOle\` 临时文件。

## 建议的修复范围

复用 QQTweaks [现有图片粘贴入口和路径插图操作](../../gif-input.md)。普通图片粘贴时，从本次传入的 `IDataObject` 获取注册格式 `PNG`。确认图片可解码、有实际透明像素且与位图对应后，将透明 PNG 保存在 QQ 的图片临时目录，按路径插入一次，跳过 24 位转换。保留原生发送检查，不改系统剪贴板。

QQ 私有消息、截图、文件列表、云文件和拖放沿用原流程。没有可信透明 PNG、数据不匹配或准备文件失败时，交回原处理器。不要按黑色抠图，也不要把所有 32 位位图都解释成有透明度。验收时应分别比较插入文件的像素、真实输入框显示和接收端文件。
