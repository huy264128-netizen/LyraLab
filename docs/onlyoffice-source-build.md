# ONLYOFFICE 源码构建与随包发布

Linux x86_64 上，LyraLab 从 [DesktopEditors v10.0.0](https://github.com/ONLYOFFICE/DesktopEditors/tree/daf8c6948148827201b2907ac1134d222fbfa7b4) 固定的源码构建桌面 SDK、Web UI 和原生转换器。Qt WebEngine 加载随包网页，[C++ 离线桥](onlyoffice-desktop-bridge.md) 调用包内程序。构建和运行都不需要安装 Desktop Editors。

## 构建和验收

在项目根目录运行。首次构建需要联网获取源码、npm 包及第三方库。普通 CMake 配置、主程序编译和 Helper 分包不会自动下载 Office。Linux x86_64 桌面包默认要求已装配的资源，缺少时安装或打包失败。明确不需要随包发布时设置 `-DLYRALAB_BUNDLE_OFFICE=OFF`。

```sh
cmake -S . -B build -G Ninja -DLYRALAB_BUNDLE_OFFICE=ON -DBUILD_TESTING=ON
cmake --build build
JOBS=6 cmake --build build --target office_runtime
ctest --test-dir build --output-on-failure
(cd build && cpack -G TGZ)
bash tools/onlyoffice/verify.sh build build/*-desktop.tar.gz
```

- 除[主项目工具链](build.md)和 Qt 6.8+ WebEngineWidgets，构建机需有 Git、Bash、curl、tar、bzip2、Python 3、Perl、Node.js、npm、GNU Make、GCC/G++、Clang、LLD、qmake6、libheif 开发头文件及图像编解码库。当前适配 Arch Linux 的 `/usr/include/libheif` 和合并的 `/usr/lib` 布局。测试机使用系统 Qt，另需 bubblewrap 和允许非特权用户命名空间的内核。未验证其他发行版、Windows、Android 或跨架构构建。
- [验收脚本](../tools/onlyoffice/verify.sh) 解压实际 desktop 包，把构建出的测试程序放到 LyraLab 旁，断网并只读挂载应用目录，隐藏 /opt、原 HOME 和构建树。检查 x2t 和 allfontsgen 的动态库，启动主程序 3 秒，再独立运行 DOCX、XLSX、PPTX、PDF 的编辑、连续保存和重开测试。缺资源返回 77 也算失败。测试通过 SDK 操作，没有模拟键鼠或验证复杂文档保真。
- 这次 desktop 压缩包约 281 MiB，Helper 只有 LyraLabHelper。Qt、glibc 和 C++ 运行库仍需匹配目标系统。Qt 部署另见 [安装与分包](build.md#安装与分包)。

## 用四个顶层 submodule 固定输入

| LyraLab 下的路径，均位于 `third_party/onlyoffice/` | 首个提交 | 用途 |
| --- | --- | --- |
| [DesktopEditors](https://github.com/ONLYOFFICE/DesktopEditors/tree/daf8c6948148827201b2907ac1134d222fbfa7b4) | `daf8c69` | 官方发布标签固定 core、sdkjs、web-apps、dictionaries、desktop-sdk |
| [build_tools](https://github.com/ONLYOFFICE/build_tools/tree/5a1f4bf174a4c8fe927625d7aba02e6306552446) | `5a1f4bf` | 独立选择的构建工具，其 version 文件为 10.0.0 |
| [core-fonts](https://github.com/ONLYOFFICE/core-fonts/tree/7030c6681fb5bbed560675cb42422f91df15d5c9) | `7030c66` | 字体源文件及相关许可 |
| [document-templates](https://github.com/ONLYOFFICE/document-templates/tree/0a52fb76fa53fddf7d70da28878537cde3d29421) | `0a52fb7` | new/default 及语言目录的空白模板 |

[build.sh](../tools/onlyoffice/build.sh) 按需初始化四个顶层和五个嵌套子模块。官方聚合仓库中 web-apps 的 URL 使用旧别名，脚本对该次 Git 调用指定公开仓库 [web-apps](https://github.com/ONLYOFFICE/web-apps)，保留原 gitlink。跳过 desktop-apps 和 CEF 桌面外壳。

[prepare.sh](../tools/onlyoffice/prepare.sh) 校验 Git 索引和检出版本，用 git archive 导出到 build/office-src-10 的并列目录，忽略工作区未提交的修改。所有生成和兼容性调整只发生在导出目录。随包的 sources.lock 列出九个提交。可运行 `bash tools/onlyoffice/prepare.sh --lock` 查看当前版本。

## 构建边界

1. 用 build_tools 配置 core、linux_64 和 update=0。运行 sdkjs 的 build.py --desktop、Web 翻译合并、npm ci 和 Grunt。保留上游 sdkjs 仓库中的字体和 PDF WASM，未重新编译这些二进制。用 index.html.desktop 作为入口。
2. [dependencies.sh](../tools/onlyoffice/dependencies.sh) 校验直接下载的归档，编译 Boost 1.72、ICU 74.2 和 OpenSSL 1.1.1w，准备 Asio、Apple 格式库等，调用 core 的依赖脚本。使用独立的 libv8-node 16.20.0.0 预编译静态库及系统图像库。构建并非所有第三方组件都从源码重编。升级前需评估这些旧依赖，尤其是 V8 和 OpenSSL。
3. [native.py](../tools/onlyoffice/native.py) 根据上游 sln.json 顺序调用 qmake6、Clang 和 LLD，跳过 docbuilder、插件管理器和独立加密工具。针对该 V8 构建关闭指针压缩和上游自定义内存限制，使用 V8 默认分配机制。每个工程的日志在 build/office-src-10/deps 下。
4. [stage.py](../tools/onlyoffice/stage.py) 组装 Web UI、SDK、本地图片、空白模板、字体、词典、转换器和动态库，生成 DoctRenderer.config。用 allfontsgen 和 allthemesgen 构建主题与缩略图，移除构建机字体索引和主题生成程序，再将临时目录整体移至 build/bin/onlyoffice。保留 allfontsgen 供首次运行使用。
5. [安装规则](../cmake/Packaging.cmake) 只向 desktop 组件复制 bin/onlyoffice。运行时按应用目录、sources.lock 和系统字体族列表计算缓存键，在用户缓存的临时目录生成 AllFonts.js 和 font_selection.bin，校验后改名发布。更换安装目录后会生成新缓存。

## 跟随上游

在干净子模块中切换到目标发布标签，按新 gitlink 更新五个嵌套仓库。配套 build_tools、core-fonts 和 document-templates 由项目另行选定。检查 build_tools/version、sln.json、V8 ABI 和 SDK 的 Local 接口。示例中的 TAG 需设置为目标标签。

```sh
base=third_party/onlyoffice
tree=$base/DesktopEditors
git -C "$tree" fetch origin "refs/tags/$TAG:refs/tags/$TAG"
git -C "$tree" checkout --detach "$TAG"
git -C "$tree" -c submodule.web-apps.url=https://github.com/ONLYOFFICE/web-apps.git \
    submodule update --init --checkout -- core sdkjs web-apps dictionaries desktop-sdk
git add -- "$tree" "$base/build_tools" "$base/core-fonts" "$base/document-templates"
bash tools/onlyoffice/prepare.sh --lock
```

升级源码、依赖或脚本时使用全新的构建目录，从头执行上方构建和验收。已有运行目录按源码版本复用，脚本或系统库的变化不会自动触发重编。回退时同时恢复 gitlink、构建脚本及配套产物。不要逐个跟踪嵌套仓库的分支头。

分发前对照[官方许可说明](https://www.onlyoffice.com/license-faq.aspx)核对源码提供方式、标识、字体、模板、词典和第三方库的再分发条件。包内收集的许可证文件仅供核对。
