using Sunfleck;

internal static class DocumentPageChecks
{
    private static void InvalidArgument(Action action)
    {
        try { action(); }
        catch (SunfleckException error) when (error.Result == Result.InvalidArgument) { return; }
        throw new InvalidOperationException("Invalid document page request succeeded.");
    }

    private static void RejectEmbeddedNull(Action action)
    {
        try { action(); }
        catch (ArgumentException) { return; }
        throw new InvalidOperationException("An embedded NUL reached the print queue.");
    }

    // Explicit opt-in only. Mirror tests/document_print.cpp for cross-language comparisons.
    public static void PrintPdf(string output)
    {
        if (!OperatingSystem.IsWindows() || !Path.IsPathFullyQualified(output) ||
            !output.EndsWith(".pdf", StringComparison.OrdinalIgnoreCase) || File.Exists(output))
        {
            throw new ArgumentException("Expected a new absolute Windows PDF path.", nameof(output));
        }
        using var app = new App(Renderer.Software, headless: true);
        var article = app.CreateNode(NodeKind.DocumentView);
        var json = new System.Text.StringBuilder(
            """{"version":1,"blocks":[{"kind":"heading","level":1,"spans":[{"text":"Document preview"}]}""");
        for (int i = 1; i <= 90; ++i)
        {
            json.Append(""",{"kind":"paragraph","spans":[{"text":"Sunfleck  段落 """)
                .Append(i).Append("""  —  Preview and print."}]}""");
        }
        article.LoadDocument(json.Append("]}").ToString());
        using var pages = article.PaginateDocument();
        const string queue = "Microsoft Print to PDF";
        pages.PrintRange(1, 2, queue, "Sunfleck 分页输出", output);
        if (new FileInfo(output).Length < 64)
        {
            throw new InvalidOperationException("Incomplete PDF output.");
        }
        InvalidArgument(() => pages.PrintRange(1, 2, queue, "Sunfleck 分页输出", output));
    }

    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        var node = app.CreateNode(NodeKind.DocumentView);
        app.SetRoot(node);
        var options = new DocumentPageSettings(Width: 320, Height: 200, MarginLeft: 16, MarginTop: 16,
            MarginRight: 16, MarginBottom: 16, Dpi: 96);
        node.LoadDocument("""
            {"version":1,"blocks":[
                {"kind":"image","image":{"width":2,"height":2,"rows":["ff0000ff0000","ff0000ff0000"]}},
                {"kind":"paragraph","spans":[{"text":"first\nsecond\nthird\nfourth\nfifth\nsixth\nseventh\neighth\nninth\nlast"}]}
            ]}
            """);
        using var pages = node.PaginateDocument(options);
        if (pages.Width != 320 || pages.Height != 200 || pages.Count < 2)
        {
            throw new InvalidOperationException("Incorrect document pagination or dimensions.");
        }
        var preview = pages.Render(0);
        bool red = false;
        for (int i = 0; i + 3 < preview.Length; i += 4)
        {
            if (preview[i] == 255 && preview[i + 1] == 0 && preview[i + 2] == 0 && preview[i + 3] == 255)
            {
                red = true;
                break;
            }
        }
        if (preview.Length != 320 * 200 * 4 || !red)
        {
            throw new InvalidOperationException("The first page is missing its red image.");
        }
        var buffer = new byte[preview.Length + 2];
        buffer[0] = buffer[^1] = 0x55;
        pages.Render(0, buffer.AsSpan(1, preview.Length));
        if (buffer[0] != 0x55 || buffer[^1] != 0x55 || !buffer.AsSpan(1, preview.Length).SequenceEqual(preview))
        {
            throw new InvalidOperationException("Rendering into a slice changed pixels outside the page.");
        }
        InvalidArgument(() => pages.Render(0, buffer.AsSpan(1, preview.Length - 1)));
        InvalidArgument(() => pages.Render(-1));
        InvalidArgument(() => pages.Render(pages.Count));
        const string printer = "Sunfleck invalid range test";
        InvalidArgument(() => pages.PrintRange(-1, 1, printer, "test"));
        InvalidArgument(() => pages.PrintRange(0, 0, printer, "test"));
        InvalidArgument(() => pages.PrintRange(pages.Count, 1, printer, "test"));
        InvalidArgument(() => pages.PrintRange(1, int.MaxValue, printer, "test"));
        RejectEmbeddedNull(() => pages.Print(printer + "\0suffix", "test"));
        RejectEmbeddedNull(() => pages.Print(printer, "test\0suffix"));
        RejectEmbeddedNull(() => pages.Print(printer, "test", "example\0.pdf"));
        if (OperatingSystem.IsWindows())
        {
            // Exercise the P/Invoke path without submitting a job.
            InvalidArgument(() => pages.PrintRange(0, 1, "Microsoft Print to PDF", "test", "relative.pdf"));
        }
        var result = Task.Run(() =>
        {
            try { pages.Render(0); }
            catch (SunfleckException error) { return error.Result; }
            return Result.InvalidArgument;
        }).GetAwaiter().GetResult();
        if (result != Result.WrongThread)
        {
            throw new InvalidOperationException("A document snapshot was read from a different thread.");
        }
        node.LoadDocument("""{"version":1,"blocks":[]}""");
        using var blank = node.PaginateDocument();
        if (blank.Count != 1 || blank.Width != 794 || blank.Height != 1123 ||
            blank.Render(0).Any(value => value != 255) || !pages.Render(0).SequenceEqual(preview))
        {
            throw new InvalidOperationException("A document reload changed the snapshot or blank paper.");
        }
        pages.Dispose();
        try
        {
            pages.Render(0);
            throw new InvalidOperationException("Rendering a disposed document snapshot succeeded.");
        }
        catch (ObjectDisposedException) { }
    }
}
