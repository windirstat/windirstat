function Test-SearchRecovery {
    param($Context, $Case)
    $root = New-TestTree
    New-TestFile (Join-Path $root 'alpha\selected-a-bin') 17 | Out-Null
    New-TestFile (Join-Path $root (('a' * 29) + 'b')) 17 | Out-Null
    $app = Start-TestApp @($root)
    Get-AppList $app -AllFiles | Out-Null
    $list = Invoke-AppSearch $app 'LECTED-A.B' -Folders $false
    Assert-Sequence (Get-AppListPaths $list) @((Join-Path $root 'alpha\selected-a.bin')) `
        'Plain text matches a substring regardless of case and treats the dot literally'
    $list = Invoke-AppSearch $app 'selec?ed-a.BIN' -Folders $false
    Assert-Sequence (Get-AppListPaths $list) @((Join-Path $root 'alpha\selected-a.bin')) `
        'A glob suffix matches text with different casing'
    $list = Invoke-AppSearch $app '^missing[(]name$|^selected-b\.bin$' -Regex -Folders $false
    Assert-Sequence (Get-AppListPaths $list) @((Join-Path $root 'alpha\selected-b.bin')) `
        'A top-level alternative can bypass a literal prefix containing a parenthesis in a class'
    $list = Invoke-AppSearch $app '^x?selected-b\.bin$' -Regex -Folders $false
    Assert-Sequence (Get-AppListPaths $list) @((Join-Path $root 'alpha\selected-b.bin')) `
        'An anchored regex can skip an optional initial character'
    $list = Invoke-AppSearch $app 'LECTED-[ab]\.bin$' -Regex -Folders $false
    $expected = @((Join-Path $root 'alpha\selected-a.bin'), (Join-Path $root 'alpha\selected-b.bin') | Sort-Object)
    Wait-Until {
        $names = [NativeListViewHelper]::GetItemTexts($list)
        -not $expected.Where({ $_ -notin $names }, 'First').Count
    } 'The search exposes both matching files beneath its summary row' | Out-Null
    $valid = @([NativeListViewHelper]::GetItemTexts($list))
    Assert-Sequence @($valid | Where-Object { [IO.Path]::IsPathFullyQualified($_) } | Sort-Object) $expected `
        'An unanchored regex matches inside names regardless of case'
    $dialog = Open-AppDialog $app 'ID_SEARCH' 'IDC_SEARCH_TERM'
    [void] [NativeListViewHelper]::FocusWindow((Get-DialogControl $dialog 'IDC_SEARCH_TERM'))
    Invoke-AppKeys $app '^a[' -Window $dialog
    Wait-Until { -not [TestDesktop]::IsWindowEnabled([TestDesktop]::GetDlgItem($dialog, 1)) } `
        'Invalid regex input prevents submission' | Out-Null
    Assert-Sequence @([NativeListViewHelper]::GetItemTexts($list)) $valid `
        'Typing invalid criteria preserves the visible results'
    Close-AppDialog $dialog
    Assert-Sequence @([NativeListViewHelper]::GetItemTexts($list)) $valid `
        'Invalid regex input preserves valid results after cancelling'
    Assert-True ([NativeListViewHelper]::FocusListView($list)) `
        'Search results remain keyboard-focusable after validation recovery'

    # A valid pattern can exceed the regex engine's complexity limit while matching a filename.
    $dialog = Open-AppDialog $app 'ID_SEARCH' 'IDC_SEARCH_TERM'
    [TestDesktop]::SetText((Get-DialogControl $dialog 'IDC_SEARCH_TERM'), '^(a+)+$')
    [void][TestDesktop]::PostMessage([TestDesktop]::GetDlgItem($dialog, 1), 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero)
    $window = Wait-Until {
        if ([TestDesktop]::IsWindowVisible($dialog)) { return }
        if ([TestDesktop]::IsWindowEnabled($app.Window)) { return $app.Window }
        Get-AppDialog $app -ButtonName 'OK'
    } 'Matching completes or reports a worker failure' -StableMilliseconds 150
    if ($window -eq $app.Window) {
        Assert-Equal (Get-AppListPaths $list).Count 0 'A completed search finds no matching names'
        return
    }
    Close-AppDialog $window -ButtonName 'OK'
    Wait-AppIdle $app
    Assert-Sequence @([NativeListViewHelper]::GetItemTexts($list)) $valid `
        'A worker failure preserves the last successful search'
}

function Test-SearchRefresh {
    param($Context, $Case)
    $root = New-TestTree
    $app = Start-TestApp @($root)
    Get-AppList $app -AllFiles | Out-Null
    $term = 'selected-[ab]\.bin$|^alpha$'
    if ($Case.Root) { $term += '|fixture$' }
    $minimum = if ($Case.Minimum) { 1000 } else { 0 }
    $list = Invoke-AppSearch $app $term -Regex -Folders $Case.Folders -MinimumBytes $minimum
    $first = Join-Path $root 'alpha\selected-a.bin'
    $second = Join-Path $root 'alpha\selected-b.bin'
    $folder = Join-Path $root 'alpha'
    $expected = @($first, $second)
    if ($Case.Folders) { $expected += $folder }
    if ($Case.Root) { $expected += $root }
    $steps = switch ($Case.Id) {
        files {
            @{ Selection = @($first); First = 32771; Second = 0 }
            @{ Selection = @($first, $second); First = 16387; Second = 8197 }
        }
        size { @{ Selection = @($folder); First = 32771; Second = 8197 } }
        root { @{ Selection = @($root); First = 32771; Second = 8197 } }
    }
    foreach ($step in $steps) {
        $selection = $step.Selection
        New-TestFile $first $step.First | Out-Null
        if ($step.Second) { New-TestFile $second $step.Second | Out-Null }
        Select-AppRows $app $list $selection
        Invoke-AppKeys $app '{F5}'
        Wait-AppIdle $app
        $paths = Get-AppListPaths $list
        Assert-Sequence @($paths | Sort-Object) @($expected | Sort-Object) `
            'Single, multiple, and folder refreshes preserve surviving search results'
        Assert-Equal ([NativeListViewHelper]::GetSelectedCount($list)) $selection.Count `
            'Refreshed search rows retain their selection'
        $sizes = [NativeListViewHelper]::GetItemTexts($list, 2)
        Assert-Equal ([long]($sizes[(Find-AppRow $list $first)] -replace '\D', '')) $step.First `
            'The first search result displays refreshed metadata'
        if ($step.Second) {
            Assert-Equal ([long]($sizes[(Find-AppRow $list $second)] -replace '\D', '')) $step.Second `
                'The second search result displays refreshed metadata'
        }
        Assert-True ([NativeListViewHelper]::GetItemTexts($list)[0] -eq "Search Results ($($expected.Count)+)") `
            'Refresh reports the surviving count and retains the existing incomplete-results marker'
    }

    if ($Case.Minimum) {
        New-TestFile $first 17 | Out-Null
        Select-AppRows $app $list @($first)
        Invoke-AppKeys $app '{F5}'
        Wait-AppIdle $app
        $expected = @($expected | Where-Object { $_ -ne $first })
        Assert-Equal (Find-AppRow $list $first -Optional) -1 'Refresh reapplies the original search size filter'
    }
    [IO.File]::Delete($second)
    Select-AppRows $app $list @($second)
    Invoke-AppKeys $app '{F5}'
    Wait-AppIdle $app
    $expected = @($expected | Where-Object { $_ -ne $second })
    $paths = Get-AppListPaths $list
    Assert-Sequence @($paths | Sort-Object) @($expected | Sort-Object) `
        'Refreshing a deleted search result removes only results that no longer match'

    Select-AppRows $app $list @([NativeListViewHelper]::GetItemTexts($list)[0])
    [void] [TestDesktop]::Message($list, 0x0100, 0x25)
    $tree = Get-AppList $app -AllFiles
    Select-AppRows $app $tree @($folder)
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Invoke-AppCommand $app 'ID_VIEW_SEARCH_RESULTS'
    Assert-Equal ([NativeListViewHelper]::GetItemCount($list)) 1 'Refreshing keeps the search root collapsed'
    [void] [NativeListViewHelper]::PostRight($list)
    Wait-Until { [NativeListViewHelper]::GetItemCount($list) -gt 1 } 'The refreshed search expands' | Out-Null
    $paths = Get-AppListPaths $list
    Assert-Sequence @($paths | Sort-Object) @($expected | Sort-Object) `
        'Collapsed search results are restored without stale rows'
}

function Test-SearchRefreshCaseSensitive {
    param($Context, $Case)
    $root = $Context.Fixture
    $folder = Join-Path $root 'alpha'
    [IO.Directory]::CreateDirectory($folder) | Out-Null
    $utility = [pscustomobject]@{ Exe = Join-Path $env:windir 'System32\fsutil.exe'; Directory = $Context.Root }
    $probe = Invoke-TestProcess $utility @('file', 'setCaseSensitiveInfo', $folder, 'enable')
    if ($probe.ExitCode -ne 0) { Skip-Scenario 'Case-sensitive directories are unavailable for this fixture.' }
    $first = New-TestFile (Join-Path $folder 'selected-a.bin') 65537
    $second = New-TestFile (Join-Path $folder 'SELECTED-A.bin') 173
    if ([IO.Directory]::GetFiles($folder).Count -ne 2) {
        Skip-Scenario 'The filesystem did not preserve two filenames differing only in case.'
    }
    $app = Start-TestApp @($root)
    Get-AppList $app -AllFiles | Out-Null
    $list = Invoke-AppSearch $app '^selected-a\.bin$|^alpha$' -Regex -Folders $true
    Assert-Equal ([NativeListViewHelper]::GetItemCount($list)) 4 `
        'The search finds both case-distinct files and their folder'
    Select-AppRows $app $list @($folder)
    Invoke-AppKeys $app '{F5}'
    Wait-AppIdle $app
    $names = [NativeListViewHelper]::GetItemTexts($list)
    $paths = @($names | Where-Object { [IO.Path]::IsPathFullyQualified($_) })
    Assert-Sequence @($paths | Sort-Object -CaseSensitive) @($first, $second, $folder | Sort-Object -CaseSensitive) `
        'Refresh preserves distinct results whose filenames differ only in case'
    $sizes = [NativeListViewHelper]::GetItemTexts($list, 2)
    Assert-Equal ([long]($sizes[[Array]::IndexOf($names, $second)] -replace '\D', '')) 173 `
        'The restored result references the file with the exact original name'
}

function Test-SearchRefreshLarge {
    param($Context, $Case)
    $root = $Context.Fixture
    $folder = Join-Path $root 'big'
    $count = [Math]::Max(50000, $script:ExtendedStressFileCount)
    $expected = @(for ($index = 0; $index -lt $count; ++$index) {
        $path = Join-Path $folder "d$index"
        [IO.Directory]::CreateDirectory($path) | Out-Null
        $path
    })
    $untouched = Join-Path $root 'd-untouched'
    [IO.Directory]::CreateDirectory($untouched) | Out-Null
    $app = Start-TestApp @($root) -Settings @{ SearchView = @{ SearchMaxResults = 1000000 } }
    Get-AppList $app -AllFiles | Out-Null
    $list = Invoke-AppSearch $app '^d' -Regex -Folders $true
    Assert-Equal ([NativeListViewHelper]::GetItemCount($list)) ($count + 2) 'Every folder appears in the search'
    $names = [NativeListViewHelper]::GetItemTexts($list)
    $indices = [int[]]@([Array]::IndexOf($names, $expected[1]), [Array]::IndexOf($names, $untouched))
    Assert-True ([NativeListViewHelper]::SelectItems($list, $indices)) `
        'Select results inside and outside the refreshed folder'
    [IO.Directory]::Delete($expected[0])
    $expected = @($expected | Select-Object -Skip 1) + @($untouched)
    [IO.Directory]::CreateDirectory((Join-Path $folder 'd-new')) | Out-Null
    $tree = Get-AppList $app -AllFiles
    Select-AppRows $app $tree @($folder)

    $timing = Measure-AppRefresh $app {
        [NativeListViewHelper]::GetItemCount($list) -eq ($expected.Count + 1)
    } 'Large folder refresh finishes'
    Write-TestNote ("Refresh $count results: {0} ms total; {1} ms longest response" -f
        $timing.Total, $timing.Longest)

    Invoke-AppCommand $app 'ID_VIEW_SEARCH_RESULTS'
    $names = [NativeListViewHelper]::GetItemTexts($list)
    $paths = @($names | Where-Object { [IO.Path]::IsPathFullyQualified($_) })
    $expectedSet = [Collections.Generic.HashSet[string]]::new([string[]]$expected, [StringComparer]::Ordinal)
    Assert-True ($paths.Count -eq $expected.Count -and $expectedSet.SetEquals([string[]]$paths)) `
        'Bulk refresh restores surviving results without adding new matches'
    Assert-Equal ([NativeListViewHelper]::GetSelectedCount($list)) 2 `
        'Refreshed and untouched search results retain their selection'
    foreach ($path in $expected[0], $untouched) {
        Assert-Equal ([TestDesktop]::Message($list, 0x102C, [Array]::IndexOf($names, $path), 2).ToInt32()) 2 `
            'Selection remains attached to the same search result after compaction'
    }
    Assert-True ($timing.Longest -lt 3000) 'Refreshing a large search does not block the UI for three seconds'

    $selected = @($expected | Select-Object -First 1000)
    $indices = [int[]]@($selected | ForEach-Object { [Array]::IndexOf($names, $_) })
    Assert-True ([NativeListViewHelper]::SelectItems($list, $indices)) 'Select a large batch of search results'
    [IO.Directory]::Delete($selected[0])
    $expected = @($expected | Select-Object -Skip 1)
    $timing = Measure-AppRefresh $app {
        [NativeListViewHelper]::GetItemCount($list) -eq ($expected.Count + 1)
    } 'Refreshing a large selection drops the deleted result'
    Write-TestNote ("Refresh 1000 selected results: {0} ms total; {1} ms longest response" -f
        $timing.Total, $timing.Longest)
    $paths = Get-AppListPaths $list
    [void]$expectedSet.Remove($selected[0])
    Assert-True ($paths.Count -eq $expected.Count -and $expectedSet.SetEquals([string[]]$paths)) `
        'Batch selection refresh preserves exact paths'
    Assert-Equal ([NativeListViewHelper]::GetSelectedCount($list)) 999 'Only surviving refreshed results stay selected'
    Assert-True ($timing.Longest -lt 3000) 'Refreshing many selected results does not block the UI for three seconds'
}

function Test-SearchEmptyRecycle {
    param($Context, $Case)
    $root = New-TestTree
    $kept = Join-Path $root 'kept'
    [IO.Directory]::CreateDirectory((Join-Path $kept 'inner')) | Out-Null
    $app = Start-TestApp @($root)
    $tree = Get-AppList $app -AllFiles
    Select-AppRows $app $tree @($root)
    Invoke-AppCommand $app 'ID_CLEANUP_SEARCH_EMPTY'
    Wait-AppIdle $app
    $results = Get-AppList $app -TabName 'Search Results'
    $expected = @('empty', 'empty\nested', 'kept', 'kept\inner' | ForEach-Object { Join-Path $root $_ })
    Wait-Until { @($expected | Where-Object { $_ -notin [NativeListViewHelper]::GetItemTexts($results) }).Count -eq 0 } `
        'The search lists every empty folder, nested ones included' | Out-Null

    # Select All has to take the focus along, or Recycle would act on the root still selected in the tree
    Assert-True ([NativeListViewHelper]::FocusListView($app.ExtensionList)) 'Another list holds the focus before Select All'
    Invoke-AppCommand $app 'ID_SEARCH_SELECT_ALL'

    # A selected folder stands for the results nested in it, so only the topmost ones stay selected
    Wait-Until {
        [NativeListViewHelper]::GetSelectedCount($results) -eq 2 -and
        [TestDesktop]::Focus($app.Window) -eq $results -and (Get-AppCommandState $app 'ID_CLEANUP_DELETE_BIN').Enabled
    } 'Select All selects every result, without the summary row, and focuses the results' -StableMilliseconds 150 | Out-Null
    Invoke-AppCommand $app 'ID_CLEANUP_DELETE_BIN'

    # The file only appears while the prompt is open, so only the deletion after the prompt sees it
    $prompt = Wait-Until {
        @([TestDesktop]::Windows($app.Process.Id) | Where-Object {
            [TestDesktop]::Class($_) -eq '#32770' -and [TestDesktop]::IsWindowVisible($_) -and
            @([TestDesktop]::Children($_) | Where-Object {
                [TestDesktop]::Class($_) -eq 'Button' -and [TestDesktop]::ControlText($_).Replace('&', '').Trim() -eq 'Yes'
            }).Count
        } | Select-Object -First 1)
    } 'Recycling asks for confirmation first' -Seconds 20
    $added = New-TestFile (Join-Path $kept 'added-after-search.txt') 41
    Close-AppDialog $prompt -ButtonName 'Yes'
    Wait-AppIdle $app
    $recycled = @(Get-RecycledEntries @($root, $kept))
    try {
        Assert-True (-not [IO.Directory]::Exists((Join-Path $root 'empty'))) `
            'An empty branch goes to the Recycle Bin along with the folder nested in it'
        Assert-True (-not [IO.Directory]::Exists((Join-Path $kept 'inner'))) `
            'A folder that stayed empty goes even when its parent stays'
        Assert-True ([IO.File]::Exists($added)) 'A file put into a listed folder while the prompt was open stays'
        Assert-True ([IO.File]::Exists((Join-Path $root 'beta\untouched.txt'))) 'Nothing outside the results is touched'
    } finally { Remove-RecycledEntries $recycled }
}

function Test-SearchSelectAll {
    param($Context, $Case)
    $root = New-TestTree
    $hitDir = Join-Path $root 'hitdir'
    New-TestFile (Join-Path $hitDir 'hitfile.txt') 17 | Out-Null
    $many = Join-Path $root 'many'
    [IO.Directory]::CreateDirectory($many) | Out-Null
    # Stays below the default result cap, so every match is listed
    $count = 9997
    for ($index = 0; $index -lt $count; ++$index) { [IO.File]::WriteAllBytes((Join-Path $many "hit$index.txt"), [byte[]]@()) }
    $app = Start-TestApp @($root)
    Get-AppList $app -AllFiles | Out-Null
    $dialog = Open-AppDialog $app 'ID_SEARCH' 'IDC_SEARCH_TERM'
    [TestDesktop]::SetText((Get-DialogControl $dialog 'IDC_SEARCH_TERM'), 'hit')
    Set-DialogCheck $dialog 'IDC_SEARCH_REGEX' $false
    Set-DialogCheck $dialog 'IDC_SEARCH_FOLDERS' $true
    Close-AppDialog $dialog 1
    $results = Get-AppList $app -TabName 'Search Results'
    Wait-Until { [NativeListViewHelper]::GetItemCount($results) -eq ($count + 3) } `
        'The text search lists the folder, the file inside it and every other match' | Out-Null
    Assert-True ((Get-AppCommandState $app 'ID_SEARCH_SELECT_ALL').Enabled) 'Select All is available for a text search'

    # The folder stands for the file inside it, so that file does not stay selected
    Assert-True ([NativeListViewHelper]::FocusListView($app.ExtensionList)) 'Another list holds the focus before Select All'
    $watch = [Diagnostics.Stopwatch]::StartNew()
    Invoke-AppCommand $app 'ID_SEARCH_SELECT_ALL'
    Wait-Until {
        [NativeListViewHelper]::GetSelectedCount($results) -eq ($count + 1) -and [TestDesktop]::Focus($app.Window) -eq $results
    } 'Select All selects every text search result, without the summary row, and focuses the results' -StableMilliseconds 150 | Out-Null
    $watch.Stop()
    Write-TestNote ("Select All on {0} text search results: {1} ms" -f ($count + 2), $watch.ElapsedMilliseconds)
}

Register-Scenario interaction.search-recovery Interaction `
    'Invalid search criteria recover without destroying the previous results' `
    Test-SearchRecovery -Requires Windows,Desktop

foreach ($search in @(
    @{ Id = 'files'; Folders = $false; Minimum = $false; Root = $false },
    @{ Id = 'size'; Folders = $true; Minimum = $true; Root = $false },
    @{ Id = 'root'; Folders = $true; Minimum = $false; Root = $true }
)) {
    Register-Scenario "interaction.search-refresh.$($search.Id)" Interaction `
        'Search refresh preserves matching rows and selections while updating metadata and filters' `
        Test-SearchRefresh -Tags External -Requires Windows,Desktop -Data $search
}
Register-Scenario interaction.search-refresh.case-sensitive Interaction `
    'Search refresh distinguishes separate files whose names differ only in case' `
    Test-SearchRefreshCaseSensitive -Tags External,Filesystem -Requires Windows,Desktop,Ntfs
Register-Scenario interaction.search-refresh.large Interaction `
    'Large search refresh remains responsive and preserves surviving results and selections' `
    Test-SearchRefreshLarge -Tags External,Extended -Requires Windows,Desktop
Register-Scenario interaction.search-empty-recycle Interaction `
    'Recycling selected empty-folder results only takes folders that are still empty' `
    Test-SearchEmptyRecycle -Tags Desktop,Filesystem,External -Requires Windows,Desktop,Ntfs
Register-Scenario interaction.search-select-all Interaction `
    'Select All selects every result of a text search' `
    Test-SearchSelectAll -Tags Desktop,Filesystem -Requires Windows,Desktop
