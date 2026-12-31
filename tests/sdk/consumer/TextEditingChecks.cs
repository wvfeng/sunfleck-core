using Sunfleck;

internal static class TextEditingChecks
{
    private sealed class Entry
    {
        public string Title { get; set; } = "abcd";
        public int Limit => 4;
    }

    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        var entry = new Entry();
        using var model = app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1">
              <TextBox Id="editor" MaxLength="{Binding Limit}" IsReadOnly="true"
                       Text="{Binding Title, Mode=TwoWay, UpdateSourceTrigger=Explicit}"/>
            </Window>
            """, entry);
        var editor = app.FindFleckNode("editor");
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Resize(420, 200);
        host.Focus(true);
        app.Poll();
        editor.Focus();
        var state = host.ReadText() ?? throw new InvalidOperationException("No hosted editor.");
        if (!editor.IsReadOnly || !state.IsReadOnly || editor.MaxLength != 4 || state.MaxLength != 4 ||
            host.UpdateText(state.Session, state.Revision, "new", 3, 3) != Result.InvalidState)
        {
            throw new InvalidOperationException("Read-only state did not reach the native editor.");
        }
        editor.IsReadOnly = false;
        editor.TextSelection = new TextSelection(1, 3, true);
        editor.ReplaceSelection("🌱extra");
        if (editor.Text != "a🌱d" || entry.Title != "abcd" || editor.CaretIndex != 3 || !editor.CanUndo)
        {
            throw new InvalidOperationException("Paste did not preserve the suffix or explicit binding.");
        }
        editor.Undo();
        if (editor.TextSelection != new TextSelection(1, 3, true) || editor.Text != "abcd" || !editor.CanRedo)
        {
            throw new InvalidOperationException("The prior selection was not restored.");
        }
        editor.Redo();
        editor.UpdateSource(PropertyTarget.Text);
        if (entry.Title != "a🌱d" || !host.KeyDown('Z', KeyModifiers.Ctrl) ||
            !host.KeyDown('Z', KeyModifiers.Ctrl | KeyModifiers.Shift) || editor.Text != entry.Title)
        {
            throw new InvalidOperationException("History replay broke keyboard input or binding writeback.");
        }
        editor.MaxLength = 0;
        editor.ClearUndo();
        if (editor.CanUndo || editor.CanRedo || editor.MaxLength != 0)
        {
            throw new InvalidOperationException("Clearing the editor history failed.");
        }
    }
}
