# LyraLab

基于 Qt 6 和 C++26 的跨平台 Agent 实验项目，当前标记支持 **Windows (`win`)**、**Linux (`linux`)** 与 **Android (`android`)**。

- General 是共用静态库，负责消息编码与协议处理。
- Desktop 是 Qt Widgets 客户端入口，打开窗口时不启动 Helper。
- [启动页](docs/pages.md#启动页与混合标签)提供聊天、网页和 Office 入口，点击 + 或按 Ctrl+T 即可在同一个窗口混排不同类型的标签。
- 主窗口点击 **New chat** 打开[聊天输入栏](docs/pages.md#聊天输入栏)，支持多行输入、文件引用和独立标签。通过 [Sessions 选单](docs/pages.md#会话选单与-processing-状态) 跨窗口切换会话和查看处理状态。关闭标签后仍可找回会话，退出应用后本地草稿和消息清空。选择模型后，发送文字会调用会话主 Agent，支持流式回复及[页面管理工具](docs/pages.md#页面管理工具)。未选模型时仅在本地显示消息。见[聊天 TODO](docs/pages.md#聊天-todo)。
- Desktop 内的 [Browser 模块](docs/build.md#desktop-浏览器模块) 提供网页标签，可从工具栏选择[水平、垂直、移动或大屏移动布局](docs/pages.md#四种窗口布局)。Windows 使用 WebView2，Linux 使用 Qt WebEngine，Android 可选用系统 WebView。前台 Agent 可通过[网页工具](docs/pages.md#网页工具)操作自己持有的网页。桌面端使用 CDP，Android 提供独立的 [WebView 工具集](docs/pages.md#android-webview-工具)。
- Helper 是只依赖 General 和 Qt Core 的控制台入口，当前以普通权限运行，仅支持 ping。尚未接入提权、插件或模型。

## 开发文档

| 文档 | 内容 |
| --- | --- |
| [项目架构](docs/architecture.md) | 模块职责、目录结构、依赖关系和进程运行流程 |
| [Dreaming 与跨会话记忆](docs/dreaming.md) | 后台整理、记忆注入、版本恢复、可靠性边界与 TODO |
| [Window、Page 与 Agent](docs/pages.md) | 窗口管理、页面寻址、跨窗口移动、持有关系和工具可见性 |
| [Android 浏览器选型](docs/android-browser.md) | Qt WebView、原生 WebView、GeckoView 与 Agent 网页操作的能力边界 |
| [ONLYOFFICE 源码构建与打包](docs/onlyoffice-source-build.md) | 子模块固定版本、构建依赖、字体缓存与上游升级 |
| [内嵌 ONLYOFFICE](docs/onlyoffice-desktop-bridge.md) | 离线打开和保存、C++ 通信桥、[运行资源配置](docs/build.md#内嵌-onlyoffice) |
| [文本与 Office 编辑器选型调研](docs/editor-selection.md) | ONLYOFFICE 离线接入、窗口内嵌、版本保存和上游同步方案 |
| [原生扩展 SDK](https://github.com/huy264128-netizen/LyraLabExtensionSDK) | C ABI v1、C99 和 C++17 示例、[独立构建与宿主测试](docs/build.md#单独构建-extensionsdk) |
| [构建与工具链](docs/build.md) | CMake 配置、MaoTL 依赖、clangd 和测试 |
| [跨平台开发与编译期信息](docs/platform.md) | 平台目录筛选、条件编译和 `GenericDefines.hpp` 字段说明 |
| [标准流协议](docs/protocol.md) | MaoTL 二进制 RPC 消息格式、接口、错误码和退出码 |
| [开发约定](docs/development.md) | LLVM 格式、Qt Views、MaoTL 反射及提交规范 |

## 构建与测试

使用支持 C++26 的编译器、CMake 和 Ninja。本机验证环境为 GCC 16、CMake 4.5 和 Qt 6.12。

```sh
git submodule update --init -- ExtensionSDK
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
./build/bin/LyraLab
```

单独构建 Helper 时可以在配置阶段传入 `-DLYRALAB_BUILD_DESKTOP=OFF`，无需 Qt Widgets。clangd 默认读取 build 下的编译数据库。

通过[环境变量配置 Provider](docs/pages.md#环境变量配置-provider) 可在当前进程使用 DeepSeek、Responses API 或 Gemini。已注入 `DEEPSEEK_API_KEY` 时，用 `LYRALAB_PROVIDER=deepseek ./build/bin/LyraLab` 启动，在 **New chat → Model** 中点击 **Select**。普通 CTest 不调用线上模型，实测入口见 [DeepSeek 工具测试](docs/build.md#deepseek-工具测试)。

## 标准流协议

使用 MaoTL 的二进制 RPC 和分块收发缓冲区，通过 stdin 和 stdout 传输请求和响应。消息采用 4 字节小端总长度头及 serde 编码的 RPC 载荷，日志保留给 stderr。请求 ID、命令 ID 和错误码均为 uint64_t。

LyraLab 默认使用 16 KiB Block，可以通过 `-DLYRALAB_RPC_BLOCK_SIZE=4096` 等 CMake 参数修改。每帧含包头最多 65,536 字节。超长、截断或外层 RPC 消息无效时 Helper 返回 2，正常 EOF 返回 0。当前 ping 的请求帧为 28 字节，响应帧为 40 字节。

## 源码与反射工具链

各模块实现和私有头放在各自的 `src/`，对外业务头文件放在 `General/include/LyraLab/`。通用编译期信息由 `General/include/GenericDefines.hpp` 提供。独立的 `tests/stdio.cpp` 直接启动 Helper，可在关闭 Desktop 时测试。

三个模块的 CMake 自动递归收集 `src/` 下的 C++ 源文件和私有头文件。任意层级的 `win/`、`linux/` 和 `android/` 目录分别仅在目标平台为 Windows、Linux 和 Android 时参与构建。大量平台相关代码放在对应的平台目录，由 CMake 选择编译；少量平台差异直接使用条件编译宏处理。

Android 交叉编译入口位于 `cmake/toolchains/android.cmake`，安装与 CPack 分包规则位于 `cmake/Packaging.cmake`。详细用法见[构建与工具链](docs/build.md)。

General 公开链接 MaoTL::MaoTL，继承其反射选项和 Asio 依赖。默认优先使用同级 MaoTL 源码，找不到时通过 FetchContent 下载固定提交。在新的构建目录中传入 `-DLYRALAB_MAOTL_DIR=` 可使用固定版本。Linux x86_64 下，CMake 默认从 MaoTL 源码目录链接 Bloomberg clang-p2996 的 clangd 和配套头文件到 build。其他位置可用以下命令指定。

```sh
cmake -S . -B build -DLYRALAB_MAOTL_DIR=/path/to/MaoTL
```

Zed 读取 `.zed/settings.json` 中的 `./build/clangd`。先配置工程，再重启语言服务器。此配置依赖 MaoTL 工具文件，缺少时仍可编译，但 Zed 的自定义 clangd 无法启动。配套 libc++ 仅用于编辑器解析，实际 GCC 构建使用 libstdc++。
