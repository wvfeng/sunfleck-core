# Editor regions

Set `App::setCulture("de-DE")` or `app.Culture = CultureInfo.GetCultureInfo("de-DE")`.
The setting belongs to the app. It leaves the process locale, stored Gregorian dates,
invariant model decimals and Fleck numeric literals unchanged.

| Region | Date pattern | First day | Decimal |
| --- | --- | --- | --- |
| zh-CN | yyyy/MM/dd | Monday | . |
| ja-JP | yyyy/MM/dd | Sunday | . |
| en-US | MM/dd/yyyy | Sunday | . |
| en-GB | dd/MM/yyyy | Monday | . |
| fr-FR | dd/MM/yyyy | Monday | , |
| de-DE | dd.MM.yyyy | Monday | , |

An empty app name (C# null) selects the original ISO editor with Chinese day
labels and Monday first. NumericBox falls back to a dot, or the managed
current separator when configured from C#. Unsupported tags return
`UI_ERROR_UNSUPPORTED`. Input uses the displayed fixed-width pattern.

Set the culture on a DatePicker or Calendar root or on a NumericBox editor
to override the app. Pass null to inherit again. Fleck accepts
`<NumericBox Culture="fr-FR" Value="1.5"/>`. An explicit first day or
numeric separator has priority. Commit or cancel active edits and close
calendar popups before changing the region. Pending input rejects the
change before other editors refresh.
