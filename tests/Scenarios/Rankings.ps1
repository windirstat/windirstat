function Test-DuplicateBatchUpdates {
    param($Context, $Case)
    $root = $Context.Fixture
    $incoming = Join-Path $root 'incoming'
    [IO.Directory]::CreateDirectory($incoming) | Out-Null
    $stable = @(foreach ($group in 1, 2) {
        foreach ($member in 'a', 'b') {
            New-TestFile (Join-Path $root "stable\group-$group-$member.bin") 32768 $group
        }
    })
    $app = Start-TestApp @($root) -Settings @{ DupeView = @{ ScanForDuplicates = 1 } }
    Get-AppList $app -AllFiles | Out-Null
    Invoke-AppCommand $app 'ID_VIEW_DUPLICATE_FILES'
    $list = Get-AppList $app
    $texts = [NativeListViewHelper]::GetItemTexts($list)
    Assert-Equal $texts.Count 3 'The initial duplicate tree exposes two collapsed hash groups'
    Select-AppRows $app $list @($texts[1])
    [void] [NativeListViewHelper]::PostRight($list)
    Wait-Until { [NativeListViewHelper]::GetItemCount($list) -eq 5 } 'Only the selected hash group expands' | Out-Null
    $texts = [NativeListViewHelper]::GetItemTexts($list)
    $expanded = @($stable | Where-Object { $_ -in $texts })
    $hidden = @($stable | Where-Object { $_ -notin $texts })
    Select-AppRows $app $list $expanded
    if ($Case.Collapsed) {
        Select-AppRows $app $list @($texts[0])
        [void] [TestDesktop]::Message($list, 0x0100, 0x25)
        Assert-Equal ([NativeListViewHelper]::GetItemCount($list)) 1 'The duplicate root collapses before refresh'
    }

    $added = @(foreach ($group in 1, 2, 3) {
        foreach ($member in 'c', 'd') {
            New-TestFile (Join-Path $incoming "group-$group-$member.bin") 32768 $group
        }
    })
    $tree = Get-AppList $app -AllFiles
    Select-AppRows $app $tree @($incoming)
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Invoke-AppCommand $app 'ID_VIEW_DUPLICATE_FILES'
    $texts = [NativeListViewHelper]::GetItemTexts($list)
    if ($Case.Collapsed) {
        Assert-Equal $texts.Count 1 'New groups and files leave the duplicate root collapsed'
        Assert-Equal ([NativeListViewHelper]::GetSelectedCount($list)) 1 'The collapsed root retains its selection'
    } else {
        Assert-Equal $texts.Count 8 'The expanded group receives new files while the other groups stay collapsed'
        Assert-Equal @($hidden | Where-Object { $_ -in $texts }).Count 0 'Existing collapsed groups remain collapsed'
        Assert-Equal ([NativeListViewHelper]::GetSelectedCount($list)) $expanded.Count `
            'Adding new groups and files preserves the existing multi-selection'
        foreach ($file in $expanded) {
            Assert-Equal ([TestDesktop]::Message($list, 0x102C, (Find-AppRow $list $file), 2).ToInt32()) 2 `
                'The same file remains selected after row insertion and sorting'
        }
        $counts = [NativeListViewHelper]::GetItemTexts($list, 1)
        $groupCounts = @(for ($index = 1; $index -lt $texts.Count; ++$index) {
            if (-not [IO.Path]::IsPathFullyQualified($texts[$index])) { $counts[$index] }
        })
        Assert-Sequence @($groupCounts | Sort-Object) @('2', '4', '4') 'Every hash group displays its updated count'
    }
    $expected = @($stable + $added | Sort-Object)
    $rows = Save-AppReport $app 'batched-duplicates' -Command 'ID_SAVE_DUPLICATES'
    Assert-Sequence @($rows.Name | Sort-Object) $expected `
        'Duplicate export includes every old and new matching file once'
    Assert-Equal @($rows | Where-Object { [long]$_.'Logical Size' -ne 32768 }).Count 0 `
        'Batched duplicate additions retain each file size'
    Expand-AppGroups $app $list $expected
    Assert-Equal ([NativeListViewHelper]::GetItemCount($list)) 14 `
        'Expanding all groups reveals every duplicate exactly once'

    Select-AppRows $app $list @($stable + @($added[-1]))
    if ($Case.Collapsed) {
        Select-AppRows $app $list @([NativeListViewHelper]::GetItemTexts($list)[0])
        [void] [TestDesktop]::Message($list, 0x0100, 0x25)
    }
    foreach ($path in $added | Select-Object -SkipLast 1) { [IO.File]::Delete($path) }
    $tree = Get-AppList $app -AllFiles
    Select-AppRows $app $tree @($incoming)
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Invoke-AppCommand $app 'ID_VIEW_DUPLICATE_FILES'
    Assert-Equal ([NativeListViewHelper]::GetItemCount($list)) $(if ($Case.Collapsed) { 1 } else { 7 }) `
        'Removing duplicate children and singleton groups preserves expansion'
    Assert-Equal ([NativeListViewHelper]::GetSelectedCount($list)) $(if ($Case.Collapsed) { 1 } else { 4 }) `
        'Batch removal preserves selection on surviving duplicate rows'
    Assert-True ([TestDesktop]::Message($list, 0x100C, -1, 1).ToInt32() -ge 0) `
        'Removing the focused duplicate group leaves a surviving row focused'
    $rows = Save-AppReport $app 'pruned-duplicates' -Command 'ID_SAVE_DUPLICATES'
    Assert-Sequence @($rows.Name | Sort-Object) @($stable | Sort-Object) `
        'Pruned duplicate exports retain only the surviving pairs'
    Expand-AppGroups $app $list $stable
    $names = [NativeListViewHelper]::GetItemTexts($list)
    $sizes = [NativeListViewHelper]::GetItemTexts($list, 3)
    for ($index = 1; $index -lt $names.Count; ++$index) {
        if ([IO.Path]::IsPathFullyQualified($names[$index])) { continue }
        Assert-Equal ([long]($sizes[$index] -replace '\D', '')) 65536 `
            'Surviving duplicate groups subtract the removed file sizes'
    }
}

function Start-LargestFiles {
    param([string] $Root)
    $app = Start-TestApp @($Root) -Settings @{ Options = @{ LargeFileCount = 3 } }
    Get-AppList $app -AllFiles | Out-Null
    Invoke-AppCommand $app 'ID_VIEW_LARGEST_FILES'
    return $app, (Get-AppList $app)
}

function Update-LargestFiles {
    param($App, [IntPtr] $List, [string[]] $Paths)
    $selected = [NativeListViewHelper]::GetSelectedCount($List)
    $tree = Get-AppList $App -AllFiles
    Select-AppRows $App $tree $Paths
    Assert-Equal ([NativeListViewHelper]::GetSelectedCount($List)) $selected `
        'Selecting refresh targets in All Files preserves the hidden Largest Files selection'
    Invoke-AppCommand $App 'ID_REFRESH_SELECTED' -Wait
    Assert-Equal ([NativeListViewHelper]::GetSelectedCount($List)) $selected `
        'Refreshing other items preserves the hidden Largest Files selection'
    Invoke-AppCommand $App 'ID_VIEW_LARGEST_FILES'
}

function Test-LargestRefresh {
    param($Context, $Case)
    $root = $Context.Fixture
    $first = New-TestFile (Join-Path $root 'changed\first.bin') 65536
    $second = New-TestFile (Join-Path $root 'changed\second.bin') 32768
    $stable = New-TestFile (Join-Path $root 'stable.bin') 49152
    $replacement = New-TestFile (Join-Path $root 'replacement.bin') 16384
    $app, $list = Start-LargestFiles $root
    foreach ($limit in @(1, 4, 0, 3)) {
        $settings = Open-AppDialog $app 'ID_CONFIGURE'
        Select-SettingsPage $settings 'Advanced'
        [TestDesktop]::SetText((Get-DialogControl $settings 'IDC_LARGEST_FILE_COUNT'), "$limit")
        Close-AppDialog $settings 1
        Invoke-AppCommand $app 'ID_VIEW_LARGEST_FILES'
        Wait-Until {
            (Get-AppListPaths $list).Count -eq $limit
        } 'Largest files applies its new limit' | Out-Null
        $paths = Get-AppListPaths $list
        $expected = @(@($first, $stable, $second, $replacement) | Select-Object -First $limit)
        Assert-Sequence @($paths | Sort-Object) @($expected | Sort-Object) `
            "Largest files refills from the scan after its limit changes to $limit"
    }
    Select-AppRows $app $list @($stable)
    [IO.File]::Delete($first)
    [IO.File]::Delete($second)
    # A full rescan would also discover the new largest file outside the selected branch.
    New-TestFile (Join-Path $root 'outside.bin') 131072 | Out-Null
    Update-LargestFiles $app $list @((Join-Path $root 'changed'))
    $paths = Get-AppListPaths $list
    Assert-Sequence @($paths | Sort-Object) @($stable, $replacement | Sort-Object) `
        'Largest files replaces removed rows with the next surviving candidate'
    Assert-Equal ([TestDesktop]::Message($list, 0x102C, (Find-AppRow $list $stable), 2).ToInt32()) 2 `
        'The surviving largest file keeps its selection across removal and insertion'
}

function Test-LargestReserve {
    param($Context, $Case)
    $root = $Context.Fixture
    $files = @(0..9 | ForEach-Object {
        New-TestFile (Join-Path $root "rank-$_.bin") ((10 - $_) * 16384)
    })
    $app, $list = Start-LargestFiles $root
    Select-AppRows $app $list @($files[0])
    $paths = Get-AppListPaths $list
    Assert-Sequence @($paths | Sort-Object) @($files[0..2] | Sort-Object) `
        'Largest files displays only the configured count with a full reserve'

    foreach ($change in @(
        @{ Index = 5; Name = 'Removing a hidden spare' }
        @{ Index = 1; Size = 1; Name = 'Shrinking a visible file below uncached files' }
        @{ Index = 4; Name = 'Reducing the reserve to exactly the display count' }
        @{ Index = 2; Name = 'Depleting the reserve below the display count' }
        @{ Index = 9; Size = 196608; Name = 'Growing a smaller file into the displayed results' }
        @{ Index = 9; Size = 0; Name = 'Shrinking the largest file to zero' }
        @{ Index = 1, 3, 6, 7, 8, 9; Name = 'Leaving fewer files than the display count' }
    )) {
        $changed = @($change.Index | ForEach-Object { $files[$_] })
        foreach ($path in $changed) {
            if ($change.ContainsKey('Size')) { New-TestFile $path $change.Size | Out-Null }
            else { [IO.File]::Delete($path) }
        }
        Update-LargestFiles $app $list $changed
        $paths = Get-AppListPaths $list
        $expected = @(Get-ChildItem -LiteralPath $root -File | Sort-Object Length -Descending |
            Select-Object -First 3 -ExpandProperty FullName)
        Assert-Sequence @($paths | Sort-Object) @($expected | Sort-Object) $change.Name
    }
    Assert-Equal ([TestDesktop]::Message($list, 0x102C, (Find-AppRow $list $files[0]), 2).ToInt32()) 2 `
        'The surviving largest file keeps its selection while the reserve is consumed and refilled'
}

function Test-LargestEqualSizes {
    param($Context, $Case)
    $root = $Context.Fixture
    $files = @(0..9 | ForEach-Object { New-TestFile (Join-Path $root "equal-$_.bin") 16384 })
    $app, $list = Start-LargestFiles $root
    Wait-Until {
        (Get-AppListPaths $list).Count -eq 3
    } 'The initial largest files are displayed' | Out-Null
    Wait-AppIdle $app
    $selected = Get-AppListPaths $list
    Select-AppRows $app $list $selected
    foreach ($path in $files | Where-Object { $_ -notin $selected }) {
        [IO.File]::Delete($path)
        Update-LargestFiles $app $list @($path)
        $remaining = Get-AppListPaths $list
        Assert-Sequence @($remaining | Sort-Object) @($selected | Sort-Object) `
            'Removing an undisplayed equal-size file preserves the displayed candidates'
        Assert-Equal ([NativeListViewHelper]::GetSelectedCount($list)) $selected.Count `
            'Removing an undisplayed equal-size file preserves every surviving selection'
    }
}

foreach ($collapsed in $false, $true) {
    $state = if ($collapsed) { 'collapsed' } else { 'expanded' }
    Register-Scenario "interaction.duplicate-batch.$state" Interaction `
        'Batched duplicate additions preserve tree expansion, selection, counts, and export contents' `
        Test-DuplicateBatchUpdates -Tags External -Requires Windows,Desktop -Data @{ Collapsed = $collapsed }
}
Register-Scenario interaction.largest-refresh Interaction `
    'Largest-file limit changes and refreshes refill candidates and preserve surviving selection' `
    Test-LargestRefresh -Tags External -Requires Windows,Desktop
Register-Scenario interaction.largest-reserve Interaction `
    'Largest-file reserves preserve ranking through deletions, shrinking files, and replenishment' `
    Test-LargestReserve -Tags External -Requires Windows,Desktop
Register-Scenario interaction.largest-equal-sizes Interaction `
    'Equal-size largest files retain their selection while undisplayed candidates are removed' `
    Test-LargestEqualSizes -Tags External -Requires Windows,Desktop
