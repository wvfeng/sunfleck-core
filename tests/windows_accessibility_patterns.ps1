using namespace System.Windows.Automation
param([Parameter(Mandatory)][string]$Executable)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName WindowsBase
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class PatternFixtureWindow {
    [DllImport("user32", CharSet=CharSet.Unicode)]
    public static extern IntPtr FindWindow(string className, string title);
    [DllImport("user32")]
    public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);
    [DllImport("user32")]
    public static extern bool PostMessage(IntPtr hwnd, uint message, IntPtr w, IntPtr l);
}
"@

function Wait-ForState([scriptblock]$check, [string]$message) {
    $deadline = [datetime]::UtcNow.AddSeconds(4)
    do {
        try { if (& $check) { return } } catch { $reason = $_.Exception.Message }
        Start-Sleep -Milliseconds 25
    } while ([datetime]::UtcNow -lt $deadline)
    throw "$message. $reason"
}

function Find-Control([string]$id) {
    $condition = [PropertyCondition]::new([AutomationElement]::AutomationIdProperty, $id)
    $element = $root.FindFirst([TreeScope]::Descendants, $condition)
    if (!$element) { throw "No UI Automation element for $id" }
    return $element
}

function Assert-GridIndexRejected($grid, [int]$row, [int]$column) {
    try { [void]$grid.GetItem($row, $column) } catch {
        $failure = $_.Exception.GetBaseException()
        if ($failure -is [ArgumentException] -or $failure.HResult.ToString('X8') -eq '80070057') { return }
        throw
    }
    throw "Grid accepted invalid index ($row,$column)"
}

function Test-GridPatterns {
    $element = Find-Control table
    $grid = $element.GetCurrentPattern([GridPattern]::Pattern)
    $table = $element.GetCurrentPattern([TablePattern]::Pattern)
    if ($grid.Current.RowCount -ne 100 -or $grid.Current.ColumnCount -ne 3) {
        throw 'Grid shape must include virtual rows and columns'
    }
    Assert-GridIndexRejected $grid -1 0
    Assert-GridIndexRejected $grid 0 -1
    Assert-GridIndexRejected $grid 100 0
    Assert-GridIndexRejected $grid 0 3
    $headers = $table.Current.GetColumnHeaders()
    if ($headers.Count -ne 3 -or $headers[0].Current.Name -ne 'Key' -or
        $headers[1].Current.Name -ne 'Name' -or $headers[2].Current.Name -ne 'Value') {
        throw 'Table headers did not follow logical column order'
    }
    $origin = $grid.GetItem(0, 0).Current.BoundingRectangle
    if ($origin.IsEmpty -or $origin.Width -le 0 -or $origin.Height -le 0 -or
        [Math]::Abs($origin.Left - $headers[0].Current.BoundingRectangle.Left) -gt 1) {
        throw 'First cell and frozen header have inconsistent screen bounds'
    }
    $last = $grid.GetItem(99, 2)
    if (!$last.Current.IsOffscreen) { throw 'Unrealized cell is visible' }
    $item = $last.GetCurrentPattern([GridItemPattern]::Pattern).Current
    $links = $last.GetCurrentPattern([TableItemPattern]::Pattern).Current.GetColumnHeaderItems()
    if ($item.Row -ne 99 -or $item.Column -ne 2 -or $item.RowSpan -ne 1 -or $item.ColumnSpan -ne 1 -or
        $item.ContainingGrid.Current.AutomationId -ne 'table' -or $last.Current.Name -notlike '*1099*' -or
        $links.Count -ne 1 -or $links[0].Current.Name -ne 'Value') {
        throw 'Virtual cell lost its value, grid coordinates or column header'
    }
    $scroll = $element.GetCurrentPattern([ScrollPattern]::Pattern)
    if ($scroll.Current.VerticalScrollPercent -ne 0 -or $scroll.Current.HorizontalScrollPercent -ne 0) {
        throw 'Reading a virtual cell scrolled the grid'
    }
    $last.GetCurrentPattern([ScrollItemPattern]::Pattern).ScrollIntoView()
    Wait-ForState {
        $r = $last.Current.BoundingRectangle
        !$r.IsEmpty -and $r.Width -gt 0 -and $r.Height -gt 0 -and
            $scroll.Current.VerticalScrollPercent -gt 0 -and $scroll.Current.HorizontalScrollPercent -gt 0
    } 'ScrollItem did not reveal the same cell provider on both axes'
    if ($last.Current.IsOffscreen) { throw 'Realized cell stayed offscreen' }
    $fixed = $grid.GetItem(99, 0).Current.BoundingRectangle
    $visible = $last.Current.BoundingRectangle
    if ($fixed.IsEmpty -or [Math]::Abs($fixed.Left - $origin.Left) -gt 1 -or $visible.Left -lt $fixed.Right - 1 -or
        [Math]::Abs($fixed.Top - $visible.Top) -gt 1) {
        throw 'Frozen cell moved or overlapped the revealed column'
    }
    $begin = Find-Control editCell
    $begin.SetFocus()
    $begin.GetCurrentPattern([InvokePattern]::Pattern).Invoke()
    $edit = [PropertyCondition]::new([AutomationElement]::ControlTypeProperty, [ControlType]::Edit)
    Wait-ForState {
        $editor = $element.FindFirst([TreeScope]::Descendants, $edit)
        $editor -and $editor.Current.HasKeyboardFocus -and
            $editor.GetCurrentPattern([ValuePattern]::Pattern).Current.Value -eq '1099'
    } 'The realized editor did not receive focus and the virtual cell value'
    $editor = $element.FindFirst([TreeScope]::Descendants, $edit)
    $owner = $editor.GetCurrentPattern([GridItemPattern]::Pattern).Current
    $label = $editor.GetCurrentPattern([TableItemPattern]::Pattern).Current.GetColumnHeaderItems()
    if ($owner.Row -ne 99 -or $owner.Column -ne 2 -or $owner.ContainingGrid.Current.AutomationId -ne 'table' -or
        $label.Count -ne 1 -or $label[0].Current.Name -ne 'Value') {
        throw 'Focused grid editor lost its containing cell or column header'
    }
}

function Test-TextPatterns {
    $editor = Find-Control editor
    $editor.SetFocus()
    $pattern = $editor.GetCurrentPattern([TextPattern]::Pattern)
    $all = $pattern.DocumentRange
    $word = [char]::ConvertFromUtf32(0x1F331) + [char]0x6C49
    if ($pattern.SupportedTextSelection -ne 'Single' -or $all.GetText(-1) -cne "A${word}Z") {
        throw 'TextBox does not expose its full Unicode document'
    }
    $part = $all.FindText($word, $false, $false)
    if (!$part -or $part.GetText(-1) -cne $word) { throw 'FindText split or missed a surrogate pair' }
    if (!$all.Compare($all.Clone()) -or $all.GetText(2) -cne 'A') {
        throw 'Clone or UTF-16 truncation returned an invalid range'
    }
    $part.Select()
    $ranges = $pattern.GetSelection()
    if ($ranges.Count -ne 1 -or $ranges[0].GetText(-1) -cne $word) { throw 'Unicode selection did not round trip' }
    $caret = $part.Clone()
    $caret.MoveEndpointByRange('End', $caret, 'Start')
    $caret.Select()
    $ranges = $pattern.GetSelection()
    if ($ranges.Count -ne 1 -or $ranges[0].GetText(-1) -ne '' -or
        $ranges[0].CompareEndpoints('Start', $part, 'Start') -ne 0) {
        throw 'Collapsed text selection did not preserve the caret'
    }
    if ($caret.MoveEndpointByUnit('End', 'Character', 1) -ne 1 -or
        $caret.GetText(-1) -cne [char]::ConvertFromUtf32(0x1F331)) {
        throw 'Character motion split a supplementary character'
    }
    $rects = $all.GetBoundingRectangles()
    if (!$rects.Count -or $rects[0].IsEmpty) { throw 'Missing screen geometry for visible text' }
    $point = [System.Windows.Point]::new($rects[0].Left + 1, $rects[0].Top + $rects[0].Height / 2)
    $hit = $pattern.RangeFromPoint($point)
    if (!$hit -or $hit.GetEnclosingElement().Current.AutomationId -ne 'editor' -or
        $hit.CompareEndpoints('Start', $hit, 'End') -ne 0) { throw 'RangeFromPoint did not return a caret in the editor' }
    $line = $hit.Clone()
    $line.ExpandToEnclosingUnit('Line')
    if ($line.GetText(-1) -cne $all.GetText(-1)) { throw "Single-line expansion failed at $($hit.CompareEndpoints('Start',$all,'Start')) with $($line.GetText(-1)) instead of $($all.GetText(-1))" }
    $editor.GetCurrentPattern([ValuePattern]::Pattern).SetValue('changed')
    Wait-ForState { $pattern.DocumentRange.GetText(-1) -ceq 'changed' } 'TextPattern missed a ValuePattern edit'
    $retired = $false
    try { [void]$all.GetText(-1) } catch {
        $failure = $_.Exception.GetBaseException()
        $retired = $failure -is [ElementNotAvailableException] -or $failure.HResult.ToString('X8') -eq '80040201'
        if (!$retired) { throw }
    }
    if (!$retired) { throw 'An old text range survived replacement of its document' }

    $accented = 'e' + [char]0x0301
    $editor.GetCurrentPattern([ValuePattern]::Pattern).SetValue($accented + 'Z')
    $cluster = $pattern.DocumentRange
    if ($cluster.GetText(1).Length -ne 0 -or
        ![string]::Equals($cluster.GetText(2), $accented, [StringComparison]::Ordinal)) {
        throw 'GetText split a base letter from its combining mark'
    }
    $cluster.MoveEndpointByRange('End', $cluster, 'Start')
    if ($cluster.MoveEndpointByUnit('End', 'Character', 1) -ne 1 -or
        ![string]::Equals($cluster.GetText(-1), $accented, [StringComparison]::Ordinal) -or
        $cluster.MoveEndpointByUnit('End', 'Character', -1) -ne -1 -or
        $cluster.CompareEndpoints('Start', $cluster, 'End') -ne 0) {
        throw 'Character motion did not preserve the combining sequence in both directions'
    }

    $editor.GetCurrentPattern([ValuePattern]::Pattern).SetValue(('X' * 1800) + 'needle')
    $long = $pattern.DocumentRange
    $start = $long.Clone()
    $start.MoveEndpointByRange('End', $start, 'Start')
    $start.Select()
    $tail = $long.FindText('needle', $true, $false)
    $tail.ScrollIntoView($false)
    Wait-ForState {
        $visible = ($pattern.GetVisibleRanges() | ForEach-Object { $_.GetText(-1) }) -join ''
        $visible.Contains('needle') -and $tail.GetBoundingRectangles().Count -gt 0
    } 'Long editor did not reveal the requested range'
    if ($pattern.GetSelection()[0].CompareEndpoints('Start', $start, 'Start') -ne 0) {
        throw 'Manual scrolling changed the editor caret'
    }
    $selectable = (Find-Control selectable).GetCurrentPattern([TextPattern]::Pattern)
    $plain = (Find-Control plain).GetCurrentPattern([TextPattern]::Pattern)
    if ($selectable.SupportedTextSelection -ne 'Single' -or $plain.SupportedTextSelection -ne 'None' -or
        $plain.DocumentRange.GetText(-1) -cne 'Read only sample') { throw 'TextBlock selection modes were conflated' }
    $selectable.DocumentRange.FindText('sample', $false, $false).Select()
    if ($selectable.GetSelection()[0].GetText(-1) -cne 'sample') { throw 'Selectable TextBlock did not expose its selection' }
    $secret = Find-Control secret
    if (!$secret.Current.IsPassword -or $secret.Current.Name -like '*private-token*' -or
        $secret.GetCurrentPropertyValue([AutomationElement]::IsTextPatternAvailableProperty)) {
        throw 'Password content is available to a text client'
    }
    $value = $null
    try { $value = $secret.GetCurrentPattern([ValuePattern]::Pattern).Current.Value } catch { }
    if ($value -like '*private-token*') { throw 'ValuePattern exposed a password' }
}

function Test-DocumentPatterns {
    $article = Find-Control article
    $text = $article.GetCurrentPattern([TextPattern]::Pattern)
    $scroll = $article.GetCurrentPattern([ScrollPattern]::Pattern)
    $all = $text.DocumentRange
    $first = $all.FindText('first marker', $false, $false)
    $last = $all.FindText('last marker', $true, $false)
    if (!$first -or !$last -or !$scroll.Current.VerticallyScrollable -or $scroll.Current.VerticalScrollPercent -ne 0 -or
        $scroll.Current.VerticalViewSize -ge 100 -or $scroll.Current.VerticalViewSize -le 0) {
        throw 'Long document ranges or initial ScrollPattern metrics are missing'
    }
    $first.Select()
    $skip = [ScrollPattern]::NoScroll
    $scroll.SetScrollPercent($skip, 100)
    Wait-ForState {
        $visible = ($text.GetVisibleRanges() | ForEach-Object { $_.GetText(-1) }) -join ''
        $scroll.Current.VerticalScrollPercent -ge 99.8 -and $visible.Contains('last marker') -and !$visible.Contains('first marker')
    } 'Document ScrollPattern did not expose the last page of text'
    $first.ScrollIntoView($true)
    Wait-ForState {
        $visible = ($text.GetVisibleRanges() | ForEach-Object { $_.GetText(-1) }) -join ''
        $scroll.Current.VerticalScrollPercent -lt 5 -and $visible.Contains('first marker') -and !$visible.Contains('last marker')
    } 'Range.ScrollIntoView did not return to the first paragraph'
    $last.ScrollIntoView($false)
    Wait-ForState { $scroll.Current.VerticalScrollPercent -gt 90 -and $last.GetBoundingRectangles().Count -gt 0 } 'End of text was not revealed'
    if ($text.GetSelection()[0].GetText(-1) -cne 'first marker') { throw 'Scrolling changed document selection' }
}

$process = Start-Process -FilePath $Executable -PassThru -WindowStyle Hidden
try {
    $deadline = [datetime]::UtcNow.AddSeconds(10)
    do {
        $process.Refresh()
        if ($process.HasExited) { throw "Fixture exited with $($process.ExitCode)" }
        $window = [PatternFixtureWindow]::FindWindow('SunfleckPreview', 'Sunfleck UIA patterns')
        [uint32]$ownerId = 0
        if ($window -ne [IntPtr]::Zero) {
            [void][PatternFixtureWindow]::GetWindowThreadProcessId($window, [ref]$ownerId)
            if ($ownerId -eq $process.Id) { break }
        }
        Start-Sleep -Milliseconds 50
    } while ([datetime]::UtcNow -lt $deadline)
    if ($ownerId -ne $process.Id) { throw 'Fixture HWND missing' }
    $root = [AutomationElement]::FromHandle($window)
    Wait-ForState { Find-Control table } 'DataGrid not ready'
    Test-GridPatterns
    Test-TextPatterns
    Test-DocumentPatterns
    $grid = (Find-Control table).GetCurrentPattern([GridPattern]::Pattern)
    $first = $grid.GetItem(0, 0)
    $old = $first.GetCurrentPattern([ScrollItemPattern]::Pattern)
    (Find-Control reorder).GetCurrentPattern([InvokePattern]::Pattern).Invoke()
    Wait-ForState { $grid.GetItem(0, 0).Current.Name -eq '99' } 'Grid failed to reorder'
    $retired = $false
    try { $old.ScrollIntoView() } catch {
        $failure = $_.Exception.GetBaseException()
        $retired = $failure -is [ElementNotAvailableException] -or $failure.HResult.ToString('X8') -eq '80040201'
        if (!$retired) { throw }
    }
    if (!$retired) { throw 'An old cell provider targeted a different row after sorting' }
    if (![PatternFixtureWindow]::PostMessage($window, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) -or
        !$process.WaitForExit(5000) -or $process.ExitCode) { throw 'Window close failed' }
} finally {
    if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
    $process.Dispose()
}
