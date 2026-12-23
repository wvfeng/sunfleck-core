using System.ComponentModel;
using System.Runtime.InteropServices;

namespace Sunfleck;

internal static partial class Native
{
    [DllImport(Library, EntryPoint = "ui_model_set_validation_error", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetValidationError(nint model,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string path, [MarshalAs(UnmanagedType.LPUTF8Str)] string message);
}

public sealed partial class PropertyModel
{
    private INotifyDataErrorInfo? validation;

    private void AttachValidation(INotifyDataErrorInfo? source)
    {
        if (source is null) { return; }
        validation = source;
        source.ErrorsChanged += ErrorsChanged;
        if (source.HasErrors) { UpdateErrors(null); }
    }

    private void DetachValidation()
    {
        if (validation is not null)
        {
            validation.ErrorsChanged -= ErrorsChanged;
            validation = null;
        }
    }

    private void ErrorsChanged(object? sender, DataErrorsChangedEventArgs args)
    {
        if (App.IsUiThread) { UpdateErrors(args.PropertyName); }
        else
        {
            try { App.Post(() => UpdateErrors(args.PropertyName)); }
            catch (ObjectDisposedException) { }
            catch (OperationCanceledException) { }
        }
    }

    private void UpdateErrors(string? path)
    {
        if (validation is null || pendingRelease || handle == 0) { return; }
        if (string.IsNullOrEmpty(path))
        {
            foreach (var property in entries.Keys) { UpdateErrors(property); }
            return;
        }
        if (!entries.ContainsKey(path)) { return; }
        var errors = validation.GetErrors(path)?.Cast<object?>() ?? [];
        SunfleckException.Check(Native.SetValidationError(Handle, path, Sunfleck.App.Utf8(string.Join(Environment.NewLine, errors))));
    }
}
