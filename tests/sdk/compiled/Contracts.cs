using System.ComponentModel;
using Sunfleck;
using Sunfleck.Generated;

namespace Demo;

internal static class Contracts
{
    internal interface ILeft { string Name { get; set; } }
    internal interface IRight { string Name { get; set; } }
    private sealed class Both : ILeft, IRight
    {
        string ILeft.Name { get; set; } = "left";
        string IRight.Name { get; set; } = "right";
    }

    internal sealed class Row { }
    internal sealed record Option(int Id, string Name);
    internal sealed class Entry(string name)
    {
        public string Name { get; set; } = name;
    }
    internal sealed record Box<T>(T Caption);
    internal sealed class Detail
    {
        public string Name => "scope";
        public List<Box<string>> Rows { get; } = [new("inferred")];
    }

    [TypeConverter(typeof(TypeConverter))]
    internal sealed class Code
    {
        public override string ToString() => "code";
    }

    internal sealed class Page(Command execute) : INotifyPropertyChanged
    {
        private readonly Both both = new();
        public event PropertyChangedEventHandler? PropertyChanged;
        public ILeft Left => both;
        public IRight Right => both;
        public Command Execute => execute;
        public bool Busy => true;
        public string Label { get; private set; } = "Test";
        public Detail Details { get; } = new();
        public DateTime Created { get; private set; } = new(2034, 1, 1);
        public List<Row> EmptyRows { get; } = [new()];
        public List<Option> Options { get; } = [new(1, "one"), new(2, "two")];
        public int? SelectedId { get; set; } = 2;
        public CollectionView<Entry> Entries { get; } = new(new Entry[] { new("first"), new("second") });
        public Entry? Preferred { get; private set; }
        public string Backup { get; set; } = "backup";
        public decimal? Amount { get; set; } = -.375m;
        public string CodeText { get; set; } = "abc";
        public List<Code> Codes { get; } = [new()];
        public Dictionary<string, int> Map { get; } = new() { ["entry"] = 1 };

        public void Change()
        {
            Preferred = new("preferred");
            PropertyChanged?.Invoke(this, new(nameof(Preferred)));
            Created = Created.AddYears(1);
            Label = "Changed";
            PropertyChanged?.Invoke(this, new(nameof(Created)));
            PropertyChanged?.Invoke(this, new(nameof(Label)));
        }
    }

    internal static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        app.RegisterFleckBindings();
        using var command = app.CreateCommand(_ => { });
        var model = new Page(command);
        using var entries = model.Entries;
        using var page = app.CreatePropertyModel(model);
        page.AddConverter<string, string>("Prefix", value => "X" + value, value => value[1..]);
        app.LoadFleck(File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "Contracts.fleck")), page);
        app.OpenWindow();
        var host = new HostedSurface(app);
        host.Focus(true);
        app.Poll();
        Node Find(string id) => app.FindFleckNode(id);
        string RowText(string id) => Find(id).GetChild(TreeKind.Visual, 0).GetChild(TreeKind.Visual, 0).Text;
        if ((double)Find("action").GetProperty(PropertyTarget.Opacity)! != .5 || Find("contextName").Text != "scope" ||
            RowText("rows") != "inferred" || RowText("codes") != "code" || RowText("map") != "entry" ||
            Find("year").Text != "2034" || Find("length").Text != "4" || Find("left").Text != "left" ||
            Find("right").Text != "right" || app.GetBindingStatistics().ReflectedModels != 0)
        {
            throw new InvalidOperationException("Compiled binding scopes, projection or row types did not resolve.");
        }
        var priority = Find("priority");
        var group = Find("form").BindingGroup!;
        if (priority.Text != "backup" || Find("entry").Text != "first" || Find("position").Text != "0")
        {
            throw new InvalidOperationException("PriorityBinding or current-item paths were not registered.");
        }
        priority.Focus();
        app.Poll();
        var draft = host.ReadText() ?? throw new InvalidOperationException("Expected the backup editor.");
        if (host.UpdateText(draft.Session, draft.Revision, "edited", 6, 6) != Result.Ok ||
            model.Backup != "backup" || !group.IsDirty || !group.CommitEdit() || model.Backup != "edited")
        {
            throw new InvalidOperationException("PriorityBinding did not use the generated backup setter.");
        }
        entries.MoveCurrentToLast();
        model.Change();
        app.Poll();
        if (Find("year").Text != "2035" || Find("length").Text != "7" || priority.Text != "preferred" ||
            Find("entry").Text != "second" || Find("position").Text != "1")
        {
            throw new InvalidOperationException("A projected path, active priority or current row did not refresh.");
        }
        Find("entry").Focus();
        app.Poll();
        draft = host.ReadText() ?? throw new InvalidOperationException("Expected a current-item editor.");
        if (host.UpdateText(draft.Session, draft.Revision, "changed", 7, 7) != Result.Ok ||
            entries[0].Name != "first" || entries[1].Name != "second" || !group.ValidateWithoutUpdate())
        {
            throw new InvalidOperationException("A slash path did not reach the current row setter.");
        }
        Find("amount").Focus();
        host.Key(HostedKey.Right);
        app.Poll();
        if (model.Amount != -.375m || (double)Find("amount").GetProperty(PropertyTarget.Value)! != -.25 ||
            !group.CommitEdit() || entries[1].Name != "changed" || model.Amount != -.25m)
        {
            throw new InvalidOperationException("Compiled decimal slider editing lost the fractional value.");
        }
        Find("right").Focus();
        app.Poll();
        var state = host.ReadText() ?? throw new InvalidOperationException("Expected a focused editor.");
        if (host.UpdateText(state.Session, state.Revision, "updated", 7, 7) != Result.Ok ||
            model.Left.Name != "left" || model.Right.Name != "updated")
        {
            throw new InvalidOperationException("A setter was routed to the wrong interface contract.");
        }
        var grid = Find("options");
        if (grid.SelectedItems().Single() != grid.GetChild(TreeKind.Visual, 1).ItemIdentity)
        {
            throw new InvalidOperationException("SelectedValue did not resolve the inferred item property.");
        }
        grid.SetSelectedItems(grid.GetChild(TreeKind.Visual, 0).ItemIdentity);
        if (model.SelectedId != 1)
        {
            throw new InvalidOperationException("SelectedValue did not write the item ID.");
        }
        grid.SetSelectedItems();
        if (model.SelectedId is not null)
        {
            throw new InvalidOperationException("Clearing SelectedValue did not set the nullable ID to null.");
        }
        var converted = Find("converted");
        converted.Focus();
        app.Poll();
        state = host.ReadText() ?? throw new InvalidOperationException("Expected a focused converter editor.");
        if (converted.Text != "Xabc" || host.UpdateText(state.Session, state.Revision, "Xnext", 5, 5) != Result.Ok ||
            model.CodeText != "next")
        {
            throw new InvalidOperationException("The compiled converter did not round trip.");
        }
    }
}
