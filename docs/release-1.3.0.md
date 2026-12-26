# Sunfleck SDK 1.3.0

本版保持 API v5 和 Fleck 资源 v16。已有 v16 页面可继续加载。默认按钮外观和自然尺寸有变化，建议升级时复核界面截图。

## 主要变化

- 普通命令使用 `Button`，需要保持选中状态时使用 `ToggleButton`。两者支持 `Default`、`Primary`、`Secondary`、`Subtle`、`Transparent`、`Danger` 六种外观，键盘焦点、禁用和选中状态分别显示。
- `Icon.Source`、`Button.Icon` 与 `ToggleButton.Icon` 内置 100 个 Microsoft Fluent System Icons 图形。图标随主题和 DPI 绘制，无需额外安装字体。图文默认整体居中，纯图标命令应提供本地化的 `AccessibleName`。
- `CommandBar` 按内容排列命令，可进行左右分组、设置溢出策略并使用键盘操作。菜单复用命令节点，保留绑定和选中状态。安装包示例见 `share/sunfleck/examples/command-bar.fleck`。
- `TabView` 默认仍等宽，设为 `IsEqualWidth="false"` 可按标题宽度排列。新增单行文本删节选项，优化共享尺寸 Grid 重复测量和 DataGrid 自动列宽计算。
- 优化 Windows 窗口与命令栏首帧路径。保留 1.2.3 的 Windows TextBox 超长单行及无硬换行段落分块排版，并沿用原文的 UTF-16 位置。

## 升级检查

1. CMake 包使用 `SameMinorVersion`。固定请求 1.2.x 的工程请改用 `find_package(Sunfleck 1.3.0 CONFIG REQUIRED)`。使用新增属性或节点时，配套更新 `fleckc`、运行库、头文件、类型目录与托管程序集。
2. 按钮显式指定的对齐仍生效。需要恢复原先左对齐或宽度下限时，可分别设置 `TextAlignment="Left"` 和 `MinWidth="96"`。保留 Flex 等权分配规则。希望按钮按内容收窄时可使用横向 StackPanel 或 CommandBar。
3. 检查窄窗口、长译文、高 DPI 和自定义模板。请随含内置图标的应用分发 `share/sunfleck/licenses/Microsoft-Fluent-System-Icons-LICENSE`。

[详细迁移示例](sdk-migration.md) · [图标名称表](../tools/development/fluent-icons/names.txt) · [安装与消费](sdk.md) · [性能验证方法](performance.md)
