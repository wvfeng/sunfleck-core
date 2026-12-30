# 分发与候选包

Sunfleck 自有源码采用 [MIT](../LICENSE)。MIT 不替代外部依赖、操作系统字体及工具链的许可。

## 跨仓库发布顺序

各仓库可以独立发布，重大更新时再统一标签。发布前记录本次涉及的仓库、各自的标签和实际依赖的 Core SDK 标签，并逐仓准备 [GitHub Release 正文](#github-release-正文要求)。只推送计划内的仓库。

1. 如果需要新版 Core，先推送 Core 源码，再推送对应的版本标签。记录标签指向的提交。
2. **推送 Docs 或 DevTools 的源码和标签前，必须等待所依赖的 Core 构建成功。** 在 [Publish SDK](https://github.com/wvfeng/sunfleck-core/actions/workflows/release-sdk.yml) 中核对标签和提交，确认包括 `publish` 在内的工作流已成功，并在 [Core Releases](https://github.com/wvfeng/sunfleck-core/releases) 核对所需的 SDK 文件已经发布、可以下载。排队、构建中、失败或缺少产物时，暂停下游推送。
3. Docs 核对站点使用的 Wasm SDK、桌面 `fleckc`、Makers 脚本和下载链接。DevTools 核对发布工作流的 `sdk_tag` 输入或 `SUNFLECK_SDK_TAG` 仓库变量。使用已发布的 Core 时，直接核验该版本的构建和产物，无需重发 Core。
4. 逐仓推送下游源码，再推送各自的标签。跨仓库链接应使用目标仓库已发布的标签。Samples 当前按自身标签下载同名 Core SDK，单独发布前应先核对该标签是否有可用的 SDK。

## GitHub Release 正文要求

从下次发布起，工作区内每个新建的 GitHub Release 都必须包含简体中文更新说明。已发布的版本无需补写。

1. **推送标签前**，对比该仓库上一个发布版本与本次待发布提交，概括主要新增功能、行为变化和修复，说明对使用者的影响。多个仓库共用版本号时，分别撰写各自的说明。
2. **涉及升级操作时**，写明兼容性变化、迁移步骤、所需的 Core SDK 版本或受影响的平台和下载包。只列出本次发布涉及的内容。
3. **创建标签前**，在各仓库提交 `.github/release-notes/<完整标签>.md`（UTF-8）。例如，`v1.3.5` 对应 `.github/release-notes/v1.3.5.md`，DevTools 的 `vscode-v1.3.5` 对应 `.github/release-notes/vscode-v1.3.5.md`。文件直接写正文，无需重复版本标题和 `Full Changelog` 链接。
4. **自动发布时**，工作流从目标标签对应的提交读取说明，并在末尾追加 GitHub 生成的变更记录。缺少文件或内容为空白时，工作流会报错并停止新版本发布。手动指定标签补发时也读取该标签的文件，只修改默认分支上的说明不会生效。
5. **发布后**，逐仓核对 Release 正文、对比链接和下载包。重跑工作流不会覆盖已发布的正文。若本次说明有误，直接编辑本次 Release 并重新核对。

## GitHub Releases

推送 `v*` 标签会触发 SDK 构建。所有平台通过后，工作流将以下文件上传到同一标签的 GitHub Release 的 Assets 区域。[发布工作流](../.github/workflows/release-sdk.yml)

| 平台 | 下载文件 |
| --- | --- |
| Windows x64 | `Sunfleck-SDK-windows-x64.zip` |
| Linux x64 | `Sunfleck-SDK-linux-x64.tar.gz` |
| macOS Apple Silicon | `Sunfleck-SDK-macos-arm64.tar.gz` |
| WebAssembly | `Sunfleck-SDK-web-wasm32.tar.gz` |

桌面包包含 C、C++ 和 C# SDK。Linux 包在 Ubuntu 24.04 上构建。Web 包包含用于 Emscripten 3.1.56 的 C/C++ 静态库、CMake 配置和浏览器宿主资源。编译 Fleck 页面时，从同一版本的桌面 SDK 获取 `fleckc`。[安装式 SDK](sdk.md) · [Wasm SDK 用法](../../docs/guides/documentation-site.md#准备-wasm-sdk)

编辑器扩展由 [Sunfleck DevTools](https://github.com/wvfeng/sunfleck-devtools) 单独发布。

| 编辑器 | 下载文件 |
| --- | --- |
| VS Code · Windows x64 | `Sunfleck-VSCode-win32-x64.vsix` |
| VS Code · Linux x64 | `Sunfleck-VSCode-linux-x64.vsix` |
| VS Code · macOS Apple Silicon | `Sunfleck-VSCode-darwin-arm64.vsix` |
| Visual Studio · Windows x64 | `Sunfleck-Visual-Studio-win-x64.vsix` |

扩展包附带对应平台的 Fleck 语言服务，需要 .NET 10 运行时。Visual Studio 扩展适用于 17.14 及以上的 x64 版本，具体范围以 VSIX 清单为准。[开发工具接入](../../docs/guides/devtools.md)

## 依赖与许可清单

| 组件 | 用途与是否打包 | 许可／交付处理 |
| --- | --- | --- |
| Sunfleck 原生库、头文件、工具、C# 绑定 | SDK 内包含 | MIT，附 LICENSE |
| Boost.Decimal 1.91.0 | 仅在原生实现中编译使用，应用无需安装 Boost | Boost Software License 1.0，随 SDK 附 `share/sunfleck/licenses/Boost.Decimal-LICENSE` |
| Microsoft Fluent System Icons | 编入桌面与 Web 库的 [@fluentui/svg-icons 1.1.348 轮廓子集](../tools/development/fluent-icons/README.md) | MIT，分发时一并附上 `share/sunfleck/licenses/Microsoft-Fluent-System-Icons-LICENSE` |
| Windows 系统 DLL（user32、gdi32、imm32、dwmapi、advapi32、D3D11 等） | 系统提供，不复制 | Microsoft Windows 许可；按实际 PE 导入表记录 |
| MSVC / Universal CRT | Windows 的 /MD 库、C# 原生依赖和 fleckc 需要动态 CRT。/MT 库静态链接 CRT，不单独分发 CRT DLL | 使用 Microsoft 官方 Visual C++ Redistributable；依赖扫描记录实际 DLL，不能以 SDK 的 MIT 覆盖 |
| .NET 10 runtime | C# 消费应用运行依赖，不随 SDK 复制 | .NET Runtime 的 MIT 及第三方 notices，应用自行选择 framework-dependent 或合规自包含发布 |
| FreeType、X11/Xext、EGL/GLES / ANGLE | Linux／可选后端／Web 所需；当前 Windows 默认 SDK 不包含 | 对应项目许可；启用或随包分发时补充版本、许可文本和组件记录 |
| Emscripten、.NET Browser runtime、ICU 等 | Web 构建／产物依赖，独立于原生 SDK | 参照实际工具链及 Web 包内容生成交付清单，不能沿用原生 SDK 的 SBOM 作为完整 Web SBOM |
| Windows 中文字体 | 本机 Web 验证使用，不放进原生 SDK | 系统字体不默认获得再分发授权；公开 Web 交付前选用有许可字体及明确字符集 |
| VS Code 扩展依赖 | 独立 VSIX，不放进原生 SDK | 维护 npm 锁文件和各依赖许可证；扩展打包另行审计 |

## 本地候选身份

`tools/sdk/package.py` 对安装树生成逐文件 SHA-256 清单、SPDX 2.3 SBOM、依赖扫描记录及 ZIP，同时归档本次源码快照和验证证据。候选名称必须唯一，拒绝覆盖。源码身份由实际文件内容计算，包括未提交源码，Git HEAD 仅作背景。ZIP 是 SDK 归档，不是 Web 站点启动器。

产物验证检查清单遗漏、篡改、ZIP 解压后的哈希与路径安全。SBOM 标明当前原生 SDK 的范围和外部运行依赖；未知版本或许可用 `NOASSERTION`，不编造推断。本机候选通过不能代表未知机器／工具链兼容性，公开发布前应按目标系统验证运行依赖。

框架基线入口与测量边界见 [性能基线](performance.md)，SDK 构建和消费见 [安装式 SDK](sdk.md)。

## 本机候选验收入口

```powershell
python tests/sdk/test_package.py
python tools/sdk/package.py out/sdk-candidates/local-001 --evidence out/sdk-validation --performance out/performance/baseline.json
python tools/sdk/package.py out/sdk-candidates/local-001 --verify
```

第二条命令创建新候选，已存在时拒绝覆盖。重跑应选择新目录。test_package.py 检查内容篡改、清单遗漏／额外成员、重复成员、越界路径、源码快照及图标许可。生成候选包含 `sdk.zip`、`source.zip`、`candidate.json`、`validation.json`、`consumers.xml`、`dependencies.json` 和 `sbom.spdx.json`。只有传入 `--performance` 时才包含 `performance.json`。本机验证没有对外发布，也没有加入 Windows 字体、MSVC 或 .NET 运行时二进制。
