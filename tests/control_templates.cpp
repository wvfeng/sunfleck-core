#include <sunfleck/property_model.hpp>
#include "../src/fleck.h"
#include "../src/components.h"
#include <cstdio>
#include <span>
#include <stdexcept>

using namespace sunfleck;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)
#define OK(expr) CHECK((expr) == UI_OK)

static void load(App& app, std::string_view xml, bool compiled, ui_model* model = nullptr,
                 std::span<const ui_fleck_resource_entry> resources = {})
{
    ui_fleck_diagnostic error{};
    if (compiled) {
        fleck::Page page;
        CHECK(fleck::parse(xml,page,error));
        for (const auto& resource : resources) {
            auto& face = page.resources.emplace_back();
            CHECK(fleck::parse({resource.utf8, resource.length}, face, error));
        }
        const auto bytes = fleck::compile_resource(page);
        if (model) OK(ui_app_load_fleck_resource_with_model(app.nativeHandle(),bytes.data(),bytes.size(),model,nullptr,&error));
        else OK(ui_app_load_fleck_resource(app.nativeHandle(),bytes.data(),bytes.size(),&error));
        return;
    }
    if (!resources.empty())
        OK(ui_app_register_fleck_resources(app.nativeHandle(),resources.data(),resources.size(),&error));
    if (model) OK(ui_app_load_fleck_with_model(app.nativeHandle(),xml.data(),xml.size(),model,nullptr,&error));
    else app.loadFleck(xml);
}

static void component_styles(bool compiled)
{
    App app(UI_SOFTWARE,true);
    PropertyModel model(app);
    int amount = 4;
    model.property("Amount",[&] { return amount; });
    constexpr std::string_view face = R"(<ControlTemplate xmlns="urn:sunfleck:v1" xmlns:c="urn:test"
        Class="BadgeFace" Namespace="urn:test" TargetType="c:Badge">
        <TextBlock Id="level" Text="{TemplateBinding Level}"/>
    </ControlTemplate>)";
    ui_fleck_resource_entry resources[] = {{"badge.fleck",face.data(),face.size()}};
    ui_component_property level{};
    level.name = "Level";
    level.default_value.kind = UI_VALUE_INT;
    level.default_mode = UI_BIND_ONE_WAY;
    ui_component_type type{};
    type.struct_size = sizeof(type);
    type.version = UI_COMPONENT_TYPE_VERSION;
    type.namespace_uri = "urn:test";
    type.name = "Badge";
    type.template_namespace = "urn:test";
    type.template_name = "BadgeFace";
    type.properties = &level;
    type.property_count = 1;
    OK(ui_app_register_component_type(app.nativeHandle(),&type));
    load(app,R"(<Window xmlns="urn:sunfleck:v1" xmlns:c="urn:test" xmlns:t="urn:test">
        <Window.Resources>
            <Style TargetType="c:Badge"><Setter Property="Level" Value="2"/></Style>
            <Style Key="base" TargetType="c:Badge"><Setter Property="Opacity" Value="0.5"/></Style>
            <Style Key="large" TargetType="t:Badge" BasedOn="base">
                <Setter Property="Level" Value="8"/>
                <Setter Property="Template" Value="t:BadgeFace"/>
            </Style>
        </Window.Resources>
        <StackPanel>
            <t:Badge Id="implicit"/>
            <c:Badge Id="explicit" Style="large" Level="10"/>
            <c:Badge Id="bound" Level="{Binding Amount}"/>
        </StackPanel>
    </Window>)",compiled,model.nativeHandle(),resources);
    auto node = app.findFleckNode("explicit");
    CHECK(node.propertyValue(UI_PROPERTY_OPACITY).number == .5);
    ui_component* badge = nullptr;
    ui_binding_value value{};
    OK(ui_node_get_component(app.findFleckNode("implicit").nativeHandle(),&badge));
    OK(ui_component_get_property(badge,"Level",&value));
    CHECK(value.integer == 2);
    OK(ui_node_get_component(node.nativeHandle(),&badge));
    OK(ui_component_get_property(badge,"Level",&value));
    CHECK(value.integer == 10);
    OK(ui_component_clear_property_layer(badge,"Level",UI_PRECEDENCE_LOCAL));
    OK(ui_component_get_property(badge,"Level",&value));
    CHECK(value.integer == 8);
    ui_property_source source{};
    OK(ui_component_get_property_source(badge,"Level",&source));
    CHECK(source == UI_PROPERTY_SOURCE_STYLE);
    auto bound = app.findFleckNode("bound");
    OK(ui_node_get_component(bound.nativeHandle(),&badge));
    auto caption = bound.child(UI_VISUAL_TREE,0);
    CHECK(caption.text() == "4");
    OK(ui_component_get_property_source(badge,"Level",&source));
    CHECK(source == UI_PROPERTY_SOURCE_BINDING);
    bound.setDataContext(nullptr);
    OK(ui_component_get_property_source(badge,"Level",&source));
    CHECK(source == UI_PROPERTY_SOURCE_STYLE && caption.text() == "2");
    amount = 6;
    model.notify("Amount");
    bound.clearDataContext();
    CHECK(caption.text() == "6");
}

static void collection_templates(bool compiled)
{
    App app(UI_SOFTWARE,true);
    PropertyModel model(app), rows(app), item(app);
    int selected = 0, quantity = 7;
    bool expanded = false;
    model.property("Index",[&] { return selected; },[&](int value) { selected = value; });
    model.property("Expanded",[&] { return expanded; },[&](bool value) { expanded = value; });
    item.property("Quantity",[&] { return quantity; },[&](int value) { quantity = value; });
    rows.enableTextCollection();
    std::vector<const char*> labels(100,"row");
    std::vector<ui_model*> models(labels.size(),item.nativeHandle());
    rows.spliceModels(0,0,labels,models);
    std::vector<std::string> faces, names;
    for (auto kind : {"ComboBox","TreeView","DataGrid"}) {
        for (auto suffix : {"Plain","Framed"}) {
            const auto name = std::string(kind) + suffix;
            names.push_back(name + ".fleck");
            faces.push_back("<ControlTemplate xmlns='urn:sunfleck:v1' Namespace='urn:views' Class='" +
                name + "' TargetType='" + kind + "'><Border Id='frame' Padding='" +
                (std::string_view(suffix) == "Plain" ? "0" : "6") +
                "' IsEnabled='{TemplateBinding IsEnabled}'><ItemsPresenter/></Border></ControlTemplate>");
        }
    }
    std::vector<ui_fleck_resource_entry> resources;
    for (size_t i = 0; i < faces.size(); ++i)
        resources.push_back({names[i].c_str(),faces[i].data(),faces[i].size()});
    load(app,R"(<Window xmlns="urn:sunfleck:v1" xmlns:v="urn:views">
        <Window.Resources><Style TargetType="ComboBox">
            <Setter Property="Template" Value="v:ComboBoxPlain"/>
        </Style></Window.Resources>
        <StackPanel Id="root">
            <ComboBox Id="combo" SelectedIndex="{Binding Index, Mode=TwoWay}">
                <ListItem Text="Alpha"/><ListItem Text="Beta"/>
            </ComboBox>
            <TreeView Id="tree" Template="v:TreeViewPlain" Height="110">
                <TreeItem Text="Branch" IsExpanded="{Binding Expanded, Mode=TwoWay}"><TreeItem Text="Leaf"/></TreeItem>
            </TreeView>
            <DataGrid Id="grid" Template="v:DataGridPlain" Height="165">
                <DataGrid.Columns>
                    <DataGridTextColumn Header="Qty" Binding="{Binding Quantity, Mode=TwoWay, UpdateSourceTrigger=LostFocus}"/>
                </DataGrid.Columns>
            </DataGrid>
        </StackPanel>
    </Window>)",compiled,model.nativeHandle(),resources);
    auto combo = app.findFleckNode("combo"), tree = app.findFleckNode("tree"), grid = app.findFleckNode("grid");
    CHECK(!app.findFleckNode("root").itemsPresenter());
    grid.setItemsSource(rows.nativeHandle());
    app.openWindow();
    OK(ui_host_resize(app.nativeHandle(),500,420,96));
    OK(ui_host_focus(app.nativeHandle(),1));
    app.poll(0);
    auto click = [&](Node node) {
        const auto p = node.toWindow({10,10});
        OK(ui_host_pointer(app.nativeHandle(),UI_POINTER_DOWN,int(p.x),int(p.y)));
        OK(ui_host_pointer(app.nativeHandle(),UI_POINTER_UP,int(p.x),int(p.y)));
        app.poll(0);
    };
    auto replace = [&](Node node, const char* face) {
        const auto panel = node.itemsPresenter();
        CHECK(panel && panel->childCount(UI_VISUAL_TREE) == node.childCount(UI_LOGICAL_TREE));
        const auto first = node.child(UI_LOGICAL_TREE,0).debugId();
        const auto previous = panel->debugId();
        ui_component* component = nullptr;
        OK(ui_node_get_component(node.nativeHandle(),&component));
        CHECK(component->declaration.children.empty() && component->declaration.supplied_content.empty());
        auto frame = node.child(UI_VISUAL_TREE,0);
        auto lease = std::make_shared<int>(0);
        const std::weak_ptr<int> retained = lease;
        frame.setRenderCallback([lease](DrawingContext&) {});
        auto overlay = AdornerLayer::add(frame,[lease](DrawingContext&) {});
        lease.reset();
        CHECK(ui_component_apply_template(component,"urn:views","missing",nullptr) != UI_OK);
        CHECK(node.itemsPresenter()->debugId() == previous && overlay.isAttached() && !retained.expired());
        OK(ui_component_apply_template(component,"urn:views",face,nullptr));
        CHECK(!overlay.isAttached() && retained.expired());
        app.poll(0);
        CHECK(node.itemsPresenter()->debugId() != previous);
        CHECK(node.child(UI_LOGICAL_TREE,0).debugId() == first);
        CHECK(node.itemsPresenter()->child(UI_VISUAL_TREE,0).debugId() == first);
    };
    click(combo);
    click(combo.child(UI_LOGICAL_TREE,1));
    CHECK(selected == 1);
    for (int i = 0; i < 32; ++i) {
        replace(combo, i % 2 ? "ComboBoxFramed" : "ComboBoxPlain");
        CHECK(combo.value() == 1);
    }
    combo.focus();
    CHECK(app.hostKeyDown(UI_KEY_UP) && selected == 0);
    selected = 1;
    model.notify("Index");
    CHECK(combo.value() == 1);
    click(tree.child(UI_LOGICAL_TREE,0));
    CHECK(expanded);
    replace(tree,"TreeViewFramed");
    click(tree.child(UI_LOGICAL_TREE,0));
    CHECK(!expanded);
    CHECK(grid.childCount(UI_LOGICAL_TREE) < labels.size());
    auto row = grid.realizedItem(rows.item(0).first);
    CHECK(row);
    auto editor = row->child(UI_VISUAL_TREE,0).child(UI_VISUAL_TREE,0);
    editor.focus();
    app.poll(0);
    ui_host_text_state text{};
    text.struct_size = sizeof(text);
    text.version = 1;
    OK(ui_host_text_read(app.nativeHandle(),&text));
    CHECK(text.active);
    OK(ui_host_text_update(app.nativeHandle(),text.session,text.revision,"19",2,2,2,0));
    replace(grid,"DataGridFramed");
    CHECK(editor.hasFocus() && quantity == 7);
    row->finishRowEdit(true);
    CHECK(quantity == 19);
}

static void data_triggers(bool compiled)
{
    App app(UI_SOFTWARE,true);
    PropertyModel model(app);
    bool busy = true;
    int count = 0;
    model.property("Busy",[&] { return busy; });
    model.property("Count",[&] { return count; });
    load(app,R"(<Window xmlns="urn:sunfleck:v1">
        <Window.Resources>
            <Style TargetType="Button">
                <Setter Property="Opacity" Value="0.75"/>
                <Style.Triggers>
                    <MultiDataTrigger>
                        <MultiDataTrigger.Conditions>
                            <Condition Binding="{Binding Busy}" Value="true"/>
                            <Condition Binding="{Binding Count}" Value="2"/>
                        </MultiDataTrigger.Conditions>
                        <Setter Property="Opacity" Value="0.25"/>
                    </MultiDataTrigger>
                </Style.Triggers>
            </Style>
        </Window.Resources>
        <StackPanel><Grid Id="scope"><Button Id="save"/></Grid></StackPanel>
    </Window>)",compiled,model.nativeHandle());
    auto save = app.findFleckNode("save"), scope = app.findFleckNode("scope");
    const auto opacity = [&] { return save.propertyValue(UI_PROPERTY_OPACITY).number; };
    CHECK(opacity() == .75);
    count = 2;
    model.notify("Count");
    CHECK(opacity() == .25);
    busy = false;
    model.notify("Busy");
    CHECK(opacity() == .75);
    scope.setDataContext(nullptr);
    busy = true;
    model.notify("Busy");
    CHECK(opacity() == .75);
    scope.clearDataContext();
    CHECK(opacity() == .25);
    count = 3;
    model.notify("Count");
    CHECK(opacity() == .75);
}

int main() try {
    for (auto condition : {"", "<Condition Binding='{Binding Busy, Mode=TwoWay}' Value='true'/>",
                           "<Condition Binding='{Binding Busy}' Value='true'/><Condition Binding='{Binding Busy}' Value='false'/>"}) {
        auto xml = std::string("<Window xmlns='urn:sunfleck:v1'><Window.Resources><Style TargetType='Button'>"
            "<MultiDataTrigger><MultiDataTrigger.Conditions>") + condition + "</MultiDataTrigger.Conditions>"
            "<Setter Property='Opacity' Value='0.5'/></MultiDataTrigger></Style></Window.Resources><Button/></Window>";
        fleck::Page page;
        ui_fleck_diagnostic diagnostic{};
        CHECK(!fleck::parse(xml,page,diagnostic));
    }
    for (bool compiled : {false,true}) {
        data_triggers(compiled);
        component_styles(compiled);
        collection_templates(compiled);
    }
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"Control templates: %s\n",error.what());
    return 1;
}
