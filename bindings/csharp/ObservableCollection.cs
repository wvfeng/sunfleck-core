using System.Collections;
using System.Diagnostics.CodeAnalysis;
using System.Collections.Specialized;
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

    [DllImport(Library, EntryPoint = "ui_model_release_when_idle", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result ReleaseModelWhenIdle(nint model, nint release, nint context);

    [DllImport(Library, EntryPoint = "ui_collection_set_selection_handler", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetSelectionHandler(nint model, nint changed, nint context);
}

public sealed partial class App
{
    // SelectedItems and ItemsSource have to expose the same native context for
    // the same object. Equality by value would conflate two editable rows.
    private readonly Dictionary<object, PropertyModel> rowModels = new(ReferenceEqualityComparer.Instance);

    internal PropertyModel AcquireRow(object row)
    {
        if (!rowModels.TryGetValue(row, out var model))
        {
            model = CreateChild(row);
            try
            {
                if (PropertyModel.FleckTypeName(row.GetType()) is { } typeName)
                {
                    model.SetDataType(typeName);
                }
                rowModels.Add(row, model);
                ++RowCreations;
                model.RowObject = row;
            }
            catch
            {
                model.ReleaseOwned();
                throw;
            }
        }
        else { ++RowReuses; }
        ++model.RowReferences;
        return model;
    }

    internal void ReleaseRow(PropertyModel model)
    {
        if (--model.RowReferences == 0)
        {
            rowModels.Remove(model.RowObject!);
            ++RowReleases;
            model.ReleaseOwned();
        }
    }
}

public sealed partial class PropertyModel
{
    internal object? RowObject { get; set; }
    internal int RowReferences { get; set; }
    private bool pendingRelease;
    private ObservedRows? observedRows;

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
            name.All(c => char.IsAsciiLetterOrDigit(c) || c is '_' or '.') ? name : null;
    }

    internal static Type? ItemType(Type type) => App.BindingReflectionEnabled ? ListItemType(type) : null;

    internal static Type? ListItemType([DynamicallyAccessedMembers(DynamicallyAccessedMemberTypes.Interfaces)] Type type)
    {
        if (type == typeof(string))
        {
            return null;
        }
        foreach (var candidate in type.GetInterfaces().Prepend(type))
        {
            if (candidate.IsGenericType && (candidate.GetGenericTypeDefinition() == typeof(IReadOnlyList<>) ||
                candidate.GetGenericTypeDefinition() == typeof(IList<>)))
            {
                var item = candidate.GenericTypeArguments[0];
                return item.IsValueType ? null : item;
            }
        }
        return null;
    }

    /// <summary>Bind an observable list of entities. Mutate the source list on the UI thread.</summary>
    public void ObserveCollection<T>(IReadOnlyList<T> source, Func<T, string>? label = null) where T : class
    {
        ArgumentNullException.ThrowIfNull(source);
        if (source is not INotifyCollectionChanged)
        {
            throw new ArgumentException("Source must implement INotifyCollectionChanged.", nameof(source));
        }
        ObserveRows(source, typeof(T), label is null ? null : item => label((T)item));
    }

    private void ObserveRows(IEnumerable source, Type element, Func<object, string>? label)
    {
        EnableTextCollection();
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
        }
        catch
        {
            observedRows = null;
            rows.Dispose();
            throw;
        }
    }

    private sealed class ObservedRows(PropertyModel owner, IEnumerable source, Type element, Func<object, string>? label) : IDisposable
    {
        private readonly List<PropertyModel?> contexts = [];
        private GCHandle selection;
        private bool synchronizing;
        private bool resetRequired;
        internal IEnumerable Source => source;

        internal unsafe void Attach()
        {
            Reset();
            if (source is INotifyCollectionChanged events)
            {
                events.CollectionChanged += Changed;
            }
            if (source is IList { IsReadOnly: false, IsFixedSize: false })
            {
                selection = GCHandle.Alloc(this);
                SunfleckException.Check(Native.SetSelectionHandler(owner.Handle,
                    (nint)(delegate* unmanaged[Cdecl]<nint, void>)&SelectionChanged, GCHandle.ToIntPtr(selection)));
            }
        }

        private void Release(IEnumerable<PropertyModel?> rows)
        {
            foreach (var row in rows)
            {
                if (row is not null)
                {
                    owner.App.ReleaseRow(row);
                }
            }
        }

        public void Dispose()
        {
            if (source is INotifyCollectionChanged events)
            {
                events.CollectionChanged -= Changed;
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
            if (contexts.Count != 0 && element != typeof(string) && label is null)
            {
                Reconcile();
            }
            else { Splice(0, checked((int)owner.ItemCount), source); }
            resetRequired = false;
        }

        // Match duplicate occurrences by object identity, publishing one native
        // permutation. A Reset from sorting must not clear a surviving selection.
        private void Reconcile()
        {
            // Reverse insertion builds a FIFO occurrence chain without a queue allocation per row.
            var previous = new Dictionary<object, int>(contexts.Count, ReferenceEqualityComparer.Instance);
            var following = new int[contexts.Count];
            for (int i = contexts.Count - 1; i >= 0; --i)
            {
                var item = contexts[i]!.RowObject!;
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
                    if (item is null || !element.IsInstanceOfType(item)) { throw new ArgumentException("Invalid row."); }
                    var row = owner.App.AcquireRow(item);
                    next.Add(row);
                    int old = previous.GetValueOrDefault(item, -1);
                    if (old >= 0) { previous[item] = following[old]; }
                    entries.Add(new Native.CollectionEntry
                    {
                        Previous = old < 0 ? uint.MaxValue : (uint)old,
                        Label = empty, Model = row.Handle
                    });
                }
                contexts.EnsureCapacity(next.Count);
                owner.App.CheckBindingResult(Native.ReconcileRows(owner.Handle, entries.ToArray(), (uint)entries.Count));
                ++owner.App.Reconciliations;
                Release(contexts);
                contexts.Clear();
                contexts.AddRange(next);
                next.Clear();
            }
            finally
            {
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
                    if (item is null || !element.IsInstanceOfType(item))
                    {
                        throw new ArgumentException($"Expected a non-null {element.FullName} row.");
                    }
                    labels.Add(label?.Invoke(item) ?? (item as string ?? ""));
                    inserted.Add(element == typeof(string) ? null : owner.App.AcquireRow(item));
                }
                contexts.EnsureCapacity(contexts.Count - previous.Count + inserted.Count);
                owner.WriteItems((uint)index, (uint)removed, labels, inserted.Select(m => m?.Handle ?? 0).ToArray());
                contexts.RemoveRange(index, previous.Count);
                contexts.InsertRange(index, inserted);
                inserted.Clear();
                Release(previous);
            }
            finally
            {
                Release(inserted);
                owner.EndUpdate();
            }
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
                            var range = contexts.GetRange(from, moved.Count);
                            owner.BeginUpdate();
                            try
                            {
                                owner.App.CheckBindingResult(Native.CollectionMove(owner.Handle, (uint)from, (uint)moved.Count, (uint)to));
                                contexts.RemoveRange(from, moved.Count);
                                contexts.InsertRange(to, range);
                            }
                            finally
                            {
                                owner.EndUpdate();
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
            var items = new List<object>();
            for (uint i = 0, count = owner.ItemCount; i < count; ++i)
            {
                var value = element == typeof(string) ? owner.GetItem(i).Text : owner.GetItemModel(i)?.RowObject;
                if (value is null || !element.IsInstanceOfType(value))
                {
                    throw new InvalidOperationException($"SelectedItems requires rows of type {element.FullName}.");
                }
                items.Add(value);
            }
            synchronizing = true;
            try
            {
                var previous = contexts.ToArray();
                contexts.Clear();
                foreach (var item in items)
                {
                    contexts.Add(element == typeof(string) ? null : owner.App.AcquireRow(item));
                }
                Release(previous);
                int first = 0;
                while (first < items.Count && first < selected.Count && ReferenceEquals(items[first], selected[first]))
                {
                    ++first;
                }
                for (int i = selected.Count - 1; i >= first; --i)
                {
                    selected.RemoveAt(i);
                }
                for (int i = first; i < items.Count; ++i)
                {
                    selected.Add(items[i]);
                }
            }
            finally
            {
                synchronizing = false;
            }
        }
    }
}
