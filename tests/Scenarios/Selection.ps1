function Preserve-TestClipboard {
    $previous = [System.Windows.Forms.Clipboard]::GetDataObject()
    $clipboard = [System.Windows.Forms.DataObject]::new()
    if ($previous) {
        foreach ($format in $previous.GetFormats($false)) {
            $value = $previous.GetData($format, $false)
            if ($null -ne $value) { $clipboard.SetData($format, $false, $value) }
        }
    }
    Add-Cleanup 'Restore clipboard' {
        param($Previous)
        if ($Previous) { [System.Windows.Forms.Clipboard]::SetDataObject($Previous, $true) }
        else { [System.Windows.Forms.Clipboard]::Clear() }
    } @($clipboard)
}

function Test-ContextSelection {
    param($Context, $Case)
    Preserve-TestClipboard
    $root = New-TestTree
    $app = Start-TestApp @($root)
    $list = Get-AppList $app -AllFiles
    Expand-AppDirectory $app $list 'alpha' -Child 'selected-a.bin'
    Select-AppRows $app $list @('selected-a.bin', 'selected-b.bin')
    [void] [NativeListViewHelper]::PostContextMenu($list)
    Wait-Until {
        @([TestDesktop]::Windows($app.Process.Id) | Where-Object { [TestDesktop]::Class($_) -eq '#32768' }).Count -gt 0
    } 'The keyboard context menu opens for the current selection' | Out-Null
    Assert-Equal ([NativeListViewHelper]::GetSelectedCount($list)) 2 `
        'Opening a keyboard context menu preserves the multi-selection'
    Invoke-AppKeys $app '{ESC}'
    Wait-Until {
        @([TestDesktop]::Windows($app.Process.Id) | Where-Object { [TestDesktop]::Class($_) -eq '#32768' }).Count -eq 0
    } 'Cancelling the context menu releases its menu loop' | Out-Null
    Invoke-AppCommand $app 'ID_EDIT_COPY_CLIPBOARD'
    $expected = @((Join-Path $root 'alpha\selected-a.bin'), (Join-Path $root 'alpha\selected-b.bin') | Sort-Object)
    Wait-Until {
        $text = [System.Windows.Forms.Clipboard]::GetText()
        $text.Contains('selected-a.bin') -and $text.Contains('selected-b.bin')
    } 'Copy Path receives the preserved context selection' | Out-Null
    Assert-Sequence @([System.Windows.Forms.Clipboard]::GetText() -split '\r?\n' | Sort-Object) $expected `
        'Context selection routes both exact paths to the clipboard'
    Assert-Equal ([TestDesktop]::CaptureOwner($app.Window)) ([IntPtr]::Zero) `
        'Cancelling the popup does not retain mouse capture'
}

function Test-ListDragSelect {
    param($Context, $Case)
    $root = $Context.Fixture
    $names = @('a.wdsa', 'b.wdsb', 'c.wdsc', 'd.wdsd')
    for ($i = 0; $i -lt $names.Count; ++$i) {
        New-TestFile (Join-Path $root $names[$i]) (8192 - $i * 1024) | Out-Null
    }
    $app = Start-TestApp @($root) -Settings @{ TreeMapView = @{ TreeMapUseLogicalSize = 0 } }
    $list = Get-AppList $app -AllFiles
    $rows = @($names | ForEach-Object { Find-AppRow $list $_ } | Sort-Object)
    [TestDesktop]::Expose($list)

    function Invoke-Drag([IntPtr] $Target, [int[]] $Indices, [switch] $Control, [switch] $Shift, [Action[int]] $AfterPoint) {
        $pts = [int[][]]@($Indices | ForEach-Object { ,([NativeListViewHelper]::GetItemScreenCenter($Target, $_)) })
        $modifier = if ($Control) { 0x11 } elseif ($Shift) { 0x10 } else { 0 }
        [TestDesktop]::DragPoints($Target, $pts, $modifier, $AfterPoint)
    }
    function Wait-Selection([IntPtr] $Target, [int[]] $Expected, [string] $Reason) {
        $want = $Expected -join ','
        Wait-Until { ([NativeListViewHelper]::GetSelectedIndices($Target) -join ',') -eq $want } $Reason -Seconds 5 | Out-Null
    }

    # Plain drag sweep A -> C and backtrack -> B selects {A, B} and deselects C.
    Invoke-Drag $list @($rows[0], $rows[2], $rows[1])
    Wait-Selection $list @($rows[0], $rows[1]) 'Plain drag sweep and backtrack selects only the final span'

    # Ctrl+drag sweep C -> D -> C preserves {A, B}, adds C, and restores D.
    Invoke-Drag $list @($rows[2], $rows[3], $rows[2]) -Control
    Wait-Selection $list @($rows[0], $rows[1], $rows[2]) 'Ctrl+drag sweep preserves existing selection and restores backtracked rows'

    # Ctrl+click deselect non-regression on B leaves {A, C}.
    Invoke-Drag $list @($rows[1]) -Control
    Wait-Selection $list @($rows[0], $rows[2]) 'Ctrl+click on a selected row toggles only that row off'

    # Ctrl+drag across mixed selection A -> C inverts each row, leaving only {B}.
    Invoke-Drag $list @($rows[0], $rows[2]) -Control
    Wait-Selection $list @($rows[1]) 'Ctrl+drag inverts each swept row individually'

    # Wait for the posted selection change to prune the children before reversing direction.
    $checkParent = {
        param($step)
        if ($step -eq 1) { Wait-Selection $list @(0) 'Only the scan root is selected while dragging over it' }
    }
    Invoke-Drag $list @($rows[1], 0, $rows[1]) -AfterPoint $checkParent
    Wait-Selection $list @($rows[1]) 'Backtracking from the parent restores the starting child'

    Invoke-Drag $list @($rows[2], 0, $rows[0]) -Shift -AfterPoint $checkParent
    Wait-Selection $list @($rows[0], $rows[1]) 'Shift-drag keeps the original anchor across the parent'

    Invoke-Drag $list @($rows[3])
    Invoke-Drag $list @($rows[0], 0, $rows[0]) -Control -AfterPoint $checkParent
    Wait-Selection $list @($rows[0], $rows[3]) 'Ctrl-drag restores selected siblings outside the swept range'

    Wait-Until { [TestDesktop]::CaptureOwner($app.Window) -eq [IntPtr]::Zero } `
        'Releasing drag-selection does not retain mouse capture' -Seconds 5 | Out-Null

    # Switching size modes sorts the rows without changing their count. Move again before mouse-up.
    $texts = [NativeListViewHelper]::GetItemTexts($list)
    $selectedNames = @($texts[$rows[0]], $texts[$rows[1]])
    Invoke-Drag $list @($rows[1], $rows[0], $rows[3]) -AfterPoint {
        param($step)
        if ($step -ne 1) { return }
        Wait-Selection $list @($rows[0], $rows[1]) 'The drag selects two files before the sort'
        Assert-Equal ([TestDesktop]::CaptureOwner($app.Window)) $list 'Drag owns capture before sorting'
        [void][TestDesktop]::Message($app.Window, 0x0111, (Get-ResourceId 'ID_TREEMAP_LOGICAL_SIZE'))
        Assert-Equal ([TestDesktop]::CaptureOwner($app.Window)) ([IntPtr]::Zero) 'Sorting ends the drag before mouse-up'
    }
    $expected = @($selectedNames | ForEach-Object { Find-AppRow $list $_ } | Sort-Object)
    Wait-Selection $list $expected 'Moving after a sort keeps the same files selected'

    # LVS_SINGLESEL opt-out on ExtensionList selects only the clicked row.
    $extList = $app.ExtensionList
    Invoke-Drag $extList @(0, 2)
    Wait-Until { [NativeListViewHelper]::GetSelectedCount($extList) -eq 1 } `
        'Single-select list views ignore click-and-drag multi-selection' | Out-Null
}

function Test-ListIncrementalSearch {
    param($Context, $Case)
    $root = $Context.Fixture
    $names = 'qalpha.bin', 'qbeta.bin', 'qbravo.bin', 'qbrisk.bin', '😀.bin',
        'p alpha\a', 'p beta\b', 'p-b.bin', 'pp.bin'
    for ($i = 0; $i -lt $names.Count; ++$i) {
        New-TestFile (Join-Path $root $names[$i]) (4096 * ($names.Count - $i)) | Out-Null
    }
    $app = Start-TestApp @($root)
    $list = Get-AppList $app -AllFiles
    $count = [NativeListViewHelper]::GetItemCount($list)

    function Test-TypedRow([string] $Keys, [string] $Name) {
        $row = Find-AppRow $list $Name
        Invoke-AppKeys $app $Keys
        Wait-Until { ([NativeListViewHelper]::GetSelectedIndices($list) -join ',') -eq "$row" } `
            "Typing '$Keys' selects only $Name" -Seconds 5 | Out-Null
        Assert-Equal ([TestDesktop]::Message($list, 0x100C, -1, 1).ToInt32()) $row "Typing '$Keys' focuses $Name"
    }

    # Start on a focused row with a different file selected.
    Select-AppRows $app $list @('qalpha.bin')
    [TestDesktop]::Activate($app.Window, $true)
    Invoke-AppKeys $app '^{DOWN}'
    $beta = Find-AppRow $list 'qbeta.bin'
    Wait-Until { [TestDesktop]::Message($list, 0x100C, -1, 1).ToInt32() -eq $beta } 'Ctrl+Down moves focus' | Out-Null
    Assert-Sequence ([NativeListViewHelper]::GetSelectedIndices($list)) @((Find-AppRow $list 'qalpha.bin')) `
        'Ctrl+Down leaves the first file selected'
    Test-TypedRow 'Q' 'qbeta.bin'
    Test-TypedRow 'BR' 'qbravo.bin'
    Test-TypedRow 'i' 'qbrisk.bin'
    Test-TypedRow '{BACKSPACE}a' 'qbravo.bin'

    # After expiry, cycle through the matches, wrap and narrow the effective prefix.
    Start-Sleep -Milliseconds 1150
    Test-TypedRow 'qq' 'qbrisk.bin'
    Test-TypedRow 'q' 'qalpha.bin'
    Test-TypedRow 'br' 'qbravo.bin'

    # Exercise actual keydown handling for Space and minus, including the tree and zoom shortcuts.
    Start-Sleep -Milliseconds 1150
    Test-TypedRow '😀' '😀.bin'
    Test-TypedRow '{BACKSPACE}p' 'p alpha'
    Test-TypedRow '{SPACE}b' 'p beta'
    Assert-Equal ([NativeListViewHelper]::GetItemCount($list)) $count 'Typing a space leaves folders collapsed'
    Test-TypedRow '{BACKSPACE}{BACKSPACE}p' 'pp.bin'
    Test-TypedRow '{BACKSPACE}{SUBTRACT}b' 'p-b.bin'
}

function Test-GraphDeselect {
    param($Context, $Case)
    New-TestFile (Join-Path $Context.Fixture 'large.bin') 1MB | Out-Null
    New-TestFile (Join-Path $Context.Fixture 'small.txt') 4096 | Out-Null
    $app = Start-TestApp @($Context.Fixture)
    $list = Get-AppList $app -AllFiles
    Invoke-AppCommand $app 'ID_VIEW_TREEMAP_ROWS'
    $graph = Get-GraphWindow $app
    Select-AppRows $app $list @('large.bin', 'small.txt')
    Get-StableFrame $graph | Out-Null
    [TestDesktop]::CtrlClickCenter($graph)
    Wait-Until { [NativeListViewHelper]::GetSelectedCount($list) -eq 1 } 'Ctrl-click deselects the large tile' |
        Out-Null
    Assert-Equal ([TestDesktop]::Message($list, 0x102C, (Find-AppRow $list 'small.txt'), 2).ToInt32()) 2 `
        'Ctrl-clicking a selected tile leaves the other file selected in the tree'
}

function Test-SameNameNavigation {
    param($Context, $Case)
    Preserve-TestClipboard
    $root = New-TestTree
    $app = Start-TestApp @($root)
    $list = Get-AppList $app -AllFiles
    foreach ($branch in 'alpha', 'beta') {
        $expected = Join-Path $root "$branch\same-name.bin"
        Invoke-AppCommand $app 'ID_VIEW_LARGEST_FILES'
        Select-AppRows $app (Get-AppList $app) @($expected)
        Invoke-AppKeys $app '^t'
        Wait-AppTab $app 'All Files'
        Assert-Equal ([TestDesktop]::Focus($app.Window)) $list 'Select in All Files focuses the tree'
        Invoke-AppCommand $app 'ID_EDIT_COPY_CLIPBOARD'
        Wait-Until { [System.Windows.Forms.Clipboard]::GetText() -eq $expected } `
            'Copy Path resolves the selected branch identity' |
            Out-Null
        Assert-Equal ([System.Windows.Forms.Clipboard]::GetText()) $expected `
            'Identical display names retain different filesystem identities'
        Select-AppRows $app $list @($branch)
        [void] [TestDesktop]::PostMessage($list, 0x0100, [IntPtr]0x25, [IntPtr]::Zero)
        [void] [TestDesktop]::PostMessage($list, 0x0101, [IntPtr]0x25, [IntPtr]::Zero)
        Wait-Until { (Find-AppRow $list 'same-name.bin' -Optional) -eq -1 } `
            'Collapsing a branch removes only its visible child rows' |
            Out-Null
    }
}

function Test-GroupFiles {
    param($Context, $Case)
    Preserve-TestClipboard
    $root = $Context.Fixture
    $large = New-TestFile (Join-Path $root 'large.bin') 32768 1
    $small = New-TestFile (Join-Path $root 'small.bin') 8192 2
    New-TestFile (Join-Path $root 'folder\inner.bin') 4096 3 | Out-Null
    $app = Start-TestApp @($root) -Hidden -Settings @{ FileTreeView = @{ GroupFiles = 1 } }
    $list = Get-AppListWithRow $app '<Files>' 'The scanned root lists its files under a <Files> node'
    $rows = { @([NativeListViewHelper]::GetItemTexts($list)) }
    $fileCount = { [NativeListViewHelper]::GetItemTexts($list, 6)[(Find-AppRow $list '<Files>')] }
    $copied = {
        param([string[]] $Expected, [string] $Because)
        # Consecutive selections have different paths, so each copy can be checked without first writing a marker.
        Invoke-AppCommand $app 'ID_EDIT_COPY_CLIPBOARD'
        $sorted = ($Expected | Sort-Object) -join '|'
        Wait-Until {
            $lines = [System.Windows.Forms.Clipboard]::GetText() -split '\r?\n' | Where-Object { $_ } | Sort-Object
            (@($lines) -join '|') -eq $sorted
        } $Because | Out-Null
    }
    Assert-Sequence (& $rows) @($root, '<Files>', 'folder') `
        'A collapsed <Files> node sorts with folders and hides its files'
    Assert-Equal (& $fileCount) '2' 'The <Files> node counts the files it groups'

    Select-AppRows $app $list @('<Files>')
    & $copied @($large, $small) 'Selecting a <Files> node selects the files it groups'
    Invoke-AppCommand $app 'ID_TREEMAP_SELECT_PARENT'
    & $copied $root 'Selecting the parent of a <Files> node with several files selects its folder'
    Invoke-AppCommand $app 'ID_TREEMAP_RESELECT_CHILD'
    & $copied @($large, $small) 'Reselecting the child of the folder selects its <Files> node again'
    [void][NativeListViewHelper]::PostRight($list)
    Wait-Until { (Find-AppRow $list 'small.bin' -Optional) -ge 0 } 'Expanding <Files> reveals its files' | Out-Null
    Assert-Sequence (& $rows) @($root, '<Files>', 'large.bin', 'small.bin', 'folder') `
        'Grouped files sort beneath their <Files> node'
    Select-AppRows $app $list @('<Files>', 'folder')
    & $copied @($large, $small, (Join-Path $root 'folder')) 'A <Files> node adds its files to a mixed selection'
    # The file is deselected as soon as its selected <Files> node is noticed, so skip the selection check
    $overlap = [int[]]@((Find-AppRow $list '<Files>'), (Find-AppRow $list 'small.bin'))
    [void][NativeListViewHelper]::SelectItems($list, $overlap)
    Wait-Until { [NativeListViewHelper]::GetSelectedCount($list) -eq 1 } `
        'A file inside a selected <Files> node is deselected' | Out-Null
    & $copied @($large, $small) 'Selecting a <Files> node and one of its files lists each file once'
    Select-AppRows $app $list @('small.bin')
    & $copied $small 'A grouped file keeps its filesystem identity'

    [IO.File]::Delete($small)
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Assert-Sequence (& $rows) @($root, '<Files>', 'large.bin', 'folder') `
        'Refreshing a deleted grouped file removes its row'
    Assert-Equal (& $fileCount) '1' 'The <Files> node recounts its remaining files'

    # Reselecting a child expands the folder and its <Files> node again
    Select-AppRows $app $list @('large.bin')
    Invoke-AppCommand $app 'ID_TREEMAP_SELECT_PARENT'
    Wait-Until { (Get-AppCommandState $app 'ID_TREEMAP_RESELECT_CHILD').Enabled } `
        'Selecting the parent records the child' | Out-Null
    [void] [TestDesktop]::PostMessage($list, 0x0100, [IntPtr]0x25, [IntPtr]::Zero)
    [void] [TestDesktop]::PostMessage($list, 0x0101, [IntPtr]0x25, [IntPtr]::Zero)
    Wait-Until { [NativeListViewHelper]::GetItemCount($list) -eq 1 } 'Only the collapsed root is shown' | Out-Null
    Invoke-AppCommand $app 'ID_TREEMAP_RESELECT_CHILD'
    Wait-Until { (Find-AppRow $list 'large.bin' -Optional) -ge 0 } 'Reselecting a grouped file reveals it' | Out-Null
    & $copied $large 'Reselecting a grouped file selects it'

    [IO.File]::Delete($large)
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Assert-Sequence (& $rows) @($root, 'folder') 'Removing the last grouped file removes its <Files> node'

    New-TestFile (Join-Path $root 'later.bin') 16384 4 | Out-Null
    Select-AppRows $app $list @($root)
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Assert-Sequence (& $rows) @($root, '<Files>', 'folder') 'Refreshed files are grouped under a <Files> node again'
    Assert-Equal (& $fileCount) '1' 'The restored <Files> node counts the refreshed files'
}

function Test-GroupFilesSetting {
    param($Context, $Case)
    $root = $Context.Fixture
    New-TestFile (Join-Path $root 'loose.bin') 16384 1 | Out-Null
    New-TestFile (Join-Path $root 'folder\inner.bin') 4096 2 | Out-Null
    $app = Start-TestApp @($root)
    $list = Get-AppList $app -AllFiles
    $rows = { @([NativeListViewHelper]::GetItemTexts($list)) -join '|' }
    Assert-Equal (& $rows) "$root|loose.bin|folder" 'Files are listed directly by default'
    foreach ($group in $true, $false) {
        $settings = Open-AppDialog $app 'ID_CONFIGURE'
        Select-SettingsPage $settings 'Folder List'
        Set-DialogCheck $settings 'IDC_GROUPFILES' $group
        Close-AppDialog $settings 1
        $expected = if ($group) { "$root|<Files>|folder" } else { "$root|loose.bin|folder" }
        Wait-Until { (& $rows) -eq $expected } 'Changing the setting regroups the expanded folder' | Out-Null
        Assert-True ([IO.File]::ReadAllText($app.Runner.Ini) -match "(?m)^GroupFiles=$([int]$group)\r?$") `
            'The grouping choice persists'
    }
}

Register-Scenario interaction.context-selection Interaction `
    'Keyboard popup cancellation preserves selection and command targeting' `
    Test-ContextSelection -Requires Windows,Desktop
Register-Scenario interaction.list-drag-select Interaction `
    'Click-and-drag multi-selection sweeps, backtracks, and respects LVS_SINGLESEL' `
    Test-ListDragSelect -Requires Windows,Desktop
Register-Scenario interaction.list-incremental-search Interaction `
    'Incremental keyboard search matches prefixes, handles Backspace, and cycles on repeat' `
    Test-ListIncrementalSearch -Requires Windows,Desktop
Register-Scenario interaction.graph-deselect Interaction `
    'Ctrl-clicking a selected treemap tile preserves its siblings' `
    Test-GraphDeselect -Tags Rendering -Requires Windows,Desktop
Register-Scenario interaction.same-name Interaction `
    'Tree navigation distinguishes identical filenames across branches' `
    Test-SameNameNavigation -Requires Windows,Desktop
Register-Scenario interaction.group-files Interaction `
    'Grouped files stay listed under <Files> nodes through expansion, selection, navigation, and refresh' `
    Test-GroupFiles -Tags External -Requires Windows,Desktop
Register-Scenario interaction.group-files.setting Interaction `
    'Changing file grouping regroups shown folders and persists the choice' `
    Test-GroupFilesSetting -Tags Persistence -Requires Windows,Desktop
