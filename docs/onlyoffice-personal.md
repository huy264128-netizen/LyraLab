# OnlyofficePersonal 源码、构建与上游同步核查

2026-12-21 · 针对 [fernfei/OnlyofficePersonal 的 7583158067](https://github.com/fernfei/OnlyofficePersonal/tree/7583158067fb0c9bdb312cbdc76d4f9fa32ef6c9) 做静态核查。默认分支为 `9.3.0.133`，`main` 仍为旧版。以下按提交和文件内容识别版本。未运行第三方编辑器，未进行端到端编译或格式兼容测试。

**建议** 将 Personal 用作离线编辑和文件往返的参考。现有公开材料不足以从源码重建该发行物，也不足以确认其中 Connector 的独立再分发权。LyraLab 若要求完整源码和可升级性，应先把三项能力分开验证，即离线打开与保存、Agent 操作文档、从源码打包。

## Connector 从哪里来

1. [入口页](https://github.com/fernfei/OnlyofficePersonal/blob/7583158067fb0c9bdb312cbdc76d4f9fa32ef6c9/onlyoffice.html)加载版本目录里的 [api.js 第 904–1139 行](https://github.com/fernfei/OnlyofficePersonal/blob/7583158067fb0c9bdb312cbdc76d4f9fa32ef6c9/9.3.0.133-24e34b4f401d86dfb31def637358e2fa/vendor/web-apps/apps/api/documents/api.js#L904-L1139)。这里包含一段独立的压缩后 JS，定义了 `Asc.EditorConnector`，再由 `DocsAPI.DocEditor` 暴露 `createConnector`。它管理命令、回调和事件。WASM 负责格式转换。入口页自己的消息协议只处理配置、保存和文件流，外层宿主没有现成的通用命令接口。
2. 官方同版本的 [web-apps/api.js](https://github.com/ONLYOFFICE/web-apps/blob/3d7f2370c2a1043d4e7839f5942f096c491923ef/apps/api/documents/api.js#L888-L928) 缺少该定义和导出。[构建脚本](https://github.com/ONLYOFFICE/web-apps/blob/3d7f2370c2a1043d4e7839f5942f096c491923ef/build/Gruntfile.js#L183-L232) 可合并外部配置和附加组件，单凭这个机制无法推断 Personal 的实际输入。对官方 `v9.3.0.133` 的 web-apps、sdkjs 和 build_tools 源码归档检索 JS、TS、HTML、构建脚本等，没有找到相应的宿主端实现。PDF 批注代码中名称相似的绘图函数与此无关。
3. 编辑器侧的 [editorscommon.js](https://github.com/ONLYOFFICE/sdkjs/blob/679a6d70ccb5487924f034cea089ff30daeeb7fd/common/editorscommon.js#L2182-L2205) 检查授权能力，随后交给 [plugins.js](https://github.com/ONLYOFFICE/sdkjs/blob/679a6d70ccb5487924f034cea089ff30daeeb7fd/common/plugins.js#L1378) 处理。Personal 发布的 Word SDK 仍包含这项检查，而其 [Word 离线应用](https://github.com/fernfei/OnlyofficePersonal/blob/7583158067fb0c9bdb312cbdc76d4f9fa32ef6c9/9.3.0.133-24e34b4f401d86dfb31def637358e2fa/vendor/web-apps/apps/documenteditor/main/app.js) 在本地初始化时宣告高级 API 可用。技术上暴露入口和获得授权是两个问题。官方 [Automation API 文档](https://api.onlyoffice.com/docs/docs-api/usage-api/automation-api) 将该功能限定于 Docs Developer。
4. Personal [使用文档第 4.8 节](https://github.com/fernfei/OnlyofficePersonal/blob/7583158067fb0c9bdb312cbdc76d4f9fa32ef6c9/docs/使用文档.md) 称它为官方连接器。[作者在 2026-07-07 回复已补充功能](https://github.com/fernfei/OnlyofficePersonal/issues/5#issuecomment-4900864041)。旧版早已带有相同的客户端代码，回复日期不能作为代码首次加入的日期，也无法证明旧版本实际可用。

### 文件级证据

下表行号均包含首尾行。按原始字节取出整个定义块，保留缩进与末尾换行。四段均为 12,434 字节，SHA-256 均为 `a7d328ec18da3402617369ba24caa211439db1d791344697f54d034008cfbb5c`。

| 样本 | api.js 行号 | 意义 |
| --- | --- | --- |
| [Personal 9.0.56 发布标签](https://github.com/fernfei/OnlyofficePersonal/blob/73f4503c905bba31ddcb78c8e4a338bcefd33f29/vendor/web-apps/apps/api/documents/api.js#L956-L1184) | 956–1184 | 至迟在 2025-08-20 已随包提供 |
| [Personal main 的 9.0.57](https://github.com/fernfei/OnlyofficePersonal/blob/0cb5e083cf7de6078c6230a2abacaf9447e6ff68/9.0.57-fd7b46cebb3e74e1f054fbba45d98d9b/vendor/web-apps/apps/api/documents/api.js#L956-L1184) | 956–1184 | 跨版本沿用 |
| [Personal 9.3 分支首次提交](https://github.com/fernfei/OnlyofficePersonal/commit/c94bab67dede56f9aaffc787f52cfac9e3294e72)及当前提交 | 904–1132 | 两次的整个 api.js 也一致，Git blob 为 `6beba5e9fd29a5bbb821b159c542fbe96193e5a4` |
| [ranuts/document 已打包的文件](https://github.com/ranuts/document/blob/09671352beb32888d72d9962ea58c233108402f4/public/web-apps/apps/api/documents/api.js#L904-L1132) | 904–1132 | 同一段实现也出现在另一个项目的静态资源里 |

可在上述版本对应的原始文件上运行 `sed -n '904,1132p' api.js | sha256sum`，旧版换用表中行号。相同哈希证明复用同一段代码，不能判定传播方向、最初来源、商业版具体版本或作者的授权情况。没有找到对应的未压缩源文件、生成脚本或上游提交映射。

## 能否完整构建

| 部分 | 已确认的输入 | 缺失或尚待验证 |
| --- | --- | --- |
| 页面与模板 | office.html、onlyoffice.html、blank、assets 可读 | 可以部署已编译资源。precompress.sh 只预压缩静态文件 |
| 编辑器 | [提交记录](https://github.com/fernfei/OnlyofficePersonal/commit/7583158067fb0c9bdb312cbdc76d4f9fa32ef6c9) 说明了编译级别和补入的文件 | 缺离线控制器和 SDK 改动的完整源文件、补丁顺序、依赖锁定和生成流程 |
| Connector | 发行物带有宿主 JS，官方 SDK 有接收代码 | 缺上述实现的对应源码与授权依据 |
| 格式转换 | x2t_helper.js、x2t.js、x2t.wasm 已提供。[升级记录](https://github.com/fernfei/OnlyofficePersonal/commit/1357ca3bdb692764e04e66d31ef34671de058ea5) 标称转换器 9.4 | 缺对应 core 提交、补丁、Emscripten 版本、导出清单和构建选项。不能用 9.3 目录名推断转换器版本 |

本次实际下载的 x2t.wasm 为 42,111,200 字节，SHA-256 为 `7db02f5c74976a82c3fe630c371a163d5df669a6c84fddc553f03e76f67d3dd2`。[作者早期回复](https://github.com/fernfei/OnlyofficePersonal/issues/4#issuecomment-3356255199)称自行编译。该哈希与[后来针对同一版本的源码请求](https://github.com/fernfei/OnlyofficePersonal/issues/4#issuecomment-6161912099)一致，核查时未看到附有完整构建输入的答复。即使只要求功能等价，仍需补齐离线改动或独立实现。

## 可复用的社区构建工作

[ranuts/document 的维护文档](https://github.com/ranuts/document/blob/09671352beb32888d72d9962ea58c233108402f4/docs/vendor-maintenance.zh.md)提供了接近目标的拆分方式。实际核查要区分其站点现有的静态资源和独立仓库新生成的包。

- [ranuts/web-apps](https://github.com/ranuts/web-apps/blob/e9457ac735ac57774e609cc1f32bc5f3c986c423/apps/common/main/lib/controller/OfflineBase.js) 有可读的离线控制器和 [CI](https://github.com/ranuts/web-apps/blob/e9457ac735ac57774e609cc1f32bc5f3c986c423/.github/workflows/build-offline.yml)。下载了 [ranuts-v9.3.0.133-2](https://github.com/ranuts/web-apps/releases/tag/ranuts-v9.3.0.133-2) 的 web-apps-offline.tar.gz，SHA-256 为 `7cfe59809f2585fa29cd656bd18d2af1b228aaaf04bdc6d7d5988fc8fb485fa2`，与发布校验清单一致。包中 api.js 为 62,552 字节，两个 Connector 符号均不存在。直接替换会丢失该入口。
- [ranuts/sdkjs](https://github.com/ranuts/sdkjs/blob/4581eff04dbd41a0e6a816bc5d900647cb2daae9/.github/workflows/build-offline.yml) 有构建、补丁、符号检查和 Source Map 发布流程。[离线补丁](https://github.com/ranuts/sdkjs/blob/4581eff04dbd41a0e6a816bc5d900647cb2daae9/offline/offline-patch.js) 仍含压缩形式的 JS，需单独核实维护源码和来源。
- [ranuts/onlyoffice-x2t-wasm](https://github.com/ranuts/onlyoffice-x2t-wasm/tree/749ecd051d2a6e68d157ca9b9da4bc4a7d120d84) 基于 [CryptPad 的构建工程](https://github.com/cryptpad/onlyoffice-x2t-wasm)。核查时该 fork 的公开 Releases 为空。需先验证导出函数、文件系统路径、字体和转换参数与宿主一致。没有证据表明它能生成 Personal 的同一份 WASM。

## LyraLab 如何跟进上游

[Personal 作者表示会跟进官方正式版](https://github.com/fernfei/OnlyofficePersonal/issues/3#issuecomment-3283937932)。本项目建议分开管理两种升级。

1. **复现现有演示。** 固定 Personal 提交，校验各文件哈希，整体更新静态目录和入口。应用自有页面、Qt 通信和测试另存，避免直接修改压缩包。用 GitHub API 监视默认分支和新分支，仅跟踪 Release 会漏掉 9.3。以内容摘要区分构建，完整保留上一套文件供回退。此方式依赖作者提供更新。
2. **自行跟进 ONLYOFFICE。** 独立构建仓库记录 web-apps、sdkjs、core、WASM 构建工程、工具链、字体、补丁和产物 SHA。先在同版上验证干净构建，再按官方发布线成对更新 web-apps 和 sdkjs，转换器单独升级。自动开更新 PR，检查补丁冲突、导出符号和功能测试。仅发布验证过的整套包给 LyraLab，保持现有 desktop/helper 分包。
3. **分离 Agent 接口。** 定义读取选区、插入文本、提交版本等有限操作。如果采用官方 Connector，先核实产品与部署授权。采用公开插件 API 时，先验证离线模式可加载插件及路由到正确文档，避免依赖未验证的高级 API。现有入口页使用通配目标发送消息，接收端没有校验来源与窗口。接入前需限制来源、窗口和文档会话，禁用任意脚本执行接口。
4. **升级验收。** 清空缓存并断网，在 WebView2 和 Qt WebEngine 分别打开含中文字体和图片的 DOCX，读取选区、插入、撤销、导出、重开并确认旧附件未变。另测 XLSX 公式、PPTX 图片、PDF 导出和多文档路由。把缺少 Connector 或插件、保存失败、恢复失败都设为显式失败条件。

若完整源码是硬要求，优先做不带 Connector 的离线 DOCX 打开、保存、重开试验，同时独立验证插件。确认构建输入和授权后再决定发布方式。不要将 Personal 整包引入 LyraLab 的默认构建。
