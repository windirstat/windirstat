function Read-CHeaderNumericDefines {
    param([Parameter(Mandatory)] [string] $Path)

    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "Required header not found: $Path"
    }

    $defines = [ordered] @{}
    foreach ($line in [System.IO.File]::ReadLines($Path)) {
        if ($line -match '^\s*#define\s+(?<name>[A-Za-z_][A-Za-z0-9_]*)\s+(?<value>(?:0[xX][0-9A-Fa-f]+)|-?\d+)\b') {
            $defines[$Matches.name] = [int]$Matches.value
        }
    }
    return $defines
}

function Get-ResourceId {
    param([string] $Name)
    if (-not $script:ResourceIds.Contains($Name)) {
        throw "Required symbol '$Name' was not found in $ResourceHeaderPath"
    }
    return $script:ResourceIds[$Name]
}

function Start-TestApp {
    param(
        [string[]] $Roots = @(), [object] $Runner, [hashtable] $Settings = @{},
        [string] $Report, [switch] $DuringScan, [string[]] $LanguageLines = @(),
        [int] $Width = 1100, [int] $Height = 760, [switch] $Hidden, [Diagnostics.Process] $Process
    )
    if (-not $Runner) { $Runner = New-TestRunner $Settings $LanguageLines }
    $arguments = if ($Report) { '/loadfrom', [IO.Path]::Combine($script:Context.Root, $Report) } else { $Roots }
    $process = if ($Process) { $Process } else { Start-TestProcess $Runner $arguments -Hidden:$Hidden }
    $app = [pscustomobject]@{
        Process = $process; Runner = $Runner; Window = [IntPtr]::Zero; Roots = $Roots
        ExpectExit = $false; TreeList = [IntPtr]::Zero; ExtensionList = [IntPtr]::Zero
    }
    $script:Context.Apps.Add($app)
    $app.Window = Wait-Until {
        @([TestDesktop]::Windows($process.Id) | Where-Object {
            ($Hidden -or [TestDesktop]::IsWindowVisible($_)) -and [TestDesktop]::Class($_) -like 'WdsWindow.*' -and
            [TestDesktop]::Text($_) -like '*WinDirStat*'
        } | Select-Object -First 1)
    } 'The process creates its main window'
    if (-not $Hidden) {
        [void] [TestDesktop]::ShowWindow($app.Window, 9)
        $screen = [System.Windows.Forms.Screen]::PrimaryScreen.WorkingArea
        [TestDesktop]::Position($app.Window, $screen.Left + 20, $screen.Top + 20,
            [Math]::Min($Width, $screen.Width - 40), [Math]::Min($Height, $screen.Height - 40))
        [TestDesktop]::KeepVisible($app.Window)
        [TestDesktop]::Activate($app.Window, $true)
    }
    if (-not $DuringScan -and ($Roots.Count -or $Report)) {
        Wait-AppIdle $app
        # The main window can be idle before a requested scan starts.
        if ($Roots.Count) {
            Wait-Until { (Get-AppCommandState $app 'ID_SAVE_RESULTS').Enabled } 'The initial scan finishes' | Out-Null
        }
    }
    return $app
}

function Stop-TestApp {
    param([object] $App)
    if ($App.ExpectExit) { return }
    $App.ExpectExit = $true
    if ($App.Process.HasExited) { throw "Application exited before shutdown: exit=$($App.Process.ExitCode)" }
    [void] [TestDesktop]::PostMessage($App.Window, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    if (-not $App.Process.WaitForExit(8000)) {
        $App.Process.Kill($true)
        [void] $App.Process.WaitForExit(5000)
        throw 'Application did not shut down within 8 seconds.'
    }
    if ($App.Process.ExitCode -ne 0) { throw "Application shutdown failed: exit=$($App.Process.ExitCode)" }
}

function Find-MenuCommand {
    param([IntPtr] $Menu, [int] $Id)
    $count = [TestDesktop]::GetMenuItemCount($Menu)
    for ($index = 0; $index -lt $count; ++$index) {
        if ([TestDesktop]::GetMenuItemID($Menu, $index) -eq $Id) {
            return $Menu
        }
        $submenu = [TestDesktop]::GetSubMenu($Menu, $index)
        if ($submenu -eq [IntPtr]::Zero) { continue }
        $item = Find-MenuCommand $submenu $Id
        if ($item) { return $item }
    }
    return $null
}

function Get-AppCommandState {
    param([object] $App, [string] $Symbol)
    $id = Get-ResourceId $Symbol
    $menu = Find-MenuCommand ([TestDesktop]::GetMenu($App.Window)) $id
    if (-not $menu) {
        foreach ($toolbar in [TestDesktop]::Children($App.Window)) {
            if ([TestDesktop]::Class($toolbar) -ne 'ToolbarWindow32' -or
                [TestDesktop]::Message($toolbar, 0x0419, $id).ToInt32() -lt 0) { continue }
            return [pscustomobject]@{
                Enabled = [TestDesktop]::Message($toolbar, 0x0409, $id).ToInt32() -ne 0
                Checked = [TestDesktop]::Message($toolbar, 0x040A, $id).ToInt32() -ne 0
            }
        }
        throw "Command is missing from the application menu and toolbar: $Symbol"
    }
    # Request current enabled and checked states before reading the popup menu.
    [void] [TestDesktop]::Message($App.Window, 0x0117, $menu.ToInt64(), 0)
    $state = [TestDesktop]::GetMenuState($menu, $id, 0)
    return [pscustomobject]@{ Enabled = ($state -band 3) -eq 0; Checked = ($state -band 8) -ne 0 }
}

function Invoke-AppCommand {
    param([object] $App, [string] $Symbol, [switch] $Unchecked, [switch] $Wait)
    $id = Get-ResourceId $Symbol
    $tabName = switch ($Symbol) {
        ID_VIEW_ALL_FILES { 'All Files' }
        ID_VIEW_LARGEST_FILES { 'Largest Files' }
        ID_VIEW_DUPLICATE_FILES { 'Duplicate Files' }
        ID_VIEW_SEARCH_RESULTS { 'Search Results' }
    }
    if (-not $Unchecked -and -not $tabName -and -not (Get-AppCommandState $App $Symbol).Enabled) {
        throw "Cannot invoke a disabled command: $Symbol"
    }
    # Finish selection changes before a synchronous Copy command can read the previous selection.
    $immediate = $Symbol -like 'ID_VIEW_*' -or $Symbol -in 'ID_EDIT_COPY_CLIPBOARD',
        'ID_TREEMAP_SELECT_PARENT', 'ID_TREEMAP_RESELECT_CHILD'
    if ($immediate) { [void] [TestDesktop]::Message($App.Window, 0x0111, $id) }
    elseif (-not [TestDesktop]::PostMessage($App.Window, 0x0111, [IntPtr]$id, [IntPtr]::Zero)) {
        throw "Could not post command: $Symbol"
    }
    if ($tabName) { Wait-AppTab $App $tabName }
    if ($Symbol -like 'ID_VIEW_TREEMAP_*' -or $Symbol -in 'ID_VIEW_FLAMEGRAPH', 'ID_VIEW_SUNBURST') {
        Assert-True (Get-AppCommandState $App $Symbol).Checked "The requested renderer is active ($Symbol)"
        if ([TestDesktop]::IsWindowVisible($App.Window)) {
            $class = switch ($Symbol) {
                ID_VIEW_FLAMEGRAPH { 'WinDirStatFlameGraphClass' }
                ID_VIEW_SUNBURST { 'WinDirStatSunburstClass' }
                default { 'WinDirStatTreeMapClass' }
            }
            Assert-Equal ([TestDesktop]::Class((Get-GraphWindow $App))) $class "The visible pane matches $Symbol"
        }
    }
    if ($Wait) { Wait-AppIdle $App }
}

function Wait-AppIdle {
    param([object] $App, [int] $Seconds = $TimeoutSeconds)
    Wait-Until {
        # Deletions keep a progress window open, hidden while Microsoft's dialogs show their progress
        [TestDesktop]::IsWindowEnabled($App.Window) -and
        [TestDesktop]::Text($App.Window) -notmatch '(?:^| - )(?:Scanning|\d+(?:[.,]\d+)?%)(?: |$)|\(Suspended\)' -and
        -not (Get-AppDialog $App 'IDC_PROGRESS_BAR' -IncludeHidden)
    } 'Scan, deletion, and modal operations finish' -Seconds $Seconds -StableMilliseconds 450 | Out-Null
}

function Wait-AppScanning {
    param([object] $App)
    Wait-Until { (Get-AppCommandState $App 'ID_SCAN_SUSPEND').Enabled } 'The active scan can be suspended' `
        -PollMilliseconds 15 | Out-Null
}

function Get-DialogButton {
    param([IntPtr] $Dialog, [string] $Name)
    foreach ($control in [TestDesktop]::Children($Dialog)) {
        if ([TestDesktop]::Class($control) -eq 'Button' -and [TestDesktop]::IsWindowVisible($control) -and
            [TestDesktop]::ControlText($control).Replace('&', '').Trim() -eq $Name) { return $control }
    }
}

function Get-AppDialog {
    param([object] $App, [string] $Control, [switch] $IncludeHidden, [string] $ButtonName)
    $id = if ($Control) { Get-ResourceId $Control } else { 0 }
    foreach ($window in [TestDesktop]::Windows($App.Process.Id)) {
        if ([TestDesktop]::Class($window) -ne '#32770') { continue }
        if (-not $IncludeHidden -and -not [TestDesktop]::IsWindowVisible($window)) { continue }
        if ($id -and [TestDesktop]::GetDlgItem($window, $id) -eq [IntPtr]::Zero) { continue }
        if ($ButtonName -and -not (Get-DialogButton $window $ButtonName)) { continue }
        return $window
    }
}

function Open-AppDialog {
    param([object] $App, [string] $Command, [string] $Control)
    Invoke-AppCommand $App $Command
    return Wait-Until { Get-AppDialog $App $Control } "Open $Command dialog" -Seconds 20
}

function Close-AppDialog {
    param([IntPtr] $Dialog, [int] $Button = 2, [string] $ButtonName)
    $buttonWindow = if ($ButtonName) {
        Get-DialogButton $Dialog $ButtonName
    } else { [TestDesktop]::GetDlgItem($Dialog, $Button) }
    if (-not $buttonWindow -or $buttonWindow -eq [IntPtr]::Zero) {
        throw "Dialog does not expose button $($ButtonName ? $ButtonName : $Button)"
    }
    [void] [TestDesktop]::PostMessage($buttonWindow, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero)
    Wait-Until { -not [TestDesktop]::IsWindow($Dialog) } 'The dialog closes after the requested action' -Seconds 20 |
        Out-Null
}

function Wait-AppTab {
    param([object] $App, [string] $Name)
    Wait-Until {
        foreach ($tab in [TestDesktop]::Children($App.Window)) {
            if ([TestDesktop]::Class($tab) -ne 'SysTabControl32') { continue }
            $lists = [TestDesktop]::Children($tab).Where({ [TestDesktop]::Class($_) -eq 'SysListView32' }, 'First')
            if (-not $lists.Count) { continue }
            $names = [NativeListViewHelper]::GetTabTexts($tab)
            $index = [TestDesktop]::Message($tab, 0x130B).ToInt32()
            if ($index -ge 0 -and $index -lt $names.Count -and $names[$index].Trim() -eq $Name) { return $true }
        }
    } "The '$Name' results tab becomes active" -StableMilliseconds 150 | Out-Null
}

function Invoke-AppSearch {
    param($App, [string] $Term, [bool] $Folders, [switch] $Regex, [bool] $Files, [int] $MinimumBytes)
    $dialog = Open-AppDialog $App 'ID_SEARCH' 'IDC_SEARCH_TERM'
    [TestDesktop]::SetText((Get-DialogControl $dialog 'IDC_SEARCH_TERM'), $Term)
    if ($Regex) { Set-DialogCheck $dialog 'IDC_SEARCH_REGEX' $true }
    if ($PSBoundParameters.ContainsKey('Files')) { Set-DialogCheck $dialog 'IDC_SEARCH_FILES' $Files }
    if ($PSBoundParameters.ContainsKey('Folders')) { Set-DialogCheck $dialog 'IDC_SEARCH_FOLDERS' $Folders }
    if ($MinimumBytes) {
        [TestDesktop]::SetText((Get-DialogControl $dialog 'IDC_SEARCH_SIZE_MIN'), [string]$MinimumBytes)
        [void][TestDesktop]::Message((Get-DialogControl $dialog 'IDC_SEARCH_SIZE_UNITS'), 0x014E, 0)
    }
    Close-AppDialog $dialog 1
    Get-AppList $App -TabName 'Search Results'
}

function Measure-AppRefresh {
    param($App, [scriptblock] $Complete, [string] $Because)
    $targetWindow = $App.Window
    $timing = [pscustomobject]@{ Total = 0L; Longest = 0L }
    $refreshTimer = [Diagnostics.Stopwatch]::StartNew()
    $responseTimer = [Diagnostics.Stopwatch]::new()
    Invoke-AppCommand $App 'ID_REFRESH_SELECTED'
    Wait-Until {
        $responseTimer.Restart()
        [void][TestDesktop]::Message($targetWindow, 0)
        $done = (& $Complete) -and
            [TestDesktop]::Text($targetWindow) -notmatch '(?:^| - )(?:Scanning|\d+(?:[.,]\d+)?%)(?: |$)'
        $timing.Longest = [Math]::Max($timing.Longest, $responseTimer.ElapsedMilliseconds)
        $done
    } $Because -StableMilliseconds 500 | Out-Null
    $timing.Total = $refreshTimer.ElapsedMilliseconds
    return $timing
}

function Get-AppListWithRow {
    param($App, [string] $Row, [string] $Because)
    Wait-Until {
        foreach ($control in [TestDesktop]::Children($App.Window)) {
            if ([TestDesktop]::Class($control) -eq 'SysListView32' -and
                [Array]::IndexOf([NativeListViewHelper]::GetItemTexts($control), $Row) -ge 0) { return $control }
        }
    } $Because
}

function Get-AppListPaths {
    param([IntPtr] $List)
    return ,@([NativeListViewHelper]::GetItemTexts($List) | Where-Object { [IO.Path]::IsPathFullyQualified($_) })
}

function Get-AppList {
    param([object] $App, [switch] $AllFiles, [string] $TabName)
    if ($TabName) { Wait-AppTab $App $TabName }
    if ($AllFiles) {
        Invoke-AppCommand $App 'ID_VIEW_ALL_FILES'
        $rootNames = @($App.Roots | ForEach-Object { [IO.Path]::GetFileName($_.TrimEnd('\')) })
        $tree = Wait-Until {
            foreach ($list in [NativeListViewHelper]::GetVisibleListViews($App.Window)) {
                $texts = [NativeListViewHelper]::GetItemTexts($list)
                if ($texts.Where({ $_ -in $rootNames -or $_ -in $App.Roots }, 'First').Count) { return $list }
            }
        } 'The All Files list exposes its scanned root'
        $App.TreeList = [IntPtr]$tree
        $extension = [NativeListViewHelper]::GetVisibleListViewsIncludingEmpty($App.Window) |
            Where-Object { $_ -ne $App.TreeList } | Select-Object -First 1
        $App.ExtensionList = if ($null -eq $extension) { [IntPtr]::Zero } else { [IntPtr]$extension }
        return $App.TreeList
    }
    return Wait-Until {
        $lists = @([NativeListViewHelper]::GetVisibleListViewsIncludingEmpty($App.Window) |
            Where-Object { $_ -ne $App.ExtensionList })
        if ($lists.Count -eq 1) { return $lists[0] }
    } 'Exactly one results list is active'
}

function Find-AppRow {
    param([IntPtr] $List, [string] $Name, [switch] $Optional,
        [string[]] $Texts = [NativeListViewHelper]::GetItemTexts($List))
    $leaf = if ($Name.Contains('\')) { [IO.Path]::GetFileName($Name.TrimEnd('\')) }
    $matches = @(for ($index = 0; $index -lt $texts.Length; ++$index) {
        if ([string]::Equals($texts[$index], $Name, [StringComparison]::OrdinalIgnoreCase) -or
            ($leaf -and [string]::Equals($texts[$index], $leaf, [StringComparison]::OrdinalIgnoreCase))) { $index }
    })
    if ($matches.Count -eq 1) { return [int]$matches[0] }
    if ($Optional -and -not $matches.Count) { return -1 }
    throw "Expected one row '$Name', found $($matches.Count). Rows: $($texts -join '; ')"
}

function Select-AppRows {
    param([object] $App, [IntPtr] $List, [string[]] $Names)
    $visible = [TestDesktop]::IsWindowVisible($App.Window)
    Wait-Until {
        if ($visible) { [TestDesktop]::Activate($App.Window) }
        if ([TestDesktop]::Focus($App.Window) -eq $List) { return $true }
        [NativeListViewHelper]::FocusListView($List) -and
            (-not $visible -or [TestDesktop]::Focus($App.Window) -eq $List)
    } "Focus list $List before selecting '$($Names[0])'" -Seconds 5 | Out-Null
    $texts = [NativeListViewHelper]::GetItemTexts($List)
    $indices = @(foreach ($name in $Names) { Find-AppRow $List $name -Texts $texts })
    if (-not [NativeListViewHelper]::SelectItems($List, [int[]]$indices)) {
        throw "Could not select rows $($indices -join ', ') in list $List for $($Names -join '; ')"
    }
    # Hidden lists receive logical focus but can lose keyboard focus when the input queues detach.
    Wait-Until {
        if ($visible -and [TestDesktop]::Focus($App.Window) -ne $List -and
            [TestDesktop]::GetForegroundWindow() -ne $App.Window) {
            [TestDesktop]::Activate($App.Window)
        }
        [NativeListViewHelper]::GetSelectedCount($List) -eq $Names.Count -and
        (-not $visible -or [TestDesktop]::Focus($App.Window) -eq $List)
    } "Select $($Names.Count) rows starting with '$($Names[0])' in list $List (visible=$visible)" `
        -StableMilliseconds 150 | Out-Null
}

function Expand-AppDirectory {
    param([object] $App, [IntPtr] $List, [string] $Name, [string] $Child)
    if ($Child -and (Find-AppRow $List $Child -Optional) -ge 0) { return }
    Select-AppRows $App $List @($Name)
    if ([TestDesktop]::IsWindowVisible($App.Window)) {
        [void] [NativeListViewHelper]::PostRight($List)
    } else {
        # Dispatch directly to the hidden tree without relying on keyboard routing.
        [void] [TestDesktop]::Message($List, 0x0100, 0x27)
    }
    Wait-Until { (Find-AppRow $List $Child -Optional) -ge 0 } "Expanding '$Name' reveals '$Child'" |
        Out-Null
}

function Expand-AppGroups {
    param([object] $App, [IntPtr] $List, [string[]] $Paths)
    $expanded = [System.Collections.Generic.HashSet[string]]::new()
    Wait-Until {
        $texts = [NativeListViewHelper]::GetItemTexts($List)
        if (-not $Paths.Where({ $_ -notin $texts }, 'First').Count) { return $true }
        foreach ($name in $texts) {
            if ($name -in $Paths -or -not $expanded.Add($name)) { continue }
            Select-AppRows $App $List @($name)
            [void] [NativeListViewHelper]::PostRight($List)
            return $false
        }
        return $false
    } 'Expanding duplicate groups exposes each requested file path' | Out-Null
}

function Invoke-AppKeys {
    param([object] $App, [string] $Keys, [IntPtr] $Window = $App.Window)
    [TestDesktop]::Activate($Window)
    Wait-Until { [TestDesktop]::GetForegroundWindow() -eq $Window } 'The target window owns foreground keyboard input' |
        Out-Null
    [TestDesktop]::TypeKeys($Keys)
}

function Select-SettingsPage {
    param([IntPtr] $Dialog, [string] $Name)
    $tab = [TestDesktop]::GetDlgItem($Dialog, 0xCAFE)
    $names = [NativeListViewHelper]::GetTabTexts($tab)
    $index = [Array]::FindIndex($names, [Predicate[string]]{ param($Label); $Label.Trim() -eq $Name })
    if ($index -lt 0) { throw "Settings tab '$Name' is missing. Tabs: $($names -join '; ')" }

    # TCM_SETCURFOCUS selects the page without relying on the painted tab positions.
    [void][TestDesktop]::Message($tab, 0x1330, $index)
    Wait-Until { [TestDesktop]::Message($tab, 0x130B).ToInt32() -eq $index } "Settings tab '$Name' becomes active" |
        Out-Null
}

function Assert-CloudConnectionFields {
    param([IntPtr] $Dialog, [string] $Provider, [hashtable] $Values, [string[]] $Required)
    foreach ($entry in $Values.GetEnumerator()) {
        [TestDesktop]::SetText((Get-DialogControl $Dialog $entry.Key), $entry.Value)
    }
    foreach ($control in $Required) {
        $field = Get-DialogControl $Dialog $control
        [TestDesktop]::SetText($field, '')
        Assert-True (-not [TestDesktop]::IsWindowEnabled([TestDesktop]::GetDlgItem($Dialog, 1))) `
            'Connections require an explicit endpoint and credentials even with valid environment defaults'
        [TestDesktop]::SetText($field, $Values[$control])
    }
    Assert-True ([TestDesktop]::IsWindowEnabled([TestDesktop]::GetDlgItem($Dialog, 1))) `
        'Connections accept supplied settings and credentials'
    Select-CloudProvider $Dialog ($Provider -eq 'S3' ? 'WebDAV' : 'S3')
    Assert-True (-not [TestDesktop]::IsWindowEnabled([TestDesktop]::GetDlgItem($Dialog, 1))) `
        'An incomplete provider cannot confirm another provider connection'
    Select-CloudProvider $Dialog $Provider
    foreach ($entry in $Values.GetEnumerator()) {
        if ($entry.Key -in 'IDC_REMOTE_SECRET', 'IDC_S3_TOKEN') { continue }
        Assert-Equal ([TestDesktop]::ControlText((Get-DialogControl $Dialog $entry.Key))) $entry.Value `
            'Switching providers preserves unfinished connection fields'
    }
    Assert-True ([TestDesktop]::IsWindowEnabled([TestDesktop]::GetDlgItem($Dialog, 1))) `
        'Returning to a valid source restores confirmation'
}

function Select-CloudProvider {
    param([IntPtr] $Dialog, [string] $Name)
    $provider = Get-DialogControl $Dialog 'IDC_REMOTE_PROVIDER'
    $index = @('S3', 'Azure Blob', 'WebDAV').IndexOf($Name)
    if ($index -lt 0) { throw "Unknown cloud provider: $Name" }
    [void][TestDesktop]::Message($provider, 0x014E, $index)
    [void][TestDesktop]::Message($Dialog, 0x0111,
        ((1 -shl 16) -bor (Get-ResourceId 'IDC_REMOTE_PROVIDER')), $provider.ToInt64())
    Wait-Until { [TestDesktop]::Message($provider, 0x0147).ToInt32() -eq $index } `
        'The cloud provider becomes active' | Out-Null
}

function Invoke-CloudAction {
    param([IntPtr] $Dialog, [string] $Control, [string] $VisibleControl)
    $button = if ($Control -eq 'IDOK') { [TestDesktop]::GetDlgItem($Dialog, 1) }
        else { Get-DialogControl $Dialog $Control }
    [void][TestDesktop]::Message($button, 0x00F5)
    if ($VisibleControl) { [void](Get-DialogControl $Dialog $VisibleControl) }
}

function Open-CloudConnection {
    param([object] $App, [IntPtr] $Picker, [string] $Action = 'IDC_REMOTE_NEW')
    $button = if ($Action -eq 'IDOK') { [TestDesktop]::GetDlgItem($Picker, 1) }
        else { Get-DialogControl $Picker $Action }
    [void][TestDesktop]::PostMessage($button, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero)
    return Wait-Until { Get-AppDialog $App 'IDC_REMOTE_PROVIDER' } 'The cloud connection editor opens'
}

function Select-CloudRecent {
    param([IntPtr] $Dialog, [int] $Index)
    $list = Get-DialogControl $Dialog 'IDC_REMOTE_RECENT'
    Assert-True ([NativeListViewHelper]::SelectItems($list, [int[]]@($Index))) `
        'The requested recent connection is selected'
}

function Get-DialogControl {
    param([IntPtr] $Dialog, [string] $Symbol)
    $id = Get-ResourceId $Symbol
    return Wait-Until {
        $controls = @([TestDesktop]::Children($Dialog) | Where-Object {
            [TestDesktop]::GetDlgCtrlID($_) -eq $id -and [TestDesktop]::IsWindowVisible($_)
        })
        if ($controls.Count -gt 1) { throw "Expected one visible control $Symbol, found $($controls.Count)" }
        if ($controls.Count -eq 1) { return $controls[0] }
    } "Control $Symbol becomes visible"
}

function Set-DialogCheck {
    param([IntPtr] $Dialog, [string] $Symbol, [bool] $Checked)
    $control = Get-DialogControl $Dialog $Symbol
    if ([TestDesktop]::Message($control, 0x00F0).ToInt32() -eq [int]$Checked) { return }
    [void] [TestDesktop]::Message($control, 0x00F5)
}

function Select-AppReportPath {
    param([object] $App, [string] $Command, [string] $Path)
    $dialog = Open-AppDialog $App $Command
    $edit = Wait-Until {
        @([TestDesktop]::Children($dialog) | Where-Object {
            [TestDesktop]::Class($_) -eq 'Edit' -and [TestDesktop]::IsWindowVisible($_) -and
            [TestDesktop]::GetDlgCtrlID($_) -in @(1001, 1148, 1152)
        } | Select-Object -First 1)
    } 'The file picker exposes its native filename field'
    [TestDesktop]::SetText($edit, $Path)
    Wait-Until { [TestDesktop]::ControlText($edit) -eq $Path } `
        'The file picker accepts the exact report path' | Out-Null
    Close-AppDialog $dialog 1
    Wait-AppIdle $App
}

function Save-AppReport {
    param([object] $App, [string] $Name = 'ui-export', [string] $Command = 'ID_SAVE_RESULTS', [string] $Format = 'csv')
    $path = Join-Path $script:Context.Root "$Name.$Format"
    if (Test-Path -LiteralPath $path) { throw "Report already exists: $path" }
    Select-AppReportPath $App $Command $path
    Wait-Until { Test-Path -LiteralPath $path -PathType Leaf } 'The UI export writes its report' | Out-Null
    return Read-ScanReport $path
}

function Get-GraphWindow {
    param([object] $App)
    return Wait-Until {
        @([TestDesktop]::Children($App.Window) | Where-Object {
            [TestDesktop]::IsWindowVisible($_) -and
            [TestDesktop]::Class($_) -in
                @('WinDirStatTreeMapClass', 'WinDirStatFlameGraphClass', 'WinDirStatSunburstClass')
        } | Select-Object -First 1)
    } 'A visualization pane is visible'
}

function Save-Frame {
    param([TestFrame] $Frame, [string] $Path)
    $bitmap = [Drawing.Bitmap]::new($Frame.Width, $Frame.Height, [Drawing.Imaging.PixelFormat]::Format32bppRgb)
    try {
        $data = $bitmap.LockBits([Drawing.Rectangle]::new(0, 0, $Frame.Width, $Frame.Height),
            [Drawing.Imaging.ImageLockMode]::WriteOnly, [Drawing.Imaging.PixelFormat]::Format32bppRgb)
        try { [Runtime.InteropServices.Marshal]::Copy($Frame.Pixels, 0, $data.Scan0, $Frame.Pixels.Length) }
        finally { $bitmap.UnlockBits($data) }
        $bitmap.Save($Path, [Drawing.Imaging.ImageFormat]::Png)
    } finally { $bitmap.Dispose() }
}

function Get-StableFrame {
    param([IntPtr] $Window, [string] $Name = 'render', [switch] $AllowOcclusion)
    $state = @{ Previous = $null }
    Wait-Until {
        $frame = [TestDesktop]::Capture($Window, $AllowOcclusion.IsPresent)
        $stable = $state.Previous -and [TestDesktop]::Difference($state.Previous, $frame) -eq 0
        $state.Previous = $frame
        return $stable
    } "$Name pixels become stable" -StableMilliseconds 300 | Out-Null
    return $state.Previous
}

function Assert-FrameEqual {
    param([TestFrame] $Expected, [TestFrame] $Actual, [string] $Because, [string] $Name = 'repaint')
    $fraction = [TestDesktop]::Difference($Expected, $Actual)
    $equal = $fraction -le 0.001
    if (-not $equal) {
        Save-Frame $Expected (Join-Path $script:Context.Root "$Name-expected.png")
        Save-Frame $Actual (Join-Path $script:Context.Root "$Name-actual.png")
    }
    Assert-True $equal "$Because (changed pixels=$($fraction.ToString('P3')))"
}

function Assert-GraphRendered {
    param([object] $App)
    $frame = Get-StableFrame (Get-GraphWindow $App)
    Assert-True ([TestDesktop]::ColorCount($frame) -gt 24) 'The graph contains more than 24 distinct colors'
    return $frame
}
