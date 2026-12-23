using System.Runtime.InteropServices;
using System.Windows.Input;

namespace Sunfleck;

internal static partial class Native
{
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate uint CanExecute(nint context, nint parameter);

    [DllImport(Library, EntryPoint = "ui_command_set_can_execute", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetCanExecute(nint command, CanExecute query, nint context);

    [DllImport(Library, EntryPoint = "ui_command_notify_can_execute_changed", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result NotifyCanExecute(nint command);

    [DllImport(Library, EntryPoint = "ui_command_set_task_adapter", CallingConvention = CallingConvention.Cdecl)]
    internal static extern Result SetTaskAdapter(nint command, uint enabled);
}

public sealed partial class App
{
    internal Predicate<ICommand>? IsTaskCommand;
    internal Func<ICommand, object?, Task?>? ExecuteTask;
    internal Action<ICommand>? CancelTask;

    /// <summary>Register before loading pages. Task-based commands start on the UI thread
    /// and retain their own concurrency and cancellation policy.</summary>
    public void RegisterAsyncCommandAdapter<T>(Func<T, object?, Task> execute, Action<T> cancel) where T : class, ICommand
    {
        _ = Handle;
        ArgumentNullException.ThrowIfNull(execute);
        ArgumentNullException.ThrowIfNull(cancel);
        IsTaskCommand = command => command is T;
        ExecuteTask = (command, parameter) => command is T typed ? execute(typed, parameter) : null;
        CancelTask = command =>
        {
            if (command is T typed) { cancel(typed); }
        };
    }
}

public sealed partial class PropertyModel
{
    private static bool StandardCommand(Type type) => typeof(ICommand).IsAssignableFrom(type);

    // Keep one native handle per property. Getters can run inside a native notification
    // where destroying and recreating the command is illegal.
    private sealed class CommandAdapter : IDisposable
    {
        private readonly App app;
        private readonly Command native;
        private readonly Native.CanExecute query;
        private ICommand? current;
        private int generation;
        private int running;
        private bool detached;

        internal CommandAdapter(App app)
        {
            this.app = app;
            query = Query;
            native = app.CreateCommand(Execute);
            SunfleckException.Check(Native.SetCanExecute(native.Handle, query, 0));
        }

        internal nint Bind(ICommand? next)
        {
            if (!ReferenceEquals(current, next))
            {
                Unsubscribe();
                SunfleckException.Check(Native.SetTaskAdapter(native.Handle, next is not null && app.IsTaskCommand?.Invoke(next) == true ? 1u : 0u));
                current = next;
                if (next is not null) { next.CanExecuteChanged += Changed; }
                Refresh();
            }
            return native.Handle;
        }

        private void Unsubscribe()
        {
            var old = current;
            ++generation;
            current = null;
            if (old is null) { return; }
            old.CanExecuteChanged -= Changed;
            if (running != 0)
            {
                running = 0;
                try { app.CancelTask?.Invoke(old); }
                catch (Exception error) { app.CaptureBindingError(error); }
            }
        }

        private void Changed(object? sender, EventArgs args)
        {
            if (app.IsUiThread) { Refresh(); }
            else
            {
                try { app.Post(Refresh); }
                catch (ObjectDisposedException) { }
                catch (OperationCanceledException) { }
            }
        }

        private void Refresh()
        {
            if (!detached) { app.CheckBindingResult(Native.NotifyCanExecute(native.Handle)); }
        }

        private static object? Unwrap(object? value) => value is PropertyModel model ? model.RowObject ?? model : value;

        private uint Query(nint context, nint parameter)
        {
            app.EnterBindingCallback();
            try
            {
                var value = parameter == 0 ? null : ComponentValues.Decode(Marshal.PtrToStructure<Native.PropertyValue>(parameter), null, app);
                return current?.CanExecute(Unwrap(value)) == true ? 1u : 0u;
            }
            catch (Exception error)
            {
                app.CaptureBindingError(error);
                return 0;
            }
            finally { app.ExitBindingCallback(); }
        }

        private void Execute(Node node)
        {
            if (current is not { } command) { return; }
            var parameter = Unwrap(node.GetProperty(PropertyTarget.CommandParameter));
            var previous = SynchronizationContext.Current;
            try
            {
                SynchronizationContext.SetSynchronizationContext(new UiContext(app));
                int started = generation;
                if (app.ExecuteTask?.Invoke(command, parameter) is { } task)
                {
                    if (started == generation) { ++running; }
                    else if (!task.IsCompleted) { app.CancelTask?.Invoke(command); }
                    _ = Observe(started, task);
                }
                else { command.Execute(parameter); }
            }
            finally { SynchronizationContext.SetSynchronizationContext(previous); }
        }

        private async Task Observe(int started, Task task)
        {
            try { await task; }
            catch (OperationCanceledException) when (task.IsCanceled) { }
            catch (Exception error)
            {
                if (app.IsUiThread && generation == started) { app.CaptureBindingError(error); }
            }
            finally
            {
                if (app.IsUiThread && generation == started)
                {
                    --running;
                    Refresh();
                }
            }
        }

        public void Dispose()
        {
            detached = true;
            Unsubscribe();
            native.Dispose();
        }
    }

    private sealed class UiContext(App app) : SynchronizationContext
    {
        public override void Post(SendOrPostCallback callback, object? state)
        {
            _ = ResumeAsync(callback, state);
        }

        private async Task ResumeAsync(SendOrPostCallback callback, object? state)
        {
            // A continuation already queued when the window closes must still be
            // able to unwind cancellation and complete its Task.
            try
            {
                await app.Dispatch(() =>
                {
                    var previous = Current;
                    try
                    {
                        SetSynchronizationContext(this);
                        callback(state);
                    }
                    catch (Exception error) { app.CaptureBindingError(error); }
                    finally { SetSynchronizationContext(previous); }
                }, default, false).ConfigureAwait(false);
            }
            catch (OperationCanceledException) { base.Post(callback, state); }
            catch (ObjectDisposedException) { base.Post(callback, state); }
        }
    }
}
