# Sunfleck 1.1.0 本地验收记录

本次以五个仓库的 `v1.1.0-pre.1` 为收尾前快照。以下结果包含快照后的修改。构建与测试仅覆盖 Windows x64 和 Ubuntu x64，产物保留在本地。升级时请一起替换 SDK、fleckc 和语言服务，重新编译 Fleck 二进制资源。

## 功能和兼容性

- SDK 选择器可通过 `ui_node_set_selector_dependencies`、`setSelectorDependencies`、`SetSelectorDependencies` 限制触发重选的模型字段。托管回归覆盖无关字段不重选、相关字段重选和空列表恢复。
- 样式触发器的 Setter 支持动态资源。回归覆盖实时变更、非法透明度拒绝、原值保留和多条规则的优先级。
- DataGrid 使用 DataGridRow，保留列布局。行模板保留一个 DataGridCellsPresenter，列通过 CellTemplate 和 CellEditingTemplate 提供显示与编辑内容。
- 组件生成器编译时使用与 DevTools 一致的 Roslyn 5.0 API。首次从源码构建需要 NuGet 中的 Microsoft.CodeAnalysis.Common 与 Microsoft.CodeAnalysis.CSharp 5.0.0，运行时由宿主提供程序集。

## 验证范围

| 检查项 | Windows | Ubuntu |
| --- | --- | --- |
| Core Release CTest | 81/81，含 Windows 辅助功能与 D3D11 | 63/63，使用 Xvfb 与 D-Bus |
| SDK 解包后构建 Samples 并运行 CTest | 10/10 | 10/10 |
| DevTools 托管测试 | 通过 | 通过 |
| 运行时属性审计 | 59 个标签，零错误 | 59 个标签，零错误 |

每端覆盖 2,901 项默认值、2,842 项显式赋值和 106 项实测尺寸。审计使用真实页面与无窗口运行时，不能替代所有布局组合的交互测试。

Windows 还完成以下检查。

- 从 fleckc 输出的 schema 重新生成 C、C++、C# 类型及目录，与仓库中的六个文件逐一比较。两个改动的 C# 文件均通过 IDE0011 检查。
- 使用 Wasm SDK 构建文档站。Canvas2D、WebGL2 两条路径均通过文字选择、API 列表、图像源变更和导航回归。
- 使用独立副本调整 WslcDesktop 的多行输入、表格行类型和 SDK 路径。engine、compose、startup-input、headless 共 4 项通过。原工程未修改。
- VS Code 扩展通过脚本语法检查、定义查找进度测试、新旧两种语言服务冒烟测试和 win32-x64 VSIX 打包。核对产物中的入口、语言客户端、终止脚本、第三方声明及服务二进制。未进行完整编辑器宿主交互验收。

首次运行时 Windows 的双向文本光标测试有一次失败，随后独立复跑三次及完整套件均通过。开发工具调试管道曾在并发测试时超时，串行复验通过。Ubuntu 的滚动条测试改为读取主题实际使用的颜色后通过。

## 固定行高模板基线

使用 [性能基线](performance.md) 的 `--templates` 模式。每组在 800 × 600 的无窗口软件渲染视口内预热 5 次，采集 50 次滚动。首帧不含集合填充。各项共享模型，首个场景包含初始化开销。

| 平台 | 控件 | 行数 | 首帧 ms | 滚动 P95 ms | 同时生成行数峰值 | Kind 读取次数 | 私有内存采样峰值 B |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Windows | ListView | 1,000 | 9.30 | 0.92 | 16 | 158 | 5144576 |
| Windows | DataGrid | 1,000 | 1.98 | 1.54 | 15 | 157 | 5443584 |
| Windows | ListView | 10,000 | 1.14 | 0.85 | 16 | 158 | 5894144 |
| Windows | DataGrid | 10,000 | 1.41 | 1.03 | 15 | 157 | 6111232 |
| Windows | ListView | 100,000 | 1.59 | 0.91 | 16 | 158 | 13053952 |
| Windows | DataGrid | 100,000 | 1.52 | 0.98 | 15 | 157 | 13017088 |
| Ubuntu | ListView | 1,000 | 4.36 | 2.21 | 16 | 158 | 6914048 |
| Ubuntu | DataGrid | 1,000 | 5.48 | 3.09 | 15 | 157 | 7974912 |
| Ubuntu | ListView | 10,000 | 0.90 | 1.74 | 16 | 158 | 8220672 |
| Ubuntu | DataGrid | 10,000 | 3.77 | 3.28 | 15 | 157 | 8613888 |
| Ubuntu | ListView | 100,000 | 1.62 | 1.96 | 16 | 158 | 13795328 |
| Ubuntu | DataGrid | 100,000 | 3.81 | 3.32 | 15 | 157 | 16379904 |

Windows 采集私有提交量，Ubuntu 采集私有驻留量。仅在同一平台、同一环境下比较。以上结果不代表可变行高、独立模型、真实 GPU 呈现或硬件输入延迟。当前基线检查滚动生效、选择字段被读取且生成的行数少于 64。
