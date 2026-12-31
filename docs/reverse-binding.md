# 反向绑定

## OneWayToSource

使用 `OneWayToSource` 可以让编辑控件拥有自己的初始值。创建绑定、切换数据上下文、模型发出属性通知时都不会把模型值复制到控件，也不会在加载页面时把控件默认值写入模型。用户编辑时按 `UpdateSourceTrigger` 的约定写回。需要提交当前控件值时可主动调用 `UpdateSource`。

```xml
<TextBox Id="quantity" Text="{Binding Quantity, Mode=OneWayToSource, UpdateSourceTrigger=Explicit}"/>
```

C 和 C++ 使用 `UI_BIND_ONE_WAY_TO_SOURCE`，C# 使用 `PropertyBindingMode.OneWayToSource`。该模式与双向绑定共用可写模型属性、编辑值解析、校验和 `PropertyChanged`、`LostFocus`、`Explicit` 三种触发方式。模型仍需提供读取当前值的 getter，用于校验、值比较和分组回滚。

```csharp
model.Bind(quantity, PropertyTarget.Text, "Quantity",
    PropertyBindingMode.OneWayToSource, UpdateSourceTrigger.Explicit);
quantity.UpdateSource(PropertyTarget.Text);
```

写回失败时保留输入内容，可改正后重新提交。显式刷新目标会撤销待提交状态并保留控件值。直接给属性设置字面量仍会按常规规则解除绑定。该模式面向可编辑标量属性，不支持 `SelectedItems` 集合、显示格式或回退值、`PriorityBinding` 候选和 DataGrid 单元格编辑模板。
