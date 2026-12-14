function Start-ObservedWatcher {
    param([object] $App, [string] $Root)
    Get-AppList $App -AllFiles | Out-Null
    Invoke-AppCommand $App 'ID_TOOLS_WATCHER'
    $list = Get-AppList $App -TabName 'File Watcher'
    $probe = New-TestFile (Join-Path $Root 'watcher-ready.probe') 101
    Wait-WatcherEvent $list $probe 'Created'
    return $list
}

function Wait-WatcherEvent {
    param([IntPtr] $List, [string] $Path, [string] $Action)
    Wait-Until {
        $names = [NativeListViewHelper]::GetItemTexts($List)
        $actions = [NativeListViewHelper]::GetItemTexts($List, 2)
        for ($index = 0; $index -lt [Math]::Min($names.Length, $actions.Length); ++$index) {
            if ($names[$index] -ieq $Path -and $actions[$index] -eq $Action) { return $true }
        }
    } "Watcher records '$Action' for '$Path'" | Out-Null
}

function Test-WatcherTransitions {
    param($Context, $Case)
    $root = New-TestTree
    $app = Start-TestApp @($root)
    $list = Start-ObservedWatcher $app $root
    $file = New-TestFile (Join-Path $root 'created-by-external-process.txt') 719
    Wait-WatcherEvent $list $file 'Created'
    [IO.File]::AppendAllText($file, 'updated')
    Wait-WatcherEvent $list $file 'Modified'
    $renamed = Join-Path $root 'renamed-externally.txt'
    [IO.File]::Move($file, $renamed)
    Wait-WatcherEvent $list $file 'Renamed (Old)'
    Wait-WatcherEvent $list $renamed 'Renamed (New)'
    [IO.File]::Delete($renamed)
    Wait-WatcherEvent $list $renamed 'Deleted'
    Invoke-AppCommand $app 'ID_WATCHER_CLEAR' -Unchecked
    Wait-Until { [NativeListViewHelper]::GetItemCount($list) -eq 0 } 'Clear removes the observed history' | Out-Null
    $next = New-TestFile (Join-Path $root 'after-clear.txt') 727
    Wait-WatcherEvent $list $next 'Created'
    Assert-True ($renamed -notin [NativeListViewHelper]::GetItemTexts($list)) `
        'Cleared history stays empty of old events when monitoring continues'
}

function Test-WatcherPauseFilter {
    param($Context, $Case)
    $root = New-TestTree
    $app = Start-TestApp @($root) -Width 1600
    $list = Start-ObservedWatcher $app $root
    Invoke-AppCommand $app 'ID_WATCHER_PAUSE' -Unchecked
    Wait-Until { (Get-AppCommandState $app 'ID_WATCHER_START').Enabled } `
        'The watcher stops its pending directory read' |
        Out-Null
    $paused = New-TestFile (Join-Path $root 'while-paused.txt') 811
    Invoke-AppCommand $app 'ID_WATCHER_START' -Unchecked
    Wait-Until { (Get-AppCommandState $app 'ID_WATCHER_PAUSE').Enabled } 'The watcher restarts' | Out-Null
    $first = New-TestFile (Join-Path $root 'include-this.txt') 821
    Wait-WatcherEvent $list $first 'Created'
    $second = New-TestFile (Join-Path $root 'hide-this.txt') 823
    Wait-WatcherEvent $list $second 'Created'
    Assert-True ($paused -notin [NativeListViewHelper]::GetItemTexts($list)) `
        'Restarting does not invent events that occurred while paused'
    $filter = Get-DialogControl $app.Window 'ID_WATCHER_FILTER'
    [TestDesktop]::SetText($filter, 'include-this')
    Wait-Until {
        $names = [NativeListViewHelper]::GetItemTexts($list)
        $first -in $names -and $second -notin $names
    } 'The quick filter selects the expected live history' | Out-Null
    $filtered = @([NativeListViewHelper]::GetItemTexts($list))
    [TestDesktop]::SetText($filter, '[')
    Assert-Sequence @([NativeListViewHelper]::GetItemTexts($list)) $filtered `
        'Invalid regex input preserves the last valid visible history'
    [TestDesktop]::SetText($filter, '')
    Wait-Until { $second -in [NativeListViewHelper]::GetItemTexts($list) } `
        'Clearing the filter restores retained history' |
        Out-Null
}

function Test-WatcherRefresh {
    param($Context, $Case)
    $root = New-TestTree
    $roots = @($root)
    if ($Case.MultiRoot) {
        $root = New-TestTree (Join-Path $Context.Root 'fixture-sibling')
        $roots += $root
    }
    $app = Start-TestApp $roots
    $list = Start-ObservedWatcher $app $root
    $sentinel = New-TestFile (Join-Path $root 'beta\unrefreshed.txt') 313
    $deleted = Join-Path $root 'alpha\selected-a.bin'
    [IO.File]::Delete($deleted)
    Wait-WatcherEvent $list $deleted 'Deleted'
    Select-AppRows $app $list @($deleted)
    Invoke-AppKeys $app '{F5}'
    Wait-AppIdle $app
    $rows = Save-AppReport $app 'watcher-deleted'
    Assert-Equal @($rows | Where-Object Name -IEQ $deleted).Count 0 'Watcher refresh removes a deleted scanned item'
    Assert-Equal @($rows | Where-Object Name -IEQ $sentinel).Count 0 'Watcher refresh preserves unrelated branches'
    Assert-True ($deleted -in [NativeListViewHelper]::GetItemTexts($list)) 'Refreshing preserves watcher history'

    # Navigation requires an exact match, while refresh can use the nearest scanned ancestor.
    $created = New-TestFile (Join-Path $root 'alpha\new-directory\created.txt') 317
    Wait-WatcherEvent $list $created 'Created'
    Select-AppRows $app $list @($deleted)
    Invoke-AppKeys $app '^t'
    Wait-AppTab $app 'File Watcher'
    Invoke-AppKeys $app '{F5}'
    Wait-AppIdle $app
    $rows = Save-AppReport $app 'watcher-missing-ancestor'
    Assert-Equal @($rows | Where-Object Name -IEQ $created).Count 1 `
        'Missing watcher paths refresh their scanned ancestor'
    Assert-Equal @($rows | Where-Object Name -IEQ $sentinel).Count 0 'Ancestor refresh stays within its scanned branch'

    $modified = Join-Path $root 'alpha\selected-b.bin'
    New-TestFile $modified 32003 | Out-Null
    Wait-WatcherEvent $list $modified 'Modified'
    $names = [NativeListViewHelper]::GetItemTexts($list)
    $actions = [NativeListViewHelper]::GetItemTexts($list, 2)
    $index = @(for ($i = 0; $i -lt $names.Length; ++$i) {
        if ($names[$i] -ieq $modified -and $actions[$i] -eq 'Modified') { $i }
    })[0]
    Assert-True ([NativeListViewHelper]::FocusListView($list) -and
        [NativeListViewHelper]::SelectItems($list, [int[]]@($index))) 'A modified watcher snapshot is selected'
    Invoke-AppKeys $app '{F5}'
    Wait-AppIdle $app
    $rows = Save-AppReport $app 'watcher-modified'
    Assert-Equal ([long]@($rows | Where-Object Name -IEQ $modified)[0].'Logical Size') 32003 `
        'Refreshing a watcher snapshot updates the scanned item size'
    Assert-Equal @($rows | Where-Object Name -IEQ $sentinel).Count 0 `
        'Modified watcher refresh preserves sibling branches'
}

function Test-WatcherShutdown {
    param($Context, $Case)
    $root = New-TestTree
    $app = Start-TestApp @($root)
    Start-ObservedWatcher $app $root | Out-Null
    $worker = Start-FixtureMutation $root
    Wait-Until { Test-Path -LiteralPath $worker.Ready } `
        'The external writer is actively mutating the watched root' | Out-Null
    Stop-TestApp $app
    Assert-Equal $app.Process.ExitCode 0 `
        'Shutdown cancels pending directory notifications and joins watcher threads cleanly'
    Stop-FixtureMutation $worker
    $moved = Join-Path $Context.Root 'moved-after-exit'
    [IO.Directory]::Move($root, $moved)
    Assert-True ([IO.Directory]::Exists($moved)) `
        'No surviving app or worker handle prevents the fixture root from moving'
}

Register-Scenario lifecycle.watcher-events Lifecycle `
    'External create/write/rename/delete notifications and history clearing' `
    Test-WatcherTransitions -Tags External,Race -Requires Windows,Desktop
Register-Scenario lifecycle.watcher-filter Lifecycle 'Watcher pause/restart and invalid live filters preserve history' `
    Test-WatcherPauseFilter -Tags External,Race -Requires Windows,Desktop

Register-Scenario lifecycle.watcher-shutdown Lifecycle `
    'Shutdown during notification traffic cancels I/O and releases handles' `
    Test-WatcherShutdown -Tags External,Race -Requires Windows,Desktop

foreach ($multiRoot in $false, $true) {
    $scope = if ($multiRoot) { 'multiple' } else { 'single' }
    Register-Scenario "interaction.watcher-refresh.$scope" Interaction `
        'Watcher snapshot refresh reconciles deleted and modified paths in the current scan' `
        Test-WatcherRefresh -Tags External -Requires Windows,Desktop -Data @{ MultiRoot = $multiRoot }
}
