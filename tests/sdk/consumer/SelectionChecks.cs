using Sunfleck;

internal static class SelectionChecks
{
    public static void Run()
    {
        using var app = new App(Renderer.Software, headless: true);
        app.LoadFleck("<Window xmlns='urn:sunfleck:v1'><TextBox Id='editor'/></Window>");
        var editor = app.FindFleckNode("editor");
        const string text = "Ae\u0301\U0001F469\u200D\U0001F4BBZ";
        editor.Text = text;
        editor.TextSelection = new TextSelection(1, 8, true);
        if (editor.CaretIndex != 1 || editor.TextSelection != new TextSelection(1, 8, true))
        {
            throw new Exception("Backward text selection did not round-trip.");
        }
        try
        {
            editor.CaretIndex = 2;
            throw new Exception("A caret split a combining sequence.");
        }
        catch (SunfleckException error) when (error.Result == Result.InvalidArgument)
        {
            if (editor.CaretIndex != 1)
            {
                throw new Exception("Invalid caret assignment changed the selection.");
            }
        }
        editor.SelectAll();
        if (editor.TextSelection != new TextSelection(0, (uint)text.Length))
        {
            throw new Exception("SelectAll must use UTF-16 offsets.");
        }
        editor.CaretIndex = 3;
        if (editor.TextSelection != new TextSelection(3, 3) || editor.Text != text)
        {
            throw new Exception("Moving the caret must collapse the selection and preserve text.");
        }
    }
}
