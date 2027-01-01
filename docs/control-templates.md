# 控件模板、样式与触发器

## 集合控件的整体模板

`ComboBox`、`TreeView`、`DataGrid` 和 `ItemsControl` 都支持 `Template` 及样式中的 `Template` Setter。将下面的模板注册为 Fleck 资源，在页面声明 `xmlns:v="urn:views"` 后即可使用 `<DataGrid Template="v:FramedGrid"/>`。

```xml
<ControlTemplate xmlns="urn:sunfleck:v1" Namespace="urn:views"
                 Class="FramedGrid" TargetType="DataGrid">
  <Border Id="frame" Padding="6" IsEnabled="{TemplateBinding IsEnabled}">
    <ItemsPresenter/>
  </Border>
</ControlTemplate>
```

每份模板必须有且只有一个空的 `<ItemsPresenter/>`。模板决定外框、附加内容和集合区域的位置。组合框仍负责选中项与弹出列表，树仍负责展开和折叠，表格仍负责滚动、虚拟化、表头与编辑。行和单元格外观沿用各控件的项、行和单元格模板。组合框模板可用 `{TemplateBinding IsExpanded}` 反映下拉状态。

逻辑树从控件直接访问项，视觉树从模板根经 `ItemsPresenter` 访问已实现的项。可通过 C 的 `ui_node_get_items_presenter`、C++ 的 `Node::itemsPresenter()` 或 C# 的 `Node.ItemsPresenter` 查询当前承载节点，未使用集合模板时返回空。用 `ApplyTemplate` 更换同类型模板后需重新查询承载节点。原有项、选择和正在编辑的输入保留，替换失败时原模板继续生效。

对已有控件模板的生成项，可通过 C++ 的 `Control(row).applyTemplate("urn:views", "Row")` 或 C# 的 `row.ApplyTemplate("urn:views", "Row")` 直接替换当前外框，无需给生成项指定 Fleck ID。承载 `ItemTemplate` 的外框必须保留一个空的 `ContentPresenter`。替换后投影节点、绑定、组合框的选中视图与树项的子分支保持原身份。项被回收并重新生成时仍按声明的样式选择模板。

修改模板前请保存需要保留的业务数据。替换成功会释放旧部件的绘制回调和装饰，C++ 调用方应重新查找部件。若 C# 的 `OnTemplateApplied` 抛出异常，框架回退到原模板，并在本次调用中报告异常。回调中取得的临时部件随回退失效。

要复测外框替换开销，可按 [性能基线](performance.md) 配置匹配当前 SDK 的构建目录，编译 `sunfleck_template_churn` 目标并运行。探针对 10、1,000 和 2,000 项的组合框各预热 8 次，再交替更换 100 次模板。计时仅含替换调用，每次调用后核对项数、选中位置和节点身份。

## 自定义类型样式

在 `Window` 声明组件命名空间，例如 `xmlns:c="urn:styles"`。样式按命名空间 URI 和类型名匹配。同一类型可以使用不同前缀，同名但不同命名空间的类型各自匹配。

```xml
<Window.Resources>
  <Style TargetType="c:Badge">
    <Setter Property="Level" Value="3"/>
  </Style>
  <Style Key="compact" TargetType="c:Badge">
    <Setter Property="Opacity" Value="0.8"/>
    <Setter Property="Template" Value="c:BadgeFace"/>
  </Style>
</Window.Resources>
```

无键样式自动应用。指定 `Style="compact"` 选择命名样式，`BasedOn` 要求相同目标类型。组件注册属性的 Setter 支持静态字面量，实例化时按注册类型校验，未知属性和只读属性会报错。局部值覆盖样式，清除局部层后恢复样式值。宿主的外观属性可沿用动态资源和触发器。可换模板的 Control 支持 Template Setter，UserControl 保留固定视觉树。

## 多条件数据触发器

`MultiDataTrigger` 放在样式中，或写在 `Style.Triggers` 内。每个条件绑定当前数据上下文中的一个不同路径，按源属性的类型解析比较值。只有所有条件都满足，才应用 Setter。任一条件不再满足或数据上下文断开时，属性恢复为其他优先级提供的有效值。

```xml
<Style TargetType="Button">
  <MultiDataTrigger>
    <MultiDataTrigger.Conditions>
      <Condition Binding="{Binding Ready}" Value="true"/>
      <Condition Binding="{Binding Total}" Value="2"/>
    </MultiDataTrigger.Conditions>
    <Setter Property="Opacity" Value="0.75"/>
  </MultiDataTrigger>
</Style>
```

与 `DataTrigger` 一样，条件接受默认或单向绑定。空条件列表、同一路径重复出现、双向绑定和带格式的条件会在解析阶段报错。
