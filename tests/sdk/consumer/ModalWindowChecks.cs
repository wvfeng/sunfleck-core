using Sunfleck;

internal static class ModalWindowChecks
{
    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        var owner = app.CurrentWindow;
        var button = app.CreateNode(NodeKind.Button);
        app.SetRoot(button);
        app.OpenWindow();
        new HostedSurface(app).Focus(true);
        app.Poll();
        button.Focus();
        var dialog = app.CreateWindow();
        dialog.Owner = owner;
        dialog.WithContext(current => current.SetRoot(current.CreateNode(NodeKind.Button)));
        ulong request = 0;
        dialog.SetClosingHandler((_, token) =>
        {
            request = token;
            return WindowCloseDecision.Defer;
        });
        dialog.BeginDialog();
        app.Poll();
        if (dialog.Owner != owner || button.HasFocus || dialog.DialogResult != null)
        {
            throw new InvalidOperationException("Modal ownership or isolation failed.");
        }
        dialog.EndDialog(true);
        dialog.CompleteClose(request, WindowCloseDecision.Cancel);
        app.Poll();
        if (dialog.DialogResult != null) { throw new InvalidOperationException("Cancelled close ended the dialog."); }
        dialog.EndDialog(false);
        dialog.CompleteClose(request, WindowCloseDecision.Allow);
        app.Poll();
        if (dialog.DialogResult != false || !button.HasFocus)
        {
            throw new InvalidOperationException("Modal close did not restore the owner.");
        }
        var next = app.CreateWindow();
        app.Post(() => next.EndDialog(true));
        if (!next.ShowDialog(owner) || next.DialogResult != true || !button.HasFocus)
        {
            throw new InvalidOperationException("Modal result mismatch.");
        }
    }
}
