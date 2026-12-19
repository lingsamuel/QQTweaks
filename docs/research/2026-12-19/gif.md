# 传统 QQ 粘贴 GIF 时如何选择图片来源

本文记录原版行为。2026-12-20 起，QQTweaks 支持[将 GIF 文件直接粘贴或拖入输入框](../../gif-input.md)，不改变仅有位图时的处理。

Windows 11，QQ 9.7.23.29400 x86。[模块指纹](modules.sha256)与同日图片调查一致。用户确认，从 QQ 消息复制 GIF 可以继续发送动画，从资源管理器复制文件进入文件上传，从图片查看器复制画面则变成静态图。

**关键区别是 QQ 在粘贴时还能否拿到原文件。** QQ 的图片插入接口可以接收 GIF 路径。只有位图时，QQ 在调用插入接口之前就已写出单帧图片。这个结果足以解释为什么输入框和发出的图片都不动，无需假设发送时又丢了一次动画。

## 实验

用同一张 16×16 的三帧 GIF 做对照。红、绿、蓝分别持续 100、200、300 ms。位图特意取绿色的第二帧，便于判断 QQ 保存了提供的画面，还是重新打开 GIF 取了首帧。

| 交给 QQ 的数据 | 编辑器收到的结果 |
| --- | --- |
| Windows Shell 为该 GIF 创建的文件对象 | 文件粘贴事件，文件列表第一项等于原路径，未插入行内图片 |
| 合成的 `QQ_Unicode_RichEdit_Format` 含 GIF 路径，同时提供 `CF_BITMAP` | 原 GIF 路径。QQ 动画对象读到 3 帧，间隔为 100、200、300 ms |
| `CF_HDROP` 含一个有效的 GIF 路径，同时提供 `CF_BITMAP` | 同样保留原路径和上述三帧时长 |
| 只有 `CF_BITMAP` | 单帧 PNG，RGB 为 (0, 128, 0) |
| 只有 `CF_DIB` | 单帧 JPEG，RGB 为 (0, 128, 1) |
| 注册名为 `GIF` 的原文件字节、`HTML Format` 图片片段、`CF_BITMAP` 和 `CF_DIB` | 单帧 PNG，RGB 为 (0, 128, 0) |

第一行使用 [Shell 的文件数据对象](https://learn.microsoft.com/en-us/windows/win32/shell/clipboard#cf_hdrop)。其余组合用 [SHCreateDataObject](https://learn.microsoft.com/en-us/windows/win32/api/shlobj_core/nf-shlobj_core-shcreatedataobject) 构造，直接传给 QQ，控制哪些格式可用。最后一行只验证这种组合下的优先级，不代表某个浏览器实际提供了完整 GIF。

在仓库根目录用单独的 32 位 Windows PowerShell 运行[回放脚本](../../../tools/Test-QQGifPaste.ps1)，指定可信的传统 QQ 安装目录。

```sh
/mnt/c/Windows/SysWOW64/WindowsPowerShell/v1.0/powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File 'tools\Test-QQGifPaste.ps1' -BinDir 'D:\Tencent\QQ\Bin'
```

格式注册顺序、粘贴分派、图片转换、文件事件构造和 GIF 帧时长读取由 QQ 原库执行。测试进程模拟编辑器接收回调，将 QQ 临时目录映射到项目下，检查插入路径及落盘图片。脚本不读写系统剪贴板，也不需要登录 QQ。没有采集真实聊天内容、验证登录窗口绘制或发送消息。

## 分支与依据

以下均为本机模块的 RVA。除另行标注外，地址属于 `AFCtrl.dll`。

1. **分派。** `0x15F15D` 依次注册 QQ 消息、Unicode 富文本、旧富文本、位图、云文件、文件列表、HTML 和文本处理器。`0x15E6F5` 顺序调用，在某个处理器返回成功后停止。因此同时有 HTML 和位图时，后者有机会先完成插入。
2. **从消息复制。** `0x164E89` 附近把图片路径写入 `EditElement` 的 `filepath` 属性。`0x16542C` 读取 Unicode 格式，解析时在 `0x1658E1` 读取路径，检查文件后可在 `0x166297` 调用编辑器的 `+0x568` 插入接口。QQ 还支持更早处理的 `QQ_Msg_RichEdit_Format`。实验确认了保留动画的一条路径，未确定用户复制的具体消息命中了哪一种私有格式。
3. **位图和文件同时存在。** `0x16683E` 的入口要求有 `CF_BITMAP` 或 `CF_DIB`，随后在 `0x1669DD` 请求文件列表。单个可读的 .gif 走原路径插入（`0x166CEB`）。只有文件列表时，该处理器直接退出，由 `0x160F56` 构造 `arFiles` 并发出 `0x3EA` 事件。两种情况下都有原文件，但编辑器收到的对象不同。
4. **只拿到画面。** `0x166D66` 优先取位图，`0x166EE5` 调用 PNG 保存例程。位图取不到时，`0x16724D` 再取 DIB，`0x1673AB` 通过 `AFUtil.dll` 的 `SaveImage` 写 JPEG。两条路径都把 `UserSysWinTemp:RichOle\` 下的新图片交给编辑器。实验中两张图均为绿色。
5. **读取动画。** `0x17B5CA` 的图片加载例程识别 GIF 后在 `0x17B60D` 调用 `CxImageHelper::LoadGif`。回放使用该对象逐帧切换并读取延时。仅凭图片宽高或扩展名无法证明保留了动画。

## 对实际操作的影响

本机 .gif 默认关联 IrfanView 4.54 x64。其[复制说明](https://www.irfanview.net/help/guida/hlp_copy.htm)和本机程序的处理逻辑一致。在 `i_view64.exe` 的 `0x64628` 和 `0x64661` 两个分支中，剪贴板格式都设为 8（`CF_DIB`），随后在 `0x6467D` 调用 `SetClipboardData`。[Windows 可以从 DIB 自动提供位图](https://learn.microsoft.com/en-us/windows/win32/dataxchg/clipboard-formats#synthesized-clipboard-formats)，所以实际落盘也可能是 PNG。两者都无法从单帧还原原动画。默认关联不能证明当次使用的查看器。

想把本地 GIF 作为行内动图发送，建议优先试 QQ 的“发送图片”按钮选择原文件。`AppFramework.dll` 的 `CTXSendPicBtn` 在 `0x8191F` 检查图片类型，通过大小、尺寸等检查后，在 `0x81AD4` 起组装原路径并在 `0x81BD7` 调用同一插入接口。这是静态代码依据，尚未验证接收端。若只有查看器复制出的位图，改动 QQ 的编码格式也无法恢复其余帧。若要改善粘贴体验，可在复制端同时保留原文件路径和位图，先保持现有纯文件上传行为。
