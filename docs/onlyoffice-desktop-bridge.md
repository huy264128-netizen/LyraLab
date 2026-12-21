# 复用 ONLYOFFICE 桌面版离线编辑流程

2026-12-21 · Linux 内嵌编辑实现及官方源码核查。

**结论** 可以在 Qt 6 WebEngine 中复用官方桌面版编辑页面、SDK 的 Local 模块和原生 x2t。宿主需实现编辑器实际调用的 JavaScript 接口、字体和媒体资源加载、文件转换及保存确认。官方的 V8 绑定和进程通信依赖 CEF。若要求原样复用这些 C++ 类，需保留 CEF、应用管理器和相应运行环境。

## 当前实现

四个 [Office 页面](pages.md#office-标签页) 分别选择 documenteditor、spreadsheeteditor、presentationeditor 和 pdfeditor。每次打开创建一个 [C++ 会话](../Desktop/src/office/offlineEditor.cpp)、独立的临时目录和非持久化 WebEngine Profile。文档先复制到工作目录。前三种格式通过本地 x2t 生成 Editor.bin，普通 PDF 直接传入原始二进制并指定 `isForm=false`。带 ONLYOFFICEFORM 标记的 PDF 使用另一种数据模型，当前阻止打开识别到的表单。

[JS 桥](../Desktop/src/office/offline.js) 在页面创建时注入本地入口和指定编辑器框架，提供 SDK 所需的 AscDesktopEditor 子集。网络请求按本地资源范围过滤。打开时通过 XHR 读取会话二进制并用 GetOpenedFile 交给 SDK。C++ 每 150 毫秒从指定子框架读取状态变化和保存请求。保存时从初始文件和累计增量生成新文件，校验磁盘原文件摘要，再用 QSaveFile 提交并通知 SDK。桥不接受 JS 指定的写入路径。记录暂存在内存中，只有保存时写入 changes/changes0.json。

[集成测试](../tests/office_offline.cpp) 使用临时文件，按格式分别修改中文正文、增加工作表、幻灯片或 PDF 页，连续保存两次再用新的 WebEngine 会话读回。测试覆盖 SDK 调用路径。真实键鼠输入、复杂排版保真、超大文档、密码保护、另存为、附件插入、崩溃恢复及跨平台行为仍需分别验证。不要将该桥视为完整官方桌面 API。

## 早期原型验证结果

以下为早期原型记录。当前随包版本已完成[源码构建和断网验收](onlyoffice-source-build.md)。

原型环境为 Linux、Qt 6.12.1、Qt WebEngine 6.140.1、onlyoffice-bin 10.0.0-1。源码按 [DesktopEditors](https://github.com/ONLYOFFICE/DesktopEditors) 聚合仓库指向的 desktop-sdk `ae6cf2a`、sdkjs `9d21388`、web-apps `f79972a` 核对。实测使用本机安装的编译产物，未从这些提交重新编译。

1. 从安装包的空白模板生成测试文件。以 XML 任务调用本机 x2t，DOCX、XLSX、PPTX 均可转成 Editor.bin 再导回原格式。三份压缩包完整性检查均通过，DOCX 正文保留中文。表格和演示仅验证空模板转换。
2. 在离屏 Qt WebEngine 中加载安装目录下的 `editors/web-apps/apps/api/documents/index.html`，通过页面创建脚本在编辑器子框架提供最小的 AscDesktopEditor 对象，重定向本机字体缓存和资源请求，拦截外部网络请求。未运行官方桌面外壳、Document Server 或 x2t.wasm，也未调用 createConnector。
3. 收到 SDK 的文档就绪回调后，使用 Word SDK 的 `asc_EditSelectAll`、`asc_GetSelectedText`、`asc_AddText` 和 `asc_Save`，将“LyraLab 中文测试”替换为“LyraLab 修改成功 123”。捕获到一次共 67 条的修改记录。x2t 合并成功，解压目标 DOCX 并检查正文后，为再次打开生成新的 Editor.bin。Qt 向编辑器子框架发出保存完成回调，第二个 Qt 进程从新文件中读回了修改后的文字。
4. 验证程序用控制台传递一次增量，使用固定样本和简化的主题、插件、拼写检查等接口。日志仍有帮助内容和字体缩略图相关资源请求未命中。未测试真实键鼠操作、复杂格式保真、持续编辑、异常恢复、多标签、Windows 和 Android。控制台和阻塞等待仅用于测试。

## 官方通信分两层

| 方向 | 调用方式 | 对 LyraLab 的含义 |
| --- | --- | --- |
| JS → CEF 渲染进程 | [OnContextCreated](https://github.com/ONLYOFFICE/desktop-sdk/blob/ae6cf2a039355183c512fc314f7a9bd1a05a6a11/ChromiumBasedEditors/lib/src/cefwrapper/client_renderer_wrapper.cpp#L6378-L6405) 创建 V8 对象并[挂到全局](https://github.com/ONLYOFFICE/desktop-sdk/blob/ae6cf2a039355183c512fc314f7a9bd1a05a6a11/ChromiumBasedEditors/lib/src/cefwrapper/client_renderer_wrapper.cpp#L6690-L6704) | 必须在页面业务脚本执行前注入，实际编辑器在子框架中。只给顶层页面注入会漏掉调用 |
| 渲染进程内部 | [原生处理器](https://github.com/ONLYOFFICE/desktop-sdk/blob/ae6cf2a039355183c512fc314f7a9bd1a05a6a11/ChromiumBasedEditors/lib/src/cefwrapper/client_renderer_wrapper.cpp#L2251-L2340) 可直接返回路径、已保存状态，或写入增量 | 同步读操作可从 JS 会话缓存返回，不能一律改成 Promise |
| 渲染进程 → CEF 浏览器进程 | 打开、保存等请求使用具名 CefProcessMessage，由 [cefview.cpp](https://github.com/ONLYOFFICE/desktop-sdk/blob/ae6cf2a039355183c512fc314f7a9bd1a05a6a11/ChromiumBasedEditors/lib/src/cefview.cpp#L3239-L3305) 处理 | 文件、对话框和转换操作可以异步交给宿主 |
| C++ → Web | [渲染进程收到结果](https://github.com/ONLYOFFICE/desktop-sdk/blob/ae6cf2a039355183c512fc314f7a9bd1a05a6a11/ChromiumBasedEditors/lib/src/cefwrapper/client_renderer_wrapper.cpp#L7026-L7114) 后，在对应编辑器框架调用 JS 回调 | 按页面和文档版本路由。标签切换时仍回给原发起页面 |

窗口命令另有一条路径。[desktopinit.js](https://github.com/ONLYOFFICE/web-apps/blob/f79972a400c3a696490094961772d1f86fac1b82/apps/common/main/lib/util/desktopinit.js#L36-L82) 将对象别名设为 window.desktop，提前缓存原生消息。[Desktop.js](https://github.com/ONLYOFFICE/web-apps/blob/f79972a400c3a696490094961772d1f86fac1b82/apps/common/main/lib/controller/Desktop.js#L209-L238) 通过 execCommand 和 on_native_message 处理窗口功能、菜单、保存请求等。实际文档数据另走 Local 接口。

## 打开与保存的关键时序

**构建。** [Word 配置](https://github.com/ONLYOFFICE/sdkjs/blob/9d2138866d929be32f1d107e8b5bfae36156e097/configs/word.json#L491-L499) 的 desktop 分组包含 common/Local/common.js 和 word/Local/api.js。表格、演示有各自的 [cell](https://github.com/ONLYOFFICE/sdkjs/blob/9d2138866d929be32f1d107e8b5bfae36156e097/configs/cell.json#L447-L455) 和 [slide](https://github.com/ONLYOFFICE/sdkjs/blob/9d2138866d929be32f1d107e8b5bfae36156e097/configs/slide.json#L468-L476) 分组。优先固定同版桌面构建产物，不能假定普通网页构建自带这些入口。

**打开。** [CCefViewEditor::OpenLocalFile](https://github.com/ONLYOFFICE/desktop-sdk/blob/ae6cf2a039355183c512fc314f7a9bd1a05a6a11/ChromiumBasedEditors/lib/src/cefview.cpp#L8500-L8536) 启动转换并加载本地页面。[转换线程](https://github.com/ONLYOFFICE/desktop-sdk/blob/ae6cf2a039355183c512fc314f7a9bd1a05a6a11/ChromiumBasedEditors/lib/src/fileconverter.h#L672-L737) 向 x2t 提交 XML 任务，普通 Office 文件的目标类型为 8192。SDK 准备完毕时调用 [LocalStartOpen](https://github.com/ONLYOFFICE/sdkjs/blob/9d2138866d929be32f1d107e8b5bfae36156e097/common/Local/common.js#L48-L65)。宿主等页面和转换均就绪后通知加载完成，渲染进程把二进制引用或 Base64 数据交给 [DesktopOfflineAppDocumentEndLoad](https://github.com/ONLYOFFICE/sdkjs/blob/9d2138866d929be32f1d107e8b5bfae36156e097/common/Local/common.js#L184-L225)。

**编辑。** [saveChanges](https://github.com/ONLYOFFICE/sdkjs/blob/9d2138866d929be32f1d107e8b5bfae36156e097/common/Local/common.js#L417-L425) 把内容、删除位置和数量交给 LocalFileSaveChanges。官方处理器在恢复目录维护 changes/changes0.json。撤销后继续编辑时可能需要截断旧记录。字符串和大批量数组两种输入都要处理。文件采用带引号和尾逗号的记录序列，不能随意改成标准 JSON 数组。

**保存。** [Word Local API](https://github.com/ONLYOFFICE/sdkjs/blob/9d2138866d929be32f1d107e8b5bfae36156e097/word/Local/api.js#L158-L281) 单独发出 LocalFileSave。宿主必须先确认先前的增量都已写入，再交给 [CASCFileConverterFromEditor](https://github.com/ONLYOFFICE/desktop-sdk/blob/ae6cf2a039355183c512fc314f7a9bd1a05a6a11/ChromiumBasedEditors/lib/src/fileconverter.h#L1035-L1088) 所采用的流程。若有增量，设置 m_bFromChanges，允许 x2t 使用同版 SDK、DoctRenderer 和字体资源合并修改。仅转换原始 Editor.bin 会遗漏编辑。落盘成功后才回调 [DesktopOfflineAppDocumentEndSave](https://github.com/ONLYOFFICE/desktop-sdk/blob/ae6cf2a039355183c512fc314f7a9bd1a05a6a11/ChromiumBasedEditors/lib/src/cefwrapper/client_renderer_wrapper.cpp#L7167-L7201)，0 为成功，1 为取消，2 为失败。

## 后续扩展

- [Page 体系](pages.md) 已分别实现 WordPage、SpreadsheetPage、PresentationPage 和 PdfPage 的文件入口。每页已持有独立的会话、工作目录和受限 Web 视图。用 PageId、打开代次、请求序号匹配回调。同一页面重新打开文件也要丢弃上一代的迟到响应。
- Linux 用 QWebEngineScript 在编辑器子框架中预置同步接口，配合受限通信通道。Windows 用 WebView2 的文档初始化脚本和框架消息。只给受信任的本地编辑器资源开放宿主接口，限制跳转，校验来源和框架，禁止任意文件路径与任意脚本执行。按会话映射字体、图片和二进制句柄，禁止把接口注入通用浏览器。
- 由独立原生进程运行 x2t。保持同版转换器、DoctRenderer、SDK、主题和字体缓存。Qt 异步等待转换，保存使用独立临时目标及原子提交。历史附件先复制到工作目录，导入新版本前再创建稳定快照。整份文档无需经过 Helper 标准流。
- 把 Agent 访问限定为读选区、应用修改等操作。此次直接调用的 SDK 方法属于版本相关接口，升级时应跑契约测试。每次更新都要额外验证撤销后再输入、连续两次保存、图片、长文档、取消与失败、崩溃恢复、跨页并发和 Windows 输入法。
- 若改用完整 CEF，可参考 [CCefViewEditor](https://github.com/ONLYOFFICE/desktop-sdk/blob/ae6cf2a039355183c512fc314f7a9bd1a05a6a11/ChromiumBasedEditors/lib/include/cefview.h#L180-L198) 和 [QCefView](https://github.com/ONLYOFFICE/desktop-sdk/blob/ae6cf2a039355183c512fc314f7a9bd1a05a6a11/ChromiumBasedEditors/lib/qt_wrapper/include/qcefview.h#L50)。本机桌面版 Qt 5 包装库无法直接作为 LyraLab 的 Qt 6 控件链接。随包分发前核对对应版本源码、许可、品牌及第三方资源。

## TODO

- [ ] 转换期间渲染进程退出时，终止转换或丢弃过期回调。验证同一次保存只发送一次完成通知，且报告失败后不会再覆盖文件。
