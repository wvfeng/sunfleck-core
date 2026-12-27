# Sunfleck SDK 1.3.1

本版修复选择状态与绑定不同步的问题，统一控件属性，并改善五套内置主题的高 DPI 绘制。API 版本保持 v5，Fleck 资源版本保持 v16。

## 控件与绑定

- `CheckBox` 继承 `ToggleButton`，支持未选、已选和半选。设置 `IsThreeState="true"` 可让用户在三种状态间切换。指定高度可调整方框大小，`FontSize` 单独控制文字。
- `RadioButton` 与 `Switch` 支持布尔属性 `IsChecked`。更换单选项时，同组中原先选中的按钮也会写回双向绑定。
- 选择容器支持 `SelectedIndex`，基于模型的集合可用 `Selector.SelectedItem`。修复了清空 DataGrid 选择时的空值处理。`TreeItem.IsExpanded` 控制展开状态。
- `Slider`、`SpinBox`、`ProgressBar` 支持 `Minimum` 和 `Maximum`，前两者还支持 `SmallChange`。键盘、指针和无障碍信息使用控件的数值范围。

## 显示与交互

加粗复选框对号，改进箭头、清除按钮、停靠菜单和状态图标的抗锯齿绘制。优化无文字控件的禁用反馈、深色进度条对比度和滑块手柄。InfoBar 支持主题自定义的成功、警告和错误颜色。

## 升级注意事项

C++ 与 C# 的控件基类有所调整，C# 的 `CommandParameter` 改为 `object?`。请同时更新编译器、运行库、头文件和托管程序集，再重新编译使用方。编写使用新属性的 CMake 项目时可指定 `find_package(Sunfleck 1.3.1 CONFIG REQUIRED)`。

[从 1.3.0 升级](sdk-migration.md#从-130-升级到-131) · [控件属性和示例](sdk.md#控件属性和迁移) · [上一版说明](release-1.3.0.md)
