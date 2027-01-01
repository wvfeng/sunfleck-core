# DataGrid 的无障碍查询

应用和平台适配器可以按当前视图的行列索引读取表头、文本、选中状态和裁剪后的显示位置。屏幕外的行不需要先创建控件。查询和滚动都在网格的 UI 线程执行。

```cpp
const auto [rows, columns] = grid.accessibleGridSize();
if (rows && columns) {
    ui_rect header{};
    auto title = grid.accessibleColumnHeader(0, &header);
    ui_grid_accessible_cell info{};
    auto text = grid.accessibleCell(rows - 1, 0, &info);
    if (!info.visible) {
        grid.scrollCellIntoView(rows - 1, 0);
    }
}
```

## 行列和位置

- 行号和列号从 0 开始。行号对应过滤、排序和层次展开之后的顺序，不包括分组标题或折叠的子行。`identity` 是集合分配的行标识。排序或过滤后应重新核对标识，避免把同一视图位置上的新行误认为旧行。
- 列号对应声明顺序。隐藏列仍占用一个列号，可以读取标题，单元格文本和矩形为空，也不能滚动到该列。`frozen` 表示列在冻结前缀内。
- `bounds` 使用窗口客户区设备像素，已考虑 DPI、冻结分界、滚动、变换和可见区域裁剪。表头和单元格部分显示时只返回可见部分。没有可见矩形时各分量均为 0，单元格的 `visible` 也为 0。几何信息来自上一次布局。
- `selected` 在整行选择模式下表示该行被选中，在单元格选择模式下表示该格在选区内。`editing` 表示此格使用已启用的编辑模板，或普通单元格编辑器拥有焦点。

`scrollCellIntoView` 只请求显示目标，不改变选择和焦点。请求保存行标识，下一次布局按当前视图解析，再调整纵向位置与未冻结列的横向位置。滚动到冻结列会保留原横向偏移。可以在下一帧检查 `grid.revealStatus()`，例如当目标被过滤掉时状态为 `UI_REVEAL_UNAVAILABLE`。

## 文本和虚拟化

已创建的单元格从当前视觉内容读取纯文本，包括尚未提交的编辑草稿。未创建的单元格按列的绑定路径读取行模型，或按需请求单元格提供器返回这个值。静态模板可读取字面文本和当前数据上下文的简单文本绑定。虚拟查询不会实例化模板，也不会执行模板选择器。依赖动态选择器、祖先绑定或自定义绘制的内容，建议同时提供可读的列绑定路径。声明了密码框的单元格模板或编辑模板不返回该列文本。

只需要行标识或状态时使用 `grid.accessibleCellInfo(row, column)`，不会查询单元格提供器。提供器在 UI 线程执行，应保持返回值稳定，禁止在回调中重入 UI。待处理的排序或层次变化会先刷新视图顺序缓存。

## C# 接口

```csharp
var (rows, columns) = grid.AccessibleGridSize;
if (rows > 0 && columns > 0)
{
    var header = grid.GetAccessibleColumnHeader(0);
    var cell = grid.GetAccessibleCell(rows - 1, 0);
    if (!cell.Visible)
    {
        grid.ScrollCellIntoView(rows - 1, 0);
    }
}
```

## Windows UI Automation

- `GridPattern` 返回完整视图的行列数。按视图位置调用 `GetItem` 取得单元格，读取屏幕外单元格不会令表格滚动。`ScrollItemPattern.ScrollIntoView` 发出定位请求后，等待下一次布局再查询可见矩形。
- `TablePattern` 按逻辑列顺序返回列标题，按行组织内容。网格没有独立行标题，单元格不跨行列。`GridItemPattern` 提供所属表格和行列位置，`TableItemPattern` 提供对应列标题。表格编辑器保留自己的输入模式，并关联所在单元格。
- 虚拟单元格在每次读取和定位时核对集合与行标识。换源或重排后，若原视图位置不再对应该行，旧引用失效，客户端应重新调用 `GetItem`。独立客户端回归见 [windows_accessibility_patterns.ps1](../tests/windows_accessibility_patterns.ps1)。

## C 接口

`ui_data_grid_accessible_size` 返回行列数。`ui_data_grid_accessible_header` 和 `ui_data_grid_accessible_cell` 支持两次调用读取 UTF-8，第一次传空文本指针取得含终止符的字节数，第二次传入缓冲区和容量。容量不足时返回 `UI_ERROR_BUFFER_TOO_SMALL` 并更新所需大小。仅取矩形或状态时将 `text` 和 `size` 同时传空，仅取字符串时可省略矩形或状态指针。`ui_data_grid_scroll_cell_into_view` 使用相同的行列索引和滚动规则。

原生回归见 `tests/accessible_grid.cpp`。测试覆盖一万行数据的按需读取、冻结列、隐藏列、部分裁剪、96 和 144 DPI、视图重排、编辑焦点与密码保护。
