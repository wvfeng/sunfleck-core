#include <sunfleck/ui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REQUIRE(test) do { if (!(test)) { fprintf(stderr,"BindingGroup %d: %s\n",__LINE__,#test); exit(1); } } while (0)
#define OK(call) REQUIRE((call)==UI_OK)

typedef struct Range { ui_model* model; int start, end, writes; } Range;
static ui_result read_number(void* context,ui_binding_value* value)
{
    value->kind=UI_VALUE_INT;
    value->integer=*(int*)context;
    return UI_OK;
}
static ui_result write_start(void* context,const ui_binding_value* value)
{
    *(int*)context=(int)value->integer;
    return UI_OK;
}
static ui_result read_end(void* context,ui_binding_value* value)
{
    return read_number(&((Range*)context)->end,value);
}
static ui_result validate_end(void* context,const ui_binding_value* value)
{
    (void)context;
    return value->integer<0 ? UI_ERROR_INVALID_ARGUMENT : UI_OK;
}
static ui_result write_end(void* context,const ui_binding_value* value)
{
    Range* range=(Range*)context;
    ++range->writes;
    range->end=(int)value->integer;
    ui_model_set_validation_error(range->model,"End",range->end==11 ? "Rejected 11" : NULL);
    return range->end==13 ? UI_ERROR_INVALID_STATE : UI_OK;
}
static ui_result rule(void* context,ui_node* root,ui_binding_group_phase phase,ui_model* source,const char* path)
{
    Range* range=(Range*)context;
    ui_binding_value a={0},b={0};
    (void)source; (void)path;
    if (phase!=UI_GROUP_VALIDATING) return UI_OK;
    OK(ui_binding_group_get_value(root,range->model,"Start",&a));
    OK(ui_binding_group_get_value(root,range->model,"End",&b));
    REQUIRE(a.kind==UI_VALUE_INT && b.kind==UI_VALUE_INT);
    REQUIRE(ui_binding_group_commit_edit(root,NULL,NULL)==UI_ERROR_INVALID_STATE);
    if (a.integer>b.integer) {
        OK(ui_binding_group_set_error(root,"Reversed range"));
        return UI_ERROR_INVALID_ARGUMENT;
    }
    return UI_OK;
}
static void edit(ui_app* app,ui_node* editor,const char* text)
{
    ui_host_text_state state={0};
    uint32_t n=(uint32_t)strlen(text);
    state.struct_size=sizeof(state);state.version=1;
    OK(ui_node_focus(editor)); OK(ui_app_poll(app,0));
    OK(ui_host_text_read(app,&state)); REQUIRE(state.active);
    OK(ui_host_text_update(app,state.session,state.revision,text,n,n,n,0)); OK(ui_app_poll(app,0));
}
static int equals(ui_node* node,const char* expected)
{
    char buffer[64];uint32_t size=sizeof(buffer);
    OK(ui_node_get_text(node,buffer,&size));
    return strcmp(buffer,expected)==0;
}
static ui_result read_choice(void* context,ui_binding_value* value)
{
    value->kind=UI_VALUE_STRING;
    value->string=(const char*)context;
    return UI_OK;
}
static ui_result write_choice(void* context,const ui_binding_value* value)
{
    if (value->kind!=UI_VALUE_STRING || strlen(value->string)>=32) return UI_ERROR_INVALID_ARGUMENT;
    memcpy(context,value->string,strlen(value->string)+1);
    return UI_OK;
}
static void text_selection(ui_app* app)
{
    ui_model *source=NULL,*rows=NULL;
    ui_node *form=NULL,*list=NULL;
    char choice[32]="second";
    const char* labels[]={"first","second","second"};
    const ui_model_property field={sizeof(field),1,"Choice",UI_VALUE_STRING,read_choice,write_choice,choice};
    ui_binding_candidate binding={0};
    binding.path="Choice";
    binding.mode=UI_BIND_TWO_WAY;
    uint32_t index=0;
    OK(ui_model_create(app,&source)); OK(ui_model_add_property(source,&field));
    OK(ui_model_create(app,&rows)); OK(ui_model_enable_text_collection(rows));
    OK(ui_collection_splice(rows,0,0,labels,3));
    OK(ui_node_create(app,UI_STACK_PANEL,&form)); OK(ui_node_set_binding_group(form,"Edit"));
    OK(ui_node_create(app,UI_COMBO_BOX,&list)); OK(ui_node_append(form,list));
    OK(ui_node_set_items_source(list,rows));
    OK(ui_node_bind_model_options(list,source,UI_PROPERTY_SELECTED_ITEM,&binding));
    OK(ui_node_get_value(list,&index)); REQUIRE(index==1);
    OK(ui_node_set_value(list,2)); OK(ui_node_update_source(list,UI_PROPERTY_SELECTED_ITEM));
    OK(ui_model_notify_property_changed(source,"Choice"));
    OK(ui_node_get_value(list,&index)); REQUIRE(index==2);
    OK(ui_node_set_value(list,0)); OK(ui_node_update_source(list,UI_PROPERTY_SELECTED_ITEM));
    REQUIRE(!strcmp(choice,"first"));
    OK(ui_model_destroy(source)); OK(ui_model_destroy(rows));
}

int main(void)
{
    const char xml[]="<Window xmlns='urn:sunfleck:v1' Width='400' Height='280'><StackPanel Id='form'>"
        "<StackPanel.BindingGroup><BindingGroup Name='Edit'/></StackPanel.BindingGroup>"
        "<TextBox Id='a' Text='{Binding Start}'/><StackPanel>"
        "<StackPanel.BindingGroup><BindingGroup/></StackPanel.BindingGroup>"
        "<TextBox Id='b' Text='{Binding End, BindingGroupName=Edit}'/>"
        "</StackPanel><TextBlock Id='mirror' Text='{Binding End}'/></StackPanel></Window>";
    ui_app* app=NULL;
    const ui_app_options opts={sizeof(opts),UI_API_VERSION,UI_SOFTWARE,UI_HEADLESS};
    Range range={NULL,1,10,0};
    ui_node *form=NULL,*a=NULL,*b=NULL,*mirror=NULL,*member=NULL;
    ui_model* source=NULL;
    ui_property target;
    const char *path=NULL,*message=NULL;
    int dirty=0,pending=0;
    ui_model_property fields[]={
        {sizeof(ui_model_property),1,"Start",UI_VALUE_INT,read_number,write_start,&range.start},
        {sizeof(ui_model_property),1,"End",UI_VALUE_INT,read_end,write_end,&range}
    };
    OK(ui_app_create(&opts,&app)); OK(ui_model_create(app,&range.model));
    OK(ui_model_add_properties(range.model,fields,2));
    OK(ui_model_set_property_validator(range.model,"End",validate_end));
    OK(ui_app_load_fleck_with_model(app,xml,sizeof(xml)-1,range.model,NULL,NULL));
    OK(ui_app_find_fleck_node(app,"form",&form)); OK(ui_app_find_fleck_node(app,"a",&a));
    OK(ui_app_find_fleck_node(app,"b",&b)); OK(ui_app_find_fleck_node(app,"mirror",&mirror));
    OK(ui_app_open_window(app)); OK(ui_host_resize(app,400,280,96)); OK(ui_host_focus(app,1)); OK(ui_app_poll(app,0));
    OK(ui_binding_group_begin_edit(form));
    edit(app,a,"4"); edit(app,b,"bad");
    OK(ui_node_group_member(form,0,&member,&target,&source,&path,&pending));
    REQUIRE(source==range.model && !strcmp(path,"Start") && member==a && pending);
    OK(ui_node_preview_source(a,UI_PROPERTY_TEXT));
    REQUIRE(ui_binding_group_commit_edit(form,rule,&range)==UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(range.start==1 && range.end==10 && equals(b,"bad"));
    edit(app,b,"-1");
    REQUIRE(ui_binding_group_validate_without_update(form,rule,&range)==UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(range.writes==0);
    edit(app,b,"3");
    REQUIRE(ui_binding_group_validate_without_update(form,rule,&range)==UI_ERROR_INVALID_ARGUMENT);
    OK(ui_binding_group_get_error(form,&message)); REQUIRE(message && !strcmp(message,"Reversed range"));
    edit(app,b,"13");
    OK(ui_binding_group_validate_without_update(form,rule,&range));
    REQUIRE(range.start==1 && range.end==10 && !range.writes);
    REQUIRE(ui_binding_group_commit_edit(form,rule,&range)==UI_ERROR_INVALID_STATE);
    REQUIRE(range.start==1 && range.end==10 && equals(a,"4") && equals(b,"13"));
    edit(app,b,"11");
    REQUIRE(ui_binding_group_commit_edit(form,rule,&range)==UI_ERROR_INVALID_ARGUMENT);
    REQUIRE(range.start==1 && range.end==10 && equals(b,"11"));
    edit(app,b,"9"); OK(ui_binding_group_update_sources(form,rule,&range));
    REQUIRE(range.start==4 && range.end==9 && equals(mirror,"9"));
    OK(ui_binding_group_is_dirty(form,&dirty)); REQUIRE(!dirty);
    edit(app,b,"8"); OK(ui_binding_group_update_sources(form,rule,&range));
    edit(app,a,"7"); OK(ui_binding_group_cancel_edit(form));
    REQUIRE(range.start==1 && range.end==10 && equals(a,"1") && equals(b,"10") && equals(mirror,"10"));
    edit(app,b,"5"); OK(ui_binding_group_commit_edit(form,rule,&range));
    REQUIRE(range.start==1 && range.end==5);
    OK(ui_binding_group_get_error(form,&message)); REQUIRE(message==NULL);
    text_selection(app);
    ui_app_destroy(app);
    return 0;
}
