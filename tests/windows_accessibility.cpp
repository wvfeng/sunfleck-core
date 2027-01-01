#include <sunfleck/ui.h>
#include <cstring>

static int start_payload(ui_node* node, ui_node*, ui_pointer_action, ui_event_phase, int32_t, int32_t, void* context)
{
    auto* data=static_cast<ui_drop_data*>(context);
    return ui_node_start_drag(node,data)==UI_OK;
}

static int accept_payload(ui_node* node,const ui_drop_data* data,void*)
{
    if (data->kind==UI_DROP_OBJECT && data->object==42)
        return ui_node_set_text(node,"object 42")==UI_OK;
    if (data->kind==UI_DROP_FILES && data->count==2 &&
        !std::strcmp(data->paths[0],"C:/Sunfleck/one.txt") && !std::strcmp(data->paths[1],"C:/Sunfleck/two.txt"))
        return ui_node_set_text(node,"two paths")==UI_OK;
    return 0;
}

static ui_result scroll_page(ui_app* app)
{
    constexpr char page[] = R"(<Window xmlns="urn:sunfleck:v1" Title="Sunfleck UIA scroll" Width="400" Height="630">
      <StackPanel Spacing="4">
        <ScrollView Id="plane" Width="214" Height="114" HorizontalScrollBarVisibility="Auto">
          <Canvas Id="surface" Width="500" Height="400">
            <Button Id="start" Content="Start" Width="72" Height="32"/>
            <Button Id="end" Content="End" Width="72" Height="32" Canvas.Left="420" Canvas.Top="360"/>
          </Canvas>
        </ScrollView>
        <Button Id="shrink" Content="Shrink" Height="28"/>
        <Button Id="open" Content="Open dialog" Height="28"/>
        <Dialog Id="modal"><Button Id="dismiss" Content="Dismiss"/></Dialog>
        <ListView Id="list" Height="78"/>
        <TreeView Id="tree" Height="60">
          <TreeItem Text="One"/><TreeItem Text="Two"/><TreeItem Text="Three"/><TreeItem Text="Four"/>
        </TreeView>
        <DataGrid Id="table" Width="264" Height="108" FrozenColumnCount="1"/>
        <ScrollView Id="rtl" Width="114" Height="48" FlowDirection="RightToLeft"
                    VerticalScrollBarVisibility="Disabled" HorizontalScrollBarVisibility="Auto">
          <Canvas Width="400" Height="80"/>
        </ScrollView>
        <ScrollView Id="disabled" Height="36" IsEnabled="false"><Canvas Height="200"/></ScrollView>
        <ScrollView Id="fit" Height="30"><TextBlock Id="status" Height="20" Text="Waiting"/></ScrollView>
      </StackPanel>
    </Window>)";
    auto status = ui_app_load_fleck(app, page, sizeof(page)-1, nullptr);
    auto find = [&](const char* id) {
        ui_node* node = nullptr;
        if (status == UI_OK) status = ui_app_find_fleck_node(app, id, &node);
        return node;
    };
    auto* plane = find("plane");
    auto* surface = find("surface");
    auto* shrink = find("shrink");
    auto* list = find("list");
    auto* grid = find("table");
    auto* open = find("open");
    auto* dismiss = find("dismiss");
    auto* modal = find("modal");
    if (status != UI_OK) return status;
    status = ui_scroll_set_changed_handler(plane, [](void* context, ui_node*, uint32_t changes, const ui_scroll_metrics* metrics) {
        if (!(changes & UI_SCROLL_PROGRAMMATIC) || metrics->max_left - metrics->left > 1.e-7 ||
            metrics->max_top - metrics->top > 1.e-7) return;
        // ScrollChanged is read-only. Update the visible marker on the next dispatch.
        ui_app_post(static_cast<ui_app*>(context), [](void* owner) {
            ui_node* label = nullptr;
            if (ui_app_find_fleck_node(static_cast<ui_app*>(owner), "status", &label) == UI_OK)
                ui_node_set_text(label, "At end");
        }, context, nullptr);
    }, app);
    if (status == UI_OK) status = ui_node_set_action(shrink, [](ui_node*, void* context) {
        ui_node_set_height(static_cast<ui_node*>(context), 40);
    }, surface);
    if (status == UI_OK) status = ui_node_set_action(open, [](ui_node*, void* context) {
        ui_node_set_value(static_cast<ui_node*>(context), 1);
    }, modal);
    if (status == UI_OK) status = ui_node_set_action(dismiss, [](ui_node*, void* context) {
        ui_node_set_value(static_cast<ui_node*>(context), 0);
    }, modal);
    ui_model* rows = nullptr;
    const char* labels[100]{};
    for (auto& item : labels) item = "row";
    labels[99] = "last row";
    if (status == UI_OK) status = ui_model_create(app, &rows);
    if (status == UI_OK) status = ui_model_enable_text_collection(rows);
    if (status == UI_OK) status = ui_collection_splice(rows, 0, 0, labels, 100);
    if (status == UI_OK) status = ui_node_set_items_source(list, rows);
    const ui_data_grid_column columns[] = {{"Id","Id",50,0}, {"Name","Name",200,0}, {"Value","Value",200,0}};
    if (status == UI_OK) status = ui_data_grid_set_columns(grid, columns, 3);
    if (status == UI_OK) status = ui_data_grid_set_cell_provider(grid, [](void*, uint64_t, uint32_t, const char* path) {
        return path;
    }, nullptr);
    if (status == UI_OK) status = ui_node_set_items_source(grid, rows);
    return status;
}

static ui_result controls_page(ui_app* app, ui_drop_data& files, ui_drop_data& object)
{
    constexpr char page[] = R"(<Window xmlns="urn:sunfleck:v1" Title="Sunfleck UIA acceptance" Width="480" Height="630">
      <StackPanel>
        <Button Id="apply" Content="Apply" DragText="dropped text"/>
        <CheckBox Id="enabled" Text="Enabled"/>
        <TextBox Id="editor" Text="initial" AllowDrop="true"/>
        <PasswordBox Id="secret" Text="sensitive"/>
        <Slider Id="level" Value="15"/>
        <ComboBox Id="choices"><ListItem Text="first"/><ListItem Text="second"/></ComboBox>
        <Button Id="fileDrag" Content="Drag two paths"/>
        <Button Id="objectDrag" Content="Drag object"/>
        <Button Id="dropTarget" Content="Drop here"/>
        <Button Id="openDialog" Content="Open"/>
        <CommandBar Id="tools" Text="More actions" AccessibleName="Document commands">
          <Button Id="save" Icon="Save" AccessibleName="Save file"/>
          <Button Id="refresh"><StackPanel Orientation="Horizontal">
            <Icon Source="Refresh"/><Label Text="Reload"/>
          </StackPanel></Button>
          <ToggleButton Id="pin" Text="Pin" Icon="Pin" Overflow="Always"/>
        </CommandBar>
        <Icon Id="state" Source="Check" AccessibleName="Ready"/>
        <Dialog Id="modal"><Button Id="closeDialog" Content="Close"/></Dialog>
      </StackPanel></Window>)";
    auto status=ui_app_load_fleck(app,page,std::strlen(page),nullptr);
    ui_node *file_node=nullptr,*object_node=nullptr,*target=nullptr;
    if(status==UI_OK) status=ui_app_find_fleck_node(app,"fileDrag",&file_node);
    if(status==UI_OK) status=ui_app_find_fleck_node(app,"objectDrag",&object_node);
    if(status==UI_OK) status=ui_app_find_fleck_node(app,"dropTarget",&target);
    if(status==UI_OK) status=ui_node_set_pointer_handler(file_node,UI_POINTER_DOWN,UI_EVENT_DIRECT,start_payload,&files);
    if(status==UI_OK) status=ui_node_set_pointer_handler(object_node,UI_POINTER_DOWN,UI_EVENT_DIRECT,start_payload,&object);
    if(status==UI_OK) status=ui_node_set_drop_handler(target,UI_DROP_FILES|UI_DROP_OBJECT,accept_payload,nullptr);
    ui_node *open=nullptr, *close=nullptr, *dialog=nullptr;
    if(status==UI_OK) status=ui_app_find_fleck_node(app,"openDialog",&open);
    if(status==UI_OK) status=ui_app_find_fleck_node(app,"closeDialog",&close);
    if(status==UI_OK) status=ui_app_find_fleck_node(app,"modal",&dialog);
    if(status==UI_OK) status=ui_node_set_action(open,[](ui_node*,void* node){ ui_node_set_value(static_cast<ui_node*>(node),1); },dialog);
    if(status==UI_OK) status=ui_node_set_action(close,[](ui_node*,void* node){ ui_node_set_value(static_cast<ui_node*>(node),0); },dialog);
    return status;
}

int main(int argc, char** argv)
{
    const ui_app_options options{sizeof(options), UI_API_VERSION, UI_SOFTWARE, 0};
    ui_app* app=nullptr;
    if (ui_app_create(&options,&app)!=UI_OK) return 1;
    const char* paths[]={"C:/Sunfleck/one.txt","C:/Sunfleck/two.txt"};
    ui_drop_data files{UI_DROP_FILES,nullptr,paths,2};
    ui_drop_data object{UI_DROP_OBJECT,nullptr,nullptr,0,app,42};
    const bool scroll = argc > 1 && !std::strcmp(argv[1], "--scroll");
    auto status = scroll ? scroll_page(app) : controls_page(app, files, object);
    if(status==UI_OK) status=ui_app_open_window(app);
    if(status==UI_OK) status=ui_app_run(app);
    ui_app_destroy(app);
    return status==UI_EXITED ? 0 : 1;
}

