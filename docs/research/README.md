# QQTweaks 技术报告

本报告记录 Windows 传统 QQ 9.7.23.29400（x86）的故障调查、修复效果和复现实验。功能介绍和安装步骤见 [QQTweaks 首页](../../README.md)。

## 当前结论

| 问题 | 已确认 | 仍待验证 |
| --- | --- | --- |
| [分享卡片提示 QQ 版本不支持](2026-12-24/ark-share.md) | [兼容显示](../ark-share.md)优先装配 StructMsg，失败回退到自绘。隔离回放验证了 QQ 模板选择、图片位像素、操作分派和回退 | 登录窗口中完整卡片的排版、实际点击、菜单及收藏结果 |
| [聊天链接在浏览器中先经过中转页](2026-12-24/chat-links.md) | [直开链接](../chat-links.md)在 QQ 提交点击检查前将原网址交给系统。隔离回放验证普通点击、提示控件和打开失败不回退 | 登录实例中的实际点击、网络请求和系统默认浏览器启动 |
| [粘贴透明图片后输入框变黑底](2026-12-24/png-paste.md) | QQ 保存临时图时降为 24 位。[修复后](../image-fixes.md#透明-png-粘贴)优先插入与位图对应的透明 PNG，隔离回放中原图字节和绘图纹理的 RGBA 均完整保留 | 登录窗口的实际显示和发送后的接收端图片 |
| [GIF 文件粘贴与拖入](../gif-input.md) | 将一个或多个 GIF 文件直接插入聊天输入框，等待用户发送。混合文件整批沿用 QQ 上传。[只有位图](2026-12-19/gif.md)时仍无法还原动画 | 登录窗口的拖放命中、可见动画和接收端文件 |
| [已收到的 GIF 在正文和大图中都不动](2026-12-20/gif-display.md) | 两条消息误用单帧缩略图，同目录的 GIF 分别有 20 帧和 99 帧。[修复后](../image-fixes.md#缓存中的动图)隔离回放的正文与点击入口都指向匹配的多帧文件 | 日用 QQ 重新加载这两条消息后的可见动画与大图播放 |
| 个别图片空白 | 原版聊天控件对静态 WebP 返回成功但布局为 0×0。兼容 DLL 已在隔离进程恢复尺寸、位图与纹理像素，并通过查看格式检查 | 登录实例中的可见预览、实际点击与重启前后路径 |
| 多图消息先能预览，随后逐张变成占位符 | [两图现场](../image-fixes.md#图片控件直接写入占位符)确认旧版保护已接入，第二张仍被换成系统图。新增保护覆盖图片控件自身的请求和回调失败，隔离回放保留预览和点击目标，[六图案例](2026-12-19/README.md#原消息显示失败图标)回归通过 | 当次失败来源、新版在登录实例中的自动更新和实际点击 |
| 嵌套记录滚动卡顿 | [深层实测](2026-12-19/scroll/deep.md)发现内置边框使首版回退到整图。修订[可见区域绘制](../scroll-fix.md)后，隔离回放的单轮外层像素区从 188.55 降至 10.24 MiB，保留惯性和动画 | 修订版日用窗口的实际滚动、选择、动态图片及不同 DPI 下的表现 |
| 截图全黑 | 一条截图路径在 `BitBlt` 失败后仍返回成功 | 当时失败的具体环节，以及与记录窗口空白是否同因 |

[2026-12-19 调查记录](2026-12-19/README.md)包括环境、测量数据、模块定位、反例和后续验证方案。截图全黑目前只做了调查，尚未提供修复。

## 从源码构建

在 WSL 中准备 GNU Make、MinGW-w64 i686 和 MinHook v1.3.4 源码。从仓库根目录运行以下命令，将 `/path/to/minhook-v1.3.4` 换成实际的源码目录。若 MinHook 已放在默认位置 `~/RefProjects/minhook-v1.3.4`，直接运行 `make` 即可。

```sh
make MINHOOK=/path/to/minhook-v1.3.4
```

构建不会自动安装。日常使用只需 `build/version.dll`。[图文分享](../ark-share.md)、[直开链接](../chat-links.md)、[图片兼容修复](../image-fixes.md)与[滚动优化](../scroll-fix.md)也包含在供测试宿主显式加载的 `build/QQTweaks.dll` 中。`build/image-probe.exe` 用于回放原生控件。

## 复现实验

完成构建后，从仓库根目录运行。以下命令适用于 WSL 调用 Windows PowerShell 的环境。Windows 会把本机 WSL 共享目录识别为远程路径，示例中的执行策略仅对本次启动的进程生效。脚本在受信任的本地路径运行时可省略该参数。

### 回放透明 PNG 粘贴及 GIF 粘贴和拖放

使用 32 位 Windows PowerShell。不带开关验证原版，`-WithFix` 验证显式加载的 `QQTweaks.dll`，`-WithProxy` 验证自动接入的 `version.dll`。每次使用独立进程，测试不读写系统剪贴板。

```sh
/mnt/c/Windows/SysWOW64/WindowsPowerShell/v1.0/powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File 'tools\Test-QQGifPaste.ps1' -BinDir 'D:\Tencent\QQ\Bin' -WithProxy
```

### 回放聊天链接、原生图片控件和嵌入帧绘制

第一条命令验证原版。第二条加入 `-WithFix`，仅在测试进程内调用 `QQTweaks.dll` 的 `InitializeImages`。第三条隔离验证 `version.dll` 代理的导出转发、进程门控与分阶段自动接入。

```sh
/mnt/c/Windows/SysWOW64/WindowsPowerShell/v1.0/powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File 'tools\Test-QQImageControls.ps1' -BinDir 'D:\Tencent\QQ\Bin'
/mnt/c/Windows/SysWOW64/WindowsPowerShell/v1.0/powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File 'tools\Test-QQImageControls.ps1' -BinDir 'D:\Tencent\QQ\Bin' -WithFix
/mnt/c/Windows/SysWOW64/WindowsPowerShell/v1.0/powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File 'tools\Test-QQVersionProxy.ps1' -BinDir 'D:\Tencent\QQ\Bin'
```

脚本核对 AFCtrl 指纹，在仓库内生成合成样本，检查运行前后文件名及内容一致。无开关时断言原始行为，带开关与代理验证时检查 Ark 分享卡片的绘制和封面策略、链接目标和打开次数、图片修复、GIF 路径与帧数、实际子画布大小、布局和像素。宿主模拟会话和窗口服务，拦截封面请求、系统打开和 QQ 后续分发，不启动 QQ 或浏览器。若测试进程启用了 `PreferSystem32Images` 且短名选中系统库，测试会报告这一限制，再按完整路径验证代理本身。

### 查看进程资源

使用 64 位 PowerShell 7。脚本对每个正在运行的传统 QQ 进程输出一行数据，不操作窗口。没有运行中的 QQ 时无输出。

```sh
pwsh.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File 'tools\Measure-QQResources.ps1'
```

`FreeMiB` 是空闲虚拟地址总量，`LargestFreeMiB` 是按 64 KiB 对齐后最大的连续空闲块。两者都不能直接代表可用物理内存。若再次黑屏，优先在重启前采样，并记下故障时间及另一个实例是否正常。

### 对照图片解码结果

使用单独的 32 位 Windows PowerShell 进程，将 `-BinDir` 指向可信的传统 QQ 安装目录。实验依赖 Windows WebP 解码器，使用内置合成样本，无需登录或启动 QQ。

```sh
/mnt/c/Windows/SysWOW64/WindowsPowerShell/v1.0/powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File 'tools\Test-QQImageDecode.ps1' -BinDir 'D:\Tencent\QQ\Bin'
```

脚本通过 QQ 的非公开原生接口测试格式识别和像素解码。其调用约定及结构布局只在[本次样本](2026-12-19/modules.sha256)上验证过。更换模块版本后应先核对接口，错误的布局可能导致测试进程退出。

对比 `ArkInfo`（图片信息）、`XImageValid`（字节解码）和 `XImageFromFile`（按路径加载）。当前版本对 WebP 三项均返回 `False`，对 JPEG、PNG 均返回 `True`。`png-as-jpg` 与 `png` 共用相同字节，只改变文件扩展名，预期均识别为 PNG 并解码为 16×16。

## 研究数据

仅提交脱敏测量和可再生样本。临时数据放在 `.tmp/`。不提交 QQ 程序文件、聊天内容、账号目录、原始截图或进程转储。
