# 构建与工具链

## 开发环境

- 支持 C++26 及静态反射的编译器。
- Qt 6 Core，构建 Desktop 时还需要 Qt 6 Widgets、Network 和 Svg。启用 Desktop 测试时需要 Qt 6 Test 模拟鼠标和触摸操作。
- Windows 和 Linux 的 Desktop 默认构建 [Browser 模块](#desktop-浏览器模块)。Linux 需要 Qt WebEngine Widgets 和 WebSockets，Windows 需要 WebView2 SDK 和运行时。
- CMake 和 Ninja。Linux 和 Windows 启用桌面测试时需要 C99 编译器来构建 SDK 的纯 C 示例。
- Desktop 需要 [QtKeychain](https://github.com/frankosterfeld/qtkeychain) 的 Qt 6 开发包，CMake 通过 `find_package(Qt6Keychain CONFIG REQUIRED)` 查找。交叉编译时也需要目标平台的库。Linux 运行时需要可用的系统密钥库，例如 GNOME Keyring 或 KWallet。仅构建 Helper 时无需此依赖。
- 构建 Desktop 时需要 OpenSSL 3 或更新版本的 Crypto 开发库，用于验证 OAuth 登录的 OIDC 签名。交叉编译时需要对应目标平台的库。
- MaoTL 及其 Asio 依赖。
- 构建 Desktop 时还需要 Rust 和 Cargo（已验证 Rust 1.100），用于 Merman 静态库。仅构建 Helper 不需要 Rust 或 Markdown 依赖。

已验证的环境为 GCC 16、CMake 4.5 和 Qt 6.12。根 CMake 文件声明最低版本为 3.25，实际版本还需要支持 C++26 工具链。

项目通过 `GenericDefines.hpp` 中的 `static_assert` 拒绝原生 MSVC 编译器的所有版本，因为当前项目依赖 C++26 静态反射。使用 Clang 前端的工具链仍需具备项目要求的反射支持。

## 支持平台

当前项目标记支持的目标平台为：

- `win`（Windows）
- `linux`（Linux）
- `android`（Android，最小 API 级别默认 `android-28`，默认 ABI 为 `arm64-v8a`）

根 CMake 文件通过 `LYRALAB_SUPPORTED_PLATFORMS` 与 `LYRALAB_TARGET_PLATFORM` 校验并筛选 `src/` 下的平台子目录。其他目标平台会在配置阶段报错退出。

## 构建完整项目

Linux 和 Windows 桌面构建需要 `ExtensionSDK` 子模块。首次克隆或切换主仓库版本后，在仓库根目录执行以下命令。第一步只取 SDK，跳过体积较大的 ONLYOFFICE 子模块。Android 和单独构建 Helper 可省略这一步。

```sh
git submodule update --init -- ExtensionSDK
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
./build/bin/LyraLab
```

默认生成 `build/bin/LyraLab` 和 `build/bin/LyraLabHelper`。Linux 和 Windows 同目录还会生成 `LyraLabExtensionHost`。Windows 下可执行文件带有 `.exe` 后缀。

### 内嵌 ONLYOFFICE

Linux x86_64 Desktop 默认开启 `LYRALAB_BUNDLE_OFFICE`，需要 Qt 6.8+ WebEngineWidgets。完成常规编译后，在安装或打包前执行以下命令。首次构建需要联网，依赖、子模块更新及断网验收见 [ONLYOFFICE 源码构建与打包](onlyoffice-source-build.md)。

```sh
cmake --build build --target office_runtime
ctest --test-dir build -R office --output-on-failure
```

应用只在可执行文件旁的 onlyoffice 目录查找资源。首次使用时由包内 allfontsgen 创建用户字体缓存。缺少资源时显示不可用，离线集成测试会跳过。无需本机安装 ONLYOFFICE、启动外部编辑器或连接 Document Server。关闭随包发布可配置 `-DLYRALAB_BUNDLE_OFFICE=OFF`，不影响已有资源的查找。

## Desktop 浏览器模块

`Desktop/src/page/` 和 `Desktop/src/window/` 分别编译为 `Page` 和 `Window` 静态库。关闭浏览器模块仍保留窗口管理、页面基类和主窗口的 Helper 控件。

`Desktop/src/browser/` 编译为 `Browser` 对象库，直接链接进 `Desktop`。从[启动页](pages.md#启动页与混合标签)输入网址或点击 **Web page** 即可在当前窗口打开网页。Helper-only 构建跳过该模块。Android 默认关闭，可按需启用。已有构建环境尚未安装浏览器依赖时，可用 `-DLYRALAB_BUILD_BROWSER=OFF` 关闭。

在完成常规 Desktop 配置后，可单独编译模块和测试。

```sh
cmake --build build --target Browser browser_test browser_cdp_test
ctest --test-dir build -R '^browser_(navigation|cdp)$' --output-on-failure
```

**Windows x64** 建议使用 MSYS2 UCRT64 环境的 MinGW-w64 GCC 16、Qt 6、OpenSSL、CMake 和 Ninja，所有 C++ 库保持同一套工具链。MaoTL 传递 [GCC 16 的反射编译选项](https://gcc.gnu.org/gcc-16/changes.html) `-freflection`。完整 Desktop 仍需 Cargo 和 `x86_64-pc-windows-gnu` Rust 标准库。

```sh
# 在 MSYS2 UCRT64 终端安装 C++ 依赖
pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,qt6-base,qt6-svg,openssl}
cmake -S . -B build-win -G Ninja -DCMAKE_CXX_COMPILER=g++
cmake --build build-win --target Browser browser_test browser_cdp_test
```

[Qt WebEngine 不支持 MinGW](https://doc.qt.io/qt-6/qtwebengine-platform-notes.html)，[Qt WebView 的 Windows 插件也要求 MSVC](https://github.com/qt/qtwebview/blob/dev/src/webview/configure.cmake)。Windows 后端直接调用 WebView2 COM 接口。[Browser.cmake](../cmake/Browser.cmake) 下载并校验 Microsoft.Web.WebView2 1.0.3537.50，离线时可用 `-DFETCHCONTENT_SOURCE_DIR_WEBVIEW2=<已解压的 NuGet 包根目录>`。构建会把对应架构的 `WebView2Loader.dll` 复制到程序旁，安装时将它和 SDK 许可证纳入 `desktop` 组件。渲染网页还需目标机安装 [WebView2 Runtime](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/distribution)。

**Android** 在下方 [Android 交叉构建](#android-构建与工具链) 的 CMake 配置命令中增加 `-DLYRALAB_BUILD_BROWSER=ON`，需要目标 ABI 的 Qt 6.11 或更新版本及 WebView 模块。Android 后端链接 `Qt6::WebView`，不编译 CDP，也不依赖 WebEngineWidgets、WebSockets 或远程调试服务。参见 [Android WebView 工具](pages.md#android-webview-工具)。

**Linux** 安装 Qt 6.6 或更新版本配套的 WebEngine Widgets、WebSockets 开发包及 WebEngine 运行资源。发布时需要随 Qt 部署 QtWebEngineProcess、资源和语言包，或依赖发行版安装的 Qt WebEngine。

[CDP 接口](architecture.md#cdp-公共接口) 在 Windows 直接使用 WebView2，不需要监听端口。Linux 默认不开启调试服务。需要 CDP 时，在启动使用该模块的程序前设置以下环境变量，端口可替换为本机空闲端口。

```sh
export QTWEBENGINE_REMOTE_DEBUGGING=127.0.0.1:9222
export QTWEBENGINE_CHROMIUM_FLAGS="--remote-allow-origins=http://127.0.0.1"
```

[Qt WebEngine 调试服务](https://doc.qt.io/qt-6/qtwebengine-debugging.html) 会向可访问该端口的本机进程提供页面控制能力，仅在受信任的调试环境中启用。上述变量仅配置调试服务，不会创建浏览器窗口。`browser_cdp` 测试自行选取临时回环端口，无需手工设置。

### Markdown 与 Mermaid 依赖

Desktop 使用固定版本的 [md4qt 5.5.0](https://github.com/KDE/md4qt/tree/v5.5.0) 和 [Merman 0.9.3](https://crates.io/crates/merman/0.9.3)。

- md4qt 由 `cmake/Markdown.cmake` 使用 FetchContent 下载指定源码及校验 SHA256，然后直接编译 Qt Core 静态库，无需额外安装 KDE Frameworks 或 ECM。也可以通过 `FETCHCONTENT_SOURCE_DIR_MD4QT` 指定对应源码目录。
- Merman 的 Rust bridge 位于 `Desktop/merman/`，Cargo 依赖由 `Cargo.lock` 固定。默认使用构建目录中的 `cargo-home` 和 `merman-target`，可通过 `LYRALAB_CARGO_HOME` 指定已有 Cargo 缓存。它启用了全部图类型、SVG 及 Cytoscape 布局，未启用 ELK、数学公式扩展或 Rust 侧光栅导出。Rust bridge 还使用固定版本的 usvg 0.47.0，将 SVG 的复杂 CSS 和文字规范化为 QtSvg 兼容的矢量样式及路径。
- 首次完整构建需要下载上述依赖，后续使用缓存。运行 Markdown 渲染器不需要安装 Cargo、Node.js 或浏览器。

交叉编译时需要对应的 Rust 标准库目标。Android 根据 `ANDROID_ABI` 自动映射 Rust target（例如 `arm64-v8a` 对应 `aarch64-linux-android`）；Windows GCC 默认选择对应位宽的 GNU Rust target。其他交叉编译环境通过 `-DLYRALAB_RUST_TARGET=<triple>` 指定。使用 Rustup 的环境可以通过 `rustup target add <triple>` 安装目标。

## 单独构建 ExtensionSDK

[独立 SDK 仓库](https://github.com/huy264128-netizen/LyraLabExtensionSDK) 提供 C ABI v1、C++17 包装、清单 Schema 和示例。使用 CMake 3.25 以上、C99 和 C++17 编译器就能独立运行测试，无需 Qt、MaoTL 或静态反射。从 LyraLab 根目录执行以下命令。

```sh
git submodule update --init -- ExtensionSDK
cmake -S ExtensionSDK -B build-extension-sdk -G Ninja
cmake --build build-extension-sdk
ctest --test-dir build-extension-sdk --output-on-failure
cmake --install build-extension-sdk --prefix "$PWD/build-extension-sdk/stage"
```

仅安装头文件、示例源码与 CMake 配置时，独立配置可加 `-DLYRALAB_BUILD_EXTENSION_EXAMPLES=OFF`。在已配置的 Linux 或 Windows 桌面构建中，也可用 `cmake --install build --component extension-sdk --prefix "$PWD/build/sdk"`。扩展工程使用 `find_package(LyraLabExtensionSDK 1 CONFIG REQUIRED)`。默认桌面分包含 `LyraLabExtensionHost`，SDK 和示例库只供开发时使用。

启用桌面测试时，`cmake --build build --target extension_host_test` 会同时构建宿主和两个 SDK 示例。运行 `ctest --test-dir build -R '^extension_host$' --output-on-failure` 可验证真实子进程的加载、初始化、调用和清理。

升级 SDK 时，先在独立仓库发布兼容版本，再在 `ExtensionSDK` 中检出目标标签，运行以上测试后在主仓库提交 `git add ExtensionSDK` 暂存的版本指针。日常构建使用主仓库固定的提交。

## 单独构建 Helper

使用独立的构建目录可以保留完整项目的配置。

```sh
cmake -S . -B build-helper -G Ninja -DLYRALAB_BUILD_DESKTOP=OFF
cmake --build build-helper
ctest --test-dir build-helper --output-on-failure
```

该配置只需要 Qt Core，仍会编译 General，并且默认构建测试程序。

## Android 构建与工具链

项目提供 [`cmake/toolchains/android.cmake`](../cmake/toolchains/android.cmake) 作为 Android 交叉编译工具链入口。它会自动从 CMake 参数或环境变量解析 NDK、SDK、Qt for Android 与 host Qt 路径，默认设置 `ANDROID_ABI=arm64-v8a`、`ANDROID_PLATFORM=android-28`、`ANDROID_STL=c++_shared` 并关闭 `CMAKE_CXX_SCAN_FOR_MODULES`。

> **编译器说明**：LyraLab 依赖 C++26 静态反射。如果默认 Android NDK Clang 尚未支持项目所需的反射特性，可以通过 `LYRALAB_ANDROID_C_COMPILER`、`LYRALAB_ANDROID_CXX_COMPILER` 与 `LYRALAB_ANDROID_CXX_FLAGS` 指定支持 C++26 反射的交叉编译器及额外参数。

### 构建单 ABI APK（含打包 Helper）

```sh
cmake -S . -B build-android -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/android.cmake \
  -DLYRALAB_ANDROID_NDK=/path/to/android-ndk \
  -DANDROID_SDK_ROOT=/path/to/android-sdk \
  -DLYRALAB_QT_ANDROID_DIR=/path/to/Qt/6.12/android_arm64_v8a \
  -DQT_HOST_PATH=/path/to/Qt/6.12/gcc_64 \
  -DANDROID_ABI=arm64-v8a
cmake --build build-android --target Desktop_make_apk
```

构建时会将 `Helper` 作为独立可执行文件以 `libs/<abi>/libLyraLabHelper.so` 暂存到 Android 包源目录中（而非放入 `QT_ANDROID_EXTRA_LIBS`，避免 Qt 在启动时对其调用 `System.loadLibrary()`），并配合 [`Desktop/android/AndroidManifest.xml`](../Desktop/android/AndroidManifest.xml) 中的 `android:extractNativeLibs="true"` 保留可执行权限。

### 构建多 ABI AAB 或仅构建 Helper

多 ABI AAB 构建可在配置时传入 `-DQT_ANDROID_ABIS="arm64-v8a;armeabi-v7a;x86_64"`，然后执行 `--target Desktop_make_aab`。

仅构建 Android `Helper` 可执行文件：

```sh
cmake -S . -B build-android-helper -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/android.cmake \
  -DLYRALAB_ANDROID_NDK=/path/to/android-ndk \
  -DLYRALAB_QT_ANDROID_DIR=/path/to/Qt/6.12/android_arm64_v8a \
  -DQT_HOST_PATH=/path/to/Qt/6.12/gcc_64 \
  -DLYRALAB_BUILD_DESKTOP=OFF
cmake --build build-android-helper
```

Android 目标默认将 `BUILD_TESTING` 设为 `OFF`，避免在交叉编译时尝试运行主机测试；如需编译测试可执行文件可显式传入 `-DBUILD_TESTING=ON`。

## 安装与分包

[`cmake/Packaging.cmake`](../cmake/Packaging.cmake) 使用 CMake Install Component 与 CPack 将构建产物拆分为 `desktop` 与 `helper` 两个组件：

- 默认开启 `LYRALAB_PACKAGE_SPLIT=ON`，生成独立分包。
- Linux 默认生成器为 `TGZ`（可通过 `-G DEB` / `-G RPM` 切换），Windows 默认为 `ZIP`，Android 下 CPack 负责独立 `helper` 分包（完整应用包通过 `Desktop_make_apk` / `Desktop_make_aab` 生成）。
- 如需在 Windows/Linux 安装与打包时收集 Qt 运行时依赖，可传入 `-DLYRALAB_DEPLOY_QT=ON`。

```sh
cpack --config build/CPackConfig.cmake -B dist
# 仅打包单个组件
cpack --config build/CPackConfig.cmake -D CPACK_COMPONENTS_ALL=helper -B dist
# 合并为单个压缩包
cmake -S . -B build -DLYRALAB_PACKAGE_SPLIT=OFF
cpack --config build/CPackConfig.cmake -B dist
```

## CMake 配置项

| 变量 | 默认值 | 说明 |
| --- | --- | --- |
| `LYRALAB_TARGET_PLATFORM` | 自动解析 | 当前目标平台：`win`、`linux` 或 `android` |
| `LYRALAB_BUILD_DESKTOP` | `ON` | 是否构建桌面应用 |
| `LYRALAB_BUILD_EXTENSION_EXAMPLES` | SDK 独立构建和桌面测试开启 | 生成 `text_stats` 和 `markdown_quote`。宿主测试直接加载这两个库 |
| `LYRALAB_BUILD_BROWSER` | Windows/Linux Desktop 为 `ON`，Android 为 `OFF` | 在 Desktop 中编译浏览器模块 |
| `LYRALAB_MAOTL_DIR` | `../MaoTL`（相对于仓库根目录） | MaoTL 源码目录 |
| `LYRALAB_RPC_BLOCK_SIZE` | `16384` | RPC 接收及发送 Block 的字节数，由 MaoTL 模板在编译期选择 |
| `LYRALAB_PACKAGE_SPLIT` | `ON` | 是否按 `desktop` / `helper` 组件拆分 CPack 包 |
| `LYRALAB_BUNDLE_OFFICE` | Linux x86_64 Desktop 默认 ON | 安装随包 Office，打包前构建 office_runtime |
| `LYRALAB_DEPLOY_QT` | `OFF` | 在非 Android 安装/打包阶段是否调用 Qt 部署脚本收集运行时依赖 |
| `LYRALAB_ANDROID_NDK` | 环境变量回退 | Android NDK 路径 |
| `LYRALAB_QT_ANDROID_DIR` | `$ENV{QT_ANDROID_DIR}` | Qt for Android 安装前缀 |
| `LYRALAB_ANDROID_CXX_COMPILER` | 空 | 可选覆盖 Android C++ 编译器（用于 C++26 反射工具链） |
| `LYRALAB_ANDROID_C_COMPILER` | 空 | 可选覆盖 Android C 编译器 |
| `LYRALAB_ANDROID_CXX_FLAGS` | 空 | 可选附加到 Android `CMAKE_CXX_FLAGS_INIT` 的编译参数 |
| `LYRALAB_ANDROID_PACKAGE_NAME` | `org.lyralab.desktop` | Android 应用包名 |
| `LYRALAB_ANDROID_MIN_SDK_VERSION` | `28` | Android `minSdkVersion` |
| `LYRALAB_ANDROID_TARGET_SDK_VERSION` | `35` | Android `targetSdkVersion` |
| `LYRALAB_ANDROID_VERSION_CODE` | `1` | Android `versionCode` |
| `BUILD_TESTING` | Android 为 `OFF`，其余为 `ON` | 是否构建和注册 CTest 测试 |
| `CMAKE_BUILD_TYPE` | 由构建配置决定 | Ninja 单配置构建的类型，例如 `Debug`、`Release` |

### MaoTL 依赖

默认优先使用同级 `MaoTL` 源码目录，否则由 FetchContent 下载根 CMake 文件固定的提交版本。当前固定在 `2dd68f5e88c192133ccffe61358731b4a5f798cd`，支持通过模板配置网络 Block 大小。若使用本地源码，应选择包含该网络模板接口的版本。

可以通过以下命令指定本地源码目录。

```sh
cmake -S . -B build -DLYRALAB_MAOTL_DIR=/path/to/MaoTL
```

在新的构建目录中，将 `LYRALAB_MAOTL_DIR` 设为空可以使用固定版本。如果已有 `FETCHCONTENT_SOURCE_DIR_MAOTL` 缓存，也需要清除该覆盖项。

## clangd 与编辑器

配置项目后，CMake 会生成 `build/compile_commands.json`。

在 Linux x86_64 构建主机上，如果当前 MaoTL 源码目录包含 `clangd` 和 `.clangd-support/`，CMake 会将它们符号链接到构建目录。Zed 通过 [.zed/settings.json](../.zed/settings.json) 使用 `./build/clangd`。

[.clangd](../.clangd) 指定编译数据库位置，并为 Bloomberg clang-p2996 调整反射选项及标准库头文件路径。配套 libc++ 用于编辑器解析，GCC 实际构建使用 libstdc++。

先完成 CMake 配置，再启动或重启语言服务器。MaoTL 缺少配套工具文件时，项目仍可通过支持反射的编译器构建，Zed 的自定义 clangd 则需要相应工具文件。

## 测试

| CTest 名称 | 验证内容 |
| --- | --- |
| `stdio_ping` | 启动 Helper，验证连续 RPC、活连接响应、分帧限制和跨线程 Packet 移交 |
| `maotl_reflection` | 通过 MaoTL 反射查找静态方法 `ping`，调用它并验证协议响应 |
| `qstring_serde` | QString 序列化、嵌套结构、边界校验及 RPC 返回值 |
| `qt_async_rpc` | QFuture 异步 RPC、多请求关联、超时和进程重启 |
| `browser_webview` | 安装 Qt 6.11+ WebView 和对应 WebEngine 插件的 Linux 构建，独立编译 Android 适配器，验证工具注册、真实 DOM、锚点与历史导航、元素操作、快照、等待、撤销和关页 |
| `browser_cdp` | CDP 反射、请求匹配、超时、关闭、工具掩码、跨 Agent 隔离、撤销后的队列与回调，Linux 另测真实 DOM、跨窗口移动、键盘编辑、表单 POST、弹窗、离开确认、动作排队、快照及截图附件 |
| `window_reorder` | 横排和竖排标签拖动、地址栏草稿保留、移动端长按排序、滑动与短按、边缘自动滚动、取消拖动和跨布局顺序 |
| `window_layout` | 四种窗口布局、标签排序、地址栏草稿、侧栏和移动选页器复用、标签悬停预览、缩略图缓存和异步回调顺序、选页和关闭 |
| `provider_settings` | 模拟异步密钥库，验证 API Key 保存、恢复、地址绑定、拒绝访问、重试、删除及环境连接隔离 |
| `provider_tool` | 本机模拟 Responses API，验证环境配置、实际 Agent 工具执行、第二轮请求与最终回复 |
| `chatgpt_oauth` | 模拟授权和异步密钥库，验证回调、旧版凭证迁移、重启恢复、刷新令牌轮换和退出清理 |
| `window_lifecycle` | 验证启动页、混合标签、拖出成窗和跨布局合并、工具栏切换、URI 模式、按 ID 寻址和关窗清理 |
| `page_identity` | 编译期页面类型、跨类型的实例 ID 分配、移动和销毁页面后的身份约束 |
| `browser_navigation` | 浏览器地址解析、导航反射代理、窗口索引、跨窗口移动、切换与关闭，Linux 还验证离屏网页、JavaScript 渲染、固定标签、收藏、缩放和独立配置 |
| `platform_defines` | 校验 `GenericDefines.hpp` 中的受支持平台标记及与目标平台一致性 |

测试程序位于 `tests/`，通过 `tests/CMakeLists.txt` 注册。提交前运行 CTest，涉及 General 或 Helper 时同时验证 Helper-only 配置。

源码的递归收集和平台目录规则见[跨平台开发](platform.md)。

### DeepSeek 工具测试

在已启用桌面和测试的非 Android 构建中运行。以下 CTest 只使用本地测试数据和回环服务，即使已经设置真实密钥也不会请求 DeepSeek。

```sh
cmake --build build --target provider_settings_test provider_tool_test chat_page_test
ctest --test-dir build -R '^(provider_settings|provider_tool|chat_page)$' --output-on-failure
```

要单独验证线上调用，先按[环境变量配置 Provider](pages.md#环境变量配置-provider)的示例在 Bash 中静默读取并导出 `DEEPSEEK_API_KEY`，或通过密钥管理器注入。显式运行以下命令会使用 API 额度。缺少密钥时测试报错退出。

```sh
QT_QPA_PLATFORM=offscreen ./build/bin/provider_tool_test --live-deepseek
```

[测试程序](../tests/provider_tool.cpp) 固定选择 `deepseek-flash` 和 `https://api.deepseek.com/responses`，忽略自定义地址和模型。通过桌面模型选择器和 SessionManager 绑定真实 Provider，使用临时目录和模拟密钥库，关闭记忆注入与运行记录。只注册无副作用的 `read_fixture`，最多执行一轮工具和两轮模型请求，每轮最多 512 个输出 token。模型应使用参数 `{"slot":17}` 调用一次工具，程序检查非空调用 ID、匹配的结果及最终精确回复 `MINT-70429`。该值只通过工具返回。测试不输出请求头、密钥或服务端原始错误。
