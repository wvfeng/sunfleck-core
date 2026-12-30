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
    public decimal? Optional { get; set; }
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
    private static void VerifyDecimalInterop()
    {
        var previous = CultureInfo.CurrentCulture;
        try
        {
            CultureInfo.CurrentCulture = CultureInfo.GetCultureInfo("fr-FR");
            if (System.Runtime.InteropServices.Marshal.SizeOf<Decimal128>() != 16 ||
                Decimal128.Parse("1") != new Decimal128(0x3040000000000000, 1) ||
                Decimal128.FromDecimal(-12.50m).ToString() != "-12.5" ||
                default(Decimal128).ToDecimal() != 0m)
            {
                throw new InvalidOperationException("The decimal128 carrier layout or invariant formatting changed.");
            }
            try
            {
                Decimal128.Parse("1,25");
                throw new InvalidOperationException("Localized text was accepted on the invariant decimal128 path.");
            }
            catch (SunfleckException error) when (error.Result == Result.InvalidArgument) { }
            foreach (var value in new[] { decimal.MinValue, decimal.MaxValue, -0.1m, 0m, 1e-28m, 1.2345678901234567890123456789m })
            {
                var native = Decimal128.FromDecimal(value);
                if (new Decimal128(native.High, native.Low).ToDecimal() != value ||
                    !Decimal128.Parse(native.ToString()).TryToDecimal(out var copy) || copy != value)
                {
                    throw new InvalidOperationException($"Native decimal128 did not preserve {value}.");
                }
            }
            foreach (var text in new[] { "1E-29", "79228162514264337593543950336",
                "1234567890123456789012345678901234", "1.123456789012345678901234567890123" })
            {
                if (Decimal128.Parse(text).TryToDecimal(out _))
                {
                    throw new InvalidOperationException($"Native decimal128 silently narrowed {text}.");
                }
            }
        }
        finally { CultureInfo.CurrentCulture = previous; }
    }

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
        if (invoice.Price != 99999999999999999999.875m || config.Count != 7 ||
            app.FindFleckNode("formatted").Text != invoice.Price.ToString("N2"))
        {
            throw new InvalidOperationException("Generated setters lost the decimal or nullable value.");
        }
        var delayed = app.FindFleckNode("deferred");
        var explicitEditor = app.FindFleckNode("explicit");
        Edit("deferred", "1e-28");
        if (invoice.Optional is not null)
        {
            throw new InvalidOperationException("A decimal draft committed before focus loss.");
        }
        explicitEditor.Focus();
        app.Poll();
        if (invoice.Optional != 1e-28m)
        {
            throw new InvalidOperationException("LostFocus failed to commit an exact decimal.");
        }
        Edit("explicit", "1e-29");
        try
        {
            explicitEditor.UpdateSource(PropertyTarget.Text);
            throw new InvalidOperationException("An inexact compiled decimal was committed.");
        }
        catch (SunfleckException error) when (error.Result == Result.InvalidArgument) { }
        if (invoice.Optional != 1e-28m || explicitEditor.Text != "1e-29" ||
            explicitEditor.GetValidation(PropertyTarget.Text).Code != "invalid_source_value")
        {
            throw new InvalidOperationException("An inexact compiled edit lost the original value or the draft.");
        }
        Edit("explicit", "0");
        explicitEditor.UpdateSource(PropertyTarget.Text);
        if (invoice.Optional != 0m || delayed.Text != "0")
        {
            throw new InvalidOperationException("A corrected nullable decimal failed to update its peer.");
        }
        Edit("explicit", "");
        explicitEditor.UpdateSource(PropertyTarget.Text);
        if (invoice.Optional is not null || delayed.Text != "")
        {
            throw new InvalidOperationException("Empty text did not clear a nullable decimal.");
        }
        Edit("explicit", "105");
        var alternate = new Invoice { Optional = 11.5m };
        config.SetInvoice(alternate);
        app.Poll();
        explicitEditor.UpdateSource(PropertyTarget.Text);
        if (alternate.Optional != 11.5m || invoice.Optional is not null || explicitEditor.Text != "11.5")
        {
            throw new InvalidOperationException("An old decimal draft followed a replaced object.");
        }
        config.SetInvoice(invoice);
        app.Poll();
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
        VerifyDecimalInterop();
        Console.WriteLine("Compiled CLR binding tests passed.");
    }
}
