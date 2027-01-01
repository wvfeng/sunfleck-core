# 从 WPF 迁移自定义属性、路由事件与动态子节点

这些接口从 SDK 1.3.5 起可用。使用同一次构建生成的原生库、头文件和托管程序集。注册表属于 `App`，请在创建应用后、首次使用前集中注册，把返回的标识保存在应用或控件服务中。操作节点和订阅均使用 UI 线程。

## 一个可以直接运行的例子

按钮从左栏移到右栏。两栏的附加属性取值不同，只有左栏处理保存事件。

```csharp
using System;
using Sunfleck;
using Sunfleck.Elements;

using (var app = new App(Renderer.Software, headless: true))
{
    var level = app.RegisterAttachedProperty("Section", "Level",
        new PropertyMetadata<int>(0, PropertyEffects.Bindable | PropertyEffects.Inherits));
    var saved = app.RegisterRoutedEvent("Order.Saved");
    var left = new StackPanel(app);
    var right = new StackPanel(app);
    var save = new Button(app);
    left.SetValue(level, 1);
    right.SetValue(level, 2);
    left.Children.Add(save);

    using (left.AddHandler(saved, (_, e) =>
    {
        Console.WriteLine(e.Value);
        e.Handled = true;
    }))
    {
        Console.WriteLine(save.GetValue(level));       // 1
        Console.WriteLine(save.RaiseEvent(saved, "完成")); // 完成、True
        save.Node.MoveTo(right.Node);
        Console.WriteLine(save.GetValue(level));       // 2
        Console.WriteLine(save.RaiseEvent(saved));     // False
    }

    right.Children.Remove(save);
    left.Children.Insert(0, save);
}
```

已有 Fleck 页面可以用 `app.FindFleckNode("id")` 取得 `Node` 后接入这些 API。运行时注册的名称不会自动成为 Fleck 的新属性或事件语法。页面或模板重建后，需要为新实例重新接线。

## 自定义属性

| WPF 中的用法 | Sunfleck 中的用法 |
|---|---|
| Register、RegisterAttached | `app.RegisterProperty(NodeKind.Button, "Units", metadata)`、`app.RegisterAttachedProperty("Section", "Level", metadata)` |
| AddOwner、OverrideMetadata | `app.AddPropertyOwner(units, NodeKind.TextBox)`、`app.OverridePropertyMetadata(units, NodeKind.Button, metadata)` |
| 读取、设置、清除本地值 | 强类型控件用 `GetValue`、`SetValue`、`ClearValue`，底层节点用 `GetProperty`、`SetProperty`、`ClearProperty` |
| 绑定和诊断 | `node.BindProperty(units, model, "Count", PropertyBindingMode.TwoWay)`、`node.GetPropertySource(units)`、`node.GetBaseProperty(units)` |

普通属性仅适用于已登记的宿主类型。附加属性可以跨类型使用，通过 `node.ResolveProperty("Section.Level")` 按限定名查找。新增宿主共用原属性标识，按宿主指定的元数据可以改变默认值和回调。请在首次读写、绑定或继承传播前配置元数据。覆盖仅适用于应用注册的扩展属性。

```csharp
var units = app.RegisterProperty(NodeKind.Button, "Units", new PropertyMetadata<int>(
    0,
    Validate: (_, value) => value >= 0,
    Coerce: (_, value) => Math.Min(10, value),
    Changed: (_, before, after) => Console.WriteLine($"{before} → {after}")));
app.AddPropertyOwner(units, NodeKind.TextBox, new PropertyMetadata<int>(2));
```

属性使用组件值系统支持的类型。先确定优先级，再对有效候选值执行 `Coerce` 和 `Validate`。上例写入 18 后基础值为 18，有效值为 10。校验拒绝时保留旧值。有效值变化才触发 `Changed`。默认标志允许绑定和双向写回，默认模式为单向。显式指定 `Effects` 时请保留需要的标志。继承使用 `PropertyEffects.Inherits`。

### 变化通知和引用释放

- 更新继承属性时，先提交整批有效值，再同步调用 `Changed`。可以在回调中更新同一节点的其他属性。回写当前属性、形成 `A → B → A` 循环或改写本批等待通知的属性会返回 `InvalidState`。请让 `Coerce` 和 `Validate` 保持只读。
- 通过应用注册的扩展属性在动画覆盖期间，写入或绑定的本地候选值仍须通过校验。拒绝时保留原基础值、动画和绑定。更新基础值而有效值不变时，不触发 `Changed`。组件类型声明的属性沿用原有规则，默认在动画结束、基础值重新生效时校验，双向写回则在提交给源之前校验。
- 释放 `Command` 或 `PropertyModel` 会清空引用它的各层值，保留原优先级。显式空值仍会遮住低优先级值。受影响的有效值各通知一次，回调可比较旧对象身份，新值为 `null`。不要保留或重新使用正在释放的原生句柄。
- C# 中，释放回调抛出异常时会先完成其余通知和清理，再由最外层 `Dispose()` 传回首个异常。重复释放同一对象无操作。应用关闭期间跳过扩展属性的 `Changed`。

## 自定义路由事件

- 从模板内部部件发出的事件经组件宿主传播，`Source` 保留原部件。通过 `ContentPresenter` 投影的页面内容走逻辑宿主，跳过模板内部面板和占位节点。
- 同一应用中用相同名称注册会得到相同事件。自定义组件已声明的事件可用 `component.GetRoutedEvent("Saved")` 启用路由，本地订阅先执行。
- `RaiseEvent` 同步沿逻辑树分发。`Preview` 从根到源，`Direct` 只在源执行，`Bubble` 从源到根。`AddHandler` 默认监听冒泡。参数中的 `Source` 是源节点，回调的第一个参数是当前监听节点，`Value` 可携带组件值。
- 同节点同阶段先调用 `app.RegisterClassHandler(NodeKind.Button, saved, EventPhase.Direct, handler)` 注册的类型处理器，再调用实例处理器。`Handled = true` 跳过后续普通处理器，`handledEventsToo: true` 可以继续观察。`RaiseEvent` 返回最终处理状态。
- 保存订阅，结束监听时在 UI 线程调用 C# 的 `Dispose()` 或 C++ 的 `reset()`。分发过程中取消订阅立即生效，新增订阅和换父从下一次事件起生效。C# 释放后的订阅对象不会再保留处理器和应用。
- C++ 的 `RoutedSubscription` 可以移交给工作线程析构。已进入的回调会运行到结束，捕获对象可能在释放线程上销毁，请勿在析构中直接访问 UI。C 调用方可用 `ui_routed_subscription_release` 同时移交上下文释放函数，每个订阅只调用一次 `release` 或 `destroy`。

## 运行时修改节点树

- `Children` 表示当前逻辑子节点，支持索引、遍历、`Add`、`Insert`、`Remove`、`RemoveAt` 和 `Clear`。增删时可传入强类型控件或 `Node`。添加或插入要求节点尚无父节点。
- `node.MoveTo(parent, index)` 使用移动后的最终索引，省略索引时移到末尾。支持同父重排、跨父移动及重新挂接。父子必须属于同一应用和窗口会话，并满足容器类型约束。
- `node.Detach()` 和移除操作保留子树、节点标识、本地值和订阅。应用创建的节点由应用持有，移除不会释放节点。高频增删时可以复用已移除的节点。页面、模板和数据源生成的节点仍受各自生命周期管理。
- 脱离或更换父节点会清理旧焦点和指针捕获，更新继承属性、数据上下文和动态资源。显式绑定到特定对象的引用保持原指向。若要改用新作用域中的命名节点或祖先，请重新设置相应绑定。
- 对 Fleck 页面额外挂接了应用创建的子树时，先将其 `Detach()`，再热刷新或卸载页面。刷新后通过 `FindFleckNode` 找到目标容器并重新挂接。更换控件模板前也应先移出模板部件上的应用子节点。框架会拒绝可能误删外部节点的替换。
- `ItemsSource` 管理的列表通过数据源增删。模板内部部件和 Dock 布局使用各自的管理接口。正在执行结构修改时，清理回调中的嵌套结构修改会被拒绝。

## C 与 C++

C 接口见 [ui.h](../include/sunfleck/ui.h)，C++ 封装见 [ui.hpp](../include/sunfleck/ui.hpp)。

| 操作 | C | C++ |
|---|---|---|
| 注册与扩展属性 | `ui_app_register_property`、`ui_app_register_attached_property`、`ui_app_add_property_owner`、`ui_app_override_property_metadata` | `registerProperty`、`registerAttachedProperty`、`addPropertyOwner`、`overridePropertyMetadata` |
| 路由 | `ui_app_register_routed_event`、`ui_node_add_handler`、`ui_app_register_class_handler`、`ui_node_raise_event` | `registerRoutedEvent`、`addHandler`、`registerClassHandler`、`raiseEvent` |
| 子节点 | `ui_node_insert`、`ui_node_remove`、`ui_node_remove_at`、`ui_node_clear_children`、`ui_node_move_to`、`ui_node_detach` | `insert`、`remove`、`removeAt`、`clearChildren`、`moveTo`、`detach` |

C 用 `ui_routed_subscription_destroy` 解除订阅，C++ 保存返回的 `RoutedSubscription` 至监听结束。C 属性元数据中的回调上下文应在应用存续期间保持有效。
