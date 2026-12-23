#include <sunfleck/commands.hpp>
#include <sunfleck/validation.hpp>

// No engine, App, window or native library is required by this target.
using namespace sunfleck;
namespace {
struct Form : ObservableValidator {
    ObservableProperty<bool> editable{true};
    int executions = 0;
    void validate(std::string message) { setError("name", std::move(message)); }
};
static_assert(INotifyDataErrorInfo<Form> && INotifyPropertyChanged<Form>);
}

int main()
{
    Form model;
    int notifications = 0, errors = 0;
    auto validation = model.subscribeErrorsChanged([&](std::string_view path) {
        if (path == "name") ++errors;
    });
    {
        RelayCommand save([&] { ++model.executions; },
                          [&] { return model.editable.value() && !model.hasErrors(); });
        save.dependsOn(model, "hasErrors");
        save.dependsOn(model.editable);
        auto subscription = save.subscribeCanExecuteChanged([&] { ++notifications; });
        ICommand& command = save;
        command.execute();
        model.validate("Required");
        model.validate("Required");
        command.execute();
        if (command.canExecute() || errors != 1 || notifications != 1 || model.executions != 1) return 1;
        model.validate("Too short");
        if (model.error("name") != "Too short" || notifications != 1 || errors != 2) return 2;
        model.editable = false;
        model.validate("");
        if (command.canExecute() || notifications != 3 || errors != 3) return 3;
        model.editable = true;
        command.execute();
        if (!command.canExecute() || model.executions != 2 || notifications != 4) return 4;
        subscription.reset();
        model.editable = false;
        if (notifications != 4) return 5;
    }
    validation.reset();
    model.validate("Required");
    model.editable = true;
    return errors == 3 && notifications == 4 ? 0 : 6;
}
