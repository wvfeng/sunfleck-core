using Sunfleck;

internal static class EditableChoiceChecks
{
    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        using var source = app.CreatePropertyModel();
        using var beta = app.CreatePropertyModel();
        source.EnableTextCollection();
        source.SpliceModels(0, 0, ("Alpha", null), ("Alpine", null), ("Beta", beta));
        var pick = new EditableChoice(app, source);
        var identity = source.GetItem(2).Identity;
        pick.Select(identity);
        app.SetRoot(pick.Root);
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Focus(true);
        app.Poll();
        pick.Editor.Focus();
        app.Poll();
        pick.Query("Al");
        if (pick.CandidateCount != 2 || !pick.IsOpen || !host.KeyDown(InputKey.Down) ||
            pick.HighlightedIdentity != source.GetItem(0).Identity || pick.SelectedIdentity != identity ||
            !host.KeyDown(InputKey.Escape) || pick.IsOpen || pick.Editor.Text != "Beta" || pick.SelectedModel != beta)
        {
            throw new Exception("Cancel must preserve the selected model.");
        }
        pick.Query("Other");
        if (pick.TryCommit() || !pick.HasError || pick.Text != "Beta" || pick.SelectedModel != beta)
        {
            throw new Exception("Restricted choice accepted an unknown value.");
        }
        pick.Query("Alpine");
        if (!pick.TryCommit() || pick.HasError || pick.SelectedIdentity != source.GetItem(1).Identity)
        {
            throw new Exception("Unique match did not resolve to the source item.");
        }
        var free = new EditableChoice(app, source, ChoiceMode.FreeText);
        free.Query("新建");
        if (!free.TryCommit() || free.Text != "新建" || free.SelectedIdentity != 0 || free.SelectedModel != null)
        {
            throw new Exception("Free text acquired an unrelated model.");
        }
        free.Query("Al");
        free.Cancel();
        if (free.Editor.Text != "新建" || pick.Text != "Alpine")
        {
            throw new Exception("Independent choice drafts leaked across views.");
        }
    }
}
