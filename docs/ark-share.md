# 旧版 QQ 的 Ark 图文分享兼容

适用于 Windows 传统 QQ 9.7.23.29400 x86。依据[分享卡片现场调查](research/2026-12-24/ark-share.md)。

## 显示和交互

仅在 Ark 应用查询返回 SDK 版本过低（结果码 6）时读取分享数据。不按应用名、来源、站点或提示文字识别。正常加载的 Ark、已有 StructMsg、其他错误和普通图文消息沿用 QQ 原有行为。

- 有网页目标的分享优先使用[传统 QQ 的原生模板](research/2026-12-24/ark-share.md#对照传统-qq-的原生网页分享)。正文使用 `TemplateShowLayout2`，左侧为图片，右侧为标题和多行摘要。来源与操作使用 `TemplateShow_OpePanel`，缺来源名称时以目标主机名代替。按控件实际测量尺寸调整宿主。
- 原生模板就绪前、原生入口不可用或控件装配失败时，保留原高度的自绘卡片。自绘时标题优先，空间不足时略去摘要。无图时文字使用整行宽度。无有效网页地址的新闻分享仍可阅读。
- 点击正文或“打开”复用[网页直开逻辑](chat-links.md)，按原样交给默认浏览器，避免父控件重复打开。只有 QQ 原生 Ark 菜单支持收藏原消息时才显示“收藏”，点击交给原 Ark 帧。未找到能从 StructMsg 转发原 Ark 消息的可靠入口，兼容卡片隐藏转发按钮。
- 临时展示对象不持久化，不修改历史消息。原 Ark 查询回调仍负责注册原消息事件，不把临时展示对象用于右键菜单或发送。

## 数据和封面

从同一帧的 ITXMsgArkApp 读取 view、prompt 和 meta。用 QQ 随附的 json-c 解析与 view 同名的对象，缺失时查找 meta.news。只从同一对象读取 title、desc、tag、preview、tagIcon 和 jumpUrl。缺标题时尝试 prompt。不跨对象拼接标题和网址，不递归猜测链接。除 news 外的视图需要有效网页目标。无法识别或缺少可读标题时保留原提示。

[StructMsg 适配](../src/struct_share.cpp)只生成固定的网页分享结构，始终转义文本和属性。AppUtil 的 Convert2StructMsg 将 XML 解析为 IStructMsgInfo，存入独立的 `pInfoData.xmlData.xmlInfo`。从原帧复制必要的会话和布局字段，不传递可供转发的 bufXml、其他操作指令或远程图片地址。

- 封面和来源图标按完整网址读取 WinINet 缓存，不扫描 QQ 私有目录，不把消息字段当文件路径。只有 `qq.ugcimg.cn`、`pic.ugcimg.cn` 和 `*.qpic.cn` 的 HTTPS 地址允许在缓存缺失或损坏时直连取图。不跟随跳转，不发送 Cookie 或自动认证信息，不访问目标网页抓图。
- 同一 UI 线程合并相同网址的在途请求，最多缓存 48 张。后台至多并行处理两张，每张限制 4 MiB、解码前检查不超过 16 兆像素。WIC 取首帧并居中裁切为 192×192。卡片只弱引用缓存，后台任务没有窗口或控件指针。
- 等图期间使用 UI 定时器检查完成状态，重新核对消息和控件，刷新匹配的卡片。原生图片位在无图时保留 QQ 的处理，图标就绪时才显示。缩放后在离屏位图补齐不透明度。

## 接入和验证

代理在图片模块加载后继续等候 ChatFrameApp.dll 和 jsonc.dll。卡片基础入口与原生模板扩展分组安装。下表位置为 x86 模块 RVA。

| 入口 | 用途 |
| --- | --- |
| ChatFrameApp+F7BA、+D794 | 原查询回调完成后创建临时卡片。重新查询或销毁时解除关联 |
| ChatFrameApp+C8388、+DF4C7 | 用原生工厂创建 StructMsg 帧，初始化到原 ArkAppControl 内 |
| ChatFrameApp+E17DB、+E0341 | QQ 先按布局号加载模板。第二次回调后检查正文、标题和操作栏，读取 RichObjStackPanel 的逻辑尺寸。失败则移除不完整的帧 |
| GF+168130 | 原生路径只接管封面和来源图标的像素，自绘回退路径绘制整个 ArkAppControl |
| ChatFrameApp+D4B24、+FDD1 | 处理匹配的 ClickPanel 单击和外层 Ark 单击。收藏资格及处理沿用 +DA88 和 +DAA6 |

按[隔离回放步骤](research/README.md#回放聊天链接原生图片控件和嵌入帧绘制)运行测试。[原生回放](../tests/struct_share.h)用 QQ 原版解析器、帧和布局回调，模拟登录窗口服务与模板控件，检查尺寸、按钮和回退。浏览器与收藏入口均已截停。验证范围及现场对照见[调查记录](research/2026-12-24/ark-share.md#原生模板接入)。
