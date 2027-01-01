#include <sunfleck/property_model.hpp>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace sunfleck;

int main() try
{
    App app(UI_SOFTWARE);
    app.loadFleck(R"(<Window xmlns="urn:sunfleck:v1" Title="Sunfleck UIA patterns" Width="500" Height="560">
      <StackPanel Spacing="4">
        <DataGrid Id="table" Width="366" Height="160" FrozenColumnCount="1" SelectionUnit="Cell">
          <DataGrid.Columns>
            <DataGridTextColumn Header="Key" Binding="{Binding Key}" Width="76"/>
            <DataGridTextColumn Header="Name" Binding="{Binding Name}" Width="290"/>
            <DataGridTemplateColumn Header="Value" Width="240" Binding="{Binding Value}">
              <DataGridTemplateColumn.CellTemplate>
                <DataTemplate><TextBlock Text="{Binding Value}"/></DataTemplate>
              </DataGridTemplateColumn.CellTemplate>
              <DataGridTemplateColumn.CellEditingTemplate>
                <DataTemplate><TextBox Text="{Binding Value, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/></DataTemplate>
              </DataGridTemplateColumn.CellEditingTemplate>
            </DataGridTemplateColumn>
          </DataGrid.Columns>
        </DataGrid>
        <Button Id="editCell" Content="Edit last cell" Height="30"/>
        <TextBox Id="editor" Text="A🌱汉Z" Height="34"/>
        <TextBlock Id="selectable" Text="Selectable sample" IsTextSelectionEnabled="true" Height="28"/>
        <TextBlock Id="plain" Text="Read only sample" Height="28"/>
        <DocumentView Id="article" Height="128"/>
        <PasswordBox Id="secret" Text="private-token" Height="34"/>
        <Button Id="reorder" Content="Sort descending" Height="30"/>
      </StackPanel>
    </Window>)");
    std::vector<std::unique_ptr<PropertyModel>> items;
    std::vector<ui_model*> models;
    std::vector<const char*> labels(100,"row");
    for (int i=0; i<100; ++i) {
        auto item = std::make_unique<PropertyModel>(app);
        item->property("Key",[i] { return std::to_string(i); });
        item->property("Name",[i] { return "Name " + std::to_string(i); });
        auto value = std::make_shared<int>(1000+i);
        item->property("Value",[value] { return *value; },[value](int next) { *value = next; });
        models.push_back(item->nativeHandle());
        items.push_back(std::move(item));
    }
    PropertyModel rows(app);
    rows.enableTextCollection();
    rows.spliceModels(0,0,labels,models);
    auto grid = app.findFleckNode("table");
    grid.setItemsSource(rows.nativeHandle());
    app.findFleckNode("reorder").setAction([](ui_node*,void* context) noexcept {
        ui_data_grid_sort_column(static_cast<ui_node*>(context),0,1);
    },grid.nativeHandle());
    struct Edit { ui_node* grid; uint64_t identity; };
    Edit edit{grid.nativeHandle(),rows.item(99).first};
    app.findFleckNode("editCell").setAction([](ui_node*,void* context) noexcept {
        const auto& target = *static_cast<Edit*>(context);
        ui_node *row = nullptr, *input = nullptr;
        if (ui_node_get_realized_item(target.grid,target.identity,UINT32_MAX,&row) == UI_OK && row &&
            ui_data_grid_begin_edit(row,2,&input) == UI_OK && input) ui_node_focus(input);
    },&edit);
    std::string article = R"({"version":1,"blocks":[{"kind":"paragraph","spans":[{"text":"first marker"}]},)";
    for (int i=0; i<40; ++i) {
        article += R"({"kind":"paragraph","spans":[{"text":"middle paragraph"}]},)";
    }
    article += R"({"kind":"paragraph","spans":[{"text":"last marker"}]}]})";
    app.findFleckNode("article").loadDocument(article);
    app.openWindow();
    return app.run() == UI_EXITED ? 0 : 1;
} catch (const std::exception& error) {
    std::fprintf(stderr,"Accessibility patterns: %s\n",error.what());
    return 1;
}
