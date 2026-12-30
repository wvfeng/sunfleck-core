using Sunfleck;

internal static class WindowStateChecks
{
    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        var window = app.CurrentWindow;
        if (window.GetNativeWindowHandle(out var none) != Result.Unsupported || none != 0)
        {
            throw new Exception("A headless session exposed a native window");
        }
        ExpectUnsupported(() => window.CreateHidden());
        ExpectUnsupported(() => window.Show());
        ExpectUnsupported(() => window.Activate());
        ExpectUnsupported(() => window.SetMinimumSize(200, 120));
        ExpectUnsupported(() => window.SetPosition(50, 50));
        ExpectUnsupported(() => window.SetClientSize(400, 260));
        ExpectUnsupported(() => window.SetDisplayState(WindowDisplayState.Maximized));
        ExpectUnsupported(() => window.SetStateHandler(null));
        ExpectUnsupported(() => _ = window.State);
        ExpectUnsupported(() => _ = window.NativeWindowHandle);
        if (OperatingSystem.IsWindows() && Environment.GetEnvironmentVariable("SUNFLECK_WINDOW_TEST_DESKTOP") == "1")
        {
            Desktop();
        }
    }

    private static void ExpectUnsupported(Action operation)
    {
        try
        {
            operation();
            throw new Exception("Missing unsupported native window error");
        }
        catch (SunfleckException error) when (error.Result == Result.Unsupported)
        {
            // The headless session is still usable through the hosted APIs.
        }
    }

    private static void Desktop()
    {
        using var app = new App(Renderer.Software);
        app.LoadFleck("<Window xmlns='urn:sunfleck:v1'><TextBox/></Window>");
        var window = app.CurrentWindow;
        var changes = WindowChange.None;
        var shown = 0;
        window.SetStateHandler((flags, state) =>
        {
            changes |= flags;
            if ((flags & WindowChange.FirstShown) != 0)
            {
                ++shown;
                if (!state.Visible || app.CurrentWindow != window)
                {
                    throw new Exception("Incorrect first-show snapshot");
                }
            }
        });
        window.SetMinimumSize(200, 120);
        window.CreateHidden();
        window.SetPosition(70, 60);
        window.SetClientSize(520, 340);
        if (window.NativeWindowHandle == 0 || window.State is not { Visible: false, ClientWidth: 520, ClientHeight: 340 })
        {
            throw new Exception("The hidden native window was not sized");
        }
        GC.Collect();
        window.Show();
        window.Activate();
        window.SetDisplayState(WindowDisplayState.Maximized);
        window.SetDisplayState(WindowDisplayState.Normal);
        app.Poll();
        window.RequestClose();
        const WindowChange required = WindowChange.Created | WindowChange.FirstShown | WindowChange.Resized |
            WindowChange.DisplayChanged | WindowChange.Closed;
        if (app.Poll() != Result.Exited || (changes & required) != required || shown != 1 ||
            window.GetNativeWindowHandle(out var closed) != Result.InvalidState || closed != 0)
        {
            throw new Exception("Native window notifications or handle lifetime failed");
        }
    }
}
