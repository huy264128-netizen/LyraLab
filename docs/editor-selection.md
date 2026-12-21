# LyraLab 文本与 Office 编辑器选型调研

2026-12-21 · 选型记录。当前采用[内嵌 ONLYOFFICE Web 编辑器和 C++ 离线桥](onlyoffice-desktop-bridge.md)。下文保留其他方案的调研对比，实际运行方式见[构建文档](build.md#内嵌-onlyoffice)。

## 按用户任务选型

| 要完成的任务 | 首选方案 | 代价和边界 |
| --- | --- | --- |
| 写提示词、TXT、Markdown，审阅 Agent 修改 | [QPlainTextEdit](https://doc.qt.io/qt-6/qplaintextedit.html) 编辑源码，复用现有 Markdown 渲染 | 可直接做选区、差异、撤销。没有 Word 分页排版 |
| 离线使用完整的文档、表格、演示和 PDF 工具，接受独立窗口 | [ONLYOFFICE Desktop Editors](https://helpcenter.onlyoffice.com/desktop/getting-started) + 可选插件 | 最容易沿用上游安装包。跨进程保存和交互要单独设计 |
| 在 LyraLab 标签页里编辑 Office 文件，需要协作或可部署服务 | [ONLYOFFICE Docs API](https://api.onlyoffice.com/docs/docs-api/usage-api/doceditor) | 能嵌入编辑界面，需要 Document Server 和存储回调。桌面版专属功能需逐项核对[版本差异](https://helpcenter.onlyoffice.com/desktop/desktop-faq) |
| 只要 DOCX，必须离线内嵌，Agent 直接改文档 | 优先与 [SuperDoc](https://github.com/superdoc/docx-editor) 做同一组文件的对照试验 | 浏览器内运行，有文档操作 API。缺少整套 Office，需验证分页、修订和[引擎许可](https://github.com/superdoc/docx-editor/issues/3927) |
| 必须离线内嵌完整 Office，不能运行文档服务 | 已采用[官方桌面资源与原生 x2t](onlyoffice-desktop-bridge.md) | Linux 已验证 DOCX、XLSX、PPTX 和普通 PDF 的编辑、连续保存和重开。需要维护宿主接口，其他平台仍需验证 |

LyraLab 目前使用第五行方案，页面内直接编辑，未提供外部启动器回退。后续需要协作时可评估第三行。若能在本机完整部署 Docs 和存储服务，断开互联网也可以工作，但要承担本机服务的启动、存储、升级和资源成本。

另一个候选是 [LibreOfficeKit](https://docs.libreoffice.org/libreofficekit.html)。它适合已有 LibreOffice 依赖、重视 ODF 或愿意自己做界面的项目。分块渲染和编辑涉及不稳定 API，宿主要负责视图、输入及工具栏。若已有 WOPI 存储可评估 [Collabora Online](https://www.collaboraonline.com/code/)，本项目目前没有这项基础设施。没有用真实文件做保真度排名。

## 为什么不直接链接桌面版

本机 Linux 的 `onlyoffice-bin 10.0.0-1` 安装大小约 1,039 MiB。通过 `pacman -Qi`、`readelf -d` 和 `nm -DC` 核对发现，`libqtascdocumentscore.so` 确有 `QCefView`、`QAscApplicationManager`，同时依赖 Qt 5 Widgets 和 X11Extras，`libascdocumentscore.so` 依赖 CEF。这个结果只针对本机发行包。LyraLab 使用 Qt 6，[Qt 不支持在同一可执行文件内混用两个主版本](https://doc.qt.io/qt-6.8/cmake-qt5-and-qt6-compatibility.html)。

[上游桌面仓库](https://github.com/ONLYOFFICE/DesktopEditors)组合了桌面外壳 `desktop-apps`、原生运行时 `desktop-sdk`、格式转换 `core`、编辑逻辑 `sdkjs`、界面 `web-apps` 及词典。仅复制网页资源会遗漏[原生文件打开、转换和保存流程](https://github.com/ONLYOFFICE/desktop-sdk/blob/master/ChromiumBasedEditors/lib/src/cefview.cpp)。也不建议用窗口句柄强行嵌入外部主窗口，[Qt 窗口容器](https://doc.qt.io/qt-6/qwidget.html#createWindowContainer)有焦点和层叠限制，还需分别验证弹窗、输入法、Wayland 和多屏缩放。

若必须走源码路线，先用上游工具链原样构建独立桌面版，再验证最小宿主能否管理一个编辑视图、CEF 子进程、消息循环和转换器。进入 Qt 6 进程前，需完成 Qt 适配层移植并验证 ABI、事件循环和退出回收。先通过打开、编辑、保存、关闭、重开这条链路，再决定是否长期维护移植。

第三方 [onlyoffice-local](https://github.com/zuoanCo/onlyoffice-local) 展示了另一条路，用 9.x 离线资源、Blob、WASM 转换器和消息回传实现浏览器内编辑。[CryptPad 的转换器](https://github.com/cryptpad/onlyoffice-x2t-wasm)也展示了维护上游 core 补丁的做法。评审时要求能从固定源码重建全部资源，核验许可、文件导出及版本匹配。不能由封装库的 MIT 许可推断编辑器资产的许可，也不能由 9.x 演示推断 10.x 兼容。

关于 OnlyofficePersonal 的 Connector 来源、源码重建和升级路径，见[专项核查](onlyoffice-personal.md)。

## 共同的文档生命周期

建议在 `Desktop/src/editor/` 放文档会话和后端适配器。用 `DocumentSessionImpl` 及其紧随声明的 MaoTL 反射别名暴露打开、生成快照和提交版本等操作。Qt 控件保持原生类型，动作通过视图的反射 Elements 分派。第一版无需扩展 Helper 协议，也无需将整份文档塞进 65,536 字节的 RPC 帧。

1. **打开。** 区分用户直接打开的文件和会话历史附件。附件经 [ResourceManager](../Desktop/src/resource/resourceManager.cpp) 读取，复制到会话私有目录，使用安全生成的文件名并保留正确扩展名。保存来源 UUID 和基准版本。不要把库内文件交给编辑器写入。
2. **编辑。** 文本以 UTF-8 源码为准，记录换行约定和 BOM。预览防抖更新。[MarkdownWidget](../Desktop/src/gui/markdownWidget.hpp) 当前用于消息列表、只读且自适应高度，长文档宜抽出渲染逻辑，使用独立滚动视图。不要从预览反向生成源码。
3. **提交。** 先取得稳定的已保存字节，复制到独立的临时快照，等待 `importResource()` 成功后再删除临时路径。导入会优先创建硬链接，直接导入仍在编辑的工作文件可能令后续原地写入改变历史内容。需要保证首次导入的附件也不会随外部原件变动时，首次入库就采用相同的复制策略。
4. **持久化。** 将新 UUID 作为新版本附到会话，保留旧引用。导入者拥有初始引用，按 [SessionStore 的计数规则](architecture.md) 在持久化接管或放弃后释放，失败保留恢复副本。覆盖用户原文件另设明确操作，先检测外部修改，冲突时另存。由 LyraLab 写本地普通文件时使用 [QSaveFile](https://doc.qt.io/qt-6/qsavefile.html)。
5. **Agent 修改。** 请求带文档标识、基准版本和选区上下文。返回建议，用户预览后再应用。期间文档或选区变化则重新定位或提示冲突。富文本替换须单测样式、批注和修订，不默认用纯文本覆盖复杂内容。

## 路线 A · 复用上游桌面应用

在[主窗口](../Desktop/src/app/mainWindow.cpp)或附件菜单提供“用 ONLYOFFICE 编辑”和“导入已保存版本”。第一版无需安装插件。

- Linux 优先检测发行包启动器。本机桌面入口为 `/usr/bin/onlyoffice-desktopeditors %F`，启动器负责设置运行库路径。Windows 检测安装目录下的 `DesktopEditors.exe`，允许用户指定安装位置。用 Qt 的 `QProcess::startDetached(program, QStringList{absolutePath})` 分开传程序和参数。只读和修订入口可验证官方 [`--view` 和 `--review`](https://api.onlyoffice.com/docs/desktop-editors/usage-api/command-line-flags) 的格式限制。
- 进程可能把文件交给已有实例。启动返回、进程退出和文件变动均不能证明文档已完整保存。先让用户在编辑器保存，再由 LyraLab 导入已保存版本。监视目录仅用于提示，防止漏掉重命名替换。处理文件被锁、复制过程中变化、另存为和编辑器仍打开等情况。
- 需要 Agent 时单独发布 [Desktop 插件](https://api.onlyoffice.com/docs/plugins/development-workflow/installing-and-testing/desktop-editors-installation)。先做“将选区发给 LyraLab”，通过[插件方法](https://api.onlyoffice.com/docs/plugins/interacting-with-editors/overview/how-to-call-methods)获取选区，用户确认后再替换。原型需验证插件来源、跨域策略和本地通信，使用短期会话凭证与限定操作，禁止任意命令和路径访问。Office 10 的 [MCP 支持](https://api.onlyoffice.com/docs/desktop-editors/usage-api/connecting-mcp-servers)让编辑器内的 AI 调用外部工具，该能力本身没有提供 LyraLab 反向控制当前选区的接口。
- 启动器适配按 `win/`、`linux/` 分目录。缺少应用时可让用户选择系统编辑器。Android 单独通过系统文件授权与外部应用交接，重新读取返回内容并检验写权限，不能沿用桌面进程模型。保持现有 desktop/helper 分包。

## 路线 B · 在 LyraLab 内嵌 ONLYOFFICE Docs

建议先用一个 DOCX 验证完整保存流程。把[现有 Page](../Desktop/src/browser/page.hpp) 的平台适配用于专用编辑视图。当前接口提供导航和 CDP，还要增加编辑器专用的来源限制、独立浏览器配置和状态通知。不要给编辑页暴露通用 CDP 工具。Windows 用 WebView2，Linux 用 Qt WebEngine。[现有构建逻辑](../Desktop/CMakeLists.txt)在 Android 和关闭 Browser 时均不构建这条路线。

1. LyraLab 将指定版本交给受信任的存储服务，取得一次性编辑入口。由服务生成签名配置。专用页面从所选 Document Server 加载 [api.js](https://api.onlyoffice.com/docs/docs-api/usage-api/doceditor)，创建 `DocsAPI.DocEditor`，配置 `documentType`、`document.fileType`、`document.key`、`document.url`、`editorConfig.callbackUrl` 和用户权限。
2. [Document Server 主动拉取原件](https://api.onlyoffice.com/docs/docs-api/get-started/how-it-works/opening-file)，之后向存储服务发送回调。远程服务不能读取桌面的 `file://`，容器内的 `127.0.0.1` 也不指向宿主机。要分别验证浏览器到编辑服务、编辑服务到存储、存储到编辑服务的连通性。采用可达的受限地址，核对[容器网络策略](https://github.com/ONLYOFFICE/Docker-DocumentServer)，不要全局放开内网访问。
3. 服务端保管 [JWT 密钥](https://api.onlyoffice.com/docs/docs-api/get-started/how-it-works/security)，校验回调签名、文档归属及版本。下载仅允许已配置的文档服务来源，检查重定向、大小和超时。远程部署要明确文档传输、缓存和删除政策，避免自动上传本地附件。
4. 按[回调协议](https://api.onlyoffice.com/docs/docs-api/usage-api/callback-handler)处理状态。1 表示编辑中，4 表示无修改关闭，3 和 7 记录保存失败并保留恢复路径。6 是[强制保存](https://api.onlyoffice.com/docs/docs-api/get-started/how-it-works/saving-file)的中间快照，保持当前协作 key。2 到达时下载最终版本并持久化，成功后返回 `{"error":0}`。按[协作规则](https://api.onlyoffice.com/docs/docs-api/get-started/how-it-works/co-editing)为下次编辑分配新 key。重复回调不能重复提交，迟到的快照不能覆盖最终版。
5. 存储服务需要在标签页关闭后仍能接收最终回调。远程模式允许客户端重启后同步已保存版本。本机模式在退出前要确认保存或保留可恢复状态。页面显示“已连接”和文件“已保存”要分开处理。
6. 外部宿主需要直接操作文档时，[Automation API](https://api.onlyoffice.com/docs/docs-api/usage-api/automation-api) 的 `createConnector()` 要求 Docs Developer。优先验证插件能否覆盖选区和审阅场景。

## 上游同步与发行

| 接入方式 | 固定什么 | 如何升级及回退 |
| --- | --- | --- |
| 用户安装 Desktop Editors | 记录已验证的应用版本范围、插件版本和通信协议版本 | 应用由系统或厂商更新。对照[上游发行页](https://github.com/ONLYOFFICE/DesktopEditors/releases)测试新版本。未知版本先保留文件交接，插件握手不兼容时关闭联动，不擅自降级用户软件 |
| 自托管 Docs | 固定镜像标签及 SHA-256 摘要，记录配置、字体、插件版本，页面从同一实例加载 api.js | 机器人提交更新 PR，在隔离实例跑样本。排空编辑会话、备份数据再切换。保留上一镜像及匹配的数据备份，验证迁移能否回退 |
| [Docs Connect](https://forum.onlyoffice.com/t/onlyoffice-docs-connect-deliver-document-editing-to-your-platform/21155) | 记录集成配置和 API 契约 | 厂商维护服务。需接受云端处理，持续做兼容测试。客户端可退回外部打开，无法自行固定云端版本 |
| 自编译 Desktop Editors | 单独维护构建仓库，锁定发布提交、递归子模块、build_tools、工具链和制品校验值 | 以新发布提交重建干净基线，检查实际检出的组件 SHA，再依序应用最小补丁并测试。回退整套匹配制品 |

源码路线可从 [build_tools](https://github.com/ONLYOFFICE/build_tools) 的 Linux 入口 `tools/linux/automate.py desktop` 开始。用 `git submodule status --recursive` 记录桌面聚合仓库的依赖，另行记录构建脚本实际拉取的仓库和提交。只锁定聚合仓库无法保证脚本取到相同代码。不要让 LyraLab 每次 CMake 配置都拉取 Office 源码，也不要分别追踪各组件的 master。通用修复优先提交上游，私有差异尽量留在适配器和插件中。

**许可需要在发行前确认。** 桌面社区版和 Docs 社区版涉及 AGPLv3。检查目标版本的 [LICENSE 及附加条款](https://github.com/ONLYOFFICE/DesktopEditors/blob/master/LICENSE)、[Docs 社区版 FAQ](https://helpcenter.onlyoffice.com/docs/installation/community/faq)和商标要求，分别评估用户自行安装、随包再分发、修改源码及网络服务。核对对应源码提供、修改说明、界面法律声明和品牌义务。进程隔离本身不能决定许可结论。本工作区未见项目根许可证，不能假设接受 AGPL。闭源分发、白标或移动 Web 编辑应向厂商确认相应产品的授权。

## 原型验收

- **首个验证用例。** 从历史附件打开中文文件名的 DOCX，改一段文字，保存并导入新版本。继续编辑同一工作文件后，验证历史原件与刚导入版本的字节都保持不变。重启 LyraLab 后能分别打开两版。
- **格式验证。** 固定中英文字体和样本文档，比较 DOCX 的分页、表格、脚注、图片、批注与修订，XLSX 的公式和图表，PPTX 的母版和字体，PDF 的表单。用原作者工具重开检查，记录差异。TXT 和 Markdown 另测无修改保存的字节一致性。
- **故障验证。** 覆盖已有实例、断网、另存为、磁盘满、重复回调、先关客户端后保存、Agent 返回前选区改变。内嵌模式另测中文输入法、复制粘贴、打印、下载和高 DPI，记录冷启动、峰值内存与安装增量。
- **升级门槛。** 在 Windows、Linux 分别用当前支持版本和候选版本跑同一批样本。保存丢失或旧版被覆盖时阻止升级。还要确认 Browser 关闭、Helper-only 与 Android 构建不会被引入 Office 依赖。
