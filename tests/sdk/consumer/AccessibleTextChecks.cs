using Sunfleck;

internal static class AccessibleTextChecks
{
    private static void Expect(Result result, Action action)
    {
        try { action(); }
        catch (SunfleckException error) when (error.Result == result) { return; }
        throw new InvalidOperationException($"Expected accessible text error {result}.");
    }

    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        app.LoadFleck("""
            <Window xmlns="urn:sunfleck:v1">
              <StackPanel>
                <TextBox Id="editor" Text="A🌱汉Z"/>
                <TextBlock Id="selectable" IsTextSelectionEnabled="true" Text="select me"/>
                <TextBlock Id="plain" Text="plain"/>
                <Label Id="caption" Text="caption"/>
                <PasswordBox Id="secret" Text="private-token"/>
                <DocumentView Id="article" Height="100"/>
              </StackPanel>
            </Window>
            """);
        var article = app.FindFleckNode("article");
        var paragraphs = Enumerable.Repeat("""{"kind":"paragraph","spans":[{"text":"Sunfleck 🌱"}]}""", 30);
        article.LoadDocument("{\"version\":1,\"blocks\":[" + string.Join(",", paragraphs) + "]}");
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Resize(520, 420);
        host.Focus(true);
        app.Poll();
        var editor = app.FindFleckNode("editor");
        editor.Focus();
        editor.SelectAccessibleText(4, 1);
        if (editor.GetAccessibleText() != new AccessibleText("A🌱汉Z", 5, 4, 1, false, true) ||
            editor.TextSelection != new TextSelection(1, 4, true))
        {
            throw new InvalidOperationException("Backward Unicode selection did not preserve UTF-16 offsets.");
        }
        Expect(Result.InvalidArgument, () => editor.SelectAccessibleText(2, 2));
        editor.SelectAccessibleText(3, 3);
        if (editor.CaretIndex != 3) { throw new InvalidOperationException("Accessible caret was not applied."); }
        var secret = app.FindFleckNode("secret");
        Expect(Result.Unsupported, () => secret.GetAccessibleText());
        Expect(Result.Unsupported, () => secret.SelectAccessibleText(0, 1));
        Expect(Result.Unsupported, () => secret.ScrollTextIntoView(0, 1));
        var selectable = app.FindFleckNode("selectable");
        selectable.SelectAccessibleText(0, 6);
        if (selectable.GetAccessibleText() != new AccessibleText("select me", 9, 0, 6, true, true) ||
            app.FindFleckNode("plain").GetAccessibleText() is not { Text: "plain", ReadOnly: true, Selectable: false } ||
            app.FindFleckNode("caption").GetAccessibleText() is not { Text: "caption", ReadOnly: true, Selectable: false })
        {
            throw new InvalidOperationException("Read-only text and selectable text were conflated.");
        }
        var document = article.GetAccessibleText();
        if (!document.ReadOnly || !document.Selectable || document.Length != document.Text.Length ||
            !document.Text.StartsWith("Sunfleck 🌱", StringComparison.Ordinal))
        {
            throw new InvalidOperationException("Invalid accessible DocumentView content.");
        }
        article.SelectAccessibleText(0, 8);
        var last = checked((uint)document.Text.LastIndexOf("Sunfleck", StringComparison.Ordinal));
        article.ScrollTextIntoView(last, last + 8, alignTop: false);
        app.Poll();
        if (article.DocumentSelection != "Sunfleck" || article.ScrollMetrics.Top <= 0 || article.DocumentScroll <= 0)
        {
            throw new InvalidOperationException("Scrolling an accessible document changed selection or failed to reveal the end.");
        }
    }
}
