# 虚拟行列定位与滚动通知

绑定 `ItemsSource` 的 `ListView` 和 `DataGrid` 可以定位尚未生成的行。请保存集合项的 `Identity`，显示索引会随着排序和筛选变化。身份只在对应数据源内有效。同一个宿主每次保留最后一个请求。

| 用途 | C | C++ Node | C# Node |
| --- | --- | --- | --- |
| 请求定位 | `ui_node_reveal_item` | `revealItem` | `RevealItem` |
| 查询最近一次请求 | `ui_node_get_reveal_status` | `revealStatus` | `RevealStatus` |
| 查找已生成的行或单元格 | `ui_node_get_realized_item` | `realizedItem` | `GetRealizedItem` |
| 查询布局结果 | `ui_scroll_get_metrics` | `scrollMetrics` | `ScrollMetrics` |
| 订阅或解除通知 | `ui_scroll_set_changed_handler` | `onScrollChanged` | `OnScrollChanged` |

## 定位到目标列并编辑

以下 C# 示例假设表格已经绑定 `rows`，第 21 列允许编辑。列参数是从 0 开始的绝对列序号。定位整行时传入 `uint.MaxValue`，C 和 C++ 使用 `UINT32_MAX`。

```csharp
var identity = rows.GetItem(900).Identity;
grid.RevealItem(identity, 20, RevealMode.Edit);
app.Poll();
if (grid.RevealStatus == RevealStatus.Completed)
{
    var row = grid.GetRealizedItem(identity);
    var cell = grid.GetRealizedItem(identity, 20);
}
```

在现有事件循环中直接发起请求，后续帧再读取状态。请避免在输入或滚动回调中嵌套调用 `Poll`。

- `Only` 只滚动到目标，`Focus` 聚焦已生成的行或可交互单元格，`Edit` 聚焦普通编辑器或进入该列的编辑模板。定位不更改选择集。
- 初始状态为 `None`。请求进入 `Pending` 后，下一次可见布局会按最新的排序和展开状态查找目标，并只生成视口附近的行列。隐藏宿主在恢复布局前可能保持 `Pending`。
- 请求成功后为 `Completed`。改用来自另一集合的数据、移除或筛掉目标、折叠其祖先、隐藏目标列等情况返回 `Unavailable`。不能聚焦或不支持编辑时返回 `NotFocusable`。只读列可使用 `Only`。
- 获取节点不会触发滚动或生成。尚未生成时返回空值。返回的是借用的可视节点，下一次布局或数据刷新后应按身份重新查找。编辑模板的单元格根节点可以是容器。

## 读取和监听滚动

`ScrollView`、`ListView`、`DataGrid` 和 `TreeView` 的 `ScrollMetrics` 使用逻辑像素。首次布局前各项为零。布局后可读取左右和上下偏移 `Left`、`Top`，视口大小 `ViewportWidth`、`ViewportHeight`，内容范围 `ExtentWidth`、`ExtentHeight` 和最大可滚动偏移 `MaxLeft`、`MaxTop`。禁用滚动轴时，最大偏移可小于内容范围减视口大小。表格的垂直视口不含表头。

```csharp
grid.OnScrollChanged(change =>
{
    if (change.Changes.HasFlag(ScrollChange.User))
    {
        lastUserTop = change.Metrics.Top;
    }
});
grid.ScrollTo(0, 120);
// 解除订阅
grid.OnScrollChanged(null);
```

每次轮询按最终布局结果合并同一控件的变化。可组合标志 `OffsetChanged`、`ViewportChanged` 和 `ExtentChanged` 分别表示偏移、视口和内容范围变化。偏移变化时，滚轮、滚动条和键盘导航可附带 `User`，显式滚动及定位可附带 `Programmatic`。内容缩短导致的偏移修正不会单独标记为用户滚动。

每个控件支持一个处理器，重新注册将替换原处理器。回调在 UI 线程执行，请直接使用事件中的快照，不要重入 UI API。C 和 C++ 回调的快照指针仅在本次回调中有效。
