namespace Sunfleck;

/// <summary>A typed Fleck property. Binding metadata is available without constructing an element.</summary>
public sealed record ElementProperty<T>(string Name, PropertyTarget? Target = null,
    PropertyBindingMode Mode = PropertyBindingMode.OneWay)
{
    public bool IsBindable => Target is not null;
}

/// <summary>Base for typed elements. Existing Node handles remain supported.</summary>
public abstract partial class FrameworkElement
{
    private readonly Node? node;
    protected FrameworkElement() { }
    protected FrameworkElement(Node node) { this.node = node; }

    public Length Height { get => Node.Height; set => Node.Height = value; }
    public Length Width { get => Node.Width; set => Node.Width = value; }
    public Length MinWidth { get => Node.MinWidth; set => Node.MinWidth = value; }
    public Length MaxWidth { get => Node.MaxWidth; set => Node.MaxWidth = value; }
    public Length MinHeight { get => Node.MinHeight; set => Node.MinHeight = value; }
    public Length MaxHeight { get => Node.MaxHeight; set => Node.MaxHeight = value; }
    public Thickness Margin { get => Node.Margin; set => Node.Margin = value; }
    public string HorizontalAlignment { get => Node.HorizontalAlignment; set => Node.HorizontalAlignment = value; }
    public string VerticalAlignment { get => Node.VerticalAlignment; set => Node.VerticalAlignment = value; }

    public T GetValue<T>(ElementProperty<T> property)
    {
        if (property.Target is >= PropertyTarget.FontFamily and <= PropertyTarget.FlowDirection) {
            var raw = Node.GetProperty(property.Target.Value);
            return typeof(T).IsEnum ? (T)Enum.ToObject(typeof(T), raw!) : (T)raw!;
        }
        if (property.Target is PropertyTarget.CornerMode or PropertyTarget.ChildCornerMode)
        {
            return (T)(object)(CornerMode)(long)Node.GetProperty(property.Target.Value)!;
        }
        if (property.Target == PropertyTarget.Visibility) { return (T)(object)(Visibility)(long)Node.GetProperty(PropertyTarget.Visibility)!; }
        if (property.Target is PropertyTarget.IsFocusScope or PropertyTarget.IsTabStop or PropertyTarget.IsHitTestVisible or PropertyTarget.ClipToBounds or PropertyTarget.Opacity or PropertyTarget.RenderTransform or PropertyTarget.RenderTransformOrigin or PropertyTarget.LayoutTransform) { return (T)Node.GetProperty(property.Target.Value)!; }
        if (property.Target is >= PropertyTarget.Background and <= PropertyTarget.CornerRadius) { return (T)Node.GetProperty(property.Target.Value)!; }
        if (property.Target is PropertyTarget.Spacing or PropertyTarget.Padding) { return (T)Node.GetProperty(property.Target.Value)!; }
        if (property.Target is PropertyTarget.Minimum or PropertyTarget.Maximum or PropertyTarget.SmallChange)
        {
            var number = Node.GetProperty(property.Target.Value);
            return typeof(T) == typeof(double) ? (T)number! : (T)(object)Convert.ToInt32(number);
        }
        if (property.Target is PropertyTarget.TabIndex or PropertyTarget.Weight or PropertyTarget.MaxLength) { return (T)(object)checked((int)(long)Node.GetProperty(property.Target.Value)!); }
        if (property.Target is >= PropertyTarget.Width and <= PropertyTarget.VerticalAlignment) { return (T)Node.GetLayoutValue(property.Target.Value); }
        if (property.Target == PropertyTarget.ExpandDirection)
        {
            return (T)(object)(ExpandDirection)(long)Node.GetProperty(PropertyTarget.ExpandDirection)!;
        }
        if (property.Target == PropertyTarget.Severity)
        {
            return (T)(object)(InfoSeverity)(long)Node.GetProperty(PropertyTarget.Severity)!;
        }
        object? value = property.Target switch {
            >= PropertyTarget.OverlayOpacity and <= PropertyTarget.Data => Node.GetProperty(property.Target.Value),
            PropertyTarget.CommandParameter or PropertyTarget.SelectedItem or PropertyTarget.ItemsSource or PropertyTarget.SelectedItems => Node.GetProperty(property.Target.Value),
            PropertyTarget.Source or PropertyTarget.Icon or PropertyTarget.Appearance or PropertyTarget.AccessibleName or
                PropertyTarget.ToolTip or PropertyTarget.Overflow or PropertyTarget.IsEqualWidth or PropertyTarget.IsThreeState => Node.GetProperty(property.Target.Value),
            PropertyTarget.Header => Node.GetProperty(PropertyTarget.Header),
            PropertyTarget.IsReadOnly or PropertyTarget.AcceptsReturn or PropertyTarget.PlaceholderText or PropertyTarget.IsClearButtonEnabled => Node.GetProperty(property.Target.Value),
            PropertyTarget.IsExpanded => Node.GetProperty(PropertyTarget.IsExpanded),
            PropertyTarget.DataContext => Node.DataContext,
            PropertyTarget.Text or PropertyTarget.Content => Node.Text,
            PropertyTarget.Height => Node.Height,
            PropertyTarget.IsEnabled => Node.IsEnabled,
            PropertyTarget.Value when typeof(T) == typeof(bool?) => Node.Value switch { 0 => false, 1 => true, _ => null },
            PropertyTarget.Value when typeof(T) == typeof(double) => Node.GetProperty(PropertyTarget.Value),
            PropertyTarget.Value => typeof(T) == typeof(bool) ? (object)(Node.Value == 1) : checked((int)Node.Value),
            _ => throw new NotSupportedException($"{property.Name} has no native value getter.")
        };
        return (T)value!;
    }
    public void SetValue<T>(ElementProperty<T> property, T value)
    {
        if (property.Target is >= PropertyTarget.Background and <= PropertyTarget.IsFocusScope) { Node.SetProperty(property.Target.Value, value); return; }
        if (property.Target is >= PropertyTarget.Spacing and <= PropertyTarget.Weight) { Node.SetProperty(property.Target.Value, value); return; }
        if (property.Target is >= PropertyTarget.Width and <= PropertyTarget.VerticalAlignment) { Node.SetLayoutValue(property.Target.Value, value!); return; }
        switch (property.Target) {
            case >= PropertyTarget.OverlayOpacity and <= PropertyTarget.Data:
            case PropertyTarget.Minimum:
            case PropertyTarget.Maximum:
            case PropertyTarget.SmallChange:
            case PropertyTarget.CornerMode:
            case PropertyTarget.ChildCornerMode:
            case PropertyTarget.CommandParameter:
            case PropertyTarget.SelectedItem:
            case PropertyTarget.SelectedItems:
            case PropertyTarget.ItemsSource:
            case PropertyTarget.Source:
            case PropertyTarget.Icon:
            case PropertyTarget.Appearance:
            case PropertyTarget.AccessibleName:
            case PropertyTarget.ToolTip:
            case PropertyTarget.Overflow:
            case PropertyTarget.IsEqualWidth:
            case PropertyTarget.IsThreeState:
            case PropertyTarget.Header:
            case PropertyTarget.IsReadOnly:
            case PropertyTarget.MaxLength:
            case PropertyTarget.AcceptsReturn:
            case PropertyTarget.PlaceholderText:
            case PropertyTarget.IsClearButtonEnabled:
            case PropertyTarget.IsExpanded:
            case PropertyTarget.ExpandDirection:
                Node.SetProperty(property.Target.Value, value);
                break;
            case PropertyTarget.DataContext: Node.DataContext = (PropertyModel?)(object?)value; break;
            case PropertyTarget.Text: case PropertyTarget.Content: Node.Text = (string)(object)value!; break;
            case PropertyTarget.Height: Node.SetProperty(PropertyTarget.Height,value); break;
            case PropertyTarget.IsEnabled: Node.IsEnabled = (bool)(object)value!; break;
            case PropertyTarget.Value when typeof(T) == typeof(double):
                Node.SetProperty(PropertyTarget.Value, value);
                break;
            case PropertyTarget.Value:
                Node.Value = value is null && typeof(T) == typeof(bool?) ? 2u : checked(Convert.ToUInt32(value));
                break;
            case PropertyTarget.Command: Node.BindCommand((Command?)(object?)value); break;
            default: throw new NotSupportedException($"{property.Name} is a Fleck declaration attribute, not a mutable native property.");
        }
    }
    public void Bind<T>(ElementProperty<T> property, PropertyModel model, string path,
        PropertyBindingMode mode = PropertyBindingMode.Default)
    {
        if (property.Target is not { } target) { throw new ArgumentException("This attribute cannot be bound.", nameof(property)); }
        model.Bind(Node, target, path, mode == PropertyBindingMode.Default ? property.Mode : mode);
    }
}
