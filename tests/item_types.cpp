#include <sunfleck/property_model.hpp>
#include <sunfleck/components.hpp>
#include "../src/fleck.h"
#include "../src/ui_tree.h"
#include <cstdio>
#include <stdexcept>

using namespace sunfleck;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

static void load(App& app, const std::string& xml, ui_model* model, bool compiled)
{
    ui_fleck_diagnostic diagnostic{};
    ui_result status;
    if (compiled) {
        fleck::Page page;
        CHECK(fleck::parse(xml, page, diagnostic));
        const auto bytes = fleck::compile_resource(page);
        status = ui_app_load_fleck_resource_with_model(app.nativeHandle(), bytes.data(), bytes.size(), model, nullptr, &diagnostic);
    } else {
        status = ui_app_load_fleck_with_model(app.nativeHandle(), xml.data(), xml.size(), model, nullptr, &diagnostic);
    }
    if (status != UI_OK) std::fprintf(stderr, "Fleck: %s\n", diagnostic.message);
    OK(status);
}

static void open(App& app)
{
    app.openWindow();
    OK(ui_host_resize(app.nativeHandle(), 500, 450, 96));
    OK(ui_host_focus(app.nativeHandle(), 1));
    app.poll(0);
}

static void check_kind(Node node, ui_node_kind expected)
{
    ui_node_kind kind{};
    OK(ui_node_get_kind(node.nativeHandle(), &kind));
    CHECK(kind == expected && node.kind() == expected);
}

static void click(App& app, Node node)
{
    const auto rect = node.nativeHandle()->visible;
    CHECK(rect.right > rect.left && rect.bottom > rect.top);
    const int x = (rect.left + rect.right) / 2, y = (rect.top + rect.bottom) / 2;
    OK(ui_host_pointer(app.nativeHandle(), UI_POINTER_DOWN, x, y));
    OK(ui_host_pointer(app.nativeHandle(), UI_POINTER_UP, x, y));
    app.poll(0);
}

static ui_node* presenter(Node node)
{
    ui_component* component = nullptr;
    ui_node* label = nullptr;
    OK(ui_node_get_component(node.nativeHandle(), &component));
    OK(ui_component_find_node(component, "label", &label));
    CHECK(label && label->kind == UI_CONTENT_PRESENTER);
    return label;
}

static void declared_items(bool compiled)
{
    App app(UI_SOFTWARE, true);
    int choice = 0, index = 0;
    bool expanded = false;
    std::string caption = "Second";
    PropertyModel model(app);
    model.property("Choice", [&] { return choice; }, [&](int v) { choice = v; });
    model.property("Index", [&] { return index; }, [&](int v) { index = v; });
    model.property("Expanded", [&] { return expanded; }, [&](bool v) { expanded = v; });
    model.property("Label", [&] { return caption; });
    ui_fleck_diagnostic diagnostic{};
    for (const std::string kind : {"ComboBoxItem", "ListViewItem", "TreeViewItem"}) {
        const auto face = "<ControlTemplate xmlns='urn:sunfleck:v1' Class='Items.Face" + kind +
            "' Namespace='urn:test:items' TargetType='" + kind +
            "'><Border><ContentPresenter Id='label'/></Border></ControlTemplate>";
        const auto file = kind + ".fleck";
        const ui_fleck_resource_entry entry{file.c_str(), face.data(), face.size()};
        OK(ui_app_register_fleck_resources(app.nativeHandle(), &entry, 1, &diagnostic));
    }
    load(app, R"(<Window xmlns="urn:sunfleck:v1" xmlns:i="urn:test:items">
      <Window.Resources>
        <Style Key="Option" TargetType="ComboBoxItem"><Setter Property="Opacity" Value="0.25"/></Style>
        <Style Key="Row" TargetType="ListViewItem"><Setter Property="Opacity" Value="0.5"/></Style>
        <Style Key="Leaf" TargetType="TreeViewItem"><Setter Property="Opacity" Value="0.75"/></Style>
      </Window.Resources>
      <StackPanel>
        <ComboBox Id="combo" SelectedIndex="{Binding Choice, Mode=TwoWay}">
          <ListItem Id="old" Text="First"/>
          <ComboBoxItem Id="option" Content="{Binding Label}" Style="Option" Template="i:FaceComboBoxItem"/>
        </ComboBox>
        <ListView Id="list" Height="100" SelectedIndex="{Binding Index, Mode=TwoWay}">
          <ListViewItem Text="First"/>
          <ListViewItem Id="row" Content="{Binding Label}" Style="Row" Template="i:FaceListViewItem"/>
        </ListView>
        <TreeView Height="160">
          <TreeViewItem Id="branch" Text="Root" Template="i:FaceTreeViewItem" IsExpanded="{Binding Expanded, Mode=TwoWay}">
            <TreeViewItem Id="leaf" Content="{Binding Label}" Style="Leaf" Template="i:FaceTreeViewItem"/>
          </TreeViewItem>
          <TreeItem Id="legacy" Text="Legacy"/>
        </TreeView>
      </StackPanel>
    </Window>)", model.nativeHandle(), compiled);
    open(app);
    const auto option = app.findFleckNode("option"), row = app.findFleckNode("row");
    const auto branch = app.findFleckNode("branch"), leaf = app.findFleckNode("leaf");
    const auto combo = app.findFleckNode("combo"), list = app.findFleckNode("list");
    check_kind(option, UI_COMBO_BOX_ITEM);
    check_kind(row, UI_LIST_VIEW_ITEM);
    check_kind(branch, UI_TREE_VIEW_ITEM);
    check_kind(leaf, UI_TREE_VIEW_ITEM);
    CHECK(branch.childCount(UI_LOGICAL_TREE) == 1 && branch.childCount(UI_VISUAL_TREE) == 2);
    CHECK(branch.child(UI_LOGICAL_TREE,0).nativeHandle() == leaf.nativeHandle());
    ui_component* header = nullptr;
    OK(ui_node_get_component(branch.nativeHandle(), &header));
    OK(ui_component_apply_template(header, "urn:test:items", "FaceTreeViewItem", &diagnostic));
    CHECK(branch.child(UI_LOGICAL_TREE,0).nativeHandle() == leaf.nativeHandle());
    app.poll(0);
    check_kind(app.findFleckNode("old"), UI_LIST_ITEM);
    check_kind(app.findFleckNode("legacy"), UI_TREE_ITEM);
    CHECK(option.nativeHandle()->opacity == 0.25 && row.nativeHandle()->opacity == 0.5 && leaf.nativeHandle()->opacity == 0.75);
    for (auto node : {option, row, leaf}) {
        CHECK(node.text() == caption && presenter(node)->display_text() == L"Second");
    }
    caption = "Changed";
    model.notify("Label");
    app.poll(0);
    for (auto node : {option, row, leaf}) {
        CHECK(node.text() == caption && presenter(node)->display_text() == L"Changed");
    }
    combo.focus();
    OK(ui_host_key_event(app.nativeHandle(), UI_HOST_ACTIVATE, 0));
    app.poll(0);
    click(app, option);
    CHECK(choice == 1 && combo.value() == 1 && !combo.nativeHandle()->expanded);
    click(app, row);
    CHECK(index == 1 && list.value() == 1);
    click(app, branch);
    CHECK(expanded && branch.nativeHandle()->tree_selected);
    click(app, leaf);
    CHECK(!branch.nativeHandle()->tree_selected && leaf.nativeHandle()->tree_selected);
    choice = 0;
    index = 0;
    expanded = false;
    model.notify();
    app.poll(0);
    CHECK(combo.value() == 0 && list.value() == 0 && !branch.nativeHandle()->expanded);
    ui_component* component = nullptr;
    OK(ui_node_get_component(row.nativeHandle(), &component));
    CHECK(ui_component_apply_template(component, "urn:test:items", "FaceComboBoxItem", &diagnostic) != UI_OK);
    CHECK(presenter(row)->display_text() == L"Changed");
}

static void replace_generated_frame(bool compiled)
{
    App app(UI_SOFTWARE, true);
    PropertyModel rows(app), item(app);
    std::string text = "First";
    item.property("Text", [&] { return text; });
    rows.enableTextCollection();
    const char* labels[] = {"One"};
    ui_model* models[] = {item.nativeHandle()};
    rows.spliceModels(0, 0, labels, models);
    ui_fleck_diagnostic error{};
    for (const std::string name : {"Row", "NoSlot"}) {
        const auto xml = "<ControlTemplate xmlns='urn:sunfleck:v1' Namespace='urn:items' Class='" +
            name + "' TargetType='ComboBoxItem'><Border>" +
            (name == "Row" ? "<ContentPresenter Id='slot'/>" : "<TextBlock/>") +
            "</Border></ControlTemplate>";
        const auto file = name + ".fleck";
        const ui_fleck_resource_entry resource{file.c_str(), xml.data(), xml.size()};
        OK(ui_app_register_fleck_resources(app.nativeHandle(), &resource, 1, &error));
    }
    load(app, R"(<Window xmlns="urn:sunfleck:v1" xmlns:i="urn:items">
      <Window.Resources>
        <Style TargetType="ComboBoxItem"><Setter Property="Template" Value="i:Row"/></Style>
      </Window.Resources>
      <ComboBox Id="combo">
        <ComboBox.ItemTemplate><DataTemplate><TextBlock Text="{Binding Text}"/></DataTemplate></ComboBox.ItemTemplate>
        <ComboBox.SelectionBoxItemTemplate><DataTemplate><TextBlock Text="Closed"/></DataTemplate></ComboBox.SelectionBoxItemTemplate>
      </ComboBox>
    </Window>)", nullptr, compiled);
    auto combo = app.findFleckNode("combo");
    combo.setItemsSource(rows.nativeHandle());
    open(app);
    auto row = combo.child(UI_VISUAL_TREE,0);
    auto content = row.child(UI_LOGICAL_TREE,0);
    auto closed = row.child(UI_VISUAL_TREE,1);
    CHECK(content.text() == "First" && closed.text() == "Closed");
    Control control(row);
    for (int i = 0; i < 8; ++i) {
        const auto previous = control.findTemplatePart("slot").debugId();
        CHECK(ui_component_apply_template(control.nativeHandle(),"urn:items","NoSlot",&error) == UI_ERROR_INVALID_ARGUMENT);
        CHECK(control.findTemplatePart("slot").debugId() == previous);
        control.applyTemplate("urn:items","Row");
        auto slot = control.findTemplatePart("slot");
        CHECK(slot.debugId() != previous && slot.child(UI_VISUAL_TREE,0).nativeHandle() == content.nativeHandle());
        CHECK(content.nativeHandle()->parent == slot.nativeHandle());
        CHECK(row.child(UI_LOGICAL_TREE,0).nativeHandle() == content.nativeHandle());
        CHECK(row.child(UI_VISUAL_TREE,1).nativeHandle() == closed.nativeHandle());
    }
    text = "Updated";
    item.notify("Text");
    app.poll(0);
    CHECK(content.text() == text && closed.text() == "Closed");
    click(app, combo);
    click(app, row);
    CHECK(!combo.nativeHandle()->expanded && combo.value() == 0);
}

static void generated_items(bool compiled)
{
    App app(UI_SOFTWARE, true);
    PropertyModel items(app);
    items.enableTextCollection();
    const char* labels[] = {"One", "Two"};
    items.spliceItems(0, 0, labels);
    ui_fleck_diagnostic diagnostic{};
    for (const std::string name : {"ComboBoxItem", "ListViewItem", "TreeViewItem"}) {
        const auto face = "<ControlTemplate xmlns='urn:sunfleck:v1' Class='Items.Generated" + name +
            "' Namespace='urn:test:generated' TargetType='" + name +
            "'><Border><ContentPresenter Id='label'/></Border></ControlTemplate>";
        const auto file = "Generated" + name + ".fleck";
        const ui_fleck_resource_entry entry{file.c_str(), face.data(), face.size()};
        OK(ui_app_register_fleck_resources(app.nativeHandle(), &entry, 1, &diagnostic));
    }
    load(app, R"(<Window xmlns="urn:sunfleck:v1" xmlns:g="urn:test:generated">
      <Window.Resources>
        <Style TargetType="ComboBoxItem">
          <Setter Property="Opacity" Value="0.25"/>
          <Setter Property="Template" Value="g:GeneratedComboBoxItem"/>
        </Style>
        <Style Key="Row" TargetType="ListViewItem">
          <Setter Property="Opacity" Value="0.5"/>
          <Setter Property="Template" Value="g:GeneratedListViewItem"/>
        </Style>
        <Style TargetType="TreeViewItem">
          <Setter Property="Opacity" Value="0.75"/>
          <Setter Property="Template" Value="g:GeneratedTreeViewItem"/>
        </Style>
      </Window.Resources>
      <StackPanel>
        <ComboBox Id="combo"/>
        <ListView Id="list" Height="120" ItemContainerStyle="Row"/>
        <TreeView Id="tree" Height="120"/>
      </StackPanel>
    </Window>)", nullptr, compiled);
    const auto combo = app.findFleckNode("combo"), list = app.findFleckNode("list"), tree = app.findFleckNode("tree");
    for (auto host : {combo, list, tree}) host.setItemsSource(items.nativeHandle());
    open(app);
    auto check = [&](Node host, ui_node_kind kind, const char* text) {
        CHECK(host.childCount(UI_VISUAL_TREE) == 2);
        auto first = host.child(UI_VISUAL_TREE, 0);
        check_kind(first, kind);
        check_kind(host.child(UI_VISUAL_TREE, 1), kind);
        CHECK(first.text() == text);
        CHECK(first.nativeHandle()->opacity == (kind == UI_COMBO_BOX_ITEM ? .25 : kind == UI_LIST_VIEW_ITEM ? .5 : .75));
        CHECK(presenter(first)->display_text() == std::wstring(text, text + first.text().size()));
    };
    for (bool replace : {false, true}) {
        if (replace) {
            const char* replacement[] = {"Changed"};
            items.spliceItems(0, 1, replacement);
            app.poll(0);
        }
        const char* first = replace ? "Changed" : "One";
        check(combo, UI_COMBO_BOX_ITEM, first);
        check(list, UI_LIST_VIEW_ITEM, first);
        check(tree, UI_TREE_VIEW_ITEM, first);
    }
}

int main() try
{
    for (bool compiled : {false, true}) {
        declared_items(compiled);
        generated_items(compiled);
        replace_generated_frame(compiled);
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Item types: %s\n", error.what());
    return 1;
}
