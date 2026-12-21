# 跨平台开发与编译期信息

## 平台代码组织

项目约定，大量平台相关实现放在独立的平台目录中，由 CMake 选择参与编译。局部、少量的平台差异可使用条件编译宏。

根 CMake 文件中的 `lyralab_add_sources()` 为 General、Desktop 和 Helper 递归收集各自 `src/` 下的文件，识别 `.cpp`、`.cc`、`.cxx`、`.h`、`.hpp`、`.hh` 和 `.hxx` 后缀。`CONFIGURE_DEPENDS` 使 CMake 在构建时检查源文件增删。

Desktop 使用 `EXCLUDE "src/(browser|page|window)"` 跳过单独编译的子树。Page、Window 和可选的 Browser 分别使用对应的 `ROOT`，沿用同一套平台筛选规则。这样关闭浏览器模块时无需引入页面后端依赖。

任何目录层级中，完整目录名 `win`、`linux` 和 `android` 均按目标平台筛选。当前项目声明的受支持平台集合为 `LYRALAB_SUPPORTED_PLATFORMS`（`win`、`linux`、`android`），配置时会解析为 `LYRALAB_TARGET_PLATFORM`；其他目标平台会直接终止配置。

| 目录 | Windows 目标 | Linux 目标 | Android 目标 |
| --- | --- | --- | --- |
| 普通目录 | 编译 | 编译 | 编译 |
| `win/` | 编译 | 排除 | 排除 |
| `linux/` | 排除 | 编译 | 排除 |
| `android/` | 排除 | 排除 | 编译 |

`lyralab_add_sources()` 还会将模块自身的 `src/` 加入目标私有包含目录，因此平台目录中的实现可以直接 `#include "io/stdio.hpp"`、`#include "helper/helperLocator.hpp"` 等模块内公共头。

`Helper/src/` 和 `Desktop/src/` 当前采用以下目录布局。

```text
Helper/src/
├── main.cpp
└── io/
    ├── stdio.hpp
    ├── win/
    │   └── stdioPlatform.cpp
    ├── linux/
    │   └── stdioPlatform.cpp
    └── android/
        └── stdioPlatform.cpp

Desktop/src/
├── main.cpp
├── context/
├── window/
├── page/
├── browser/
├── app/
│   ├── mainWindow.hpp
│   └── mainWindow.cpp
└── helper/
    ├── helperLocator.hpp
    ├── win/
    │   └── helperLocator.cpp
    ├── linux/
    │   └── helperLocator.cpp
    └── android/
        └── helperLocator.cpp
```

共享接口放在公共目录，各平台实现分别实现对应接口。`win/`、`linux/` 和 `android/` 以外的源码会被所有受支持平台共同编译。新增其他目标平台时，应同步扩展 `LYRALAB_SUPPORTED_PLATFORMS` 及 `GenericDefines.hpp`。

CMake 的判断依据为 `WIN32`、`ANDROID` 与 `CMAKE_SYSTEM_NAME`，因此在交叉编译时仍按目标系统筛选。平台目录筛选只控制加入目标的源文件和私有头文件，公开头文件中的平台专属包含关系仍应由维护者正确组织。

小范围差异可以采用现有 Desktop 中处理可执行文件后缀的方式。

```cpp
auto path = QCoreApplication::applicationDirPath() + "/LyraLabHelper";
#ifdef Q_OS_WIN
path += ".exe";
#endif
```

当系统头文件或 API 只存在于特定平台时，使用平台目录或者 `#if` 条件编译保护对应代码。

## GenericDefines.hpp

[`General/include/GenericDefines.hpp`](../General/include/GenericDefines.hpp) 提供目标平台和编译环境的静态信息。所有字段均为 `inline constexpr`，由编译器预定义宏与标准库推导，无需链接额外实现。

```cpp
#include <GenericDefines.hpp>
```

所有字段位于 `platform` 命名空间。

### 操作系统与架构

| 字段 | 含义 |
| --- | --- |
| `os` | 目标操作系统名称，例如 `windows`、`linux`、`android`、`macos`、`freebsd`、`emscripten` 或其他 Apple 平台名称 |
| `isWindows` | Windows 目标 |
| `isLinux` | Linux 目标，Android 单独识别 |
| `isAndroid` | Android 目标 |
| `supportedPlatforms` | 当前项目声明的受支持平台名称数组（`windows`、`linux`、`android`） |
| `isSupportedPlatform` | 目标系统是否属于 `supportedPlatforms` |
| `isMacOS` | macOS 目标 |
| `isApple` | Apple 目标平台 |
| `arch` | 目标 CPU 架构，例如 `x86_64`、`x86`、`arm64`、`arm64ec`、`arm`、`riscv64`、`riscv32`、`ppc64`、`ppc`、`loongarch64`、`wasm64`、`wasm32` |
| `pointerBits` | 指针位宽，等于 `sizeof(void *) * CHAR_BIT` |
| `is32Bit`、`is64Bit` | 指针位宽是否为 32 或 64 位 |
| `endian` | 原生字节序，类型为 `std::endian` |
| `isLittleEndian`、`isBigEndian` | 原生字节序是否为小端或大端 |

无法识别的操作系统和架构返回 `unknown`。Apple 系统识别包括 macOS、iOS、tvOS、watchOS、visionOS 和 Mac Catalyst。指针位宽取决于目标 ABI，例如使用 32 位 ABI 的 64 位 CPU 仍可能具有 32 位指针。

### 编译器、语言与标准库

原生 MSVC 编译器会触发 `static_assert`，项目要求 C++26 静态反射支持。Clang 前端按 Clang 识别，包括使用 MSVC 兼容模式的 Clang。

| 字段 | 含义 |
| --- | --- |
| `compiler` | `gcc`、`clang`、`msvc` 或 `unknown` |
| `compilerMajor` | 编译器主版本号 |
| `compilerMinor` | 编译器次版本号 |
| `compilerPatch` | 编译器补丁或构建版本号 |
| `cppVersion` | 当前 C++ 语言模式，取自 `_MSVC_LANG` 或 `__cplusplus` |
| `standardLibrary` | `libstdc++`、`libc++`、`msvc-stl` 或 `unknown` |
| `standardLibraryVersion` | 标准库原始版本宏数值 |
| `assertionsEnabled` | 标准断言是否启用，由 `NDEBUG` 决定 |

编译器版本字段在无法识别编译器时为 `0`。标准库版本字段分别取自 `__GLIBCXX__`（日期格式）、`_LIBCPP_VERSION`、`_MSVC_STL_VERSION`，未知时为 `0`。版本字段保留工具链的原始编码，跨标准库比较时需要考虑编码差异。

`assertionsEnabled` 描述标准断言的编译状态。CMake 的 Debug 或 Release 模式与断言状态通常相关，但具体值取决于当前编译选项。

### 使用方式

编译期检查与常量分支可以直接读取上述字段。

```cpp
#include <GenericDefines.hpp>

static_assert(platform::pointerBits == sizeof(void *) * CHAR_BIT);

constexpr auto helperSuffix() {
  if constexpr (platform::isWindows) {
    return ".exe";
  } else {
    return "";
  }
}
```

`os`、`arch`、`compiler` 和 `standardLibrary` 是字符串指针常量，比较内容时使用 `std::string_view` 或对应的布尔字段。

```cpp
constexpr bool isClang = std::string_view{platform::compiler} == "clang";
```

这些信息描述编译产物的目标环境。实际运行设备的 CPU 特性、操作系统版本及可用运行资源应通过运行时接口查询。头文件能够识别某个目标平台也仅代表编译期识别能力，项目在该平台上的完整构建和运行仍需验证。

## 本地资源访问

`LyraLab/types.hpp` 中的 `lyra::types::resource` 接收 UTF-8 本地文件路径。Linux、Windows 和 Android 共用 Qt 的文件访问接口；Android 还接受已获得读取授权的 `content://` URI，直接交由 Qt 文件引擎处理。

`name()` 返回 UTF-8 文件名，`mimeType()` 根据文件名和内容识别 MIME 类型，`size()` 返回可选的字节数（顺序流可能未知）。`open()` 每次创建独立的只读 `QIODevice`，支持分块读取。无法打开资源时抛出异常。相对路径在构造时转换为绝对路径。资源对象保存位置，读取时获取当前数据，因此不保证文件内容快照。Android 读取授权由资源选择方负责维护。

Provider 负责服务相关的上传及编码逻辑。


## Desktop 应用目录

Desktop 在 `main.cpp` 中统一设置 Qt 应用名称、显示名称和组织名称为 `LyraLab`，应用版本来自 CMake 的项目版本。创建窗口之前，通过 `QStandardPaths::writableLocation()` 获取并创建以下应用专属可写目录：

| Qt 位置 | 用途 |
| --- | --- |
| `AppConfigLocation` | 持久化应用配置 |
| `AppLocalDataLocation` | 持久化本地应用数据，其 `Resources/` 子目录用于管理导入的资源 |
| `CacheLocation` | 可重新生成的缓存 |

各平台使用 Qt 返回的路径，后续模块应使用相同的标准位置访问数据。目录创建失败时，Desktop 在 stderr 输出诊断并终止启动。Helper 不依赖 Desktop 的目录初始化。

### ResourceManager

`Desktop/src/resource/resourceManager.hpp` 提供 Desktop 的持久化资源库接口。默认位置为 `AppLocalDataLocation/Resources`，也可以为独立的资源库指定目录。每个资源由两个文件组成，例如：

```text
Resources/
├── 550e8400-e29b-41d4-a716-446655440000
└── 550e8400-e29b-41d4-a716-446655440000.json
```

同名 JSON 保存元数据：

```json
{
  "filename": "document.pdf",
  "type": "application/pdf",
  "ref_count": 1,
  "storage": "hardlink"
}
```

- `importResource()` 在 Qt 线程池异步执行并返回 UUID。优先对本地普通文件创建硬链接，失败时通过 `QIODevice` 分块复制；Android content URI 直接使用复制路径。复制使用 `QSaveFile` 提交，元数据写入失败时清理新建的数据文件。
- `getResource()` 根据 UUID 读取元数据并返回资源对象，`name()` 和 `mimeType()` 采用元数据中的值。文件大小和数据读取仍由实际文件决定。UUID 对应的数据文件无扩展名。
- `retain()` 与 `release()` 更新持久化引用数量，导入成功时初始计数为 1。`SessionStore` 管理快照文件及从文件恢复的 Session 对 UUID 的独立引用。复制或销毁 C++ 资源对象不影响引用计数。调用方读取时应保持已有的持久化引用有效。
- 每个资源库使用 `QLockFile` 协调不同线程及进程，引用计数的读取、更新与删除在同一锁内完成，JSON 由 `QSaveFile` 原子提交。计数归零时先持久化零计数，再删除资源文件与元数据；删除失败时保留零计数元数据以便重试 `release()`。异常进程终止后孤立文件的扫描和清理暂未实现。

硬链接共享源文件的底层数据，删除源路径不会影响资源库中的链接，但直接修改源文件可能改变导入资源的内容。通过复制导入的资源独立于源文件。
