function Test-PauseResumeScan {
    param($Context, $Case)
    $app = Start-TestApp @($Context.Fixture) -Settings @{
        Options = @{ ScanningThreads = 8 }; DupeView = @{ ScanForDuplicates = 1 }
    }
    $count = $script:ExtendedStressFileCount
    $root = New-StressTree -Count $count
    $first = Get-ChildItem -LiteralPath $root -File -Recurse | Select-Object -First 1 -ExpandProperty FullName
    $duplicates = @($first, (Join-Path $root 'duplicate-a.bin'), (Join-Path $root 'duplicate-b.bin'))
    Copy-Item -LiteralPath $first -Destination $duplicates[1]
    Copy-Item -LiteralPath $first -Destination $duplicates[2]
    Invoke-AppCommand $app 'ID_REFRESH_ALL'
    Wait-AppScanning $app
    Invoke-AppCommand $app 'ID_SCAN_SUSPEND'
    Wait-Until {
        (Get-AppCommandState $app 'ID_SCAN_RESUME').Enabled -and [TestDesktop]::Text($app.Window) -like '*(Suspended)*'
    } 'Suspension reaches the UI and worker queues' | Out-Null
    $list = Get-AppList $app -AllFiles
    $state = @{ Last = '' }
    Wait-Until {
        $counts = [NativeListViewHelper]::GetItemTexts($list, 6) -join '|'
        $same = $state.Last -eq $counts
        $state.Last = $counts
        return $same
    } 'In-flight scan updates settle while suspended' -StableMilliseconds 500 | Out-Null
    $before = $state.Last
    Wait-Until { ([NativeListViewHelper]::GetItemTexts($list, 6) -join '|') -eq $before } `
        'Suspended file counts remain unchanged' -StableMilliseconds 700 | Out-Null
    Invoke-AppCommand $app 'ID_SCAN_RESUME' -Wait
    Wait-Until { -not (Get-AppCommandState $app 'ID_SCAN_STOP').Enabled } `
        'Scan completion disables Stop without additional input' -Seconds 3 | Out-Null
    $rows = Save-AppReport $app 'resumed'
    Assert-Equal @(Get-ReportFiles $rows).Count ($count + 2) 'Resume completes every file exactly once'
    Assert-Equal ([long]$rows[0].'Logical Size') (([long]$count + 2) * 65536) `
        'Resume preserves recursive byte totals'
    $dupeRows = Save-AppReport $app 'resumed-duplicates' -Command 'ID_SAVE_DUPLICATES'
    Assert-Sequence @($dupeRows.Name | Sort-Object) @($duplicates | Sort-Object) `
        'Resume completes pending duplicate hashes and publishes each matching file once'
    Assert-Equal @($dupeRows.'Hash Prefix' | Sort-Object -Unique).Count 1 `
        'Resumed matching files belong to the same duplicate group'
    Assert-GraphRendered $app | Out-Null
}

function Test-DriveScanProgress {
    param($Context, $Case)

    # Hashing sparse duplicates keeps a drive scan below one percent without filling the fixture volume.
    foreach ($name in 'first.bin', 'second.bin') {
        New-SparseTestFile (Join-Path $Context.Fixture $name) 1GB
    }
    $used = [IO.Directory]::GetLogicalDrives()
    $drive = 90..68 | ForEach-Object { "$([char]$_):" } | Where-Object { "$_\" -notin $used } | Select-Object -First 1
    if (-not $drive) { Skip-Scenario 'No unused drive letter is available.' }
    subst.exe $drive $Context.Fixture
    if ($LASTEXITCODE) { throw 'Cannot map the drive scan fixture.' }
    Add-Cleanup 'Remove the fixture drive mapping' {
        param($Drive)
        subst.exe $Drive /D
        if ($LASTEXITCODE) { throw 'Cannot remove the fixture drive mapping.' }
    } @($drive)

    $app = Start-TestApp @("$drive\") -Settings @{
        Options = @{ PacmanAnimation = 0; ScanningThreads = 1; FileHashAlgorithm = 4 }
        DupeView = @{ ScanForDuplicates = 1 }
    } -DuringScan
    Wait-AppScanning $app
    $bar = [TestDesktop]::Children($app.Window) | Where-Object { [TestDesktop]::Class($_) -eq 'msctls_progress32' } |
        Select-Object -First 1
    Assert-True ([TestDesktop]::Text($app.Window) -like "* - Scanning $drive\") 'The title identifies the active scan'
    Assert-True ($bar -and [TestDesktop]::IsWindowVisible($bar)) 'The status bar shows progress'
    $first = [TestDesktop]::Capture($bar)
    Wait-Until { [TestDesktop]::Difference($first, [TestDesktop]::Capture($bar)) -gt 0.02 } `
        'The progress bar animates before the first percent' -Seconds 3 | Out-Null

    Invoke-AppCommand $app 'ID_SCAN_SUSPEND'
    Wait-Until { [TestDesktop]::Text($app.Window) -like '*(Suspended)*' } 'The scan suspends' | Out-Null
    $paused = Get-StableFrame $bar
    [TestDesktop]::Repaint($bar)
    Assert-FrameEqual $paused (Get-StableFrame $bar) 'A repaint keeps the suspended marquee stationary'
    Invoke-AppCommand $app 'ID_SCAN_RESUME'
    Wait-Until { [TestDesktop]::Difference($paused, [TestDesktop]::Capture($bar)) -gt 0.02 } `
        'The marquee resumes with the scan' -Seconds 3 | Out-Null
    Invoke-AppCommand $app 'ID_SCAN_STOP' -Wait
    Assert-True (-not [TestDesktop]::IsWindow($bar)) 'Stopping the scan removes the progress bar'
}

function Test-StopAndRescan {
    param($Context, $Case)
    $count = if ($Case.Threads -gt 1) { $script:ExtendedStressFileCount } else { $StressFileCount }
    $root = New-StressTree -Count $count
    $app = Start-TestApp @($root) -Settings @{
        Options = @{ ScanningThreads = $Case.Threads }; DupeView = @{ ScanForDuplicates = 1 }
    } -DuringScan
    Wait-AppScanning $app
    if ($Case.Suspended) {
        Invoke-AppCommand $app 'ID_SCAN_SUSPEND'
        Wait-Until { (Get-AppCommandState $app 'ID_SCAN_RESUME').Enabled } `
            'All workers suspend before cancellation' | Out-Null
    }
    Invoke-AppCommand $app 'ID_SCAN_STOP' -Wait
    Assert-True (-not (Get-AppCommandState $app 'ID_SCAN_RESUME').Enabled) `
        'A stopped scan cannot accidentally resume old workers'
    $new = New-TestFile (Join-Path $root 'after-stop.txt') 853
    Invoke-AppCommand $app 'ID_REFRESH_ALL' -Wait
    $rows = Save-AppReport $app 'rescanned'
    Assert-Equal @(Get-ReportFiles $rows).Count ($count + 1) `
        'Rescanning replaces partial data without duplicate rows'
    Assert-Equal @($rows | Where-Object Name -IEQ $new).Count 1 'The new scan observes the external sentinel'
    Assert-GraphRendered $app | Out-Null

    # Queue Stop immediately behind Refresh so it can arrive before the first worker starts.
    foreach ($attempt in 1..3) {
        Invoke-AppCommand $app 'ID_REFRESH_ALL' -Unchecked
        Invoke-AppCommand $app 'ID_SCAN_STOP' -Unchecked -Wait
        Assert-True (-not (Get-AppCommandState $app 'ID_SCAN_STOP').Enabled) 'Stopping a starting scan completes'
    }
    Invoke-AppCommand $app 'ID_REFRESH_ALL' -Unchecked
    Stop-TestApp $app
}

function Test-ScanResizeOverlap {
    param($Context, $Case)
    $root = New-StressTree
    $app = Start-TestApp @($root) -Settings @{ Options = @{ ScanningThreads = 1 }; DupeView = @{ ScanForDuplicates = 1 } } `
        -DuringScan
    Wait-AppScanning $app
    [void] [TestDesktop]::Message($app.Window, 0x0231)
    Add-Cleanup 'Release resize suspension' {
        param($ResizedApp)
        if ([TestDesktop]::IsWindow($ResizedApp.Window)) { [void] [TestDesktop]::Message($ResizedApp.Window, 0x0232) }
    } @($app)
    $rect = [TestDesktop]::Rectangle($app.Window)
    [TestDesktop]::Position($app.Window, $rect[0], $rect[1], 900, 640)
    Invoke-AppCommand $app 'ID_SCAN_SUSPEND'
    Wait-Until { (Get-AppCommandState $app 'ID_SCAN_RESUME').Enabled } `
        'The scan suspends during a live resize' | Out-Null
    [void] [TestDesktop]::Message($app.Window, 0x0232)
    Invoke-AppCommand $app 'ID_SCAN_RESUME' -Wait
    Assert-GraphRendered $app | Out-Null
    $rows = Save-AppReport $app 'resize-overlap'
    Assert-Equal @(Get-ReportFiles $rows).Count $StressFileCount `
        'Overlapping resize and scan suspension releases every worker'
    $baseline = Get-StableFrame (Get-GraphWindow $app)
    [TestDesktop]::Repaint((Get-GraphWindow $app))
    Assert-FrameEqual $baseline (Get-StableFrame (Get-GraphWindow $app)) `
        'Rendering resumes with the current complete model'
}

function Test-ExternalMutationDuringScan {
    param($Context, $Case)
    $root = New-StressTree -Count $script:ExtendedStressFileCount
    $worker = Start-FixtureMutation $root
    Wait-Until { Test-Path -LiteralPath $worker.Ready } 'External mutations have begun' | Out-Null
    $app = Start-TestApp @($root) -Settings @{
        Options = @{ ScanningThreads = 16 }; DupeView = @{ ScanForDuplicates = 1 }
    }
    Wait-Until { (Get-AppCommandState $app 'ID_REFRESH_ALL').Enabled } 'The scan finishes during mutation' | Out-Null
    Assert-True (-not $worker.Process.HasExited) 'The external writer remained active throughout the scan'
    Stop-FixtureMutation $worker
    Invoke-AppCommand $app 'ID_REFRESH_ALL' -Wait
    $rows = Save-AppReport $app 'after-mutations'
    $expected = @([IO.Directory]::EnumerateFiles($root, '*', [IO.SearchOption]::AllDirectories) |
        ForEach-Object { Get-NormalPath $_ } | Sort-Object)
    Assert-Sequence @(Get-ReportFiles $rows | ForEach-Object { Get-NormalPath $_.Name } | Sort-Object) $expected `
        'After external create/rename/delete races, a settled refresh converges to the actual filesystem'
    Assert-GraphRendered $app | Out-Null
}

function Test-ExtensionGroupingDuringScan {
    param($Context, $Case)
    $root = New-StressTree
    $app = Start-TestApp @($root) -Settings @{
        Options = @{ UseFastScanEngine = 0; ScanningThreads = 1 }; DupeView = @{ ScanForDuplicates = 1 }
    } -DuringScan
    Wait-AppScanning $app
    Invoke-AppCommand $app 'ID_SCAN_SUSPEND'
    Wait-Until { (Get-AppCommandState $app 'ID_SCAN_RESUME').Enabled } 'The scan suspends' | Out-Null
    $grouping = Get-AppCommandState $app 'ID_VIEW_GROUP_TYPES'
    Assert-True (-not $grouping.Enabled) 'Extension grouping is unavailable until the scan settles'
    [void] [TestDesktop]::Message($app.Window, 0x0111, (Get-ResourceId 'ID_VIEW_GROUP_TYPES'))
    Assert-Equal (Get-AppCommandState $app 'ID_VIEW_GROUP_TYPES').Checked $grouping.Checked `
        'Direct command dispatch cannot rebuild extension data while workers are active'
    Invoke-AppCommand $app 'ID_SCAN_RESUME' -Wait
    Wait-Until { (Get-AppCommandState $app 'ID_VIEW_GROUP_TYPES').Enabled } `
        'Extension grouping becomes available after worker completion' | Out-Null
    Invoke-AppCommand $app 'ID_VIEW_GROUP_TYPES'
    Assert-Equal (Get-AppCommandState $app 'ID_VIEW_GROUP_TYPES').Checked (-not $grouping.Checked) `
        'Extension grouping works after the scan settles'
    Assert-Equal @(Get-ReportFiles (Save-AppReport $app 'grouped')).Count $StressFileCount `
        'Regrouping preserves the completed scan model'
}

Register-Scenario lifecycle.extension-grouping Lifecycle 'Extension regrouping waits for scan worker completion' `
    Test-ExtensionGroupingDuringScan -Tags Race -Requires Windows,Desktop

Register-Scenario lifecycle.pause-resume Lifecycle 'Suspended workers resume enumeration and duplicate hashing' `
    Test-PauseResumeScan -Tags Race -Requires Windows,Desktop
Register-Scenario lifecycle.drive-progress Lifecycle 'Drive scan progress animates and pauses before one percent' `
    Test-DriveScanProgress -Tags Rendering -Requires Windows,Desktop,Ntfs
Register-Scenario lifecycle.stop-rescan Lifecycle 'Stopping an active scan allows a clean rescan' `
    Test-StopAndRescan -Tags Race -Requires Windows,Desktop -Data @{ Threads = 1; Suspended = $false }
Register-Scenario lifecycle.stop-suspended Lifecycle 'Cancellation of suspended workers permits a clean rescan' `
    Test-StopAndRescan -Tags Race -Requires Windows,Desktop -Data @{ Threads = 8; Suspended = $true }
Register-Scenario lifecycle.resize-overlap Lifecycle `
    'Live resize and scan suspension overlap without stranding rendering' `
    Test-ScanResizeOverlap -Tags Race,Rendering -Requires Windows,Desktop

Register-Scenario lifecycle.mutation-stress Lifecycle `
    'Parallel enumeration and external create/rename/delete traffic converge' `
    Test-ExternalMutationDuringScan -Tags External,Race,Extended -Requires Windows,Desktop
