# Android 浏览器选型

调研于 2026-12-21。目标是在 LyraLab 的 Qt Widgets 窗口里显示网页，用户和 Agent 可以先后操作同一标签。假设发布版在普通设备上独立运行，无需连接开发机或打开调试服务。

**已选择通过 Qt WebView 接入 Android 系统 WebView。** 首版提供独立的 [WebView 工具集](pages.md#android-webview-工具)。 只做浏览、导航和简单内容提取时，优先通过 Qt 的 C++ 接口接入。若后续需要控制新窗口、权限、脚本隔离和原生输入，可改用原生 WebView 加 AndroidX WebKit。两条路线使用同一个系统内核，区别在于宿主能控制哪些行为，无需同时维护两套实现。

## 方案比较

| 路线 | 适用场景 | 对 LyraLab 的影响 |
| --- | --- | --- |
| [Qt WebView 的 QWebView](https://doc.qt.io/qt-6/qwebview.html) | 多标签浏览、标题和地址同步、前进后退、用 `runJavaScript` 读取主文档 | Qt 6.11 起有 C++ 窗口类。可沿用 Widgets，无需改用 QML。公开接口没有新窗口请求、文件选择、分配置存储或 CDP 命令 |
| [android.webkit.WebView](https://developer.android.com/reference/android/webkit/WebView) 加 [AndroidX WebKit](https://developer.android.com/reference/androidx/webkit/WebViewCompat) | 需要逐页控制的内置浏览器 | 用 [WebChromeClient](https://developer.android.com/reference/android/webkit/WebChromeClient) 处理弹窗、权限和文件选择。需维护 JNI、线程切换和视图生命周期。设备间 WebView 版本可能不同 |
| [Mozilla GeckoView](https://mozilla.github.io/geckoview/) | 希望随应用固定内核版本，或需要 Firefox 扩展能力 | 可用 [WebExtension 内容脚本和原生消息](https://mozilla.github.io/geckoview/consumer/docs/web-extensions) 对接页面。要承担内核分发、更新和另一套自动化适配，无法直接沿用 Chromium CDP |
| [Custom Tabs](https://developer.chrome.com/docs/android/custom-tabs) 或系统浏览器 | 第三方链接、复用用户浏览器登录态。授权流程也可评估 [Auth Tab](https://developer.chrome.com/docs/android/custom-tabs/guide-auth-tab) | 由外部浏览器管理页面，宿主无法对任意网站执行 DOM 操作。不要假设登录态会同步到内嵌 WebView |

## 桌面 CDP 能复用多少

[现有实现](architecture.md#cdp-公共接口)在 Windows 通过 WebView2 COM 调用 CDP，在 Linux 通过 Qt WebEngine 的页面 ID 连接调试服务。Android 的公开 WebView API 提供 [Web 内容调试开关](https://developer.android.com/reference/android/webkit/WebView#setWebContentsDebuggingEnabled(boolean))，作用于应用内所有 WebView。本次未找到类似 WebView2 的逐页 CDP 调用接口。[Android 官方调试指南](https://developer.android.com/develop/ui/views/layout/webapps/debug-chrome-devtools)建议只在开发构建开启调试。

若要求完整保留现有 CDP 命令和返回值，上表没有可直接替换的本地方案。可单独评估在受控主机运行 Chromium，但那会引入联网依赖，页面、登录态和截图也会留在另一环境，手机端接管需要另做交互。若要求在手机上操作同一网页，可继续按[桌面 WebController](pages.md#controller-与调度规划)统一业务操作，让各平台声明实际能力。

| 操作 | Android 首版建议 | 需要区分的行为 |
| --- | --- | --- |
| 导航与历史 | 每个标签持有一个 WebView，回传 URL、标题和加载状态 | 接受导航请求不代表页面已就绪。测试重定向和单页应用历史 |
| 读取与定位 | 用固定脚本提取主文档文本、链接、表单和边界框 | 不承诺跨源子框架、完整无障碍树或 CDP 节点 ID。换文档后使旧引用失效 |
| 点击、滚动与填写 | 先支持普通表单，动作后回读页面状态 | 脚本点击与真实触摸有差异。单测中文输入、受控表单、依赖用户手势的操作，失败时交回用户 |
| 截图 | 原生方案先验证 [PixelCopy](https://developer.android.com/reference/android/view/PixelCopy) 按窗口区域取可见网页 | 需检查缩放、遮挡及页面是否已绘制。后台标签和整页截图单独评估，不能用当前前台页代替 |

## 已接入的行为

Qt WebView 复用桌面端的 [固定文档操作](../Desktop/src/browser/documentScript.hpp)，包括交互目标快照、正文、表格、链接、表单与条件等待。普通导航和同文档片段跳转均会更新 ready 状态。窗口菜单提供查找、缩放、收藏和历史。系统返回键优先退出选页器或后退。

Android 专有的 `webview_screenshot` 使用 [WebViewThumbnail](../Desktop/android/src/org/lyralab/desktop/WebViewThumbnail.java) 绘制可见 WebView，原生视图数量、地址、页面可见性代次和持有授权都要符合要求。图片最长边 2048 像素，通过资源库返回 PNG。转场时可能返回不可用，视频等独立渲染表面需要真机验收。Linux 的 WebView 测试不注册此工具。Qt WebView 未提供与桌面等价的新窗口接管、原生触摸注入和按标签独立配置。

## 接入位置与验证顺序

1. **构建。** [Desktop/CMakeLists.txt](../Desktop/CMakeLists.txt) 在 Android 默认关闭 Browser。设置 `-DLYRALAB_BUILD_BROWSER=ON` 后，[Browser.cmake](../cmake/Browser.cmake) 选择 Qt 6.11+ WebView，排除 CDP 源码。
2. **嵌入。** 选 Qt 路线时链接 `Qt6::WebView`，在 [main.cpp](../Desktop/src/main.cpp) 创建 QApplication 前调用 [QtWebView::initialize()](https://doc.qt.io/qt-6/qtwebview-index.html)，用 [QWidget::createWindowContainer](https://doc.qt.io/qt-6/qwidget.html#createWindowContainer) 承载 QWebView。原生路线可按 [Qt 原生视图嵌入文档](https://doc.qt.io/qt-6/mixing-qt-with-other-ui-toolkits.html) 用 QWindow::fromWinId 包装 Android View，保留 Java 引用。在 [Android UI 线程](https://doc.qt.io/qt-6/android-how-it-works.html) 操作 WebView，回到 Qt GUI 线程更新 Page。
3. **通道与持有关系。** Android 使用独立的 `tools::webview` 和 `lyra::webViewTools()`，不依赖 `cdpChannel()`。[WebViewPage](../Desktop/src/browser/android/webViewPage.cpp) 按标签串行执行固定脚本，检查页面持有授权，导航和关页时结束待处理请求。
4. **权限与隔离。** 当前未引入 AndroidX，以下为原生接入备选。 [AndroidX WebKit 1.16.0](https://developer.android.com/jetpack/androidx/releases/webkit#1.16.0) 的最低 API 24 低于项目默认 28。按 WebViewFeature 检测 `MULTI_PROFILE` 和 `JS_INJECTION_IN_FRAME_AND_WORLD`。标签分开不保证 Cookie 隔离，如任务要求独立登录态且设备不支持，应拒绝该任务。不要向通用网页暴露 [addJavascriptInterface 宿主权限](https://developer.android.com/privacy-and-security/risks/insecure-webview-native-bridges)。项目默认 target SDK 35，[明文 HTTP 默认受限](https://developer.android.com/privacy-and-security/security-config)，地址栏接受 HTTP 不保证可以加载。
5. **设备验收。** 用两个同 URL、不同表单内容的标签，验证切换后动作和截图仍绑定原页。再测软键盘、旋转、前后台切换、返回键、新窗口、跨窗口移动、渲染进程退出和异步操作中关页。至少覆盖最低支持系统和较新系统，记录系统 WebView 版本。对照现有 [导航](../tests/browser.cpp) 和 [CDP](../tests/browser_cdp.cpp) 回归用例。

**验证范围。** 本机使用 Linux Qt 6.12.1 的 WebView 插件运行[集成测试](../tests/browser_webview.cpp)，并用 Android SDK 37 的 android.jar 编译 Java 截图辅助类。缺少 Android 目标 Qt，未构建 APK，未在模拟器或真机验证视图合成、输入、性能或包体大小。
