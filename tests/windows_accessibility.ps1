param([Parameter(Mandatory)][string]$Executable)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class FixtureWindow {
    [DllImport("user32", CharSet=CharSet.Unicode)]
    public static extern IntPtr FindWindow(string className,string title);
    [DllImport("user32")]
    public static extern uint GetWindowThreadProcessId(IntPtr hwnd,out uint pid);
    [DllImport("user32")]
    public static extern bool PostMessage(IntPtr hwnd,uint message,IntPtr w,IntPtr l);
}
"@
function Invoke-Fixture([string]$mode, [string]$title, [scriptblock]$verify) {
    $process = Start-Process -FilePath $Executable -ArgumentList $mode -PassThru -WindowStyle Hidden
    try {
        $deadline = [datetime]::UtcNow.AddSeconds(10)
        do {
            $process.Refresh()
            if ($process.HasExited) { throw "Fixture exited with $($process.ExitCode)" }
            $window = [FixtureWindow]::FindWindow("SunfleckPreview",$title)
            [uint32]$ownerId = 0
            if ($window -ne [IntPtr]::Zero) {
                [void][FixtureWindow]::GetWindowThreadProcessId($window,[ref]$ownerId)
                if ($ownerId -eq $process.Id) { break }
            }
            Start-Sleep -Milliseconds 50
        } while ([datetime]::UtcNow -lt $deadline)
        if ($ownerId -ne $process.Id) { throw "Fixture HWND missing" }
        $root = [System.Windows.Automation.AutomationElement]::FromHandle($window)
        function Find-Control([string]$id) {
            $condition = New-Object System.Windows.Automation.PropertyCondition(
                [System.Windows.Automation.AutomationElement]::AutomationIdProperty, $id)
            $element = $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$condition)
            if (!$element) { throw "No UI Automation element for $id" }
            $element
        }
        & $verify
        if (![FixtureWindow]::PostMessage($window,0x10,[IntPtr]::Zero,[IntPtr]::Zero) -or !$process.WaitForExit(5000) -or $process.ExitCode) { throw "Window close failed" }
    } finally {
        if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
        $process.Dispose()
    }
}

Invoke-Fixture '--controls' 'Sunfleck UIA acceptance' {
    foreach ($entry in @{fileDrag='Drag two paths'; objectDrag='Drag object'; dropTarget='Drop here'}.GetEnumerator()) {
        $control = Find-Control $entry.Key
        if ($control.Current.Name -ne $entry.Value -or $control.Current.BoundingRectangle.IsEmpty) {
            throw "Missing drag-and-drop fixture control: $($entry.Key)"
        }
    }
    $button = Find-Control apply
    if ($button.Current.Name -ne 'Apply') { throw "Incorrect button name" }
    $button.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    $toggle = (Find-Control enabled).GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
    $toggle.Toggle()
    if ($toggle.Current.ToggleState -ne 'On') { throw "Toggle failed" }
    $edit = (Find-Control editor).GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)
    $edit.SetValue('updated')
    if ($edit.Current.Value -ne 'updated') { throw "SetValue failed" }
    $secret = Find-Control secret
    if (!$secret.Current.IsPassword) { throw "Password role missing" }
    $password = $secret.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)
    $revealed = $null
    try { $revealed = $password.Current.Value } catch {}
    if ($revealed) { throw "Password value exposed" }
    $slider = (Find-Control level).GetCurrentPattern([System.Windows.Automation.RangeValuePattern]::Pattern)
    $slider.SetValue(68)
    if ($slider.Current.Value -ne 68) { throw "Slider value mismatch" }
    $combo = (Find-Control choices).GetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern)
    $combo.Expand()
    if ($combo.Current.ExpandCollapseState -ne 'Expanded') { throw "Expansion failed" }
    $combo.Collapse()
    $tools = Find-Control tools
    if ($tools.Current.ControlType -ne [System.Windows.Automation.ControlType]::ToolBar -or
        $tools.Current.Name -ne 'Document commands') { throw "Command bar group missing" }
    if ((Find-Control save).Current.Name -ne 'Save file' -or
        (Find-Control refresh).Current.Name -ne 'Reload') { throw "Icon or visual button name missing" }
    $state = Find-Control state
    if ($state.Current.ControlType -ne [System.Windows.Automation.ControlType]::Image -or
        $state.Current.Name -ne 'Ready') { throw "Named icon not exposed as an image" }
    $more = Find-Control 'tools.More'
    if ($more.Current.Name -ne 'More actions') { throw "More name missing" }
    $menu = $more.GetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern)
    $pin = $null
    try { $pin = Find-Control pin } catch {}
    if ($pin) { throw "Closed overflow command is accessible" }
    $menu.Expand()
    $deadline = [datetime]::UtcNow.AddSeconds(5)
    do {
        try { $pin = Find-Control pin } catch { Start-Sleep -Milliseconds 20 }
    } while (!$pin -and [datetime]::UtcNow -lt $deadline)
    if (!$pin -or $menu.Current.ExpandCollapseState -ne 'Expanded') { throw "More expansion failed" }
    $pinToggle = $pin.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
    $pinToggle.Toggle()
    if ($menu.Current.ExpandCollapseState -ne 'Collapsed') { throw "Activation left overflow open" }
    $blocked = $false
    try { $pinToggle.Toggle() } catch { $blocked = $true }
    if (!$blocked) { throw "Stale provider invoked a closed overflow command" }
    $menu.Expand()
    $pin = $null
    $deadline = [datetime]::UtcNow.AddSeconds(5)
    do {
        try { $pin = Find-Control pin } catch { Start-Sleep -Milliseconds 20 }
    } while (!$pin -and [datetime]::UtcNow -lt $deadline)
    if (!$pin -or $pin.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Current.ToggleState -ne 'On') {
        throw "Overflow toggle lost its state"
    }
    $menu.Collapse()
    (Find-Control openDialog).GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    $deadline = [datetime]::UtcNow.AddSeconds(5)
    do {
        try { $close = Find-Control closeDialog } catch { Start-Sleep -Milliseconds 20 }
    } while (!$close -and [datetime]::UtcNow -lt $deadline)
    if (!$close) { throw "Modal UI Automation subtree missing" }
    $background = $null
    try { $background = Find-Control apply } catch {}
    if ($background) { throw "Background button is still exposed in a modal dialog" }
    $blocked = $false
    try { $edit.SetValue('blocked') } catch { $blocked = $true }
    if (!$blocked) { throw "A stale UI Automation provider edited the background" }
    $close.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
    if ((Find-Control editor).GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).Current.Value -ne 'updated') {
        throw "Background editor did not survive modal dismissal"
    }
}

function Wait-ForState([scriptblock]$check, [string]$message) {
    $deadline = [datetime]::UtcNow.AddSeconds(3)
    do {
        try { if (& $check) { return } } catch { $reason = $_.Exception.Message }
        Start-Sleep -Milliseconds 20
    } while ([datetime]::UtcNow -lt $deadline)
    throw "$message. $reason"
}

function Assert-ScrollError([string]$expected, [scriptblock]$attempt) {
    try { & $attempt } catch {
        $code = $_.Exception.GetBaseException().HResult.ToString('X8')
        if ($code -ne $expected) { throw "Expected HRESULT $expected, got $code. $_" }
        return
    }
    throw "Scroll request succeeded instead of returning $expected"
}

function Assert-Percent($pattern, [double]$x, [double]$y) {
    $left = $pattern.Current.HorizontalScrollPercent
    $top = $pattern.Current.VerticalScrollPercent
    if ([Math]::Abs($left - $x) -gt 0.2 -or [Math]::Abs($top - $y) -gt 0.2) {
        throw "Expected scroll ($x,$y), got ($left,$top)"
    }
}

Invoke-Fixture '--scroll' 'Sunfleck UIA scroll' {
    $scroll = [System.Windows.Automation.ScrollPattern]::Pattern
    $available = [System.Windows.Automation.AutomationElement]::IsScrollPatternAvailableProperty
    $invoke = [System.Windows.Automation.InvokePattern]::Pattern
    $skip = [System.Windows.Automation.ScrollPattern]::NoScroll
    Wait-ForState { (Find-Control plane).GetCurrentPropertyValue($available) } 'ScrollView unavailable'
    if ((Find-Control fit).GetCurrentPropertyValue($available) -or (Find-Control shrink).GetCurrentPropertyValue($available)) {
        throw 'Unexpected scroll pattern on fitting content or button'
    }
    $plane = (Find-Control plane).GetCurrentPattern($scroll)
    if (!$plane.Current.HorizontallyScrollable -or !$plane.Current.VerticallyScrollable -or
        [Math]::Abs($plane.Current.HorizontalViewSize - 40) -gt 0.5 -or
        [Math]::Abs($plane.Current.VerticalViewSize - 25) -gt 0.5) { throw 'Incorrect ScrollView viewport' }
    Assert-Percent $plane 0 0
    $plane.Scroll('SmallIncrement', 'SmallIncrement')
    $plane.Scroll('SmallIncrement', 'NoAmount')
    Assert-Percent $plane 16 8
    $plane.SetScrollPercent(50, $skip)
    Assert-Percent $plane 50 8
    $plane.Scroll('SmallDecrement', 'LargeIncrement')
    Assert-Percent $plane 42 (8 + 100 / 3)
    Assert-ScrollError '80070057' { $plane.SetScrollPercent(15, 100.5) }
    Assert-ScrollError '80070057' { $plane.SetScrollPercent([double]::NaN, 50) }
    Assert-Percent $plane 42 (8 + 100 / 3)
    $plane.SetScrollPercent(100, 100)
    $plane.Scroll('LargeIncrement', 'SmallIncrement')
    Assert-Percent $plane 100 100
    Wait-ForState { (Find-Control end).Current.Name -eq 'End' } 'End did not become visible'
    Wait-ForState { (Find-Control status).Current.Name -eq 'At end' } 'Programmatic ScrollChanged was lost'
    $plane.Scroll('LargeDecrement', 'LargeDecrement')
    Assert-Percent $plane (100 / 3) (200 / 3)
    $plane.SetScrollPercent(0, 0)
    $plane.Scroll('SmallDecrement', 'SmallDecrement')
    Assert-Percent $plane 0 0

    foreach ($id in 'list', 'tree') {
        $items = (Find-Control $id).GetCurrentPattern($scroll)
        if ($items.Current.HorizontallyScrollable -or !$items.Current.VerticallyScrollable -or
            $items.Current.HorizontalViewSize -ne 100) { throw "Invalid axes on $id" }
        Assert-Percent $items $skip 0
        $items.SetScrollPercent($skip, 100)
        Assert-Percent $items $skip 100
    }
    $last = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::NameProperty, 'last row')
    Wait-ForState { (Find-Control list).FindFirst([System.Windows.Automation.TreeScope]::Descendants, $last) } 'Virtualized list did not realize its last row'
    $table = (Find-Control table).GetCurrentPattern($scroll)
    if ([Math]::Abs($table.Current.HorizontalViewSize - 50) -gt 0.5) { throw 'Frozen column included in grid viewport' }
    $table.SetScrollPercent(100, 100)
    Assert-Percent $table 100 100
    $rtl = (Find-Control rtl).GetCurrentPattern($scroll)
    Assert-Percent $rtl 100 $skip
    $rtl.Scroll('SmallDecrement', 'NoAmount')
    if ($rtl.Current.HorizontalScrollPercent -ge 100) { throw 'RTL decrement did not move toward the right' }
    $rtl.SetScrollPercent(0, $skip)
    Assert-Percent $rtl 0 $skip
    $disabled = (Find-Control disabled).GetCurrentPattern($scroll)
    Assert-ScrollError '80040200' { $disabled.SetScrollPercent($skip, 50) }
    Assert-Percent $disabled $skip 0

    (Find-Control shrink).GetCurrentPattern($invoke).Invoke()
    Wait-ForState { !$plane.Current.VerticallyScrollable } 'Vertical scrollbar did not retire after content shrank'
    Assert-ScrollError '80131509' { $plane.SetScrollPercent(50, 0) }
    Assert-ScrollError '80131509' { $plane.Scroll('SmallIncrement', 'LargeIncrement') }
    Assert-Percent $plane 0 $skip
    (Find-Control open).GetCurrentPattern($invoke).Invoke()
    Wait-ForState { Find-Control dismiss } 'Dialog missing'
    Assert-ScrollError '80040201' { $plane.SetScrollPercent(50, $skip) }
    (Find-Control dismiss).GetCurrentPattern($invoke).Invoke()
    Wait-ForState { Find-Control plane } 'Background not restored'
    Assert-Percent ((Find-Control plane).GetCurrentPattern($scroll)) 0 $skip
}

