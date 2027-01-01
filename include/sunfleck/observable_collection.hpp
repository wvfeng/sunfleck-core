#pragma once
#include <sunfleck/property_model.hpp>
#include <ranges>
#include <variant>
#include <unordered_map>
#include <unordered_set>

namespace sunfleck {
namespace detail {
template<class T> inline constexpr bool variantRow = false;
template<class... Ts> inline constexpr bool variantRow<std::variant<Ts...>> = true;
template<class T> inline constexpr bool scalarRow =
    std::is_arithmetic_v<T> || TextConvertible<T> || std::same_as<T,decimal> || std::is_enum_v<T> || std::convertible_to<T,std::string_view>;
template<class T> inline constexpr bool scalarRow<std::optional<T>> = scalarRow<T>;
template<class T> struct NullableRow { using type = std::optional<T>; };
template<class T> struct NullableRow<std::optional<T>> { using type = std::optional<T>; };

template<class T, class Expected> inline constexpr bool supportsRow = std::same_as<T, Expected>;
template<class Expected, class... Ts>
inline constexpr bool supportsRow<std::variant<Ts...>, Expected> = (std::same_as<Ts, Expected> || ...);

// The native registry queues the owner itself, not a pointer to a container
// slot. No allocations are needed when a row removes itself from a callback.
template<class Owner> struct ReleaseWhenIdle {
    void operator()(Owner* owner) const noexcept
    {
        auto* model = owner->handle();
        if (!model) { delete owner; return; }
        auto status = ui_model_release_when_idle(model, [](void* p) { delete static_cast<Owner*>(p); }, owner);
        if (status != UI_OK) { std::terminate(); } // Violated the UI-thread / App lifetime contract.
    }
};
}

template<class T> class SelectionCollection;
template<class T> class SelectedItem;
template<class T> class CollectionView;

struct CurrentChangingEventArgs {
    int64_t position;
    bool isCancelable;
    mutable bool cancel = false;
};
using CurrentChangingHandler = std::function<void(const CurrentChangingEventArgs&)>;

// A UI-thread collection of stable entities. It can be populated before a page
// is bound. Only the binding owns native resources, so the data can outlive it.
template<class T>
class ObservableCollection {
    friend class SelectionCollection<T>;
    friend class SelectedItem<T>;
    friend class CollectionView<T>;
    struct Entry {
        std::string key;
        T value;
        template<class... Args>
        Entry(std::string label, Args&&... args)
            : key(std::move(label)), value(std::forward<Args>(args)...) {}
    };
    using Item = std::shared_ptr<Entry>;
    struct Row {
        Item item;
        std::shared_ptr<void> page; // Must dispose commands before releasing the entity.
        PropertyModel* properties = nullptr;
        ui_model* handle() const noexcept { return properties ? properties->nativeHandle() : nullptr; }
    };
    using Binding = std::shared_ptr<Row>;
    template<class... Ts> inline static const char type = 0;
    struct Owner { const ObservableCollection* collection; };
    struct Adapter {
        const void* factory = nullptr;
        const void* contract = nullptr;
        App& app;
        std::function<void(App&,Row&)> setup;
        std::vector<Binding> rows;
        PropertyModel source;
        std::weak_ptr<Owner> owner;
        Adapter(App& app, std::function<void(App&,Row&)> setup)
            : app(app), setup(std::move(setup)), source(app) {
            if constexpr (detail::scalarRow<T>) {
                source.property("CurrentItem",[this]() -> typename detail::NullableRow<T>::type {
                    const auto position = source.currentPosition();
                    if (position < 0 || size_t(position) >= rows.size()) return {};
                    return rows[size_t(position)]->item->value;
                });
            }
            source.enableTextCollection();
        }
        void notify(size_t at, std::string_view path = {}) {
            rows.at(at)->properties->notify(path);
            if constexpr (detail::scalarRow<T>) {
                if (source.currentPosition()==int64_t(at)) source.notify("CurrentItem");
            }
        }
        ui_model* handle() const noexcept { return source.nativeHandle(); }
        Binding bind(const Item& item) {
            Binding row(new Row{item},detail::ReleaseWhenIdle<Row>{});
            setup(app,*row);
            return row;
        }
    };
    struct Mutation {
        bool& active;
        explicit Mutation(bool& busy) : active(busy) {
            if (std::exchange(active,true)) { throw Error(UI_ERROR_INVALID_STATE); }
        }
        ~Mutation() { active = false; }
    };
    std::vector<Item> items_;
    // A projection can publish its header ranges in the same native update
    // as the row permutation, before any observer sees the new order.
    std::function<void(PropertyModel&)> publishGroups_;
    mutable std::vector<std::weak_ptr<Adapter>> adapters_;
    mutable bool changing_ = false;
    CollectionChangedEvent changes_;
    detail::ChangeEvent<std::function<void(const std::vector<Item>&)>> edits_;
    bool reconciling_ = false;
    mutable std::shared_ptr<Owner> owner_;
    mutable int64_t position_ = -1;
    mutable uint32_t count_ = 0;
    mutable Item current_;
    mutable detail::ChangeEvent<CurrentChangingHandler> currentChanging_;
    mutable detail::ChangeEvent<std::function<void(int64_t)>> currentChanged_;

    using Adapters = std::vector<std::shared_ptr<Adapter>>;
    Adapters live() const {
        Adapters result;
        for (const auto& weak : adapters_) {
            if (auto adapter = weak.lock()) { result.push_back(std::move(adapter)); }
        }
        return result;
    }
    std::shared_ptr<Adapter> attached(const void* factory = nullptr) const {
        for (const auto& weak : adapters_) {
            if (auto a = weak.lock(); a && (!factory || a->factory == factory)) { return a; }
        }
        throw Error(UI_ERROR_INVALID_STATE);
    }
    static void capture(ChangedItems& out, const std::vector<Item>& items, size_t start, size_t count) {
        for (size_t i = start; i < start + count; ++i) {
            out.append(std::shared_ptr<T>(items[i], &items[i]->value));
        }
    }
    // A typed view can be navigated before binding, and can have more than
    // one native projection (different row factories) after binding.
    bool setCurrent(int64_t position, bool cancelable, const Adapter* origin = nullptr) const {
        const auto count = index(size());
        if (position < -1 || position > count) throw Error(UI_ERROR_INVALID_ARGUMENT);
        auto item = position >= 0 && position < count ? items_[size_t(position)] : Item{};
        if (position == position_ && item == current_ && (!count == !count_)) {
            count_ = count;
            return current_ != nullptr;
        }
        CurrentChangingEventArgs event{position,cancelable};
        currentChanging_.publish(event);
        if (cancelable && event.cancel) return false;
        position_ = position;
        count_ = count;
        current_ = std::move(item);
        // Structural edits have already adjusted native cursors by identity.
        if (cancelable) {
            for (const auto& adapter : live()) {
                if (adapter.get() != origin) adapter->source.moveCurrentToPosition(position);
            }
        }
        currentChanged_.publish(position);
        return current_ != nullptr;
    }
    void refreshCurrent() {
        int64_t match = -1, next = -1;
        if (current_) {
            if (size_t(position_) < size() && items_[size_t(position_)] == current_) match = position_;
            else {
                auto found = std::find(items_.begin(),items_.end(),current_);
                if (found != items_.end()) match = found - items_.begin();
            }
        }
        detail::check(ui_collection_adjust_position(position_,count_,index(size()),match,&next));
        setCurrent(next,false);
    }
    void changed(CollectionChangedEventArgs event, const std::vector<Item>& old, size_t start = 0) {
        refreshCurrent();
        if (changes_.empty()) { return; }
        const bool reset = event.action == CollectionChangedAction::Reset;
        capture(event.oldItems,old,start,reset ? old.size() : event.oldCount);
        capture(event.newItems,items_,event.newIndex,reset ? size() : event.newCount);
        changes_.notify(event);
    }
    static uint32_t index(size_t n) {
        if (n > UINT32_MAX) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
        return static_cast<uint32_t>(n);
    }
    static size_t alternative(const T& value) {
        if constexpr (detail::variantRow<T>) { return value.index(); }
        else { return 0; }
    }

    // Strip the common prefix and suffix. An isolated move is a rotation of
    // the intervening range. More complex edits are published as one Reset.
    static CollectionChangedEventArgs describe(size_t first, size_t oldEnd,
                                                const std::vector<ui_collection_entry>& order) {
        using Event = CollectionChangedEventArgs;
        auto end = order.size();
        while (first < end && first < oldEnd && order[end-1].previous_index == oldEnd-1) {
            --end;
            --oldEnd;
        }
        if (end == first) { return Event::remove(first, oldEnd-first); }
        if (oldEnd == first) { return Event::add(first, end-first); }
        const auto split = order[first].previous_index;
        if (split == UINT32_MAX && std::all_of(order.begin()+first,order.begin()+end,
                [](const auto& entry) { return entry.previous_index == UINT32_MAX; })) {
            return Event::replace(first,oldEnd-first,end-first);
        }
        if (oldEnd != end || split <= first || split >= end) { return Event::reset(); }
        size_t expected = split;
        for (size_t i = first; i < end; ++i) {
            if (order[i].previous_index != expected) { return Event::reset(); }
            if (++expected == end) { expected = first; }
        }
        const size_t left = split-first, right = end-split;
        return left <= right ? Event::move(first,first+right,left) : Event::move(split,first,right);
    }

    // Stage allocations and validation before changing either order. Defer
    // Count/Revision observers until native and typed lookups agree.
    template<class Change, class Commit>
    static void publish(const Adapters& live, Change change, Commit commit) {
        size_t begun = 0;
        std::exception_ptr failure;
        try {
            for (const auto& a : live) { a->source.beginUpdate(); ++begun; }
            for (size_t i = 0; i < live.size(); ++i) { change(live[i]->source,i); }
            commit();
        } catch (...) { failure = std::current_exception(); }
        while (begun) {
            try { live[--begun]->source.endUpdate(); }
            catch (...) { if (!failure) { failure = std::current_exception(); } }
        }
        if (failure) { std::rethrow_exception(failure); }
    }
    template<class V> static void reserve(V& v, size_t count) {
        if (count > v.capacity()) { v.reserve(std::max(count, v.capacity() + v.capacity()/2)); }
    }
    void splice(size_t at, size_t removed, std::vector<Item> added, CollectionChangedEventArgs event)
    {
        Mutation guard(changing_);
        if (at > size() || removed > size()-at || added.size() > UINT32_MAX-(size()-removed)) {
            throw Error(UI_ERROR_INVALID_ARGUMENT);
        }
        const auto count = size()-removed+added.size();
        reserve(items_,count);
        auto views = live();
        std::vector<Item> old;
        if (!changes_.empty()) { old.assign(items_.begin()+at,items_.begin()+at+removed); }
        struct Insert { std::vector<Binding> rows; std::vector<ui_model*> contexts; };
        std::vector<Insert> inserts(views.size());
        std::vector<const char*> labels;
        for (const auto& item : added) { labels.push_back(item->key.c_str()); }
        for (size_t i = 0; i < views.size(); ++i) {
            reserve(views[i]->rows,count);
            auto& insert = inserts[i];
            for (const auto& item : added) {
                insert.rows.push_back(views[i]->bind(item));
                insert.contexts.push_back(insert.rows.back()->handle());
            }
        }
        auto apply = [=](auto& list, auto& insert) {
            auto pos = list.erase(list.begin()+at,list.begin()+at+removed);
            list.insert(pos,std::make_move_iterator(insert.begin()),std::make_move_iterator(insert.end()));
        };
        publish(views,[&](PropertyModel& source, size_t i) {
            source.spliceModels(index(at),index(removed),labels,inserts[i].contexts);
            if (publishGroups_) publishGroups_(source);
        },[&] {
            apply(items_,added);
            for (size_t i = 0; i < views.size(); ++i) { apply(views[i]->rows,inserts[i].rows); }
        });
        changed(std::move(event),old);
    }
public:
    using value_type = T;
    ObservableCollection() = default;
    ObservableCollection(const ObservableCollection&) = delete;
    ObservableCollection& operator=(const ObservableCollection&) = delete;

    [[nodiscard]] CollectionChangedConnection subscribeCollectionChanged(CollectionChangedHandler handler) {
        return changes_.subscribe(std::move(handler));
    }
    size_t size() const noexcept { return items_.size(); }
    bool empty() const noexcept { return items_.empty(); }
    const T* currentItem() const noexcept { return current_ ? &current_->value : nullptr; }
    int64_t currentPosition() const noexcept { return position_; }
    bool isCurrentBeforeFirst() const noexcept { return !count_ || position_ < 0; }
    bool isCurrentAfterLast() const noexcept { return !count_ || position_ >= count_; }
    bool moveCurrentToPosition(int64_t position) {
        if (changing_) return false;
        Mutation guard(changing_);
        return setCurrent(position,true);
    }
    bool moveCurrentToFirst() { return moveCurrentToPosition(empty() ? -1 : 0); }
    bool moveCurrentToLast() { return moveCurrentToPosition(int64_t(size())-1); }
    bool moveCurrentToNext() { return moveCurrentToPosition(position_ + !isCurrentAfterLast()); }
    bool moveCurrentToPrevious() { return moveCurrentToPosition(position_ - !isCurrentBeforeFirst()); }
    bool moveCurrentTo(const T& item) {
        int64_t equal = -1;
        for (size_t i = 0; i < size(); ++i) {
            const auto& value = items_[i]->value;
            if (&value == &item) return moveCurrentToPosition(int64_t(i));
            if constexpr (requires { value == item; }) {
                if (equal < 0 && value == item) equal = int64_t(i);
            }
        }
        return moveCurrentToPosition(equal);
    }
    [[nodiscard]] PropertyChangedConnection subscribeCurrentChanging(CurrentChangingHandler handler) {
        return currentChanging_.subscribe(std::move(handler));
    }
    [[nodiscard]] PropertyChangedConnection subscribeCurrentChanged(std::function<void()> handler) {
        if (!handler) throw Error(UI_ERROR_INVALID_ARGUMENT);
        return currentChanged_.subscribe([handler=std::move(handler)](int64_t){ handler(); });
    }
    // Changing an active variant in place would invalidate its generated page.
    // Use replace() for an alternative change.
    T& operator[](size_t at) requires (!detail::variantRow<T>) { return items_.at(at)->value; }
    const T& operator[](size_t at) const { return items_.at(at)->value; }
    const std::string& key(size_t at) const { return items_.at(at)->key; }

    template<class... Args> decltype(auto) emplaceBack(std::string label, Args&&... args) {
        auto item = std::make_shared<Entry>(std::move(label),std::forward<Args>(args)...);
        splice(size(),0,{item},CollectionChangedEventArgs::add(size()));
        return (*this)[size()-1];
    }
    void add(T value, std::string label = {}) { emplaceBack(std::move(label),std::move(value)); }
    void insert(size_t at, T value, std::string label = {}) {
        splice(at,0,{std::make_shared<Entry>(std::move(label),std::move(value))},CollectionChangedEventArgs::add(at));
    }
    void removeAt(size_t at, size_t count = 1) {
        if (count) { splice(at,count,{},CollectionChangedEventArgs::remove(at,count)); }
    }
    void replace(size_t at, T value, std::string label) {
        splice(at,1,{std::make_shared<Entry>(std::move(label),std::move(value))},CollectionChangedEventArgs::replace(at));
    }
    void replace(size_t at, T value) { replace(at,std::move(value),key(at)); }
    void reset(std::vector<T> values) {
        std::vector<Item> added;
        added.reserve(values.size());
        for (auto& value : values) { added.push_back(std::make_shared<Entry>("",std::move(value))); }
        splice(0,size(),std::move(added),CollectionChangedEventArgs::reset());
    }
    void clear() {
        if (!empty()) { splice(0,size(),{},CollectionChangedEventArgs::reset()); }
    }
    // destination is the first index of the range after the move.
    void move(size_t from, size_t destination, size_t count = 1) {
        Mutation guard(changing_);
        if (from > size() || count > size()-from || destination > size()-count) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
        if (!count || from == destination) { return; }
        auto views = live();
        auto rotate = [=](auto& list) {
            auto b = list.begin();
            if (from < destination) { std::rotate(b+from,b+from+count,b+destination+count); }
            else { std::rotate(b+destination,b+from,b+from+count); }
        };
        publish(views,[&](PropertyModel& source, size_t) {
            source.moveItems(index(from),index(count),index(destination));
            if (publishGroups_) publishGroups_(source);
        },[&] {
            rotate(items_);
            for (const auto& view : views) { rotate(view->rows); }
        });
        changed(CollectionChangedEventArgs::move(from,destination,count),items_,destination);
    }
    void notify(size_t at, std::string_view path = {}) {
        auto item = items_.at(at);
        if (!edits_.empty()) edits_.publish(std::vector<Item>{item});
        for (const auto& adapter : live()) { adapter->notify(at,path); }
    }
    // The page holds this alias. Multiple bindings to the same collection
    // share its row pages, commands and native identities.
    template<class... Expected, class Factory>
    std::shared_ptr<PropertyModel> bind(App& app, Factory factory) const {
        static_assert((detail::supportsRow<T,Expected> && ...),
            "ItemModel must match the element type of ObservableCollection");
        std::erase_if(adapters_,[](const auto& ref) { return ref.expired(); });
        for (const auto& existing : live()) {
            if (&app != &existing->app) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
            if (existing->factory == &type<Factory> && existing->contract == &type<Expected...>) {
                return {existing,&existing->source};
            }
        }
        Mutation guard(changing_);
        auto setup = [factory](App& owner, Row& row) {
            auto bindValue = [&](auto& value) {
                using Actual = std::remove_cvref_t<decltype(value)>;
                if constexpr (sizeof...(Expected) && !(std::same_as<Actual, Expected> || ...)) {
                    // A shared variant may include other tables' row types.
                    throw Error(UI_ERROR_INVALID_ARGUMENT);
                } else {
                    auto page = factory(owner,value);
                    auto* properties = &page->properties();
                    if constexpr (detail::scalarRow<Actual>) { properties->scalarRow(value); }
                    row.page = std::move(page);
                    row.properties = properties;
                }
            };
            if constexpr (detail::variantRow<T>) { std::visit(bindValue,row.item->value); }
            else { bindValue(row.item->value); }
        };
        std::shared_ptr<Adapter> adapter(new Adapter(app,setup),detail::ReleaseWhenIdle<Adapter>{});
        std::vector<const char*> labels;
        std::vector<ui_model*> contexts;
        adapter->rows.reserve(size());
        for (const auto& item : items_) {
            adapter->rows.push_back(adapter->bind(item));
            labels.push_back(item->key.c_str());
            contexts.push_back(adapter->rows.back()->handle());
        }
        adapter->source.spliceModels(0,0,labels,contexts);
        if (publishGroups_) publishGroups_(adapter->source);
        adapter->source.moveCurrentToPosition(position_);
        if (!owner_) owner_ = std::make_shared<Owner>(Owner{this});
        adapter->owner = owner_;
        adapter->source.setCurrentHandlers([](void* data, int64_t position, int cancelable) noexcept -> int {
            auto* adapter = static_cast<Adapter*>(data);
            auto owner = adapter->owner.lock();
            if (!cancelable || !owner) return 0;
            const auto& collection = *owner->collection;
            if (collection.position_ == position) return 0;
            if (collection.changing_) return 1;
            try {
                Mutation guard(collection.changing_);
                collection.setCurrent(position,true,adapter);
                return collection.position_ != position;
            } catch (...) { return 1; }
        },nullptr,adapter.get());
        adapter->factory = &type<Factory>;
        adapter->contract = &type<Expected...>;
        adapters_.push_back(adapter);
        return {adapter,&adapter->source};
    }
    std::shared_ptr<T> resolveRow(ui_model* handle) const {
        for (const auto& weak : adapters_) {
            if (auto adapter = weak.lock()) {
                for (const auto& row : adapter->rows) {
                    if (row->handle() == handle) return {row->item,&row->item->value};
                }
            }
        }
        return {};
    }
    ui_model* nativeHandle() const { return attached()->handle(); }
    uint32_t itemCount() const { return index(size()); }
    std::pair<uint64_t,std::string> item(uint32_t at) const { return attached()->source.item(at); }
    ui_model* itemModel(uint32_t at) const { return attached()->rows.at(at)->handle(); }

    template<class Predicate> void selectInto(PropertyModel& selection, Predicate include) const {
        auto adapter = attached();
        std::vector<const char*> labels;
        std::vector<ui_model*> selected;
        for (const auto& row : adapter->rows) {
            if (include(row->item->key)) {
                labels.push_back(row->item->key.c_str());
                selected.push_back(row->handle());
            }
        }
        selection.spliceModels(0,selection.itemCount(),labels,selected);
    }

    // Update a domain snapshot. Equal keys (and, for variants, alternatives)
    // match in encounter order. Only the unmatched entries need new bindings.
    // The return value indicates a structural change, not a value edit.
    template<class Range, class Key, class Project = std::identity>
    bool reconcile(const Range& next, Key keyOf, Project project = {}) {
        Mutation guard(changing_);
        const size_t n = std::ranges::size(next);
        index(n);
        auto views = live();
        auto value = [&](size_t i) -> decltype(auto) { return std::invoke(project,next[i]); };
        auto matches = [&](size_t i) {
            return key(i) == std::invoke(keyOf,next[i]) && alternative((*this)[i]) == alternative(value(i));
        };
        size_t first = 0;
        while (first < n && first < size() && matches(first)) { ++first; }
        const bool changed = first != n || n != size();
        std::vector<Item> staged;
        std::vector<std::vector<Binding>> bindings(views.size());
        std::vector<ui_collection_entry> order;
        CollectionChangedEventArgs event;
        if (changed) {
            using Match = std::pair<std::string_view,size_t>;
            std::multimap<Match,uint32_t> available;
            for (size_t i = first; i < size(); ++i) {
                available.emplace(Match{key(i),alternative((*this)[i])},index(i));
            }
            staged.reserve(n);
            order.reserve(n);
            for (auto& list : bindings) { list.reserve(n); }
            for (size_t i = 0; i < n; ++i) {
                uint32_t prior = index(i);
                if (i >= first) {
                    const auto& label = std::invoke(keyOf,next[i]);
                    auto found = available.find({label,alternative(value(i))});
                    if (found == available.end()) {
                        prior = UINT32_MAX;
                        staged.push_back(std::make_shared<Entry>(std::string(label),value(i)));
                    } else {
                        prior = found->second;
                        available.erase(found);
                    }
                }
                if (prior != UINT32_MAX) { staged.push_back(items_[prior]); }
                for (size_t j = 0; j < views.size(); ++j) {
                    bindings[j].push_back(prior == UINT32_MAX ? views[j]->bind(staged.back()) : views[j]->rows[prior]);
                }
                order.push_back({prior,staged.back()->key.c_str(),nullptr});
            }
            event = describe(first,size(),order);
            publish(views,[&](PropertyModel& source, size_t j) {
                for (size_t i = 0; i < n; ++i) { order[i].model = bindings[j][i]->handle(); }
                detail::check(ui_collection_reconcile(source.nativeHandle(),order.data(),index(n)));
            },[&] {
                items_.swap(staged);
                for (size_t j = 0; j < views.size(); ++j) { views[j]->rows.swap(bindings[j]); }
            });
        }
        // A snapshot may update several sort keys before publishing a move.
        // No view may compare against a partially updated ordering.
        Mutation snapshot(reconciling_);
        std::vector<Item> edited;
        for (size_t i = 0; i < n; ++i) {
            if (changed && order[i].previous_index == UINT32_MAX) { continue; }
            auto& current = items_[i]->value;
            const auto& incoming = value(i);
            if constexpr (requires { current == incoming; }) {
                if (current == incoming) { continue; }
            }
            if (!edits_.empty()) edited.push_back(items_[i]);
            if (views.empty()) { current = incoming; continue; }
            auto& properties = *views.front()->rows[i]->properties;
            properties.beginUpdate();
            try {
                current = incoming;
                for (const auto& view : views) { view->notify(i); }
            } catch (...) { properties.endUpdate(); throw; }
            properties.endUpdate();
        }
        reconciling_ = !edited.empty();
        if (changed) { this->changed(std::move(event),staged,event.oldIndex); }
        reconciling_ = false;
        if (!edited.empty()) edits_.publish(edited);
        return changed;
    }
};

// Views share entities, but maintain independent presentation order, native
// identity and subscriptions. The source must outlive all views.
template<class T>
class CollectionView {
    using Source = ObservableCollection<T>;
    using Item = typename Source::Item;
    using Binding = typename Source::Binding;
public:
    using GroupKey = std::function<std::string(const T&)>;
    struct Group {
        std::string key;
        size_t first, count;
        std::vector<Group> children{};
        bool operator==(const Group&) const = default;
    };
    explicit CollectionView(Source& source) : source_(source),
        subscription_(source.subscribeCollectionChanged([this](const auto& change) {
            project([&] { updateSource(change); });
        })),
        edits_(source.edits_.subscribe([this](const auto& items) {
            if (items.size() == 1) requestUpdate(items.front());
            else refresh();
            if (!rows_.adapters_.empty()) {
                for (const auto& item : items) notifyVisible(item);
            }
        })),
        flush_(dirty_.subscribe([this](auto) {
            auto item = std::exchange(modified_,{});
            if (pending_) refresh();
            else if (item && tracked_.contains(&item->value)) requestUpdate(item);
        })) {
        rows_.publishGroups_ = [this](PropertyModel& model) {
            if (!groups_.empty()) writeGroups(model,groups_);
        };
        refresh();
    }
    CollectionView(const CollectionView&) = delete;
    CollectionView& operator=(const CollectionView&) = delete;

    // C++ has no field reflection. Rows implementing INotifyPropertyChanged
    // are observed automatically; standalone fields opt in by member pointer.
    template<class... Members> void observe(Members... fields) {
        watchFields_ = [=](T& row, const PropertyChangedHandler& notify, auto& connections) {
            (connections.push_back(std::invoke(fields,row).subscribePropertyChanged(notify)), ...);
        };
        refresh();
    }
    size_t size() const { return rows_.size(); }
    const T* currentItem() const noexcept { return rows_.currentItem(); }
    int64_t currentPosition() const noexcept { return rows_.currentPosition(); }
    bool isCurrentBeforeFirst() const noexcept { return rows_.isCurrentBeforeFirst(); }
    bool isCurrentAfterLast() const noexcept { return rows_.isCurrentAfterLast(); }
    bool moveCurrentToPosition(int64_t position) { return navigate([&] { return rows_.moveCurrentToPosition(position); }); }
    bool moveCurrentToFirst() { return moveCurrentToPosition(size() ? 0 : -1); }
    bool moveCurrentToLast() { return moveCurrentToPosition(int64_t(size())-1); }
    bool moveCurrentToNext() { return moveCurrentToPosition(currentPosition() + !isCurrentAfterLast()); }
    bool moveCurrentToPrevious() { return moveCurrentToPosition(currentPosition() - !isCurrentBeforeFirst()); }
    bool moveCurrentTo(const T& item) { return navigate([&] { return rows_.moveCurrentTo(item); }); }
    [[nodiscard]] PropertyChangedConnection subscribeCurrentChanging(CurrentChangingHandler handler) {
        return rows_.subscribeCurrentChanging(std::move(handler));
    }
    [[nodiscard]] PropertyChangedConnection subscribeCurrentChanged(std::function<void()> handler) {
        return rows_.subscribeCurrentChanged(std::move(handler));
    }
    std::vector<T> toVector() const requires std::copy_constructible<T> {
        std::vector<T> result;
        result.reserve(size());
        for (const auto& item : rows_.items_) result.push_back(item->value);
        return result;
    }
    const T& operator[](size_t i) const { return rows_[i]; }
    std::shared_ptr<T> resolveRow(ui_model* handle) const { return rows_.resolveRow(handle); }
    const auto& groups() const { return groups_; }
    void setFilter(std::function<bool(const T&)> filter) { filter_ = std::move(filter); refresh(); }
    void setSort(std::function<bool(const T&,const T&)> less) { less_ = std::move(less); refresh(); }
    void setGroupBy(GroupKey key) {
        keys_.clear();
        if (key) keys_.push_back(std::move(key));
        refresh();
    }
    void setGroupLevels(std::vector<GroupKey> keys) {
        for (const auto& key : keys) if (!key) throw Error(UI_ERROR_INVALID_ARGUMENT);
        keys_ = std::move(keys);
        refresh();
    }
    [[nodiscard]] CollectionChangedConnection subscribeCollectionChanged(CollectionChangedHandler handler) {
        return rows_.subscribeCollectionChanged(std::move(handler));
    }
    template<class... Expected, class Factory>
    auto bind(App& app, Factory factory) const { return rows_.template bind<Expected...>(app,factory); }

    // A scoped callback allows user predicates and allocation failures to
    // propagate normally without throwing from a guard destructor.
    template<class F> void deferRefresh(F change) {
        ++depth_;
        try { change(); }
        catch (...) {
            auto failure = std::current_exception();
            if (!--depth_ && pending_) refresh();
            std::rethrow_exception(failure);
        }
        if (!--depth_ && pending_) refresh();
    }
    void refresh() {
        pending_ = true;
        project([] {});
    }
private:
    // A listener may edit another entity during collection or currency
    // publication. Wait for the first edit to finish reindexing before
    // evaluating any new keys or changing the published group ranges.
    template<class F> void project(F change) {
        if (depth_ || projecting_ || rows_.changing_) { pending_ = true; return; }
        typename Source::Mutation guard(projecting_);
        try {
            if (!pending_) change();
            while (pending_ && !depth_) {
                pending_ = false;
                refreshCore();
            }
        } catch (...) {
            pending_ = true;
            throw;
        }
    }
    template<class F> bool navigate(F move) {
        const bool moved = move();
        if (pending_) refresh();
        return moved;
    }
    void requestUpdate(const Item& item) {
        if (source_.reconciling_) { pending_ = true; return; }
        project([&] { update(item); });
    }
    void refreshCore() {
        typename Source::Mutation guard(rows_.changing_);
        std::vector<Item> next;
        next.reserve(source_.size());
        tracked_.clear();
        for (size_t i = 0; i < source_.size(); ++i) {
            const auto item = source_.items_[i];
            track(item,i);
            if (!filter_ || filter_(item->value)) next.push_back(item);
            if (pending_) return;
        }
        if (less_) std::stable_sort(next.begin(),next.end(),[&](const auto& a,const auto& b) {
            return less_(a->value,b->value);
        });
        std::vector<Group> groups;
        if (!keys_.empty()) {
            std::map<GroupPath,std::vector<Item>> buckets;
            for (const auto& item : next) {
                auto& group = tracked_.at(&item->value).group;
                group = groupPath(item->value);
                buckets[group].push_back(item);
            }
            next.clear();
            for (auto& [path,items] : buckets) {
                auto* siblings = &groups;
                for (const auto& key : path) {
                    if (siblings->empty() || siblings->back().key != key)
                        siblings->push_back({key,next.size(),0});
                    siblings->back().count += items.size();
                    siblings = &siblings->back().children;
                }
                next.insert(next.end(),items.begin(),items.end());
            }
        }
        for (size_t i = 0; i < next.size(); ++i) tracked_.at(&next[i]->value).visible = i;
        if (next == rows_.items_) {
            if (groups != groups_) {
                Source::publish(rows_.live(),[&](PropertyModel& model,size_t) { writeGroups(model,groups); },
                    [&] { groups_.swap(groups); });
            }
            return;
        }
        std::unordered_map<const void*,uint32_t> old;
        for (size_t i = 0; i < size(); ++i) old.emplace(rows_.items_[i].get(),Source::index(i));
        auto views = rows_.live();
        std::vector<std::vector<Binding>> staged(views.size());
        std::vector<ui_collection_entry> order;
        for (auto& item : next) {
            auto found = old.find(item.get());
            const auto prior = found == old.end() ? UINT32_MAX : found->second;
            order.push_back({prior,item->key.c_str(),nullptr});
            for (size_t j = 0; j < views.size(); ++j)
                staged[j].push_back(prior == UINT32_MAX ? views[j]->bind(item) : views[j]->rows[prior]);
        }
        Source::publish(views,[&](PropertyModel& model, size_t j) {
            for (size_t i = 0; i < order.size(); ++i) order[i].model = staged[j][i]->handle();
            detail::check(ui_collection_reconcile(model.nativeHandle(),order.data(),Source::index(order.size())));
            if (!groups.empty()) writeGroups(model,groups);
        },[&] {
            rows_.items_.swap(next);
            groups_.swap(groups);
            for (size_t j = 0; j < views.size(); ++j) views[j]->rows.swap(staged[j]);
        });
        rows_.changed(CollectionChangedEventArgs::reset(),next);
    }
private:
    friend class SelectedItem<T>;
    friend class SelectionCollection<T>;
    Source& source_;
    Source rows_;
    std::vector<Group> groups_;
    std::function<bool(const T&)> filter_;
    std::function<bool(const T&,const T&)> less_;
    using GroupPath = std::vector<std::string>;
    std::vector<GroupKey> keys_;
    unsigned depth_ = 0;
    bool pending_ = false, projecting_ = false;
    struct Tracked {
        size_t index = 0, visible = SIZE_MAX;
        GroupPath group;
        std::vector<PropertyChangedConnection> connections;
    };
    std::unordered_map<const T*,Tracked> tracked_;
    std::function<void(T&,const PropertyChangedHandler&,std::vector<PropertyChangedConnection>&)> watchFields_;
    Item modified_;
    PropertyChangedEvent dirty_;
    CollectionChangedConnection subscription_, edits_, flush_;

    void track(const Item& item, size_t index) {
        auto& state = tracked_[&item->value];
        state.index = index;
        PropertyChangedHandler changed = [this,weak = std::weak_ptr(item)](auto) {
            if (source_.reconciling_) return; // The snapshot publishes its edited rows after commit.
            if (auto row = weak.lock()) {
                if (!detail::NotificationBatch::current) { requestUpdate(row); return; }
                // Several keys may already have changed. Binary search is only
                // valid when removing one row restores the previous order.
                if (modified_ && modified_ != row) pending_ = true;
                modified_ = std::move(row);
                dirty_.notify();
            }
        };
        if constexpr (INotifyPropertyChanged<T>) {
            state.connections.push_back(item->value.subscribePropertyChanged(changed));
        }
        if (watchFields_) watchFields_(item->value,changed,state.connections);
    }
    void notifyVisible(const Item& item) {
        auto it = tracked_.find(&item->value);
        if (it != tracked_.end() && it->second.visible < size()) rows_.notify(it->second.visible);
    }
    GroupPath groupPath(const T& item) const {
        GroupPath path;
        path.reserve(keys_.size());
        for (const auto& key : keys_) path.push_back(key(item));
        return path;
    }
    static void writeGroups(PropertyModel& model, const std::vector<Group>& groups) {
        std::vector<ui_collection_group_range> ranges;
        auto append = [&](auto& self, const auto& siblings, uint32_t level) -> void {
            for (const auto& group : siblings) {
                ranges.push_back({group.key.c_str(),Source::index(group.first),Source::index(group.count),level});
                self(self,group.children,level+1);
            }
        };
        append(append,groups,0);
        detail::check(ui_collection_set_group_ranges(model.nativeHandle(),ranges.data(),Source::index(ranges.size())));
    }
    void countGroup(const GroupPath& path, bool add) {
        auto shift = [&](auto& self, Group& group) -> void {
            if (add) ++group.first;
            else --group.first;
            for (auto& child : group.children) self(self,child);
        };
        auto* siblings = &groups_;
        size_t start = 0;
        for (const auto& key : path) {
            auto it = std::lower_bound(siblings->begin(),siblings->end(),key,
                [](const Group& group, const auto& value) { return group.key < value; });
            if (add && (it == siblings->end() || it->key != key)) {
                if (it != siblings->begin()) start = (it-1)->first + (it-1)->count;
                it = siblings->insert(it,Group{key,start,0});
            }
            for (auto next = it+1; next != siblings->end(); ++next) shift(shift,*next);
            if (add) ++it->count;
            else if (!--it->count) { siblings->erase(it); return; }
            start = it->first;
            siblings = &it->children;
        }
    }
    void updateSource(const CollectionChangedEventArgs& e) {
        using Action = CollectionChangedAction;
        if (source_.reconciling_ || pending_ || depth_ || e.action == Action::Reset || e.oldCount > 1 || e.newCount > 1) {
            refresh();
            return;
        }
        // Cached source ordinals break ties exactly like stable_sort. Moving
        // a single entity never changes the relative order of its siblings.
        size_t first = e.newIndex;
        if (e.action == Action::Remove) first = e.oldIndex;
        if (e.action == Action::Move) first = std::min(e.oldIndex,e.newIndex);
        if (e.oldCount && e.action != Action::Move) {
            auto old = e.oldItems.template get<T>(0);
            if (!old || !tracked_.contains(old.get())) { refresh(); return; }
            auto& slot = tracked_.at(old.get());
            if (slot.visible < size()) hide(slot);
            tracked_.erase(old.get());
        }
        if (e.newCount && e.action != Action::Move) track(source_.items_[e.newIndex],e.newIndex);
        for (size_t i = first; i < source_.size(); ++i) tracked_.at(&source_.items_[i]->value).index = i;
        if (e.newCount) update(source_.items_[e.newIndex]);
    }
    void reindex(size_t first, size_t end) {
        for (size_t i = first; i < end; ++i) tracked_.at(&rows_.items_[i]->value).visible = i;
    }
    void hide(Tracked& slot) {
        countGroup(slot.group,false);
        auto at = std::exchange(slot.visible,SIZE_MAX);
        rows_.removeAt(at);
        reindex(at,size());
    }
    void update(const Item& item) {
        if (pending_) return;
        auto& slot = tracked_.at(&item->value);
        auto& items = rows_.items_;
        const auto before = slot.visible;
        const bool visible = before < size();
        if (filter_ && !filter_(item->value)) {
            if (visible) hide(slot);
            return;
        }
        auto group = groupPath(item->value);
        // Search the sorted sequence with this row virtually removed.
        size_t low = 0, high = size() - size_t(visible);
        while (low < high) {
            const auto mid = low + (high-low)/2;
            const auto& other = items[mid + (mid >= before)];
            const auto& peer = tracked_.at(&other->value);
            bool earlier;
            if (peer.group != group) earlier = peer.group < group;
            else if (less_ && less_(other->value,item->value)) earlier = true;
            else if (less_ && less_(item->value,other->value)) earlier = false;
            else earlier = peer.index < slot.index;
            if (earlier) low = mid+1;
            else high = mid;
        }
        if (pending_) return;
        const bool regroup = slot.group != group;
        if (!visible || regroup) {
            if (visible) countGroup(slot.group,false);
            slot.group = std::move(group);
            countGroup(slot.group,true);
        }
        if (!visible) {
            rows_.splice(low,0,{item},CollectionChangedEventArgs::add(low));
            reindex(low,size());
        } else if (before != low) {
            rows_.move(before,low);
            reindex(std::min(low,before),std::max(low,before)+1);
        } else if (regroup) {
            typename Source::Mutation guard(rows_.changing_);
            for (const auto& view : rows_.live()) writeGroups(view->source,groups_);
            rows_.changed(CollectionChangedEventArgs::replace(low),items,low);
        }
    }
};

// A selection is a view of a source, never a second copy of its rows. The
// source must outlive this view. An adapter is local to a generated page schema.
template<class T>
class SelectionCollection {
    using Source = ObservableCollection<T>;
    using Item = typename Source::Item;
    using Items = std::vector<Item>;
    struct View {
        const SelectionCollection& selection;
        std::shared_ptr<typename Source::Adapter> rows;
        PropertyModel model;
        ui_model* handle() const noexcept { return model.nativeHandle(); }
        View(const SelectionCollection& owner, std::shared_ptr<typename Source::Adapter> source)
            : selection(owner), rows(std::move(source)), model(rows->app) {
            model.enableTextCollection();
            detail::check(ui_collection_set_selection_handler(handle(),[](void* context) {
                auto& view = *static_cast<View*>(context);
                view.read();
            },this));
        }
        void write(const Items& selected) {
            std::vector<const char*> labels;
            std::vector<ui_model*> models;
            if (!selected.empty()) {
                std::unordered_set<const void*> included;
                for (const auto& item : selected) { included.insert(item.get()); }
                for (const auto& row : rows->rows) {
                    if (included.contains(row->item.get())) {
                        labels.push_back(row->item->key.c_str());
                        models.push_back(row->handle());
                    }
                }
            }
            model.spliceModels(0,model.itemCount(),labels,models);
        }
        void read() {
            std::unordered_set<ui_model*> selected;
            const auto count = model.itemCount();
            for (uint32_t i = 0; i < count; ++i) { selected.insert(model.itemModel(i)); }
            Items next;
            for (const auto& row : rows->rows) {
                if (selected.contains(row->handle())) { next.push_back(row->item); }
            }
            if (next.size() != count) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
            selection.replace(std::move(next),this);
        }
    };
    Source& source_;
    mutable Items items_;
    mutable std::unordered_set<std::string_view> keys_;
    mutable std::vector<std::weak_ptr<View>> views_;
    mutable bool changing_ = false;
    mutable CollectionChangedEvent changes_;
    CollectionChangedConnection subscription_;

    void replace(Items next, View* origin = nullptr) const {
        if (items_ == next) { return; }
        typename Source::Mutation guard(changing_);
        std::unordered_set<std::string_view> keys;
        for (const auto& item : next) { keys.insert(item->key); }
        for (const auto& ref : views_) {
            if (auto view = ref.lock(); view && view.get() != origin) { view->write(next); }
        }
        keys_.swap(keys);
        items_.swap(next);
        if (!changes_.empty()) {
            auto event = CollectionChangedEventArgs::reset();
            Source::capture(event.oldItems,next,0,next.size());
            Source::capture(event.newItems,items_,0,size());
            changes_.notify(event);
        }
    }
    std::shared_ptr<View> attached() const {
        for (const auto& ref : views_) {
            if (auto view = ref.lock()) { return view; }
        }
        throw Error(UI_ERROR_INVALID_STATE);
    }
public:
    explicit SelectionCollection(CollectionView<T>& view) : SelectionCollection(view.rows_) {}
    explicit SelectionCollection(Source& source) : source_(source),
        subscription_(source.subscribeCollectionChanged([this](const auto&) {
            if (items_.empty()) { return; }
            std::unordered_set<const void*> previous;
            for (const auto& item : items_) { previous.insert(item.get()); }
            Items next;
            for (const auto& item : source_.items_) {
                if (previous.contains(item.get())) { next.push_back(item); }
            }
            replace(std::move(next));
        })) {}
    SelectionCollection(const SelectionCollection&) = delete;
    SelectionCollection& operator=(const SelectionCollection&) = delete;
    using value_type = T;
    size_t size() const noexcept { return items_.size(); }
    bool empty() const noexcept { return items_.empty(); }
    const T& operator[](size_t at) const { return items_.at(at)->value; }
    T& operator[](size_t at) requires (!detail::variantRow<T>) { return items_.at(at)->value; }
    const std::string& key(size_t at) const { return items_.at(at)->key; }
    bool containsKey(std::string_view key) const { return keys_.contains(key); }
    [[nodiscard]] CollectionChangedConnection subscribeCollectionChanged(CollectionChangedHandler handler) {
        return changes_.subscribe(std::move(handler));
    }
    void clear() { replace({}); }
    template<class Predicate> void selectWhere(Predicate predicate) {
        Items next;
        for (const auto& item : source_.items_) {
            if (predicate(item->key,std::as_const(item->value))) { next.push_back(item); }
        }
        replace(std::move(next));
    }
    void select(size_t index, bool additive = false) {
        const auto& item = source_.items_.at(index);
        if (!additive) { replace({item}); return; }
        std::unordered_set<const void*> selected;
        for (const auto& old : items_) { selected.insert(old.get()); }
        if (!selected.erase(item.get())) { selected.insert(item.get()); }
        Items next;
        for (const auto& row : source_.items_) {
            if (selected.contains(row.get())) { next.push_back(row); }
        }
        replace(std::move(next));
    }
    uint32_t itemCount() const { return Source::index(size()); }
    ui_model* itemModel(uint32_t at) const { return attached()->model.itemModel(at); }
    ui_model* nativeHandle() const { return attached()->handle(); }
    template<class Factory> std::shared_ptr<PropertyModel> bind(App& app) const {
        auto rows = source_.attached(&Source::template type<Factory>);
        if (&app != &rows->app) { throw Error(UI_ERROR_INVALID_ARGUMENT); }
        std::erase_if(views_,[](const auto& ref) { return ref.expired(); });
        for (const auto& ref : views_) {
            if (auto view = ref.lock(); view && view->rows == rows) { return {view,&view->model}; }
        }
        std::shared_ptr<View> view(new View(*this,rows),detail::ReleaseWhenIdle<View>{});
        view->write(items_);
        views_.push_back(view);
        return {view,&view->model};
    }
};

// A single selection shares the source entity and follows it across moves.
template<class T>
class SelectedItem : public ObservableObject {
    using Source = ObservableCollection<T>;
    Source& source_;
    typename Source::Item current_;
    PropertyChangedConnection changes_;
    void set(typename Source::Item item) { setProperty(current_,std::move(item),{}); }
public:
    explicit SelectedItem(CollectionView<T>& view) : SelectedItem(view.rows_) {}
    explicit SelectedItem(Source& source) : source_(source),
        changes_(source.subscribeCollectionChanged([this](const auto&) {
            if (current_ && std::find(source_.items_.begin(),source_.items_.end(),current_) == source_.items_.end()) clear();
        })) {}
    T* get() const noexcept { return current_ ? &current_->value : nullptr; }
    void clear() { set({}); }
    void select(size_t index) { set(source_.items_.at(index)); }
    template<class Factory> void bind(PropertyModel& model, const char* path) {
        auto rows = source_.attached(&Source::template type<Factory>);
        model.property(path, [this,rows]() -> ui_model* {
            if (current_) for (const auto& row : rows->rows) if (row->item == current_) return row->handle();
            return nullptr;
        }, [this,rows](ui_model* value) {
            if (!value) { clear(); return; }
            for (const auto& row : rows->rows) if (row->handle() == value) { set(row->item); return; }
            throw Error(UI_ERROR_INVALID_ARGUMENT);
        });
    }
};

namespace detail {
template<class T> inline constexpr bool selectedItem = false;
template<class T> inline constexpr bool selectedItem<SelectedItem<T>> = true;
template<class T> inline constexpr bool selectionCollection = false;
template<class T> inline constexpr bool selectionCollection<SelectionCollection<T>> = true;
template<class T> inline constexpr bool observableCollection = false;
template<class T> inline constexpr bool observableCollection<ObservableCollection<T>> = true;
template<class T> inline constexpr bool observableCollection<CollectionView<T>> = true;
}
} // namespace sunfleck
