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
        Expand-AppDirectory $app $list $branch -Child 'same-name.bin'
        Select-AppRows $app $list @('same-name.bin')
        Invoke-AppCommand $app 'ID_EDIT_COPY_CLIPBOARD'
        $expected = Join-Path $root "$branch\same-name.bin"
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
