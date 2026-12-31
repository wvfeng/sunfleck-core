#pragma once
#include <sunfleck/decimal.hpp>
#include <sunfleck/notifications.hpp>
#include <exception>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <span>
#include <string_view>
#include <type_traits>
#include <algorithm>
#include <source_location>
#include <cstring>
#include <cmath>
#include <optional>

namespace sunfleck {
// Register a custom scalar by specializing TextConverter<T> with
// static std::string format(const T&) and static T parse(std::string_view).
// Throw on malformed input. std::optional<T> reserves empty text for null.
template<class T> struct TextConverter;
template<class T> concept TextConvertible = requires(const T& value, std::string_view text) {
    { TextConverter<T>::format(value) } -> std::convertible_to<std::string>;
    { TextConverter<T>::parse(text) } -> std::same_as<T>;
};

class PropertyModel {
    template<class T> struct Optional : std::false_type {};
    template<class T> struct Optional<std::optional<T>> : std::true_type {};
    struct Entry {
        PropertyModel& owner;
        std::function<void(Entry&, ui_binding_value&)> read;
        std::function<void(const ui_binding_value&)> write;
        std::string text;
        std::string path;
        bool reports_state = false;
        uint32_t flags = 0;
        uint64_t revision = 0;
    };
    Entry* reading_ = nullptr;
public:
    explicit PropertyModel(App& app) { detail::check(ui_model_create(app.nativeHandle(), &model_)); }
    ~PropertyModel() { connections_.clear(); if (owns_ && model_) { (void)ui_model_destroy(model_); } }
    PropertyModel(const PropertyModel&) = delete;
    PropertyModel& operator=(const PropertyModel&) = delete;
    ui_model* nativeHandle() const noexcept { return model_; }
    // Generated path getters identify their current receiver. Replacing it
    // invalidates drafts even when the new leaf has the same name and value.
    void setReadState(const char* path, uint32_t flags, uint64_t revision) {
        if (!reading_ || !path || reading_->path != path) throw Error(UI_ERROR_INVALID_STATE);
        reading_->reports_state = true;
        reading_->flags = flags;
        reading_->revision = revision;
    }
    void setDataType(const char* type) { detail::check(ui_model_set_data_type(model_,type)); }
    void setDecimalSeparator(const char* path, char separator) {
        detail::check(ui_model_set_decimal_separator(model_,path,separator));
    }
    void enableTextCollection() { detail::check(ui_model_enable_text_collection(model_)); }
    void addConverter(const char* name,ui_value_kind output,ui_binding_convert convert,void* context=nullptr) {
        detail::check(ui_model_add_converter(model_,name,output,convert,context));
    }
    void setMultiConvertBack(const char* name,ui_multi_convert_back convertBack,void* context=nullptr) {
        detail::check(ui_model_set_multi_convert_back(model_,name,convertBack,context));
    }
    void addMultiBinding(const char* path,const char* converter,std::span<const char* const> inputs) {
        if (inputs.size()>UINT32_MAX) throw Error(UI_ERROR_INVALID_ARGUMENT);
        detail::check(ui_model_add_multi_binding(model_,path,converter,inputs.data(),static_cast<uint32_t>(inputs.size())));
    }
    void setCollectionView(PropertyModel& source, ui_collection_sort sort = UI_COLLECTION_SOURCE_ORDER, const char* filter = "") {
        detail::check(ui_collection_set_view(model_,source.nativeHandle(),sort,filter));
    }
    void setDecimalView(PropertyModel& source, const char* path, ui_collection_sort sort = UI_COLLECTION_ASCENDING, const char* filter = "") {
        detail::check(ui_collection_set_decimal_view(model_, source.nativeHandle(), path, sort, filter));
    }
    void setGroupByLabel(bool enabled) { detail::check(ui_collection_set_group_by_label(model_,enabled)); }
    void setGroupPaths(std::span<const char* const> paths) {
        if (paths.size() > UINT32_MAX) throw Error(UI_ERROR_INVALID_ARGUMENT);
        detail::check(ui_collection_set_group_paths(model_,paths.data(),static_cast<uint32_t>(paths.size())));
    }
    void setGroupPaths(std::initializer_list<const char*> paths) {
        setGroupPaths(std::span<const char* const>(paths.begin(),paths.size()));
    }
    ui_collection_current current() const {
        ui_collection_current state{};
        detail::check(ui_collection_get_current(model_,&state));
        return state;
    }
    int64_t currentPosition() const { return current().position; }
    bool isCurrentBeforeFirst() const { return current().before_first != 0; }
    bool isCurrentAfterLast() const { return current().after_last != 0; }
    bool moveCurrentToPosition(int64_t position) {
        int onItem{};
        detail::check(ui_collection_move_current_to_position(model_,position,&onItem));
        return onItem != 0;
    }
    bool moveCurrentToIdentity(uint64_t identity) {
        int onItem{};
        detail::check(ui_collection_move_current_to_identity(model_,identity,&onItem));
        return onItem != 0;
    }
    bool moveCurrentToFirst() { return navigate(ui_collection_move_current_to_first); }
    bool moveCurrentToLast() { return navigate(ui_collection_move_current_to_last); }
    bool moveCurrentToNext() { return navigate(ui_collection_move_current_to_next); }
    bool moveCurrentToPrevious() { return navigate(ui_collection_move_current_to_previous); }
    void setCurrentHandlers(ui_current_changing changing, ui_current_changed changed, void* context) {
        detail::check(ui_collection_set_current_handlers(model_,changing,changed,context));
    }
    template<class T> void scalarRow(T& value) {
        if (std::none_of(entries_.begin(),entries_.end(),[](const auto& e){ return e->path == "Value"; })) {
            property("Value",[&value]() -> const T& { return value; });
        }
    }
private:
    bool navigate(ui_result (*move)(ui_model*,int*)) {
        int onItem{};
        detail::check(move(model_,&onItem));
        return onItem != 0;
    }
public:
    uint32_t groupCount() const {
        uint32_t count{};
        detail::check(ui_collection_group_count(model_,&count));
        return count;
    }
    struct Group { std::string key; uint32_t first, count; };
    struct GroupRange { std::string key; uint32_t first, count, level; };
    GroupRange groupRange(uint32_t index) const {
        ui_collection_group_range range{};
        detail::check(ui_collection_group_at(model_,index,&range));
        return {range.key,range.first,range.count,range.level};
    }
    Group group(uint32_t index) const {
        const char* key{};
        uint32_t first{}, count{};
        detail::check(ui_collection_group(model_,index,&key,&first,&count));
        return {key,first,count};
    }
    uint32_t itemCount() const {
        uint32_t count{};
        detail::check(ui_collection_size(model_, &count));
        return count;
    }
    std::pair<uint64_t,std::string> item(uint32_t index) const {
        uint64_t identity{};
        const char* text{};
        detail::check(ui_collection_item(model_, index, &identity, &text));
        return {identity,text};
    }
    void spliceItems(uint32_t index, uint32_t removed, std::span<const char* const> inserted) {
        if (inserted.size() > UINT32_MAX) throw Error(UI_ERROR_INVALID_ARGUMENT);
        detail::check(ui_collection_splice(model_, index, removed, inserted.data(), static_cast<uint32_t>(inserted.size())));
    }
    void spliceModels(uint32_t index, uint32_t removed, std::span<const char* const> labels,
                      std::span<ui_model* const> contexts) {
        if (labels.size() != contexts.size() || labels.size() > UINT32_MAX) throw Error(UI_ERROR_INVALID_ARGUMENT);
        detail::check(ui_collection_splice_models(model_,index,removed,labels.data(),contexts.data(),static_cast<uint32_t>(labels.size())));
    }
    ui_model* itemModel(uint32_t index) const {
        ui_model* context{};
        detail::check(ui_collection_item_model(model_,index,&context));
        return context;
    }
    void moveItems(uint32_t index, uint32_t count, uint32_t destination) {
        detail::check(ui_collection_move(model_, index, count, destination));
    }
    std::string describe(const char* name) const
    {
        return detail::json([&](char* value, size_t* size) { return ui_model_describe(model_, name, value, size); });
    }
    bool running() const { uint32_t value = 0; detail::check(ui_model_is_running(model_, &value)); return value != 0; }
    void setCommandModes(const char* path, uint32_t modes)
    {
        detail::check(ui_model_set_command_modes(model_, path, modes));
    }
    template<class T>
    static void encode(T&& input, ui_binding_value& value, std::string& text)
    {
        using V = std::remove_cvref_t<T>;
        value = {};
        value.kind = kind<V>();
        if constexpr (Optional<V>::value) {
            if (input) {
                encode(*input, value, text);
                if constexpr (TextConvertible<typename V::value_type>) {
                    if (text.empty()) throw Error(UI_ERROR_INVALID_ARGUMENT);
                }
            }
            else if constexpr (TextConvertible<typename V::value_type>) { text.clear(); value.string = text.c_str(); }
            else {
                // Keep the descriptor's kind stable while the read-state flag
                // distinguishes null from an actual zero or empty string.
                static const typename V::value_type empty{};
                encode(empty, value, text);
            }
        }
        else if constexpr (std::same_as<V, decimal>) { value = ui_value_from_decimal(input.nativeValue()); }
        else if constexpr (TextConvertible<V>) {
            text = TextConverter<V>::format(input);
            if (text.find('\0') != text.npos) throw Error(UI_ERROR_INVALID_ARGUMENT);
            value.string = text.c_str();
        }
        else if constexpr (kind<V>() == UI_VALUE_STRING) { text = std::string(input); value.string = text.c_str(); }
        else if constexpr (kind<V>() == UI_VALUE_COMMAND) { value.command = input; }
        else if constexpr (kind<V>() == UI_VALUE_MODEL) { value.model = input; }
        else if constexpr (kind<V>() == UI_VALUE_DOUBLE) { value.number = input; }
        else if constexpr (kind<V>() == UI_VALUE_COLOR) { value.integer = input.argb; }
        else if constexpr (kind<V>() == UI_VALUE_LENGTH) { value.number = input.value; value.integer = input.unit; }
        else if constexpr (kind<V>() >= UI_VALUE_THICKNESS && kind<V>() <= UI_VALUE_MATRIX) { value.geometry = reinterpret_cast<const double*>(&input); }
        else { value.integer = static_cast<int64_t>(input); }
    }
    template<class T> static T decode(const ui_binding_value& value) {
        if constexpr (Optional<T>::value) {
            if (value.kind == UI_VALUE_MODEL && !value.model) return std::nullopt;
            if constexpr (TextConvertible<typename T::value_type> || std::same_as<typename T::value_type, decimal>) {
                if (value.kind == UI_VALUE_STRING && value.string && !*value.string) return std::nullopt;
            }
            return T(decode<typename T::value_type>(value));
        }
        else if (value.kind != kind<T>()) throw Error(UI_ERROR_INVALID_ARGUMENT);
        else if constexpr (std::same_as<T,decimal>) return decimal(ui_value_as_decimal(value));
        else if constexpr (TextConvertible<T>) {
            if (!value.string) throw Error(UI_ERROR_INVALID_ARGUMENT);
            return TextConverter<T>::parse(value.string);
        }
        else if constexpr (kind<T>() == UI_VALUE_STRING) return T(value.string);
        else if constexpr (kind<T>() == UI_VALUE_COMMAND) return value.command;
        else if constexpr (kind<T>() == UI_VALUE_MODEL) return value.model;
        else if constexpr (kind<T>() == UI_VALUE_DOUBLE) {
            if (!std::isfinite(value.number) || value.number < (std::numeric_limits<T>::lowest)() ||
                value.number > (std::numeric_limits<T>::max)()) throw Error(UI_ERROR_INVALID_ARGUMENT);
            const auto result = static_cast<T>(value.number);
            if (value.number != 0 && result == 0) throw Error(UI_ERROR_INVALID_ARGUMENT);
            return result;
        }
        else if constexpr (kind<T>() == UI_VALUE_COLOR) return {static_cast<uint32_t>(value.integer)};
        else if constexpr (kind<T>() == UI_VALUE_LENGTH) return {value.number, static_cast<ui_length_unit>(value.integer)};
        else if constexpr (kind<T>() >= UI_VALUE_THICKNESS && kind<T>() <= UI_VALUE_MATRIX) {
            if (!value.geometry) throw Error(UI_ERROR_INVALID_ARGUMENT);
            T result{}; std::memcpy(&result, value.geometry, sizeof(T)); return result;
        } else {
            if constexpr (std::integral<T> && !std::same_as<T, bool>) {
                if (static_cast<long double>(value.integer) < std::numeric_limits<T>::lowest() ||
                    static_cast<long double>(value.integer) > std::numeric_limits<T>::max()) throw Error(UI_ERROR_INVALID_ARGUMENT);
            }
            return static_cast<T>(value.integer);
        }
    }
    template<class T> static T parse(const char* literal) {
        ui_binding_value value{};
        double geometry[6]{};
        detail::check(ui_value_parse(kind<T>(), literal, &value, geometry, 6));
        return decode<T>(value);
    }
    void textSource(const char* path, const TextSource& source)
    {
        if (!path) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
        std::string name(path);
        adapters_.reserve(adapters_.size() + 1);
        detail::check(ui_model_add_text_source(model_, path, source.nativeHandle()));
        adapters_.push_back(std::move(name));
    }
    void command(const char* path, ui_command* command)
    {
        if (!path) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
        std::string name(path);
        adapters_.reserve(adapters_.size() + 1);
        detail::check(ui_model_add_command(model_, path, command));
        adapters_.push_back(std::move(name));
    }
    template<bool Writable = true, class T>
    void observable(const char* path, ObservableProperty<T>& field)
    {
        auto read = [&field]() -> const T& { return field.value(); };
        if constexpr (Writable) {
            property(path, read, [&field](T value) { field = std::move(value); });
        } else {
            property(path, read);
        }
        connections_.push_back(field.subscribePropertyChanged([this, name = std::string(path)](std::string_view) {
            notify(name);
        }));
    }
    template<class Model>
    void updateErrors(Model& model, std::string_view path)
    {
        for (const auto& entry : entries_) {
            if (path.empty() || path == entry->path) {
                std::string message(model.error(entry->path));
                detail::check(ui_model_set_validation_error(model_,entry->path.c_str(),message.c_str()));
            }
        }
    }
    void notifyIfRegistered(std::string_view path)
    {
        if (path.empty()) { notify(); return; }
        // Generated current-item paths may be stored on the collection as a
        // derived member or exported by a flattened C++ row adapter.
        std::string expanded;
        if (path.find('/') != path.npos) {
            bool in_index = false;
            for (size_t i=0; i<path.size(); ++i) {
                const auto c = path[i];
                if (c=='[') in_index = true;
                if (c==']') in_index = false;
                if (c=='/' && !in_index) {
                    if (i) expanded+='.';
                    expanded+="CurrentItem";
                    if (i+1<path.size()) expanded+='.';
                } else expanded+=c;
            }
        }
        const auto matches = [&](std::string_view name) {
            const auto match = [&](std::string_view changed) {
                return name == changed || (name.starts_with(changed) && name[changed.size()]=='.') ||
                    (changed.starts_with(name) && changed.substr(name.size()).starts_with(".CurrentItem"));
            };
            return match(path) || (!expanded.empty() && match(expanded));
        };
        // A parent assignment can replace the owner of a flattened C++ path.
        for (const auto& entry : entries_) {
            if (matches(entry->path)) notify(entry->path);
        }
        for (const auto& adapter : adapters_) if (matches(adapter)) notify(adapter);
    }

    template<class Read>
    void property(const char* path, Read read, std::source_location source = std::source_location::current())
    {
        add(path, std::move(read), nullptr);
        detail::check(ui_model_set_property_source(model_, path, source.file_name(), source.line(), source.column()));
    }
    template<class Read, class Write>
    void property(const char* path, Read read, Write write, std::source_location source = std::source_location::current())
    {
        add(path, std::move(read), std::move(write));
        detail::check(ui_model_set_property_source(model_, path, source.file_name(), source.line(), source.column()));
    }
    void notify(std::string_view path = {})
    {
        const std::string name(path);
        detail::check(ui_model_notify_property_changed(model_, name.c_str()));
    }
    void beginUpdate() { detail::check(ui_model_begin_update(model_)); }
    void endUpdate() { detail::check(ui_model_end_update(model_)); }
    std::exception_ptr takeError() noexcept { return std::exchange(error_, {}); }
    void bind(Node node, ui_property property, const char* path, ui_binding_mode mode = UI_BIND_DEFAULT,
              std::optional<ui_update_source_trigger> trigger = {}, const char* format = "")
    {
        ui_binding_candidate binding{};
        binding.path=path; binding.mode=mode; binding.string_format=format;
        if (trigger) { binding.trigger=*trigger; binding.flags=UI_BIND_TRIGGER_SPECIFIED; }
        detail::check(ui_node_bind_model_options(node.nativeHandle(),model_,property,&binding));
    }
public:
    template<class T> static constexpr ui_value_kind kind()
    {
        if constexpr (Optional<T>::value) { return kind<typename T::value_type>(); }
        else if constexpr (std::same_as<T, decimal>) { return UI_VALUE_DECIMAL; }
        else if constexpr (TextConvertible<T>) { return UI_VALUE_STRING; }
        else if constexpr (std::same_as<T, bool>) { return UI_VALUE_BOOL; }
        else if constexpr (std::integral<T>) { return UI_VALUE_INT; }
        else if constexpr (std::floating_point<T>) { return UI_VALUE_DOUBLE; }
        else if constexpr (std::same_as<T, ui_command*>) { return UI_VALUE_COMMAND; }
        else if constexpr (std::same_as<T, ui_model*>) { return UI_VALUE_MODEL; }
        else if constexpr (std::same_as<T, ui_color>) return UI_VALUE_COLOR;
        else if constexpr (std::same_as<T, ui_thickness>) return UI_VALUE_THICKNESS;
        else if constexpr (std::same_as<T, ui_corner_radius>) return UI_VALUE_CORNER_RADIUS;
        else if constexpr (std::same_as<T, ui_point>) return UI_VALUE_POINT;
        else if constexpr (std::same_as<T, ui_size>) return UI_VALUE_SIZE;
        else if constexpr (std::same_as<T, ui_matrix>) return UI_VALUE_MATRIX;
        else if constexpr (std::same_as<T, ui_length>) return UI_VALUE_LENGTH;
        else if constexpr (std::is_enum_v<T>) return UI_VALUE_ENUM;
        else { static_assert(std::convertible_to<T, std::string_view>, "Unsupported property type"); return UI_VALUE_STRING; }
    }
private:
    template<class Read, class Write>
    void add(const char* path, Read read, Write write)
    {
        if (!path) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
        using T = std::remove_cvref_t<std::invoke_result_t<Read>>;
        // Text is copied into Entry::text. A custom value returned by the
        // getter need not be default constructible or assignable.
        using Storage = std::conditional_t<kind<T>() == UI_VALUE_STRING, std::nullptr_t, T>;
        auto entry = std::make_unique<Entry>(Entry{*this, [read = std::move(read), storage = Storage{}](Entry& item, ui_binding_value& value) mutable {
            auto publish = [&](const T& current) {
                if constexpr (Optional<T>::value) {
                    item.reports_state = true;
                    if (!current) item.flags |= UI_PROPERTY_STATE_NULL;
                }
                encode(current, value, item.text);
            };
            if constexpr (kind<T>() == UI_VALUE_STRING) {
                (void)storage;
                publish(std::invoke(read));
            } else {
                storage = std::invoke(read);
                publish(storage);
            }
        }, {}, {}, path});
        if constexpr (!std::same_as<Write, std::nullptr_t>) {
            entry->write = [write = std::move(write)](const ui_binding_value& value) { std::invoke(write, decode<T>(value)); };
        }
        const ui_model_property descriptor{sizeof(descriptor), 1, path, kind<T>(),
            [](void* context, ui_binding_value* value) noexcept -> ui_result {
                auto& entry = *static_cast<Entry*>(context);
                struct Restore { Entry*& slot; Entry* saved; ~Restore() { slot = saved; } };
                Restore restore{entry.owner.reading_, std::exchange(entry.owner.reading_, &entry)};
                entry.flags = 0;
                entry.revision = 0;
                try {
                    entry.read(entry, *value);
                    return entry.reports_state ? ui_model_set_property_state(entry.owner.nativeHandle(),
                        entry.path.c_str(),entry.flags,entry.revision) : UI_OK;
                } catch (...) {
                    if (!ui_binding_reading_candidate()) entry.owner.error_ = std::current_exception();
                    return UI_ERROR_INVALID_STATE;
                }
            }, entry->write ? +[](void* context, const ui_binding_value* value) noexcept -> ui_result {
                auto& entry = *static_cast<Entry*>(context);
                try { entry.write(*value); return UI_OK; }
                catch (...) { entry.owner.error_ = std::current_exception(); return UI_ERROR_INVALID_STATE; }
            } : nullptr, entry.get()};
        entries_.reserve(entries_.size() + 1);
        detail::check(ui_model_add_property(model_, &descriptor));
        entries_.push_back(std::move(entry));
        if constexpr (std::same_as<T, decimal> || std::same_as<T, std::optional<decimal>>) {
            setDecimalSeparator(path, '.');
        }
        if constexpr (!std::same_as<Write, std::nullptr_t>) {
            detail::check(ui_model_set_property_validator(model_,path,[](void*,const ui_binding_value* value) noexcept {
                try { (void)decode<T>(*value); return UI_OK; }
                catch (const std::bad_alloc&) { return UI_ERROR_OUT_OF_MEMORY; }
                catch (...) { return UI_ERROR_INVALID_ARGUMENT; }
            }));
        }
    }
    std::vector<PropertyChangedConnection> connections_;
    friend class Binding;
    friend class PriorityBinding;
    explicit PropertyModel(ui_model* borrowed) : model_(borrowed), owns_(false) {}
    ui_model* model_ = nullptr;
    bool owns_ = true;
    std::vector<std::unique_ptr<Entry>> entries_;
    std::vector<std::string> adapters_;
    std::exception_ptr error_;
};
}
