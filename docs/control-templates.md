# 控件模板、样式与触发器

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
