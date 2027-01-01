# Sunfleck SDK 1.3.5

## 控件、绑定与数据编辑

- 应用可以注册自定义属性、附加属性和路由事件，也可以在运行时增删或移动节点。自绘、装饰层、指针捕获和 Win32 子窗口宿主为自定义控件提供了新的扩展方式。
- DataGrid 支持冻结列、单元格和矩形选区、下拉与多字段编辑。整行提交时先校验，失败时回滚。集合视图支持多级分组和实时筛选、排序。
- 新增 OneWayToSource、双向 MultiBinding 和 MultiDataTrigger。ComboBoxItem、ListViewItem、TreeViewItem 可以分别定义样式和模板。
- 文本框增加只读、最大长度和撤销重做。日期与数字编辑器支持应用级地区设置及控件覆盖。未指定地区时，日历的星期标题默认使用中文。
- DocumentView 可分页并生成预览。Windows 桌面支持指定打印队列，改进了 UI Automation 对表格、滚动和文本范围的访问。

## 从 1.3.4 升级

API v5 和 Fleck 资源 v16 保持不变，1.3.4 原生库缺少本次新增入口。请成套替换 SDK 的头文件、原生库、托管程序集、组件生成器和 `fleckc`，重新生成页面并编译应用。使用新接口的 CMake 项目请指定 `find_package(Sunfleck 1.3.5 CONFIG REQUIRED)`。Web 项目请搭配相同版本的 Wasm SDK 和桌面编译器。

旧的 ListItem 和 TreeItem 声明可以继续使用。通过 ItemsSource 自动生成的容器现在具有独立类型，按类型选择模板或判断节点类型的应用需要检查匹配规则。

## 使用指南

- [自定义属性、路由与节点操作](dynamic-controls.md) · [模态窗口](modal-windows.md)
- [反向绑定](reverse-binding.md) · [集合分组](collection-groups.md) · [项容器](item-types.md) · [控件模板](control-templates.md)
- [文本编辑](text-editing.md) · [地区设置](regional-settings.md) · [分页与打印](document-print.md)
- [表格无障碍访问](accessible-grid.md) · [文本范围](uia-text.md) · [滚动](uia-scroll.md)

[迁移清单](sdk-migration.md#从-134-升级到-135) · [上一版说明](release-1.3.4.md)
