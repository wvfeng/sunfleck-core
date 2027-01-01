using System.Collections;
using System.Collections.Specialized;
using System.ComponentModel;
using System.Diagnostics.CodeAnalysis;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Sunfleck;

internal static partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct CollectionEntry
    {
        internal uint Previous;
        internal nint Label, Model;
    }

    [DllImport(Library, EntryPoint = "ui_collection_reconcile", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ReconcileRows(nint model, [In] CollectionEntry[] rows, uint count);
    [DllImport(Library, EntryPoint = "ui_collection_reconcile_labeled", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ReconcileLabeledRows(nint model, [In] CollectionEntry[] rows, uint count);

    [DllImport(Library, EntryPoint = "ui_model_release_when_idle", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ReleaseModelWhenIdle(nint model, nint release, nint context);

    [DllImport(Library, EntryPoint = "ui_collection_set_selection_handler", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetSelectionHandler(nint model, nint changed, nint context);
}

// Entity rows share an adapter by reference. Scalars get boxed on each enumeration,
// so use their value and declared type instead. Keep distinct representations such
// as 1.20m and 1.2m or DateTimeOffsets with different offsets separate as well.
internal readonly record struct CollectionRowKey(object? Item, Type? ScalarType = null, string? Text = null, Type? Projection = null)
{
    private bool ByValue => ScalarType is not null && (ScalarType.IsValueType || ScalarType == typeof(string));

    public bool Equals(CollectionRowKey other) => Projection == other.Projection && ScalarType == other.ScalarType && Text == other.Text &&
        (ByValue ? Equals(Item, other.Item) : ReferenceEquals(Item, other.Item));

    public override int GetHashCode() => ByValue
        ? HashCode.Combine(ScalarType, Item, Text)
        : HashCode.Combine(Projection, RuntimeHelpers.GetHashCode(Item!));
}

public sealed partial class App
{
    // SelectedItems and ItemsSource must expose the same native context.
    private readonly Dictionary<CollectionRowKey, PropertyModel> rowModels = [];

    internal CollectionRowKey EntityKey(object row, Type? declaredType)
        => new(row, Projection: Projection(row.GetType(), declaredType));

    internal PropertyModel AcquireRow(object row, Type? declaredType = null)
        => AcquireRow(EntityKey(row, declaredType), declaredType);

    internal PropertyModel AcquireRow(CollectionRowKey row, Type? declaredType)
    {
        if (!rowModels.TryGetValue(row, out var model))
        {
            model = row.ScalarType is null ? CreateChild(row.Item!, declaredType: declaredType) : CreatePropertyModel();
            try
            {
                model.RowKey = row;
                if (row.ScalarType is { } scalar)
                {
                    model.AddScalar(scalar, row.Item);
                }
                var type = row.ScalarType ?? row.Item!.GetType();
                if (PropertyModel.FleckTypeName(Nullable.GetUnderlyingType(type) ?? type) is { } typeName)
                {
                    model.SetDataType(typeName);
                }
                rowModels.Add(row, model);
                ++RowCreations;
            }
            catch
            {
                model.ReleaseOwned();
                throw;
            }
        }
        else
        {
            model.IncludeInterface(declaredType);
            ++RowReuses;
        }
        ++model.RowReferences;
        return model;
    }

    internal void ReleaseRow(PropertyModel model)
    {
        if (--model.RowReferences == 0)
        {
            rowModels.Remove(model.RowKey);
            ++RowReleases;
            model.ReleaseOwned();
        }
    }
}

public sealed partial class PropertyModel
{
    internal CollectionRowKey RowKey { get; set; }
    internal object? RowObject => RowKey.Item;
    internal int RowReferences { get; set; }
    private bool pendingRelease;
    private ObservedRows? observedRows;

    // Scalar elements are immutable snapshots. Collection replacement supplies
    // the next value, including for compiled models with reflection disabled.
    internal void AddScalar(Type element, object? item)
    {
        if (item is DictionaryEntry entry)
        {
            Add("Key", () => entry.Key).Add("Value", () => entry.Value);
            return;
        }
        if (item is not null && App.DictionaryItems.TryGetValue(element, out var register))
        {
            register(this, item);
            return;
        }
        var pair = element.IsGenericType && element.GetGenericTypeDefinition() == typeof(KeyValuePair<,>);
        if (!pair || !App.BindingReflectionEnabled)
        {
            AddCore("Value", element, () => item!, null);
        }
        // A boxed struct is a snapshot. Project its real properties read-only,
        // retaining the synthetic Value for ordinary scalar templates.
        if (App.BindingReflectionEnabled && item is not null && element.IsValueType &&
            !element.IsPrimitive && !element.IsEnum && Nullable.GetUnderlyingType(element) is null)
        {
            foreach (var property in BindableProperties(element))
            {
                if (property.Name == "Value" && !pair) { continue; }
                AddCore(property.Name, property.PropertyType, () => property.GetValue(item)!, null);
            }
        }
    }

    // An event can remove the row that is currently handling a native callback.
    // Keep all delegates and the reflected object alive until that stack unwinds.
    internal unsafe void ReleaseOwned()
    {
        if (handle == 0 || pendingRelease)
        {
            return;
        }
        pendingRelease = true;
        var state = GCHandle.Alloc(this);
        var result = Native.ReleaseModelWhenIdle(Handle,
            (nint)(delegate* unmanaged[Cdecl]<nint, void>)&ReleaseAdapter, GCHandle.ToIntPtr(state));
        if (result != Result.Ok)
        {
            pendingRelease = false;
            state.Free();
            SunfleckException.Check(result);
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void ReleaseAdapter(nint context)
    {
        var state = GCHandle.FromIntPtr(context);
        var adapter = (PropertyModel)state.Target!;
        state.Free();
        adapter.pendingRelease = false;
        try
        {
            adapter.Dispose();
        }
        catch (Exception error)
        {
            adapter.App.CaptureBindingError(error);
        }
    }

    internal static string? FleckTypeName(Type type)
    {
        var name = type.FullName?.Replace('+', '.');
        return name is { Length: > 0 and <= 512 } &&
            name.All(c => char.IsLetterOrDigit(c) || c is '_' or '.') ? name : null;
    }

    internal static Type? ItemType(Type type) => App.BindingReflectionEnabled ? ListItemType(type) : null;

    internal static Type? ListItemType([DynamicallyAccessedMembers(DynamicallyAccessedMemberTypes.Interfaces)] Type type)
    {
        if (type == typeof(string) || type == typeof(System.Dynamic.ExpandoObject))
        {
            return null;
        }
        Type? enumerable = null;
        foreach (var candidate in type.GetInterfaces().Prepend(type))
        {
            if (!candidate.IsGenericType)
            {
                continue;
            }
            var contract = candidate.GetGenericTypeDefinition();
            if (contract == typeof(IReadOnlyList<>) || contract == typeof(IList<>))
            {
                return candidate.GenericTypeArguments[0];
            }
            if (contract == typeof(IEnumerable<>))
            {
                enumerable ??= candidate.GenericTypeArguments[0];
            }
        }
        return enumerable ?? (typeof(IEnumerable).IsAssignableFrom(type) ? typeof(object) : null);
    }

    /// <summary>Observe entities or scalar values on the UI thread. Scalar rows expose a read-only Value property.</summary>
    public void ObserveCollection<T>(IReadOnlyList<T> source, Func<T, string>? label = null)
    {
        ArgumentNullException.ThrowIfNull(source);
        if (source is not INotifyCollectionChanged && source is not IBindingList { SupportsChangeNotification: true })
        {
            throw new ArgumentException("Source must provide collection or list change notifications.", nameof(source));
        }
        ObserveRows(source, typeof(T), label is null ? null : item => label((T)item!));
    }

    private void ObserveRows(IEnumerable source, Type element, Func<object?, string>? label)
    {
        if (observedRows is not null)
        {
            if (ReferenceEquals(source, observedRows.Source))
            {
                observedRows.Reset();
                return;
            }
            throw new InvalidOperationException("This adapter already observes another collection.");
        }
        if (textSource is not null)
        {
            throw new InvalidOperationException("This adapter already observes a text collection.");
        }
        var rows = new ObservedRows(this, source, element, label);
        observedRows = rows;
        try
        {
            rows.Attach();
            if (source is Array array)
            {
                Add("Length", () => array.Length).Add("LongLength", () => array.LongLength).Add("Rank", () => array.Rank);
            }
        }
        catch
        {
            observedRows = null;
            rows.Dispose();
            throw;
        }
    }

    // Preserve the CLR key, including keys with the same display text. Follow
    // registered getters first so explicit interfaces and compiled projections
    // use the same dispatch as a row template, even without reflection.
    internal object? ReadSelectionKey(string path)
    {
        if (path is "" or ".") { return RowObject ?? sourceInstance; }
        if (ResolvePath(path)) { return entries[path].Read(); }
        var split = path.IndexOf('.');
        if (split <= 0 || split == path.Length - 1 || !entries.TryGetValue(path[..split], out var entry))
        {
            return null;
        }
        App.CheckBindingResult(entry.Get(0, out var value));
        if (value.Kind != Native.ValueKind.Model || value.Command == 0) { return null; }
        var child = App.ResolveComponentModel(value.Command);
        return child.ReadSelectionKey(path[(split + 1)..]);
    }

    private sealed class ObservedRows(PropertyModel owner, IEnumerable source, Type element, Func<object?, string>? label) : IDisposable
    {
        private readonly List<PropertyModel?> contexts = [];
        private readonly bool scalar = IsScalar(owner.App, element);
        private GCHandle selection;
        private bool synchronizing;
        private bool resetRequired;
        private CollectionCurrency? currency;
        private bool fromNative;
        internal IEnumerable Source => source;

        private void AttachCurrency()
        {
            currency = source switch
            {
                ICurrentItemSource view => view.Currency,
                IList list => owner.App.GetCurrency(list),
                _ => new CollectionCurrency(source, contexts.Count, index => contexts[index]?.RowObject)
            };
            owner.AddCore("CurrentItem", element, () => currency.Item!, null);
            owner.Add("CurrentPosition", () => currency.Position)
                .Add("IsCurrentBeforeFirst", () => currency.BeforeFirst)
                .Add("IsCurrentAfterLast", () => currency.AfterLast);
            currency.Updated += CurrencyChanged;
        }

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static int CurrentChanging(nint context, long position, int cancelable)
        {
            if (cancelable == 0) { return 0; }
            var rows = (ObservedRows)GCHandle.FromIntPtr(context).Target!;
            var app = rows.OwnerApp;
            var cursor = rows.currency!;
            if (cursor.Position == position) { return 0; }
            rows.fromNative = true;
            app.EnterBindingCallback();
            try
            {
                cursor.MoveToPosition(checked((int)position));
                return cursor.Position == position ? 0 : 1;
            }
            catch (Exception error)
            {
                app.CaptureBindingError(error);
                return 1;
            }
            finally
            {
                app.ExitBindingCallback();
                rows.fromNative = false;
            }
        }

        private void RefreshCurrency()
        {
            if (currency is null) { return; }
            if (source is ICurrentItemSource)
            {
                CurrencyChanged();
            }
            else if (selection.IsAllocated || source is not IList)
            {
                // The native collection is authoritative for ordinary lists.
                // Its stable identities distinguish repeated references and
                // equal values even when a move does not change the count.
                SunfleckException.Check(Native.GetCurrent(owner.Handle, out var current));
                currency.ApplyNativeEdit(contexts.Count, checked((int)current.Position));
            }
        }

        private void CurrencyChanged()
        {
            if (owner.pendingRelease || owner.handle == 0 || fromNative) { return; }
            owner.App.CheckBindingResult(Native.MoveCurrentToPosition(owner.Handle, currency!.Position, out _));
        }

        internal PropertyModel? FindScalar(Type type, object? value, PropertyModel? current)
        {
            var target = Nullable.GetUnderlyingType(type) ?? type;
            var item = Nullable.GetUnderlyingType(element) ?? element;
            if (element != typeof(object) && !target.IsAssignableFrom(item) && !item.IsAssignableFrom(target))
            {
                throw new ArgumentException($"SelectedItem of type {type} is incompatible with rows of type {element}.");
            }
            if (value is null) { return null; }
            bool Matches(PropertyModel? row) => row is not null && (row.RowKey.ScalarType is not null
                ? Equals(row.RowObject, value) : ReferenceEquals(row.RowObject, value));
            if (Matches(current)) { return current; }
            return contexts.Find(Matches);
        }

        internal PropertyModel? FindKey(string path, Type type, object? value, PropertyModel? current)
        {
            if (value is null) { return null; }
            var target = Nullable.GetUnderlyingType(type) ?? type;
            bool Matches(PropertyModel? row) => row?.ReadSelectionKey(path) is { } key &&
                target.IsInstanceOfType(key) && Equals(key, value);
            if (Matches(current)) { return current; }
            return contexts.Find(Matches);
        }

        private static bool IsScalar(App app, Type type)
            => BindingValueConversion.IsText(type) || app.CompiledScalars.Contains(type) || app.BindingTextConverters.ContainsKey(type);

        private CollectionRowKey Key(object? item)
        {
            var valid = item is null
                ? !element.IsValueType || Nullable.GetUnderlyingType(element) is not null
                : element.IsInstanceOfType(item);
            if (!valid)
            {
                throw new ArgumentException($"Expected a row of type {element.FullName}.");
            }
            if (item is null && !scalar) { return default; }
            var type = item is not null && (element == typeof(object) || !scalar) ? item.GetType() : element;
            if (type == element ? scalar : IsScalar(owner.App, type))
            {
                var text = owner.App.BindingTextConverters.TryGetValue(type, out var converter)
                    ? converter.Format(item) : BindingValueConversion.Format(item, type);
                return new CollectionRowKey(item, type, text);
            }
            return owner.App.EntityKey(item!, element);
        }

        private PropertyModel? Acquire(CollectionRowKey key)
            => key is { Item: null, ScalarType: null } ? null : owner.App.AcquireRow(key, element);

        internal unsafe void Attach()
        {
            // Register the CLR projections before the native collection creates
            // its default text/row descriptors. Navigation and selection use
            // the native position, never the formatted value of a CLR property.
            AttachCurrency();
            owner.EnableTextCollection();
            Reset();
            CurrencyChanged();
            selection = GCHandle.Alloc(this);
            SunfleckException.Check(Native.SetCurrentHandlers(owner.Handle,
                (nint)(delegate* unmanaged[Cdecl]<nint, long, int, int>)&CurrentChanging, 0, GCHandle.ToIntPtr(selection)));
            if (source is INotifyCollectionChanged events)
            {
                events.CollectionChanged += Changed;
            }
            else if (source is IBindingList { SupportsChangeNotification: true } list)
            {
                list.ListChanged += ListChanged;
            }
            if (source is IList { IsReadOnly: false, IsFixedSize: false })
            {
                SunfleckException.Check(Native.SetSelectionHandler(owner.Handle,
                    (nint)(delegate* unmanaged[Cdecl]<nint, void>)&SelectionChanged, GCHandle.ToIntPtr(selection)));
            }
        }

        private void Release(IEnumerable<PropertyModel?> rows)
        {
            foreach (var row in rows)
            {
                if (row is not null) { owner.App.ReleaseRow(row); }
            }
        }

        public void Dispose()
        {
            if (currency is not null)
            {
                currency.Updated -= CurrencyChanged;
                if (source is IList rows and not ICurrentItemSource) { owner.App.ReleaseCurrency(rows, currency); }
            }
            if (source is INotifyCollectionChanged events)
            {
                events.CollectionChanged -= Changed;
            }
            else if (source is IBindingList { SupportsChangeNotification: true } list)
            {
                list.ListChanged -= ListChanged;
            }
            if (selection.IsAllocated)
            {
                selection.Free();
            }
            Release(contexts);
            contexts.Clear();
        }

        internal void Reset()
        {
            if (contexts.Count != 0)
            {
                Reconcile();
            }
            else { Splice(0, checked((int)owner.ItemCount), source); }
            resetRequired = false;
        }

        // Match duplicate occurrences in their previous order, publishing one native
        // permutation. A Reset from sorting must not clear a surviving selection.
        private void Reconcile()
        {
            // Reverse insertion builds a FIFO occurrence chain without a queue allocation per row.
            var previous = new Dictionary<CollectionRowKey, int>(contexts.Count);
            var following = new int[contexts.Count];
            for (int i = contexts.Count - 1; i >= 0; --i)
            {
                var item = contexts[i]?.RowKey ?? default;
                following[i] = previous.GetValueOrDefault(item, -1);
                previous[item] = i;
            }
            var next = new List<PropertyModel?>(contexts.Count);
            var entries = new List<Native.CollectionEntry>(contexts.Count);
            owner.BeginUpdate();
            nint empty = 0;
            try
            {
                empty = Marshal.StringToCoTaskMemUTF8("");
                foreach (var item in source)
                {
                    var key = Key(item);
                    var row = Acquire(key);
                    next.Add(row);
                    int old = previous.GetValueOrDefault(key, -1);
                    if (old >= 0) { previous[key] = following[old]; }
                    var text = label?.Invoke(item) ?? (old < 0 ? key.Text : null);
                    entries.Add(new Native.CollectionEntry
                    {
                        Previous = old < 0 ? uint.MaxValue : (uint)old,
                        Label = string.IsNullOrEmpty(text)
                            ? empty : Marshal.StringToCoTaskMemUTF8(Sunfleck.App.Utf8(text)),
                        Model = row?.Handle ?? 0
                    });
                }
                contexts.EnsureCapacity(next.Count);
                var rows = entries.ToArray();
                owner.App.CheckBindingResult(label is null
                    ? Native.ReconcileRows(owner.Handle, rows, (uint)rows.Length)
                    : Native.ReconcileLabeledRows(owner.Handle, rows, (uint)rows.Length));
                (source as IGroupedRows)?.PublishGroups(owner);
                ++owner.App.Reconciliations;
                Release(contexts);
                contexts.Clear();
                contexts.AddRange(next);
                next.Clear();
                RefreshCurrency();
            }
            finally
            {
                foreach (var entry in entries)
                {
                    if (entry.Label != empty)
                    {
                        Marshal.FreeCoTaskMem(entry.Label);
                    }
                }
                Marshal.FreeCoTaskMem(empty);
                Release(next);
                owner.EndUpdate();
            }
        }

        private void Splice(int index, int removed, IEnumerable added)
        {
            var inserted = new List<PropertyModel?>();
            var labels = new List<string>();
            var previous = contexts.Count == 0 ? [] : contexts.GetRange(index, removed);
            owner.BeginUpdate();
            try
            {
                foreach (object? item in added)
                {
                    var key = Key(item);
                    labels.Add(label?.Invoke(item) ?? key.Text ?? "");
                    inserted.Add(Acquire(key));
                }
                contexts.EnsureCapacity(contexts.Count - previous.Count + inserted.Count);
                owner.WriteItems((uint)index, (uint)removed, labels, inserted.Select(m => m?.Handle ?? 0).ToArray());
                (source as IGroupedRows)?.PublishGroups(owner);
                contexts.RemoveRange(index, previous.Count);
                contexts.InsertRange(index, inserted);
                inserted.Clear();
                Release(previous);
                RefreshCurrency();
            }
            finally
            {
                Release(inserted);
                owner.EndUpdate();
            }
        }

        private void ListChanged(object? sender, ListChangedEventArgs change)
        {
            if (synchronizing || owner.pendingRelease || owner.handle == 0) { return; }
            try
            {
                var list = (IBindingList)source;
                var index = change.NewIndex;
                if (!resetRequired && index >= 0)
                {
                    switch (change.ListChangedType)
                    {
                        case ListChangedType.ItemAdded:
                            Splice(index, 0, new[] { list[index] });
                            return;
                        case ListChangedType.ItemDeleted:
                            Splice(index, 1, Array.Empty<object>());
                            return;
                        case ListChangedType.ItemMoved when change.OldIndex >= 0:
                            Move(change.OldIndex, index, 1);
                            return;
                        case ListChangedType.ItemChanged:
                            var value = list[index];
                            var row = contexts[index];
                            if ((row?.RowKey ?? default) != Key(value) || label is not null)
                            {
                                Splice(index, 1, new[] { value });
                            }
                            else if (value is not INotifyPropertyChanged || change.PropertyDescriptor is null)
                            {
                                row?.NotifyPropertyChanged();
                            }
                            return;
                    }
                }
                Reset();
            }
            catch
            {
                resetRequired = true;
                throw;
            }
        }

        private void Move(int from, int to, int count)
        {
            var range = contexts.GetRange(from, count);
            owner.BeginUpdate();
            try
            {
                owner.App.CheckBindingResult(Native.CollectionMove(owner.Handle, (uint)from, (uint)count, (uint)to));
                (source as IGroupedRows)?.PublishGroups(owner);
                contexts.RemoveRange(from, count);
                contexts.InsertRange(to, range);
                RefreshCurrency();
            }
            finally { owner.EndUpdate(); }
        }

        private void Changed(object? sender, NotifyCollectionChangedEventArgs change)
        {
            if (synchronizing || owner.pendingRelease || owner.handle == 0)
            {
                return;
            }
            try
            {
                if (!resetRequired)
                {
                    int from = change.OldStartingIndex, to = change.NewStartingIndex;
                    switch (change.Action)
                    {
                        case NotifyCollectionChangedAction.Add when to >= 0 && change.NewItems is { } added:
                            Splice(to, 0, added);
                            return;
                        case NotifyCollectionChangedAction.Remove when from >= 0 && change.OldItems is { } removed:
                            Splice(from, removed.Count, Array.Empty<object>());
                            return;
                        case NotifyCollectionChangedAction.Replace when from >= 0 && from == to && change.OldItems is { } old && change.NewItems is { } next:
                            Splice(from, old.Count, next);
                            return;
                        case NotifyCollectionChangedAction.Move when from >= 0 && to >= 0 && change.OldItems is { } moved:
                            if (label is not null && source is IGroupedRows)
                            {
                                Reconcile();
                                return;
                            }
                            Move(from, to, moved.Count);
                            return;
                    }
                }
                Reset();
            }
            catch
            {
                resetRequired = true;
                throw;
            }
        }

        [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
        private static void SelectionChanged(nint context)
        {
            var rows = (ObservedRows)GCHandle.FromIntPtr(context).Target!;
            var app = rows.OwnerApp;
            app.EnterBindingCallback();
            try
            {
                rows.ReadSelection();
            }
            catch (Exception error)
            {
                rows.resetRequired = true;
                app.CaptureBindingError(error);
            }
            finally
            {
                app.ExitBindingCallback();
            }
        }

        private App OwnerApp => owner.App;

        private void ReadSelection()
        {
            if (owner.pendingRelease || synchronizing)
            {
                return;
            }
            var selected = (IList)source;
            var next = new List<PropertyModel?>();
            synchronizing = true;
            try
            {
                for (uint i = 0, count = owner.ItemCount; i < count; ++i)
                {
                    var row = owner.GetItemModel(i);
                    var key = Key(row is null && element == typeof(string) ? owner.GetItem(i).Text : row?.RowObject);
                    next.Add(Acquire(key));
                }
                contexts.EnsureCapacity(next.Count);
                Release(contexts);
                contexts.Clear();
                contexts.AddRange(next);
                next.Clear();
                int first = 0;
                while (first < contexts.Count && first < selected.Count && (contexts[first]?.RowKey ?? default) == Key(selected[first]))
                {
                    ++first;
                }
                for (int i = selected.Count - 1; i >= first; --i)
                {
                    selected.RemoveAt(i);
                }
                for (int i = first; i < contexts.Count; ++i)
                {
                    selected.Add(contexts[i]?.RowObject);
                }
                RefreshCurrency();
            }
            finally
            {
                Release(next);
                synchronizing = false;
            }
        }
    }
}
