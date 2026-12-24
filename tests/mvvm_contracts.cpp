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

struct Editor : ObservableValidator {
    ObservableProperty<int> count{0}, price{2};
    int total() const { return price.value()*count.value(); }
    Editor() {
        dependsOn("total",count,price);
        dependsOn("summary","total");
        addRule("count",count,[](int n) { return n <= 0 ? "Required" : ""; });
        addRule("count",count,[](int n) { return n > 99 ? "Maximum" : ""; });
    }
};

int main()
{
    Editor editor;
    if (!editor.hasErrors() || editor.error("count") != "Required") return 10;
    int totals = 0, summaries = 0, invalidations = 0;
    auto fields = editor.subscribePropertyChanged([&](auto path) {
        totals += path == "total";
        summaries += path == "summary";
    });
    mvvm::RelayCommand<int> change([&](int n) { editor.count = n; }, [](int n) { return n > 0; });
    change.dependsOn(editor.price);
    change.dependsOn(editor.count);
    auto updated = change.subscribeCanExecuteChanged([&] { ++invalidations; });
    if (change.canExecute() || change.canExecute(true) || change.canExecute(INT64_MAX) ||
        change.canExecute(std::string("2")) || change.canExecute(int64_t{0})) return 11;
    batchUpdate([&] {
        change.execute(int64_t{1});
        batchUpdate([&] { change.execute(int64_t{3}); editor.price = 5; });
        if (totals) throw std::runtime_error("early property event");
    });
    if (editor.total() != 15 || totals != 1 || summaries != 1 || invalidations != 1 || !editor.validateAll()) return 12;
    try {
        batchUpdate([&] { editor.count = 111; throw 42; });
    } catch (int) {}
    if (editor.error("count") != "Maximum" || editor.validateAll() || totals != 2) return 13;
    std::string result;
    mvvm::RelayCommand<std::string> text([&](const auto& s) { result = s; });
    text.execute(std::string("typed"));
    if (result != "typed") return 14;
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
