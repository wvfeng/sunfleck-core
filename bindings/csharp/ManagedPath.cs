using System.Collections;
using System.Collections.Specialized;
using System.ComponentModel;
using System.Globalization;
using System.Reflection;

namespace Sunfleck;

public sealed partial class PropertyModel
{
    // Model-valued links are traversed natively. Only materialize a CLR path
    // when crossing a scalar projection, an indexer or a dynamic property.
    private bool ResolvePath(string path)
    {
        if (entries.ContainsKey(path)) { return true; }
        if (path == ".")
        {
            AddCore(path, typeof(object), () => (RowObject ?? sourceInstance)!, null);
            return true;
        }
        var split = path.IndexOfAny(['.', '[']);
        var first = split < 0 ? path : path[..split];
        entries.TryGetValue(first, out var entry);
        if (entry is not null && (split < 0 || (path[split] == '.' &&
            SourceKind(entry.SourceType, ItemType(entry.SourceType)) == Native.ValueKind.Model &&
            !App.BindingTextConverters.ContainsKey(entry.SourceType) && !App.CompiledScalars.Contains(entry.SourceType))))
        {
            return false;
        }
        if (entry is null && sourceInstance is not IDictionary<string, object?> && !path.StartsWith('['))
        {
            return false;
        }
        if (!App.BindingReflectionEnabled) { return false; }
        var member = new ManagedPath(this, path, entry, entry is null ? path : path[split..]);
        try
        {
            if (!member.Describe(out var type, out var writable)) { return false; }
            AddCore(path, type, member.Read, writable ? member.Write : null);
            entries[path].Path = member;
            return true;
        }
        catch
        {
            member.Dispose();
            throw;
        }
    }

    private sealed class ManagedPath(PropertyModel owner, string path, Entry? prefix, string tail) : IDisposable
    {
        private readonly string[] parts = Split(tail);
        private static string[] Split(string path)
        {
            var result = new List<string>();
            for (int i = 0; i < path.Length;)
            {
                if (path[i] == '.') { ++i; continue; }
                int end = path[i] == '[' ? path.IndexOf(']', i) + 1 : path.IndexOfAny(['.', '['], i);
                if (end < 0) { end = path.Length; }
                if (end <= i) { throw new ArgumentException("Unclosed path index."); }
                result.Add(path[i..end]);
                i = end;
            }
            return result.ToArray();
        }
        private readonly List<Action> detach = [];
        private Action<object>? writer;
        private object? receiver;
        internal bool Unavailable { get; private set; }
        internal ulong Revision { get; private set; }

        private static PropertyInfo? Property(Type type, string name)
        {
            if (!App.BindingReflectionEnabled) { return null; }
            return BindableProperties(type).FirstOrDefault(p => p.Name == name);
        }

        internal bool Describe(out Type type, out bool writable)
        {
            type = prefix?.SourceType ?? owner.sourceInstance?.GetType() ?? typeof(object);
            writable = true;
            foreach (var part in parts)
            {
                type = Nullable.GetUnderlyingType(type) ?? type;
                if (type == typeof(object) || typeof(IDictionary<string, object?>).IsAssignableFrom(type))
                {
                    type = typeof(object);
                    return true;
                }
                if (part[0] == '[')
                {
                    if (!typeof(IList).IsAssignableFrom(type) && !typeof(IDictionary).IsAssignableFrom(type) &&
                        !typeof(IEnumerable).IsAssignableFrom(type)) { return false; }
                    var item = ItemType(type);
                    type = item?.IsGenericType == true && item.GetGenericTypeDefinition() == typeof(KeyValuePair<,>)
                        ? item.GetGenericArguments()[1] : item ?? typeof(object);
                    writable = true;
                }
                else
                {
                    if (Property(type, part) is not { } property) { return false; }
                    writable = !type.IsValueType && IsWritable(property);
                    type = property.PropertyType;
                }
            }
            return parts.Length != 0;
        }

        private void Invalidate()
        {
            if (!owner.App.IsUiThread) { owner.App.Post(Invalidate); }
            else if (owner.handle != 0 && !owner.pendingRelease) { owner.NotifyPropertyChanged(path); }
        }

        private void Observe(object target, string name)
        {
            if (target is INotifyCollectionChanged collection && name == "Item[]")
            {
                NotifyCollectionChangedEventHandler changed = (_, _) => Invalidate();
                collection.CollectionChanged += changed;
                detach.Add(() => collection.CollectionChanged -= changed);
            }
            else if (target is IBindingList list && list.SupportsChangeNotification && name == "Item[]")
            {
                ListChangedEventHandler changed = (_, _) => Invalidate();
                list.ListChanged += changed;
                detach.Add(() => list.ListChanged -= changed);
            }
            else if (target is INotifyPropertyChanged observable && !ReferenceEquals(target, owner.sourceInstance))
            {
                PropertyChangedEventHandler changed = (_, e) =>
                {
                    if (string.IsNullOrEmpty(e.PropertyName) || e.PropertyName == name) { Invalidate(); }
                };
                observable.PropertyChanged += changed;
                detach.Add(() => observable.PropertyChanged -= changed);
            }
        }

        internal object Read()
        {
            Dispose();
            Unavailable = false;
            object? current = prefix is null ? owner.sourceInstance : prefix.Read();
            object? last = null;
            foreach (var part in parts)
            {
                if (current is not { } target) { Unavailable = true; break; }
                last = target;
                writer = null;
                var index = part[0] == '[';
                var name = index ? part[1..^1] : part;
                Observe(target, index ? "Item[]" : name);
                if (target is IDictionary<string, object?> dynamicObject)
                {
                    if (!dynamicObject.TryGetValue(name, out current)) { Unavailable = true; break; }
                    if (!dynamicObject.IsReadOnly) { writer = value => dynamicObject[name] = value; }
                }
                else if (index && target is IList list && int.TryParse(name, NumberStyles.None, CultureInfo.InvariantCulture, out int number))
                {
                    if (number >= list.Count) { Unavailable = true; break; }
                    current = list[number];
                    if (!list.IsReadOnly) { writer = value => list[number] = value; }
                }
                else if (index && target is IDictionary dictionary)
                {
                    var item = ItemType(target.GetType());
                    var keyType = item?.IsGenericType == true ? item.GetGenericArguments()[0] : typeof(string);
                    var key = BindingValueConversion.Parse(name, keyType)!;
                    if (!dictionary.Contains(key)) { Unavailable = true; break; }
                    current = dictionary[key];
                    if (!dictionary.IsReadOnly) { writer = value => dictionary[key] = value; }
                }
                else if (!index && Property(target.GetType(), name) is { } property)
                {
                    current = property.GetValue(target);
                    if (!target.GetType().IsValueType && IsWritable(property)) { writer = value => property.SetValue(target, value); }
                }
                else { Unavailable = true; break; }
            }
            if (Unavailable) { last = null; }
            if (!ReferenceEquals(receiver, last)) { ++Revision; receiver = last; }
            return Unavailable ? null! : current!;
        }

        internal void Write(object value)
        {
            if (Unavailable || writer is null) { throw new InvalidOperationException($"Binding path '{path}' is read-only or unavailable."); }
            writer(value);
        }

        public void Dispose()
        {
            foreach (var release in detach) { release(); }
            detach.Clear();
            writer = null;
        }
    }
}
