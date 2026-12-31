using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
using Sunfleck;

internal static class NativeControlChecks
{
    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        var target = app.CreateNode(NodeKind.Canvas);
        app.SetRoot(target);
        app.OpenWindow();
        if (NativeControlHost.GetBackend(app) != NativeControlBackend.None)
        {
            throw new InvalidOperationException("A headless app exposed a native control backend.");
        }
        Expect(Result.Unsupported, () => NativeControlHost.Attach(target, 1));
        Expect(Result.Unsupported, () => NativeControlHost.Detach(target));
        Expect(Result.Unsupported, () => NativeControlHost.GetHandle(target));
        app.Poll();
    }

    private static void Expect(Result expected, Action operation)
    {
        try
        {
            operation();
            throw new InvalidOperationException($"Expected a native control error of {expected}.");
        }
        catch (SunfleckException error) when (error.Result == expected) { }
    }

    public static void Desktop()
    {
        if (!OperatingSystem.IsWindows())
        {
            throw new PlatformNotSupportedException("The native EDIT test requires a Windows desktop.");
        }
        using var app = new App(Renderer.Software);
        app.SetWindowOptions("Sunfleck native control test", 480, 240);
        var root = app.CreateNode(NodeKind.Canvas);
        var clip = app.CreateNode(NodeKind.Canvas);
        clip.SetCanvasPosition(12, 12);
        clip.Width = 116;
        clip.Height = 56;
        clip.SetProperty(PropertyTarget.ClipToBounds, true);
        var target = app.CreateNode(NodeKind.Border);
        target.SetCanvasPosition(6, 6);
        target.Width = 160;
        target.Height = 32;
        clip.Append(target);
        root.Append(clip);
        app.SetRoot(root);
        app.OpenWindow();
        var window = app.CurrentWindow;
        window.Activate();
        app.Poll();
        if (NativeControlHost.GetBackend(app) != NativeControlBackend.Win32Child ||
            NativeControlHost.GetHandle(target) != 0)
        {
            throw new InvalidOperationException("Expected an empty Win32 child host.");
        }

        const uint child = 0x40000000, tabStop = 0x00010000, autoHScroll = 0x0080;
        var edit = CreateWindowExW(0, "EDIT", "", child | tabStop | autoHScroll,
            0, 0, 1, 1, window.NativeWindowHandle, 0, GetModuleHandleW(null), 0);
        if (edit == 0) { throw new Win32Exception(Marshal.GetLastPInvokeError()); }
        NativeControlHost.Attach(target, edit);
        Expect(Result.InvalidState, () => NativeControlHost.Attach(target, edit));
        app.Poll();
        if (NativeControlHost.GetHandle(target) != edit || !IsWindowVisible(edit) || !HasClip(edit))
        {
            throw new InvalidOperationException("The attached EDIT was not visible and clipped by its ancestor.");
        }
        target.Focus();
        app.Poll();
        if (!target.HasFocus || GetFocus() != edit)
        {
            throw new InvalidOperationException("Framework and Win32 focus disagree on the EDIT.");
        }
        const uint wmChar = 0x0102;
        const string input = "Sun光";
        foreach (var character in input)
        {
            SendMessageW(edit, wmChar, (nuint)character, 1);
        }
        var text = new StringBuilder(32);
        if (GetWindowTextW(edit, text, text.Capacity) != input.Length || text.ToString() != input)
        {
            throw new InvalidOperationException("The hosted EDIT did not receive Unicode input.");
        }

        NativeControlHost.Detach(target);
        NativeControlHost.Detach(target);
        app.Poll();
        if (NativeControlHost.GetHandle(target) != 0 || !IsWindow(edit) || IsWindowVisible(edit) || HasClip(edit))
        {
            throw new InvalidOperationException("Detaching a borrowed EDIT should leave it alive, hidden and unclipped.");
        }
        NativeControlHost.Attach(target, edit, NativeControlOwnership.Owned);
        app.Poll();
        if (!IsWindowVisible(edit) || NativeControlHost.GetHandle(target) != edit)
        {
            throw new InvalidOperationException("Reattaching the EDIT with ownership failed.");
        }
        target.Detach();
        app.Poll();
        if (IsWindow(edit) || NativeControlHost.GetHandle(target) != 0)
        {
            throw new InvalidOperationException("Removing the target did not destroy the owned EDIT.");
        }
        Console.WriteLine("Installed C# Win32 native control host passed.");
    }

    private static bool HasClip(nint window)
    {
        var region = CreateRectRgn(0, 0, 0, 0);
        if (region == 0) { throw new Win32Exception(Marshal.GetLastPInvokeError()); }
        try { return GetWindowRgn(window, region) != 0; }
        finally { DeleteObject(region); }
    }

    [DllImport("kernel32.dll", ExactSpelling = true, CharSet = CharSet.Unicode)]
    private static extern nint GetModuleHandleW(string? moduleName);
    [DllImport("user32.dll", ExactSpelling = true, CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern nint CreateWindowExW(uint exStyle, string className, string name, uint style,
        int x, int y, int width, int height, nint parent, nint menu, nint instance, nint parameter);
    [DllImport("user32.dll")]
    private static extern bool IsWindow(nint window);
    [DllImport("user32.dll")]
    private static extern bool IsWindowVisible(nint window);
    [DllImport("user32.dll")]
    private static extern nint GetFocus();
    [DllImport("user32.dll", ExactSpelling = true)]
    private static extern nint SendMessageW(nint window, uint message, nuint wParam, nint lParam);
    [DllImport("user32.dll", ExactSpelling = true, CharSet = CharSet.Unicode)]
    private static extern int GetWindowTextW(nint window, StringBuilder text, int capacity);
    [DllImport("user32.dll")]
    private static extern int GetWindowRgn(nint window, nint region);
    [DllImport("gdi32.dll", SetLastError = true)]
    private static extern nint CreateRectRgn(int left, int top, int right, int bottom);
    [DllImport("gdi32.dll")]
    private static extern bool DeleteObject(nint handle);
}
