using System.ComponentModel;
using System.Globalization;
using System.Text.Json;
using Sunfleck;
using Sunfleck.Generated;

namespace Demo;

public interface IBaseConfig
{
    Invoice? Invoice { get; }
    int? Count { get; set; }
    int? SelectedNumber { get; set; }
}

public interface IConfig : IBaseConfig { }

public sealed class Config : IConfig, INotifyPropertyChanged
{
    private int? selectedNumber;
    public event PropertyChangedEventHandler? PropertyChanged;
    public Invoice? Invoice { get; private set; }
    public int? Count { get; set; }
    public int? SelectedNumber
    {
        get => selectedNumber;
        set
        {
            if (selectedNumber == value) { return; }
            selectedNumber = value;
            PropertyChanged?.Invoke(this, new(nameof(SelectedNumber)));
        }
    }
    public string Title => "Concrete";

    public void SetInvoice(Invoice? invoice)
    {
        Invoice = invoice;
        PropertyChanged?.Invoke(this, new(nameof(Invoice)));
    }
}

public sealed class Badge
{
    public override string ToString() => "Display only";
}

public sealed class Invoice
{
    public decimal Price { get; set; } = 12345678901234567890.125m;
    public Guid Id { get; set; } = Guid.NewGuid();
    public DateTimeOffset Created { get; set; } = new(2030, 1, 2, 3, 4, 5, TimeSpan.FromHours(8));
    public DateTime? Deadline { get; set; } = new DateTime(2031, 2, 3);
}

public sealed class Editor : INotifyPropertyChanged
{
    public event PropertyChangedEventHandler? PropertyChanged;
    public IConfig? Config { get; private set; }
    public Config? Concrete => Config as Config;
    public Badge Badge { get; } = new();
    public List<int> Numbers { get; } = [42, 17, 42];

    public void SetConfig(IConfig? config)
    {
        Config = config;
        PropertyChanged?.Invoke(this, new(nameof(Config)));
        PropertyChanged?.Invoke(this, new(nameof(Concrete)));
    }
}

internal static class Program
{
    private static void Main()
    {
        CultureInfo.CurrentCulture = CultureInfo.InvariantCulture;
        Contracts.Run();
        using var app = new App(Renderer.Software, headless: true);
        app.RegisterFleckBindings();
        var model = new Editor();
        var xml = File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "Page.fleck"));
        using var page = app.LoadFleck(xml, model);
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Focus(true);
        app.Poll();
        var grid = app.FindFleckNode("numbers");
        if (app.FindFleckNode("price").Text != "" || grid.SelectedItems().Length != 0)
        {
            throw new InvalidOperationException("An unresolved interface path should start empty.");
        }
        using (var description = JsonDocument.Parse(page.Describe("Editor")))
        {
            var root = description.RootElement;
            if (root.GetProperty("properties").EnumerateArray().Any(p => p.GetProperty("path").GetString() == "Config.SelectedNumber") ||
                !root.GetProperty("unresolvedPaths").EnumerateArray().Any(p => p.GetString() == "Config.SelectedNumber"))
            {
                throw new InvalidOperationException("DevTools should list an unresolved path without inventing its type.");
            }
        }
        grid.SetSelectedItems(grid.GetChild(TreeKind.Visual, 0).ItemIdentity);
        app.Poll();
        if (grid.SelectedItems().Length != 0 || model.Config is not null)
        {
            throw new InvalidOperationException("Disconnected selection created a new source or retained a stale row.");
        }
        var config = new Config { SelectedNumber = 17 };
        model.SetConfig(config);
        app.Poll();
        var secondId = grid.GetChild(TreeKind.Visual, 1).ItemIdentity;
        if (app.FindFleckNode("price").Text != "" || grid.SelectedItems().Single() != secondId)
        {
            throw new InvalidOperationException("Attaching the first intermediate object did not resolve selection.");
        }
        using (var description = JsonDocument.Parse(page.Describe("Editor")))
        {
            var properties = description.RootElement.GetProperty("properties").EnumerateArray();
            if (properties.Single(p => p.GetProperty("path").GetString() == "Config.SelectedNumber")
                    .GetProperty("clrType").GetString() != "System.Int32?" ||
                description.RootElement.GetProperty("unresolvedPaths").EnumerateArray().Any(p => p.GetString() == "Config.SelectedNumber") ||
                properties.Single(p => p.GetProperty("path").GetString() == "Numbers")
                    .GetProperty("itemModel").GetString() != "System.Int32")
            {
                throw new InvalidOperationException("Compiled selection metadata does not match the CLR contract.");
            }
        }
        grid.SetSelectedItems();
        if (config.SelectedNumber is not null)
        {
            throw new InvalidOperationException("Clearing the scalar selection did not reach the nullable setter.");
        }
        grid.SetSelectedItems(grid.GetChild(TreeKind.Visual, 0).ItemIdentity);
        if (config.SelectedNumber != 42)
        {
            throw new InvalidOperationException("Selecting an integer row did not reach the generated setter.");
        }
        var invoice = new Invoice();
        config.SetInvoice(invoice);
        app.Poll();
        if (app.FindFleckNode("badge").Text != "Display only" || app.FindFleckNode("title").Text != "Concrete" ||
            app.FindFleckNode("price").Text != invoice.Price.ToString() || app.FindFleckNode("count").Text != "" ||
            app.FindFleckNode("id").Text != invoice.Id.ToString() ||
            app.FindFleckNode("created").Text != invoice.Created.ToString("O") ||
            app.FindFleckNode("deadline").Text != invoice.Deadline?.ToString("O"))
        {
            throw new InvalidOperationException("Compiled CLR values did not reach the controls.");
        }
        var row = grid.GetChild(TreeKind.Visual, 0);
        if (row.GetChild(TreeKind.Visual, 0).GetChild(TreeKind.Visual, 0).Text != "42")
        {
            throw new InvalidOperationException("The scalar row adapter did not export Value.");
        }
        void Edit(string id, string text)
        {
            app.FindFleckNode(id).Focus();
            app.Poll();
            var state = host.ReadText() ?? throw new InvalidOperationException($"No editor for {id}.");
            if (host.UpdateText(state.Session, state.Revision, text, (uint)text.Length, (uint)text.Length) != Result.Ok)
            {
                throw new InvalidOperationException($"Could not edit {id}.");
            }
            app.Poll();
        }
        Edit("price", "99999999999999999999.875");
        Edit("count", "7");
        if (invoice.Price != 99999999999999999999.875m || config.Count != 7)
        {
            throw new InvalidOperationException("Generated setters lost the decimal or nullable value.");
        }
        Edit("count", "");
        var id = Guid.NewGuid();
        var created = invoice.Created.ToOffset(TimeSpan.FromHours(-4)).AddTicks(12);
        Edit("id", id.ToString());
        Edit("created", created.ToString("O"));
        Edit("deadline", "");
        if (config.Count is not null || invoice.Deadline is not null ||
            invoice.Id != id || !invoice.Created.EqualsExact(created))
        {
            throw new InvalidOperationException("Compiled setters lost nulls, a Guid or a timestamp offset.");
        }
        config.SetInvoice(null);
        app.Poll();
        if (app.FindFleckNode("price").Text != "" || grid.SelectedItems().Length != 1)
        {
            throw new InvalidOperationException("Clearing the second link affected the wrong path.");
        }
        model.SetConfig(null);
        config.SelectedNumber = 17;
        config.SetInvoice(invoice);
        app.Poll();
        if (app.FindFleckNode("price").Text != "" || grid.SelectedItems().Length != 0)
        {
            throw new InvalidOperationException("A detached interface instance continued to update the page.");
        }
        var next = new Editor();
        using var nextPage = app.CreatePropertyModel(next);
        app.RefreshFleck(xml, nextPage);
        app.Poll();
        model.SetConfig(config);
        var replacement = new Config();
        replacement.SetInvoice(new Invoice { Price = 25m });
        next.SetConfig(replacement);
        app.Poll();
        grid = app.FindFleckNode("numbers");
        if (app.FindFleckNode("price").Text != "25" || grid.SelectedItems().Length != 0)
        {
            throw new InvalidOperationException("Rebinding a page with an initially missing path retained old data.");
        }
        grid.SetSelectedItems(grid.GetChild(TreeKind.Visual, 0).ItemIdentity);
        if (replacement.SelectedNumber != 42 || config.SelectedNumber != 17)
        {
            throw new InvalidOperationException("Selection wrote to the previous page.");
        }
        if (app.GetBindingStatistics() is not { ReflectedModels: 0, CompiledModels: >= 3 })
        {
            throw new InvalidOperationException("Expected compiled root, interface and DTO models.");
        }
        Console.WriteLine("Compiled CLR binding tests passed.");
    }
}
