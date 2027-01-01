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

## 双向 MultiBinding

`MultiBinding` 默认仍是单向显示。要让一个编辑框修改多个模型字段，给同名转换器注册反向转换，显式声明 `Mode="TwoWay"`。输入是同一模型下的可写路径，按声明顺序对应反向结果。不能用两个路径向同一字段重复写入。

```xml
<TextBox Id="pair">
  <TextBox.Text>
    <MultiBinding Converter="Pair" Mode="TwoWay" UpdateSourceTrigger="Explicit">
      <Binding Path="First"/>
      <Binding Path="Second"/>
    </MultiBinding>
  </TextBox.Text>
</TextBox>
```

模型导出两个可写的 `int` 属性后，在加载页面前注册转换器。

```csharp
model.AddMultiConverter<string>("Pair",
    values => $"{values[0]},{values[1]}",
    text =>
    {
        var parts = text.Split(',');
        if (parts.Length != 2) { throw new FormatException(); }
        return [int.Parse(parts[0]), int.Parse(parts[1])];
    });
```

C 使用 `ui_model_add_converter` 注册正向函数，再用 `ui_model_set_multi_convert_back` 注册反向函数。C++ 对应 `PropertyModel::addConverter` 和 `setMultiConvertBack`。反向回调接收目标值和固定长度的输出数组，每一项都要写入类型和值。字符串和几何数据由回调方保持有效，直到框架复制完成。输入无效时返回 `UI_ERROR_INVALID_ARGUMENT`。原生完整用例见 `tests/reverse_binding.cpp`。

纯代码绑定时用 `ui_model_add_multi_binding`、`PropertyModel::addMultiBinding` 或 `PropertyModel.AddMultiBinding` 给组合属性命名，再按普通属性绑定。Fleck 与编译资源会自动执行命名步骤。

```csharp
model.AddMultiBinding("Combined", "Pair", "First", "Second");
model.Bind(input, PropertyTarget.Text, "Combined", PropertyBindingMode.TwoWay, UpdateSourceTrigger.Explicit);
input.UpdateSource(PropertyTarget.Text);
```

一次验证只执行一次反向转换。C# 返回的每项应与对应 CLR 字段类型匹配，数量或类型错误、转换时抛出 `FormatException` 等输入错误都会保留草稿，所有业务 setter 均不会执行。框架在第一次写入前记录本次提议的各字段。某个 setter 拒绝写入时，先逆序恢复已尝试的字段，再按提议顺序核对同组字段，处理 setter 连带修改后续字段的情况。显式绑定组在校验期间拒绝重入写回，原草稿仍可修改或取消。setter 应能接受自己的原值，并避免字段间循环写入。框架无法撤销未加入事务的字段变化、文件或网络等外部副作用。业务保存操作宜放在提交成功之后。

可在 `MultiBinding` 上设置 `BindingGroupName`。分组验证按输入路径提供各个候选值，整组提交共用一份回滚记录。子 `Binding` 只接受 `Path`，触发方式和模式统一设置在 `MultiBinding` 上。
