# CollectionView 分组与实时刷新

视图先筛选，再稳定排序，最后按从外到内的键分组。组内保持排序结果，重复标签不合并数据行。每组提供组名、首行索引、行数和子组，所有索引都相对于整个视图的数据行。

## C#

```csharp
using var view = new CollectionView<Order>(orders)
{
    Filter = order => order.Amount > 0,
    Sort = (left, right) => left.Amount.CompareTo(right.Amount)
};
view.SetGroupLevels(order => order.Region, order => order.Department);
using var rows = app.CreatePropertyModel();
rows.ObserveCollection(view, order => order.Name);
grid.SetItemsSource(rows);
```

`Groups` 包含外层分组，`Children` 包含子组。`GroupBy` 保留单键用法。`SetGroupLevels()` 清除所有分组。

集合和行通知在 UI 线程处理。默认观察实现 `INotifyPropertyChanged` 的行，包括已被筛除的行。同一对象的多个位置共用一次订阅。移除最后一个位置或释放视图时取消订阅。普通行属性通知触发重新计算，视图顺序、成员和分组均未变化时不发送集合重置。批量修改可使用 `using (view.DeferRefresh()) { … }`。关闭 `IsLiveShaping` 后，行内属性修改可通过 `Refresh()` 手动应用。

## C++ 和原生接口

```cpp
sunfleck::CollectionView<Order> view(orders);
view.setGroupLevels({
    [](const Order& row) { return row.region; },
    [](const Order& row) { return row.department; }
});
```

`groups()` 返回外层组，逐层读取 `children`。单键继续使用 `setGroupBy`。行可以继承 `ObservableObject` 并通知属性变化，也可以通过 `observe` 指定独立的可观察字段。单行变动使用缓存的其他行键值定位新位置。

已有 `PropertyModel` 集合视图可用 `setGroupPaths({"Region","Department"})`、`SetGroupPaths("Region", "Department")` 或 `ui_collection_set_group_paths` 指定模型属性路径。键按文本比较。原有 `setGroupByLabel` 仍按标签首次出现的顺序分组。原生 `ui_collection_group_at` 按先序返回分组、层级和全局行范围。自定义投影可用 `ui_collection_set_group_ranges` 发布已排好序的范围，每一层同级范围须连续且完整覆盖父组。应将行更新与范围更新放在同一批次内。

## 呈现和选择

单列 ListView 和使用视图顺序的 DataGrid 自动显示带缩进的组名与数量。标题参与滚动范围和定位计算，不参与选择、当前项位置或数据行索引。滚动时只绘制视口内的标题。多列平铺列表、网格另行排序或使用行层级时不显示这些标题，以免显示错位的分组。需要排序的分组网格应在集合视图上排序。

重新排序、重新分组或筛除其他行时，仍在视图中的行保留标识、当前项和选择。一个对象多次出现时按原出现次序匹配。已从投影移除的行重新进入时可能获得新标识。
