# Item types

Use ComboBoxItem inside ComboBox, ListViewItem inside ListView, and
TreeViewItem inside TreeView or another tree item. These are distinct
types for Style, ControlTemplate, class handlers, component metadata and
the inspector. The new enum values are appended. Existing ListItem and
TreeItem declarations and their numeric identifiers remain valid.

```xml
<ComboBox>
  <ComboBoxItem Content="One"/>
  <ComboBoxItem Text="{Binding Caption}"/>
</ComboBox>
```

Content aliases the string Text property on the three new types. Use
ContentPresenter in an item template to show the label, or to project
the data visual produced by ItemTemplate. A tree item template styles the
header and leaves its logical descendants in place.

ItemsSource generates the matching container type. Select its style by
TargetType, ItemContainerStyle or ItemContainerStyleSelector. A legacy
ListItem or TreeItem container style can still supply appearance setters.
A ControlTemplate must target the actual item type. Read the public type
with `ui_node_get_kind`, `Node::kind()` or `Node.Kind`.
