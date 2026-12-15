function Test-ScopedRefresh {
    param($Context, $Case)
    $root = New-TestTree
    $before = @(Get-DiskSnapshot $root)
    $app = Start-TestApp @($root)
    $list = Get-AppList $app -AllFiles
    Select-AppRows $app $list @('alpha')
    Remove-Item -LiteralPath (Join-Path $root 'alpha\selected-a.bin')
    New-TestFile (Join-Path $root 'alpha\external-selected.wdsnew') 9001 | Out-Null
    $outside = New-TestFile (Join-Path $root 'beta\external-unselected.wdsnew') 9011
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    $rows = Save-AppReport $app 'selected-refresh'
    $prefix = (Get-NormalPath (Join-Path $root 'alpha')) + '\'
    $snapshot = @(@($before | Where-Object { -not $_.Path.StartsWith($prefix) }) +
        @(Get-DiskSnapshot $root | Where-Object { $_.Path.StartsWith($prefix) }))
    Assert-ScanSnapshot $rows $snapshot $root
    Assert-Equal @($rows | Where-Object Name -IEQ $outside).Count 0 `
        'Refresh Selected preserves the unselected branch snapshot'
    Invoke-AppCommand $app 'ID_REFRESH_ALL' -Wait
    Assert-ScanSnapshot (Save-AppReport $app 'whole-refresh') (Get-DiskSnapshot $root) $root -Physical
}

function Assert-RefreshTimestamps {
    param($App, $List, $Root, $Folder, $Because)
    $readTimes = {
        $names = [NativeListViewHelper]::GetItemTexts($List)
        $times = [NativeListViewHelper]::GetItemTexts($List, 8)
        foreach ($path in $Root, $Folder) { $times[(Find-AppRow $List $path -Texts $names)] }
    }
    $refreshed = @(& $readTimes)
    Invoke-AppCommand $App 'ID_REFRESH_ALL' -Wait
    Assert-Sequence $refreshed @(& $readTimes) $Because
}

function Test-RefreshTimestamps {
    param($Context, $Case)
    $folder = Join-Path $Context.Fixture 'changed'
    $paths = @(foreach ($index in 0..3) {
        $path = New-TestFile (Join-Path $folder "file-$index.bin") (16384 -shr $index)
        [IO.File]::SetLastWriteTimeUtc($path, [datetime]::new(2030 - $index, 1, 1, 0, 0, 0, [DateTimeKind]::Utc))
        $path
    })
    $app = Start-TestApp @($Context.Fixture) -Hidden -Settings @{
        Options = @{ FilteringSizeMinimum = 1; FilteringSizeUnits = 1 }
    }
    $list = Get-AppListWithRow $app 'changed' 'The hidden model exposes the refreshed directory'
    Expand-AppDirectory $app $list 'changed' 'file-0.bin'
    Select-AppRows $app $list @($paths[0], $paths[1], $paths[2])
    [IO.File]::Delete($paths[0])
    [IO.File]::Delete($paths[1])
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    $names = [NativeListViewHelper]::GetItemTexts($list)
    Assert-Sequence @($names | Where-Object { $_ -like 'file-*' } | Sort-Object) @('file-2.bin', 'file-3.bin') `
        'Refreshing deleted siblings preserves only the surviving files'
    $times = [NativeListViewHelper]::GetItemTexts($list, 8)
    $latest = $times[(Find-AppRow $list $paths[2] -Texts $names)]
    foreach ($path in $Context.Fixture, $folder) {
        Assert-Equal $times[(Find-AppRow $list $path -Texts $names)] $latest `
            'Removing consecutive newest children updates the folder and ancestor timestamps'
    }

    foreach ($year in 2031, 2020) {
        Select-AppRows $app $list @($paths[2])
        [IO.File]::SetLastWriteTimeUtc($paths[2], [datetime]::new($year, 1, 1, 0, 0, 0, [DateTimeKind]::Utc))
        Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
        $times = [NativeListViewHelper]::GetItemTexts($list, 8)
        $newest = $year -eq 2031 ? $paths[2] : $paths[3]
        $latest = $times[(Find-AppRow $list $newest)]
        foreach ($path in $Context.Fixture, $folder) {
            Assert-Equal $times[(Find-AppRow $list $path)] $latest `
                'Refreshing a surviving file updates ancestors when its timestamp increases or decreases'
        }
    }

    Select-AppRows $app $list @($paths[2])
    [IO.File]::WriteAllBytes($paths[2], [byte[]]::new(128))
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Assert-True ((Find-AppRow $list $paths[2] -Optional) -lt 0 -and [IO.File]::Exists($paths[2])) `
        'Selected refresh removes a file that now falls below the size filter'

    Select-AppRows $app $list @($folder)
    [IO.File]::SetLastWriteTimeUtc($paths[3], [datetime]::new(2021, 1, 1, 0, 0, 0, [DateTimeKind]::Utc))
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Assert-RefreshTimestamps $app $list $Context.Fixture $folder 'Refreshed directory timestamps match a new scan'
    Assert-True (-not [TestDesktop]::IsWindowVisible($app.Window)) 'Timestamp checks leave the main window hidden'
}

function Test-RefreshManyFiles {
    param($Context, $Case)
    $folder = Join-Path $Context.Fixture 'many'
    $count = if ($Profile -in 'Extended', 'All') { 3000 } else { 300 }
    $paths = @(for ($index = 0; $index -lt $count; ++$index) { New-TestFile (Join-Path $folder "file-$index.bin") 1 })
    $app = Start-TestApp @($Context.Fixture) -Hidden
    $list = Get-AppListWithRow $app 'many' 'The hidden model exposes the large directory'
    Expand-AppDirectory $app $list 'many' 'file-0.bin'
    $names = [NativeListViewHelper]::GetItemTexts($list)
    $indices = [int[]]@(for ($index = 0; $index -lt $names.Count; ++$index) {
        if ($names[$index] -like 'file-*') { $index }
    })
    Assert-Equal $indices.Count $count 'The expanded directory exposes every created file'
    Assert-True ([NativeListViewHelper]::FocusListView($list) -and
        [NativeListViewHelper]::SelectItems($list, $indices)) 'Select every file in the folder'
    for ($index = 0; $index -lt $paths.Count; $index += 2) { [IO.File]::Delete($paths[$index]) }
    [IO.File]::Move($paths[1], (Join-Path $folder 'FILE-1.BIN'))

    $timing = Measure-AppRefresh $app {
        [NativeListViewHelper]::GetItemCount($list) -lt $names.Count
    } 'Refreshing many deleted files finishes'
    Write-TestNote ("Refresh $($paths.Count) files: {0} ms total; {1} ms longest response" -f
        $timing.Total, $timing.Longest)
    Assert-True ($timing.Longest -lt 3000) 'Refreshing many deleted files does not block the UI for three seconds'

    $expected = [Collections.Generic.HashSet[string]]::new([string[]]@(
        [IO.Directory]::GetFiles($folder) | ForEach-Object { [IO.Path]::GetFileName($_) }),
        [StringComparer]::OrdinalIgnoreCase)
    $actual = [string[]]([NativeListViewHelper]::GetItemTexts($list) -like 'file-*')
    Assert-True ($actual.Count -eq $expected.Count -and $expected.SetEquals($actual)) `
        'Refreshing many files keeps exactly the surviving files, including one renamed only in case'
    Assert-RefreshTimestamps $app $list $Context.Fixture $folder 'A folder that lost files matches a new scan'
    Assert-True (-not [TestDesktop]::IsWindowVisible($app.Window)) 'Large refresh checks leave the window hidden'
}

function Test-RefreshReplacements {
    param($Context, $Case)
    $root = $Context.Fixture
    $file = New-TestFile (Join-Path $root 'was-file') 1024
    $folder = Join-Path $root 'was-folder'
    $old = New-TestFile (Join-Path $folder 'old.bin') 2048
    $app = Start-TestApp @($root)
    Select-AppRows $app (Get-AppList $app -AllFiles) @('was-file', 'was-folder')
    [IO.File]::Delete($file)
    [IO.File]::Delete($old)
    [IO.Directory]::Delete($folder)
    New-TestFile (Join-Path $file 'new.bin') 4096 | Out-Null
    New-TestFile $folder 8192 | Out-Null
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Assert-ScanSnapshot (Save-AppReport $app 'replaced') (Get-DiskSnapshot $root) $root -Physical
}

function Test-RemovedRootRefresh {
    param($Context, $Case)
    $root = New-TestTree
    $second = New-TestTree (Join-Path $Context.Root 'second-root')
    $app = Start-TestApp @($root, $second)
    $list = Get-AppList $app -AllFiles
    Select-AppRows $app $list @($second)
    Remove-OwnedTree $second
    $sentinel = New-TestFile (Join-Path $root 'after-second-root-disappeared.txt') 10103
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    $rows = Save-AppReport $app 'removed-root'
    Assert-Equal @($rows | Where-Object { $_.Name -like "$second*" }).Count 0 `
        'A missing direct root is removed without dereferencing stale selections'
    Assert-Equal @($rows | Where-Object Name -IEQ $sentinel).Count 0 `
        'Refreshing the removed root does not silently rescan surviving roots'
    Invoke-AppCommand $app 'ID_REFRESH_ALL' -Wait
    $rows = Save-AppReport $app 'surviving-root'
    Assert-Equal @($rows | Where-Object Name -IEQ $sentinel).Count 1 'Refresh All still reaches the surviving root'
    Assert-GraphRendered $app | Out-Null
}

Register-Scenario interaction.scoped-refresh Interaction `
    'Selected refresh reconciles mutations without rescanning sibling branches' `
    Test-ScopedRefresh -Tags External -Requires Windows,Desktop
Register-Scenario interaction.refresh-timestamps Interaction `
    'Batch refresh reconciles deleted siblings and timestamps that increase or decrease' `
    Test-RefreshTimestamps -Tags External -Requires Windows,NativeLists
Register-Scenario interaction.refresh-many-files Interaction `
    'Refreshing many selected files removes deleted ones without blocking and keeps case-renamed survivors' `
    Test-RefreshManyFiles -Tags External -Requires Windows,NativeLists
Register-Scenario interaction.refresh-replacements Interaction `
    'Refresh replaces files with folders and folders with files' `
    Test-RefreshReplacements -Tags External -Requires Windows,Desktop
Register-Scenario interaction.removed-root Interaction `
    'Refreshing a vanished multi-root selection preserves surviving roots' `
    Test-RemovedRootRefresh -Tags External,Race -Requires Windows,Desktop
