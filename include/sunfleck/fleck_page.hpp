#pragma once

#include <sunfleck/ui.hpp>
#include <sunfleck/binding.hpp>
#include <sunfleck/commands.hpp>
#include <sunfleck/validation.hpp>
#include <sunfleck/observable_collection.hpp>

#include <exception>
#include <functional>
#include <optional>
#include <type_traits>

namespace sunfleck {

namespace detail {
template<class T> auto childAddress(T& value)
{
    if constexpr (std::is_pointer_v<T>) {
        return value;
    } else if constexpr (requires { value.get(); *value; }) {
        return value.get();
    } else if constexpr (requires { value.has_value(); *value; }) {
        return value.has_value() ? std::addressof(*value) : nullptr;
    } else {
        return std::addressof(value);
    }
}

// Generated paths walk each owner anew. Listeners belong to one bound path,
// so replacing an intermediate object drops all downstream subscriptions.
struct PathWatch {
    std::function<void()> invalidate;
    std::vector<std::shared_ptr<const void>> keep;
    std::vector<PropertyChangedConnection> connections;
    const void* receiver = nullptr;
    uint64_t revision = 0;
    void publish(PropertyModel& model, const std::string& path, const void* current) {
        if (receiver != current) {
            receiver = current;
            ++revision;
        }
        model.setReadState(path.c_str(), current ? 0 : UI_PROPERTY_STATE_UNRESOLVED, revision);
    }
    void reset() { connections.clear(); keep.clear(); }
    template<class Owner> void observe(Owner& parent, std::string_view segment) {
        if constexpr (INotifyPropertyChanged<Owner>) {
            if (invalidate) {
                connections.push_back(parent.subscribePropertyChanged(
                    [changed = invalidate, name = std::string(segment)](std::string_view path) {
                        if (path.empty() || path == name) { changed(); }
                    }));
            }
        }
    }
    template<class Owner, class Read>
    auto step(Owner* parent, const char* name, Read read, bool root) {
        using Value = std::remove_cvref_t<decltype(read(*parent))>;
        if constexpr (observableProperty<Value>) {
            using Pointer = decltype(childAddress(read(*parent).value()));
            if (!parent) { return Pointer{}; }
            auto& field = read(*parent);
            observe(field,"");
            return childAddress(field.value());
        } else {
            using Pointer = decltype(childAddress(std::declval<decltype(read(*parent))&>()));
            if (!parent) { return Pointer{}; }
            if (!root) { observe(*parent,name); }
            auto&& member = read(*parent);
            if constexpr (!std::is_lvalue_reference_v<decltype(member)> && !std::is_pointer_v<Value>) {
                static_assert(std::is_convertible_v<Value,std::shared_ptr<const void>>,
                    "An intermediate getter must return a reference, pointer or shared_ptr");
                keep.emplace_back(member);
            }
            return childAddress(member);
        }
    }
};
}

// A page and its model must outlive the event loop, on the same UI thread.
// Async methods use the original model. Post changes to the UI thread.
template<class Model>

class FleckPage {
public:
    FleckPage(App& app, Model& model) : app_(app), model_(model), properties_(app)
    {
        if constexpr (NotifiesPropertyChanged<Model>) {
            connection_ = model.subscribePropertyChanged([this](std::string_view path) {
                properties_.notifyIfRegistered(path);
                refreshCommands(path);
            });
        }
    }
    ~FleckPage()
    {
        connection_.reset();
        validation_.reset();
        // Destroy commands first: native disposal joins their workers before
        // releasing the callbacks and model they reference.
        for (auto& action : actions_) {
            action->changed.reset();
            action->cancel.reset();
        }
        context_.reset();
        // Native disposal joins and discards completion. Other pages may
        // still bind the same command, so restore its idle state as well.
        for (auto& action : actions_) action->finish({});
    }

    FleckPage(const FleckPage&) = delete;
    FleckPage& operator=(const FleckPage&) = delete;

    template<auto Method>
        requires (requires(Model& model, CancellationToken token) { { (model.*Method)(token) } -> std::same_as<void>; } ||
            requires(Model& model) { { (model.*Method)() } -> std::same_as<void>; })
    void bindAsyncCommand(const char* name)
    {
        requireUnloaded();
        actions_.push_back(std::make_unique<Action>(Action{*this, name, nullptr,
            [](Model& model, CancellationToken token) {
                if constexpr (requires { (model.*Method)(token); }) { (model.*Method)(token); }
                else { (model.*Method)(); }
            }}));
    }

    template<auto Method>
        requires (requires(Model& model, Node node) { { (model.*Method)(node) } -> std::same_as<void>; } ||
            requires(Model& model) { { (model.*Method)() } -> std::same_as<void>; })
    void bindCommand(const char* name)
    {
        requireUnloaded();
        actions_.push_back(std::make_unique<Action>(Action{*this, name, [](FleckPage& page, Node node) {
            if constexpr (requires { (page.model_.*Method)(node); }) { (page.model_.*Method)(node); }
            else { (page.model_.*Method)(); }
            page.refresh();
        }}));
    }

    void load(FleckModelLoader loader)
    {
        if (loaded_) { throw Error(UI_ERROR_INVALID_STATE); }
        prepareBindings();
        context_->load(nullptr, loader, properties_.nativeHandle());
        loaded_ = true;
    }
    // Create adapters and commands without loading a page or evaluating getters.
    void prepareBindings()
    {
        if (context_) { return; }
        for (auto& connect : selections_) { connect(); }
        selections_.clear();
        DataContext context(app_.nativeHandle());
        exportBindings(context);
        if constexpr (INotifyDataErrorInfo<Model>) {
            auto validate = [this](std::string_view path) {
                properties_.updateErrors(model_,path);
            };
            validation_ = model_.subscribeErrorsChanged(validate);
            if (model_.hasErrors()) validate({});
        }
        context_.emplace(std::move(context));
    }
    void load(std::string_view xml)
    {
        if (loaded_) { throw Error(UI_ERROR_INVALID_STATE); }
        prepareBindings();
        detail::check(ui_app_load_fleck_with_model(app_.nativeHandle(), xml.data(), xml.size(),
            properties_.nativeHandle(), nullptr, nullptr));
        loaded_ = true;
    }
    PropertyModel& properties() noexcept { return properties_; }
    template<class Read>
    void bindProperty(const char* name, Read read)
    {
        requireUnloaded();
        properties_.property(name, [this, read] { return read(model_); });
    }
    template<class Read, class Write>
    void bindProperty(const char* name, Read read, Write write)
    {
        requireUnloaded();
        properties_.property(name, [this, read] { return read(model_); }, [this, write](auto value) {
            write(model_, std::move(value));
        });
    }
    void notifyPropertyChanged(std::string_view path = {}) { properties_.notifyIfRegistered(path); refreshCommands(path); }
    template<bool Writable, class Factory = void, class... Expected, class Read, class Write>
    void bindGeneratedProperty(const char* name, Read read, Write write)
    {
        using Value = std::remove_cvref_t<decltype(read(model_))>;
        if constexpr (detail::selectedItem<Value>) {
            selections_.push_back([this,read,path = std::string(name)] {
                auto& field = read(model_);
                field.template bind<Factory>(properties_,path.c_str());
                selectedConnections_.push_back(field.subscribePropertyChanged([this,path](auto) { properties_.notify(path); }));
            });
        } else if constexpr (detail::selectionCollection<Value>) {
            static_assert(std::is_lvalue_reference_v<decltype(read(model_))>);
            // ItemsSource must be registered first, independent of member names.
            selections_.push_back([this,read,path = std::string(name)] {
                auto selected = read(model_).template bind<Factory>(app_);
                properties_.property(path.c_str(),[selected] { return selected->nativeHandle(); });
            });
        } else if constexpr (detail::observableCollection<Value>) {
            static_assert(std::is_lvalue_reference_v<decltype(read(model_))>, "Collections must be returned by reference");
            auto source = read(model_).template bind<Expected...>(app_,Factory{});
            properties_.property(name,[source] { return source->nativeHandle(); });
        } else if constexpr (detail::observableProperty<Value>) {
            auto& field = read(model_);
            properties_.template observable<Writable>(name, field);
        } else if constexpr (std::same_as<Value, TextSource>) {
            properties_.textSource(name, read(model_));
        } else if constexpr (Writable) {
            bindProperty(name, read, write);
        } else {
            bindProperty(name, read);
        }
    }

    // Keep accepting headers produced by the previous generator.
    template<bool Writable, class Factory = void, class... Expected, class Owner, class Read, class Write>
    void bindGeneratedChild(const char* name, Owner owner, Read read, Write write) {
        bindGeneratedPath<Writable,Factory,Expected...>(name,
            [owner](Model& root, detail::PathWatch&) { return detail::childAddress(owner(root)); },read,write);
    }

    template<bool Writable, class Factory, class... Expected, class Owner, class Read, class Write>
    void bindGeneratedPath(const char* name, Owner owner, Read read, Write write) {
        auto watch = std::make_shared<detail::PathWatch>();
        watch->invalidate = [this,path = std::string(name)] { properties_.notify(path); };
        auto resolve = [owner,watch](Model& root) {
            watch->reset();
            return owner(root,*watch);
        };
        using Child = std::remove_pointer_t<decltype(resolve(model_))>;
        using Field = std::remove_cvref_t<decltype(read(std::declval<Child&>()))>;
        const std::string path(name);
        auto leaf = path.substr(path.rfind('.') + 1);
        if constexpr (detail::observableCollection<Field> || detail::selectionCollection<Field>) {
            static_assert(std::is_lvalue_reference_v<decltype(read(std::declval<Child&>()))>);
            auto current = std::make_shared<std::shared_ptr<PropertyModel>>();
            bindProperty(name,[this,resolve,watch,path,leaf,read,current](Model& root) -> ui_model* {
                auto* child = resolve(root);
                watch->publish(properties_,path,child);
                if (!child) { current->reset(); return nullptr; }
                watch->observe(*child,leaf);
                if constexpr (detail::selectionCollection<Field>) {
                    *current = read(*child).template bind<Factory>(app_);
                } else {
                    *current = read(*child).template bind<Expected...>(app_,Factory{});
                }
                return (*current)->nativeHandle();
            });
        } else if constexpr (std::same_as<Field, TextSource>) {
            auto* child = resolve(model_);
            if (!child) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
            properties_.textSource(name,read(*child));
        } else {
            auto get = [this,resolve,watch,path,leaf,read](Model& root) {
                auto* child = resolve(root);
                // The native engine owns draft invalidation and priority selection.
                // The transport value below is immaterial for a disconnected leaf.
                watch->publish(properties_,path,child);
                if constexpr (INotifyDataErrorInfo<Child>) {
                    auto update = [this,child,leaf,path](std::string_view changed) {
                        if (changed.empty() || changed == leaf) {
                            const auto message = child ? std::string(child->error(leaf)) : std::string{};
                            detail::check(ui_model_set_validation_error(properties_.nativeHandle(),path.c_str(),message.c_str()));
                        }
                    };
                    if (child) watch->connections.push_back(child->subscribeErrorsChanged(update));
                    update({});
                }
                if constexpr (detail::observableProperty<Field>) {
                    if (!child) { return typename Field::value_type{}; }
                    auto& field = read(*child);
                    watch->observe(field,"");
                    return field.value();
                } else {
                    if (!child) { return Field{}; }
                    watch->observe(*child,leaf);
                    return read(*child);
                }
            };
            if constexpr (Writable) {
                bindProperty(name,get,[owner,watch,write](Model& root, auto value) {
                    detail::PathWatch access;
                    auto* child = owner(root,access);
                    if (!child || child != watch->receiver) { throw Error(UI_ERROR_INVALID_STATE); }
                    write(*child,std::move(value));
                });
            } else {
                bindProperty(name,get);
            }
        }
    }

    template<bool Async, class Owner, class Member, class Invoke>
    void bindGeneratedCommand(const char* name, Owner owner, Member member, Invoke invoke) {
        using Child = std::remove_pointer_t<decltype(owner(model_,std::declval<detail::PathWatch&>()))>;
        using Field = decltype(member(std::declval<Child&>()));
        if constexpr (std::same_as<Field, std::nullptr_t>) {
            bindPathCommand<Async>(name,owner,invoke);
        } else {
            requireUnloaded();
            using Command = std::remove_pointer_t<decltype(detail::childAddress(std::declval<Field>()))>;
            static_assert(Async == std::same_as<Command,AsyncRelayCommand>,
                          "AsyncRelayCommand requires CommandMode=Async");
            auto action = std::make_unique<Action>(Action{*this,name,nullptr});
            action->resolve = [this,owner,member](Action& target) -> ICommand* {
                detail::PathWatch access;
                auto* child = owner(model_,access);
                if (!child) { target.owner.clear(); return nullptr; }
                auto& field = member(*child);
                if constexpr (std::is_convertible_v<Field,std::shared_ptr<const void>>) access.keep.emplace_back(field);
                auto* current = detail::childAddress(field);
                target.owner = std::move(access.keep);
                return current;
            };
            if constexpr (Async) {
                action->worker = [raw = action.get()](Model&, CancellationToken token) {
                    raw->running->execute(raw->parameter,token);
                };
            } else {
                action->execute = [raw = action.get()](FleckPage&, Node) {
                    auto parameter = raw->parameter;
                    auto keep = raw->owner;
                    raw->relay->execute(parameter);
                };
            }
            actions_.push_back(std::move(action));
        }
    }

    template<bool Async, class Owner, class Invoke>
    void bindPathCommand(const char* name, Owner owner, Invoke invoke) {
        requireUnloaded();
        auto invokeCurrent = [owner,invoke](Model& root, auto argument) {
            detail::PathWatch access;
            auto* child = owner(root,access);
            if (!child) { throw Error(UI_ERROR_INVALID_STATE); }
            invoke(*child,argument);
        };
        auto action = std::make_unique<Action>(Action{*this,name,nullptr});
        if constexpr (Async) { action->worker = invokeCurrent; }
        else {
            action->execute = [invokeCurrent](FleckPage& page, Node node) {
                invokeCurrent(page.model_,node);
                page.refresh();
            };
        }
        actions_.push_back(std::move(action));
    }

    // Export hook for App::loadFleck. Business models need no Sunfleck types.
    void exportBindings(DataContext& context)
    {
        for (const auto& action : actions_) {
            auto* command = action->worker ? context.asyncCommand(action->name.c_str(), action->options())
                : context.command<&Action::invoke>(action->name.c_str(), *action);
            if (action->resolve) {
                action->native = command;
                if (action->worker) detail::check(ui_command_set_started(command,Action::start));
                detail::check(ui_command_set_can_execute(command,Action::query,action.get()));
            }
            properties_.command(action->name.c_str(), command);
        }
    }

    bool busy() const { return properties_.running(); }
    std::exception_ptr takeError() noexcept
    {
        if (lastError_) { return std::exchange(lastError_, {}); }
        return properties_.takeError();
    }

    void refresh()
    {
        properties_.notify();
    }

    ui_result poll(uint32_t timeoutMs)
    {
        return app_.poll(timeoutMs);
    }

    void run()
    {
        while (poll(1000) != UI_EXITED) {
        }
    }

private:
    struct Action {
        FleckPage& page;
        std::string name;
        std::function<void(FleckPage&, Node)> execute;
        std::function<void(Model&, CancellationToken)> worker;
        std::exception_ptr error;
        ui_command* native = nullptr;
        std::function<ICommand*(Action&)> resolve;
        ICommand* relay = nullptr;
        CommandParameter parameter;
        std::vector<std::shared_ptr<const void>> owner;
        PropertyChangedConnection changed, cancel;
        AsyncRelayCommand* running = nullptr;
        std::vector<std::shared_ptr<const void>> runningOwner;
        static void start(void* context) {
            auto& action = *static_cast<Action*>(context);
            action.runningOwner = action.owner;
            action.running = static_cast<AsyncRelayCommand*>(action.relay);
            action.running->setRunning(true);
        }
        void finish(std::exception_ptr failure) noexcept {
            if (!running) return;
            auto keep = std::move(runningOwner);
            auto* command = std::exchange(running,nullptr);
            try { command->setRunning(false,failure); }
            catch (...) { page.lastError_ = std::current_exception(); }
        }
        static uint32_t query(void* context, const ui_binding_value* value) noexcept {
            auto& action = *static_cast<Action*>(context);
            try {
                // The final query precedes dispatch. Native single-flight blocks
                // subsequent queries until the worker has been joined.
                auto* current = action.resolve(action);
                if (current != action.relay) {
                    action.changed.reset();
                    action.cancel.reset();
                    action.relay = current;
                    if (current) {
                        action.changed = current->subscribeCanExecuteChanged([handle = action.native] {
                            detail::check(ui_command_notify_can_execute_changed(handle));
                        });
                        if (action.worker) {
                            action.cancel = static_cast<AsyncRelayCommand*>(current)->subscribeCancellation([handle = action.native] {
                                detail::check(ui_command_cancel(handle));
                            });
                        }
                    }
                }
                if (!current) return 0;
                action.parameter = commandParameter(value);
                return action.relay->canExecute(action.parameter);
            } catch (...) {
                action.page.lastError_ = std::current_exception();
                return 0;
            }
        }
        ui_async_command_options options()
        {
            return {sizeof(ui_async_command_options), 2,
                [](void* context, const ui_cancellation_token* token) noexcept -> ui_result {
                    auto& action = *static_cast<Action*>(context);
                    action.error = {};
                    try { action.worker(action.page.model_, CancellationToken(token)); return UI_OK; }
                    catch (const Error& failure) {
                        if (failure.result() == UI_CANCELLED) { return UI_CANCELLED; }
                        action.error = std::current_exception(); return failure.result();
                    }
                    catch (...) { action.error = std::current_exception(); return UI_ERROR_INVALID_STATE; }
                }, nullptr,
                [](void* context, ui_result result) {
                    auto& action = *static_cast<Action*>(context);
                    auto failure = std::exchange(action.error, {});
                    if (!failure && result != UI_OK && result != UI_CANCELLED) failure = std::make_exception_ptr(Error(result));
                    if (failure) action.page.lastError_ = failure;
                    action.finish(failure);
                }, this};
        }

        void invoke(Node node) noexcept
        {
            try {
                execute(page, node);
            } catch (...) {
                page.lastError_ = std::current_exception();
            }
        }
    };

    void refreshCommands(std::string_view path) {
        for (auto& action : actions_) {
            if (action->native && (path.empty() || path == action->name ||
                (action->name.starts_with(path) && action->name[path.size()] == '.'))) {
                detail::check(ui_command_notify_can_execute_changed(action->native));
            }
        }
    }

    void requireUnloaded() const
    {
        if (context_) {
            throw Error(UI_ERROR_INVALID_STATE);
        }
    }

    App& app_;
    Model& model_;
    PropertyModel properties_;
    PropertyChangedConnection connection_, validation_;
    std::vector<PropertyChangedConnection> selectedConnections_;
    std::vector<std::unique_ptr<Action>> actions_;
    std::vector<std::function<void()>> selections_;
    std::exception_ptr lastError_;
    std::optional<DataContext> context_;
    bool loaded_ = false;
};

} // namespace sunfleck
