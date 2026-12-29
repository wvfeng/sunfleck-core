using System.Collections;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Sunfleck;

internal static partial class Native
{
    [DllImport(Library, EntryPoint = "ui_node_set_currency_sync", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetCurrencySync(nint node, int enabled);

    [DllImport(Library, EntryPoint = "ui_node_get_currency_sync", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetCurrencySync(nint node, out int enabled);

    [DllImport(Library, EntryPoint = "ui_collection_set_current_handlers", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetCurrentHandlers(nint model, nint changing, nint changed, nint context);

    [DllImport(Library, EntryPoint = "ui_collection_move_current_to_position", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result MoveCurrentToPosition(nint model, long position, out int onItem);

    [DllImport(Library, EntryPoint = "ui_collection_adjust_position", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result AdjustCurrentPosition(long current, uint count, uint length, long match, out long position);

    [StructLayout(LayoutKind.Sequential)]
    internal struct CollectionCurrent
    {
        internal long Position;
        internal ulong Identity;
        internal nint Row;
        internal nint Label;
        internal int BeforeFirst;
        internal int AfterLast;
    }

    [DllImport(Library, EntryPoint = "ui_collection_get_current", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result GetCurrent(nint model, out CollectionCurrent current);

    [DllImport(Library, EntryPoint = "ui_collection_move_current_to_identity", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result MoveCurrentToIdentity(nint model, ulong identity, out int onItem);

    [DllImport(Library, EntryPoint = "ui_collection_move_current_to_first", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result MoveCurrentToFirst(nint model, out int onItem);

    [DllImport(Library, EntryPoint = "ui_collection_move_current_to_last", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result MoveCurrentToLast(nint model, out int onItem);

    [DllImport(Library, EntryPoint = "ui_collection_move_current_to_next", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result MoveCurrentToNext(nint model, out int onItem);

    [DllImport(Library, EntryPoint = "ui_collection_move_current_to_previous", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result MoveCurrentToPrevious(nint model, out int onItem);
}

public sealed partial class PropertyModel
{
    private Native.CollectionCurrent ReadCurrent()
    {
        SunfleckException.Check(Native.GetCurrent(Handle, out var current));
        return current;
    }

    public long CurrentPosition => ReadCurrent().Position;
    public ulong CurrentIdentity => ReadCurrent().Identity;
    public bool IsCurrentBeforeFirst => ReadCurrent().BeforeFirst != 0;
    public bool IsCurrentAfterLast => ReadCurrent().AfterLast != 0;
    public PropertyModel? CurrentItemModel
    {
        get
        {
            var row = ReadCurrent().Row;
            return row == 0 ? null : App.ResolveComponentModel(row);
        }
    }

    private bool Moved(Result status, int onItem)
    {
        App.CheckBindingResult(status);
        return onItem != 0;
    }

    public bool MoveCurrentToPosition(long position) => Moved(Native.MoveCurrentToPosition(Handle, position, out var item), item);
    public bool MoveCurrentToIdentity(ulong identity) => Moved(Native.MoveCurrentToIdentity(Handle, identity, out var item), item);
    public bool MoveCurrentToFirst() => Moved(Native.MoveCurrentToFirst(Handle, out var item), item);
    public bool MoveCurrentToLast() => Moved(Native.MoveCurrentToLast(Handle, out var item), item);
    public bool MoveCurrentToNext() => Moved(Native.MoveCurrentToNext(Handle, out var item), item);
    public bool MoveCurrentToPrevious() => Moved(Native.MoveCurrentToPrevious(Handle, out var item), item);
}

public sealed partial class Node
{
    /// <summary>Keep the selected row synchronized with the collection view's current item.</summary>
    public bool IsSynchronizedWithCurrentItem
    {
        get
        {
            SunfleckException.Check(Native.GetCurrencySync(Handle, out var enabled));
            return enabled != 0;
        }
        set => App.CheckBindingResult(Native.SetCurrencySync(Handle, value ? 1 : 0));
    }
}

/// <summary>A requested move may be cancelled. Changes forced by the collection cannot be cancelled.</summary>
public sealed class CurrentChangingEventArgs(bool isCancelable = true) : EventArgs
{
    public bool IsCancelable { get; } = isCancelable;
    public bool Cancel
    {
        get;
        set
        {
            if (value && !IsCancelable) { throw new InvalidOperationException("The collection has already changed."); }
            field = value;
        }
    }
}

internal interface ICurrentItemSource
{
    CollectionCurrency Currency { get; }
    Type ElementType { get; }
}

// Explicit views own their currency. Ordinary lists share a default cursor
// across all adapters in the same app, without subscribing the app to the list.
public sealed partial class App
{
    private readonly ConditionalWeakTable<IList, CollectionCurrency> defaultCurrency = new();

    internal CollectionCurrency GetCurrency(IList list)
        => defaultCurrency.GetValue(list, static rows => new CollectionCurrency(rows, rows.Count, index => rows[index]));

    internal void ReleaseCurrency(IList list, CollectionCurrency currency)
    {
        if (!currency.Observed) { defaultCurrency.Remove(list); }
    }
}

internal sealed class CollectionCurrency(object sender, int count, Func<int, object?> at)
{
    private int size = count;
    private bool changing;
    internal object? Item { get; private set; } = count == 0 ? null : at(0);
    internal int Position { get; private set; } = count == 0 ? -1 : 0;
    internal bool BeforeFirst => size == 0 || Position < 0;
    internal bool AfterLast => size == 0 || Position >= size;
    internal int SelectedIndex => BeforeFirst || AfterLast ? -1 : Position;

    internal event EventHandler<CurrentChangingEventArgs>? CurrentChanging;
    internal event EventHandler? CurrentChanged;
    internal event Action? Updated;
    internal bool Observed => Updated is not null;
    internal event Action<string>? PropertyChanged;

    internal bool MoveTo(object? item)
    {
        if (SelectedIndex >= 0 && Same(Item, item)) { return true; }
        int equal = -1;
        for (int i = 0; i < size; ++i)
        {
            var candidate = at(i);
            if (Same(candidate, item)) { return MoveToPosition(i); }
            if (equal < 0 && Equals(candidate, item)) { equal = i; }
        }
        return MoveToPosition(equal);
    }

    internal bool MoveToPosition(int position)
    {
        if (position < -1 || position > size) { throw new ArgumentOutOfRangeException(nameof(position)); }
        if (changing) { return false; }
        if (position != Position)
        {
            var item = position < 0 || position >= size ? null : at(position);
            if (!Change(size, position, item, true, null)) { return false; }
        }
        return SelectedIndex >= 0;
    }

    internal void ApplyNativeEdit(int length, int position)
    {
        Change(length, position, position < 0 || position >= length ? null : at(position), false, null);
    }

    // Preserve the actual item across filtering, sorting and insertions, even
    // for reference types whose Equals considers distinct instances equal.
    internal void Refresh(int length, Func<int, object?>? next = null, Action? publish = null)
    {
        next ??= at;
        var match = -1;
        if (length != 0 && SelectedIndex >= 0)
        {
            // The old projection still exists until publish. Match duplicate
            // occurrences in the same order as the row reconciliation code.
            int occurrence = 0;
            if (publish is not null)
            {
                for (int i = 0; i < Position; ++i)
                {
                    if (Same(Item, at(i))) { ++occurrence; }
                }
            }
            if (occurrence != 0 || Position >= length || !Same(Item, next(Position)))
            {
                for (int i = 0; i < length; ++i)
                {
                    if (!Same(Item, next(i))) { continue; }
                    match = i;
                    if (occurrence-- == 0) { break; }
                }
            }
            else { match = Position; }
        }
        SunfleckException.Check(Native.AdjustCurrentPosition(Position, (uint)size, (uint)length, match, out var resolved));
        var position = checked((int)resolved);
        var item = position < 0 || position >= length ? null : next(position);
        Change(length, position, item, false, publish);
    }

    private bool Change(int length, int position, object? item, bool cancelable, Action? publish)
    {
        var oldPosition = Position;
        var oldBefore = BeforeFirst;
        var oldAfter = AfterLast;
        var itemChanged = !Same(item, Item) || (SelectedIndex >= 0) != (position >= 0 && position < length);
        var changed = itemChanged || oldPosition != position || (size == 0) != (length == 0);
        if (changing) { throw new InvalidOperationException("The current item is already changing."); }
        changing = true;
        try
        {
            if (changed && CurrentChanging is not null)
            {
                var args = new CurrentChangingEventArgs(cancelable);
                CurrentChanging(sender, args);
                if (args.Cancel) { return false; }
            }
            size = length;
            Position = position;
            Item = item;
            publish?.Invoke();
            if (changed)
            {
                // Each projection processes its own collection edit. Forwarding
                // an index before a peer has seen the edit selects the old row.
                if (cancelable) { Updated?.Invoke(); }
                CurrentChanged?.Invoke(sender, EventArgs.Empty);
                if (itemChanged) { PropertyChanged?.Invoke("CurrentItem"); }
                if (oldPosition != Position) { PropertyChanged?.Invoke("CurrentPosition"); }
                if (oldBefore != BeforeFirst) { PropertyChanged?.Invoke("IsCurrentBeforeFirst"); }
                if (oldAfter != AfterLast) { PropertyChanged?.Invoke("IsCurrentAfterLast"); }
            }
            return true;
        }
        finally { changing = false; }
    }

    private static bool Same(object? left, object? right)
    {
        if (ReferenceEquals(left, right)) { return true; }
        if (left is null || !left.GetType().IsValueType || !Equals(left, right)) { return false; }
        return (left, right) switch
        {
            (DateTimeOffset a, DateTimeOffset b) => a.Offset == b.Offset,
            (DateTime a, DateTime b) => a.Kind == b.Kind,
            (decimal a, decimal b) => a.Scale == b.Scale,
            _ => true
        };
    }
}
