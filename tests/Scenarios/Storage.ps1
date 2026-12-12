function Test-StorageRoundTrip {
    param($Context, $Case)
    $protocol = $Case.Protocol
    if ($protocol -eq 's3') {
        $runner = New-S3Runner
        $uri = Get-S3Target
    } else {
        $runner = New-RemoteRunner -Protocol $protocol
        $uri = Get-RemoteTarget $protocol
    }
    $source = Invoke-ScanReport $runner @($uri) 'source' -Format $Case.Format
    $app = Start-TestApp -Runner $runner -Report "source.$($Case.Format)" -Roots @($uri)
    $loaded = Save-AppReport $app 'loaded' -Format $Case.Format
    $fields = @('Name', 'Files', 'Folders', 'Logical Size', 'Physical Size', 'Last Change', 'WinDirStat Attributes')
    Assert-Sequence (Get-ReportSignature $loaded $fields) (Get-ReportSignature $source $fields) `
        'Remote identities, metadata, empty directories, and marker objects survive save/reload'
    $list = Get-AppList $app -AllFiles
    Select-AppRows $app $list @('unicode')
    Assert-True (Get-AppCommandState $app 'ID_CLEANUP_DELETE').Enabled 'Remote children support permanent deletion'
    foreach ($command in 'ID_CLEANUP_DELETE_BIN', 'ID_CLEANUP_MOVE_TO', 'ID_CLEANUP_OPEN_SELECTED',
        'ID_CLEANUP_OPEN_IN_CONSOLE', 'ID_COMPUTE_HASH') {
        Assert-True (-not (Get-AppCommandState $app $command).Enabled) `
            'Filesystem actions are unavailable for remote items'
    }
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    $refreshed = Save-AppReport $app 'refreshed'
    if ($protocol -eq 's3') {
        Assert-S3Objects $refreshed
        Assert-GraphRendered $app | Out-Null
    } else { Assert-RemoteObjects $refreshed $protocol }
}

function Test-StorageRecentTargets {
    param($Context, $Case)
    $protocol = $Case.Protocol
    $target = if ($protocol -eq 's3') { Get-S3Target } else { Get-RemoteTarget $protocol }
    $older = if ($protocol -eq 's3') { Get-S3Target -Prefix 'unicode/' } else { Get-RemoteTarget $protocol 'unicode/' }
    $missing = switch ($protocol) {
        s3 { $target.Replace('windirstat-test/', 'windirstat-unsaved/') }
        azure { $target.Replace('/objects/', '/unsavedobjects/') }
        webdav { $target + 'unsaved/' }
    }
    $history = @($older, $missing, $older.Replace('unicode/', 'Unicode/')) +
        @(0..6 | ForEach-Object { $older.Replace('unicode/', "recent-$_/") })
    $otherTargets = @{
        s3 = 's3://other-bucket/path/?region=us-east-1&endpoint=https%3A%2F%2Fstorage.example.invalid'
        azure = 'azure://otheraccount/container/path/?endpoint=https%3A%2F%2Fstorage.example.invalid'
        webdav = 'https://storage.example.invalid/path/'
    }
    $others = @(foreach ($other in $otherTargets.Keys | Where-Object { $_ -ne $protocol }) {
        0..9 | ForEach-Object { $otherTargets[$other].Replace('path/', "path-$_/") }
    })
    $local = New-TestTree
    $settings = @{ DriveSelect = @{
        SelectDrivesCloud = ($history + $others) -join '|'; SelectDrivesFolder = $local
        SelectDrivesRadio = 1; FolderHistoryCount = 1
        SelectDrivesDrives = [IO.Path]::GetPathRoot($local).TrimEnd('\')
    } }
    $runner = if ($protocol -eq 's3') { New-S3Runner $settings } else { New-RemoteRunner $settings -Protocol $protocol }
    $app = Start-TestApp -Runner $runner -Roots @($local)
    $dialog = Open-AppDialog $app 'ID_FILE_SELECT_CLOUD' 'IDC_REMOTE_RECENT'
    $recent = Get-DialogControl $dialog 'IDC_REMOTE_RECENT'
    $names = [NativeListViewHelper]::GetItemTexts($recent)
    Assert-Equal $names.Count 30 'Recent connections from all providers share one chronological list'
    Assert-True ($names[0].Contains('unicode/')) 'The most recent target is first'
    Assert-True (-not ($names -join '|').Contains('?endpoint=')) 'Labels omit encoded connection parameters'
    Assert-Equal ([TestDesktop]::ControlText((Get-DialogControl $dialog 'IDC_REMOTE_STATUS'))) `
        'Credentials Available' 'Available credentials are summarized without exposing secrets'

    Select-CloudRecent $dialog 1
    $editor = Open-CloudConnection $app $dialog 'IDOK'
    Assert-True ([TestDesktop]::IsWindowVisible((Get-DialogControl $editor 'IDC_REMOTE_SECRET'))) `
        'Scanning a target without credentials opens the credential form'
    $userField = if ($protocol -eq 's3') { 'IDC_S3_ACCESS' } else { 'IDC_REMOTE_ACCOUNT' }
    [TestDesktop]::SetText((Get-DialogControl $editor $userField), $(if ($protocol -eq 'azure') { 'windirstat' }
        elseif ($protocol -eq 's3') { 'windirstat-test' } else { 'fixture' }))
    Assert-True (-not [TestDesktop]::IsWindowEnabled([TestDesktop]::GetDlgItem($editor, 1))) `
        'Missing credentials cannot reuse the previous secret'
    Close-AppDialog $editor
    Close-AppDialog $dialog

    $dialog = Open-AppDialog $app 'ID_FILE_SELECT_CLOUD' 'IDC_REMOTE_RECENT'
    $recent = Get-DialogControl $dialog 'IDC_REMOTE_RECENT'
    Assert-True ([NativeListViewHelper]::GetItemTexts($recent)[0].Contains('unicode/')) `
        'Cancel does not promote a selected target'
    $editor = Open-CloudConnection $app $dialog 'IDC_REMOTE_EDIT'
    Assert-True (-not @([TestDesktop]::Children($editor) | Where-Object {
        [TestDesktop]::GetDlgCtrlID($_) -eq (Get-ResourceId 'IDC_REMOTE_SECRET') -and [TestDesktop]::IsWindowVisible($_)
    }).Count) 'Saved credentials are collapsed when editing a connection'
    $endpoint = Get-DialogControl $editor 'IDC_REMOTE_ENDPOINT'
    [TestDesktop]::SetText($endpoint, 'https://another.example.invalid/')
    [void](Get-DialogControl $editor 'IDC_REMOTE_SECRET')
    [TestDesktop]::SetText((Get-DialogControl $editor $userField), $(if ($protocol -eq 'azure') { 'windirstat' }
        elseif ($protocol -eq 's3') { 'windirstat-test' } else { 'fixture' }))
    Assert-True (-not [TestDesktop]::IsWindowEnabled([TestDesktop]::GetDlgItem($editor, 1))) `
        'Changing a connection expands credentials and requires a new secret'
    Close-AppDialog $editor
    $editor = Open-CloudConnection $app $dialog 'IDC_REMOTE_EDIT'
    $field = if ($protocol -eq 'webdav') { 'IDC_REMOTE_ENDPOINT' } else { 'IDC_REMOTE_PREFIX' }
    [TestDesktop]::SetText((Get-DialogControl $editor $field), $(if ($protocol -eq 'webdav') { $target } else { '' }))
    if ($protocol -eq 'webdav') {
        [TestDesktop]::SetText((Get-DialogControl $editor 'IDC_REMOTE_ACCOUNT'), 'fixture')
        [TestDesktop]::SetText((Get-DialogControl $editor 'IDC_REMOTE_SECRET'), 'windirstat-test-password')
    }
    Close-AppDialog $editor 1
    Wait-Until { [TestDesktop]::IsWindowEnabled($dialog) } 'Saving an edit returns to the connection list' | Out-Null
    Close-AppDialog $dialog 1
    Wait-AppIdle $app
    $app.Roots = @($target)
    $localDialog = Open-AppDialog $app 'ID_FILE_SELECT' 'IDC_TARGET_DRIVES_LIST'
    Assert-Equal ([TestDesktop]::Message((Get-DialogControl $localDialog 'IDC_RADIO_TARGET_DRIVES_SUBSET'),
        0x00F0).ToInt32()) 1 'Cloud confirmation preserves local selection mode'
    Assert-Equal ([TestDesktop]::ControlText((Get-DialogControl $localDialog 'IDC_BROWSE_FOLDER'))) $local `
        'The local picker preserves its own recent folder'
    Close-AppDialog $localDialog
    $dialog = Open-AppDialog $app 'ID_FILE_SELECT_CLOUD' 'IDC_REMOTE_RECENT'
    $recent = Get-DialogControl $dialog 'IDC_REMOTE_RECENT'
    Assert-Equal ([NativeListViewHelper]::GetItemTexts($recent).Count) 30 `
        'Adding a target evicts only its oldest provider entry'
    Select-CloudRecent $dialog 1
    Close-AppDialog $dialog 1
    Wait-AppIdle $app
    $app.Roots = @($older)
    $dialog = Open-AppDialog $app 'ID_FILE_SELECT_CLOUD' 'IDC_REMOTE_RECENT'
    $recent = Get-DialogControl $dialog 'IDC_REMOTE_RECENT'
    Assert-Equal ([NativeListViewHelper]::GetItemTexts($recent).Count) 30 `
        'Scanning an existing target does not duplicate it'
    Assert-True ([NativeListViewHelper]::GetItemTexts($recent)[0].Contains('unicode/')) `
        'A scanned target moves to the top'
    Select-CloudRecent $dialog 1
    Invoke-CloudAction $dialog 'IDC_REMOTE_REMOVE' 'IDC_REMOTE_RECENT'
    Assert-Equal ([NativeListViewHelper]::GetItemTexts($recent).Count) 29 `
        'Remove deletes only the selected history entry'
    Close-AppDialog $dialog
    Stop-TestApp $app
    $ini = [IO.File]::ReadAllText($runner.Ini)
    $saved = [regex]::Match($ini, '(?m)^SelectDrivesCloud=(.*)\r?$').Groups[1].Value.TrimEnd("`r") -split '\|'
    Assert-True ($target -cnotin $saved -and $history[-1] -cnotin $saved) 'Removal and oldest-entry eviction persist'
    Assert-True ($older -cin $saved -and $older.Replace('unicode/', 'Unicode/') -cin $saved) `
        'History preserves distinct prefix casing'
    foreach ($other in $others) { Assert-True ($other -cin $saved) 'Other providers retain their ten targets' }
    Assert-True ($ini.Contains("SelectDrivesFolder=$local")) 'Cloud history leaves local folder history intact'

    $app = Start-TestApp -Runner $runner -Roots @($local)
    $dialog = Open-AppDialog $app 'ID_FILE_SELECT_CLOUD' 'IDC_REMOTE_RECENT'
    $recent = Get-DialogControl $dialog 'IDC_REMOTE_RECENT'
    Assert-Equal ([NativeListViewHelper]::GetItemTexts($recent).Count) 29 'A new process restores saved history'
    Close-AppDialog $dialog
    Stop-TestApp $app
    if ($protocol -eq 'webdav') {
        $report = Join-Path $Context.Root 'removed.csv'
        $probe = Invoke-TestProcess $runner @('/saveto', $report, $target)
        Assert-Equal $probe.ExitCode 1 'Removing the only reference revokes the WebDAV collection credential'
        Assert-True (Test-ReportIncomplete (Read-ScanReport $report)[0]) `
            'The inaccessible collection is marked incomplete'
        Assert-RemoteObjects (Invoke-ScanReport $runner @($older) 'retained') $protocol 'unicode/'
        return
    }
    $rows = Invoke-ScanReport $runner @($target) 'credential-retained'
    if ($protocol -eq 's3') { Assert-S3Objects $rows } else { Assert-RemoteObjects $rows $protocol }
}

function Test-StorageResume {
    param($Context, $Case)
    if ($Case.Protocol -eq 's3') {
        $endpoint = $env:WDS_S3_TEST_ENDPOINT
        $app = Suspend-StorageTestScan $endpoint (New-S3Runner) (Get-S3Target -Bucket 'windirstat-slow')
    } else {
        $endpoint = $env:WDS_REMOTE_TEST_ENDPOINT
        $app = Suspend-StorageTestScan $endpoint (New-RemoteRunner -Protocol $Case.Protocol) `
            (Get-RemoteTarget $Case.Protocol -Mode 'slow')
    }
    Invoke-RestMethod "$endpoint/__control?slow=0" | Out-Null
    Invoke-AppCommand $app 'ID_SCAN_RESUME' -Wait
    $resumed = Save-AppReport $app 'resumed'
    if ($Case.Protocol -eq 's3') { Assert-S3Objects $resumed '' 'windirstat-slow' }
    else { Assert-Equal @(Get-ReportFiles $resumed).Count 1 'Resume retries the interrupted directory once' }
}

function Test-StorageDeletion {
    param($Context, $Case)
    $protocol = $Case.Protocol
    $endpoint = if ($protocol -eq 's3') { $env:WDS_S3_TEST_ENDPOINT } else { $env:WDS_REMOTE_TEST_ENDPOINT }
    $settings = @{ Options = @{ ShowMicrosoftProgress = [int]$Case.Microsoft }
        DriveSelect = @{ FilteringExcludeFiles = 'filtered.bin' } }
    $runner, $target = New-StorageDeletionRunner $protocol $settings -Sas:$Case.Sas
    $local = $Context.Fixture
    $localDelete = New-TestFile (Join-Path $local 'local-delete.txt') 73
    $localKeep = New-TestFile (Join-Path $local 'local-keep.txt') 79
    $localEmpty = Join-Path $local 'local-empty'
    New-TestFile (Join-Path $localEmpty 'member.txt') 83 | Out-Null
    $app = Start-TestApp -Runner $runner -Roots @($target, $local)
    $list = Get-AppList $app -AllFiles
    Select-AppRows $app $list @($target)
    foreach ($command in 'ID_CLEANUP_DELETE', 'ID_CLEANUP_EMPTY_FOLDER', 'ID_CLEANUP_DELETE_BIN') {
        Assert-True (-not (Get-AppCommandState $app $command).Enabled) 'Remote scan roots cannot be deleted or emptied'
    }
    Expand-AppDirectory $app $list $target 'bulk'
    Expand-AppDirectory $app $list $local 'local-delete.txt'

    # Select exact case without the harness's Windows filename normalization, together with a local file.
    $texts = [NativeListViewHelper]::GetItemTexts($list)
    $indices = @(for ($i = 0; $i -lt $texts.Length; ++$i) {
        if ($texts[$i] -ceq 'Case.txt' -or $texts[$i] -ceq 'local-delete.txt') { $i }
    })
    Assert-Equal $indices.Count 2 'An exact remote object and a local file form a mixed selection'
    [void][NativeListViewHelper]::FocusListView($list)
    Assert-True ([NativeListViewHelper]::SelectItems($list, [int[]]$indices)) 'The mixed deletion is selected'
    Assert-True (-not (Get-AppCommandState $app 'ID_CLEANUP_DELETE_BIN').Enabled) `
        'Remote selections have no recycle action'
    Invoke-AppCommand $app 'ID_CLEANUP_DELETE' -Wait
    Assert-True (-not [IO.File]::Exists($localDelete) -and [IO.File]::Exists($localKeep)) `
        'Mixed deletion removes only the selected local file'
    $names = Get-StorageDeletionNames (Save-AppReport $app 'case') $target
    Assert-True ('Case.txt' -cnotin $names -and 'case.txt' -cin $names) `
        'Remote deletion preserves case-sensitive siblings'

    Expand-AppDirectory $app $list 'unicode' 'café 雪.txt'
    Expand-AppDirectory $app $list 'odd' '%23 &+.txt'
    Select-AppRows $app $list @('café 雪.txt', '%23 &+.txt')
    if ($protocol -eq 's3') { $before = Invoke-RestMethod "$endpoint/__stats" }
    Invoke-AppCommand $app 'ID_CLEANUP_DELETE' -Wait
    if ($protocol -eq 's3') {
        $after = Invoke-RestMethod "$endpoint/__stats"
        Assert-Equal ($after.batches - $before.batches) 1 'Selected files from separate folders share one batch'
        Assert-Equal ($after.deletions - $before.deletions) 1 `
            'Selected exact identities require one destructive request'
    }
    $names = Get-StorageDeletionNames (Save-AppReport $app 'encoded') $target
    Assert-True ('unicode/café 雪.txt' -cnotin $names -and 'odd/%23 &+.txt' -cnotin $names) `
        'Unicode, percent escapes, spaces, ampersands, and plus signs retain exact deletion identities'
    if ($protocol -eq 's3') {
        Select-AppRows $app $list @('a\b|c"d&%? #.txt', 'dots')
        Invoke-AppCommand $app 'ID_CLEANUP_DELETE' -Wait
        $names = Get-StorageDeletionNames (Save-AppReport $app 'path-syntax') $target
        Assert-True ('odd/a\b|c"d&%? #.txt' -cnotin $names -and 'dots/../file' -cnotin $names) `
            'Object deletion retains literal backslashes and dot path components'
    }

    Select-AppRows $app $list @('empty', 'local-empty')
    Invoke-AppCommand $app 'ID_CLEANUP_EMPTY_FOLDER' -Wait
    $names = Get-StorageDeletionNames (Save-AppReport $app 'emptied') $target
    Assert-True ('empty/member.txt' -cnotin $names -and (Find-AppRow $list 'empty' -Optional) -ge 0) `
        'Empty folder preserves the selected collection'
    Assert-True ([IO.Directory]::Exists($localEmpty) -and
        [IO.Directory]::GetFileSystemEntries($localEmpty).Length -eq 0) `
        'Mixed empty folder also preserves the local folder while removing its contents'
    if ($protocol -ne 'webdav') { Assert-True ('empty/' -cin $names) 'Empty folder preserves its own marker object' }

    # Distinguish a directory from a blob with the same display name using their available actions.
    $texts = [NativeListViewHelper]::GetItemTexts($list)
    $directory = @(for ($i = 0; $i -lt $texts.Length; ++$i) {
        if ($texts[$i] -cne 'same') { continue }
        [void][NativeListViewHelper]::SelectItems($list, [int[]]@($i))
        if ((Get-AppCommandState $app 'ID_CLEANUP_EMPTY_FOLDER').Enabled) { $i }
    })
    Assert-Equal $directory.Count 1 'The directory sharing a blob name is independently selectable'
    [void][NativeListViewHelper]::SelectItems($list, [int[]]$directory)
    Invoke-AppCommand $app 'ID_CLEANUP_DELETE' -Wait
    $names = Get-StorageDeletionNames (Save-AppReport $app 'same-name') $target
    Assert-True (-not @($names | Where-Object { $_.StartsWith('same/', [StringComparison]::Ordinal) }).Count) `
        'Deleting a directory removes its descendants and marker'
    if ($protocol -ne 'webdav') { Assert-True ('same' -cin $names) 'The similarly named sibling blob remains' }

    Invoke-RestMethod "$endpoint/__control?seed=late" | Out-Null
    foreach ($folder in 'folder', 'bulk') {
        $before = if ($protocol -eq 's3') { (Invoke-RestMethod "$endpoint/__stats").deleted } else { 0 }
        if ($folder -eq 'folder') {
            Expand-AppDirectory $app $list 'folder' 'visible.txt'
            Select-AppRows $app $list @('folder')
            $indices = [int[]]@((Find-AppRow $list 'folder'), (Find-AppRow $list 'visible.txt'))
            [void][NativeListViewHelper]::SelectItems($list, $indices)
            Assert-Equal ([NativeListViewHelper]::GetSelectedCount($list)) 1 `
                'Selecting a folder and its child retains only the folder selection'
            Assert-True (Get-AppCommandState $app 'ID_CLEANUP_EMPTY_FOLDER').Enabled `
                'The retained selection is the folder'
        } else { Select-AppRows $app $list @($folder) }
        Invoke-AppCommand $app 'ID_CLEANUP_DELETE' -Wait
        if ($protocol -eq 's3' -and $folder -eq 'folder') {
            Assert-Equal ((Invoke-RestMethod "$endpoint/__stats").deleted - $before) 2 `
                'Overlapping selections delete each scanned object only once'
        }
        if ($protocol -eq 's3' -and $folder -eq 'bulk') {
            Assert-Equal ((Invoke-RestMethod "$endpoint/__stats").deleted - $before) 1005 `
                'The complete paginated deletion plan is processed exactly once'
        }
    }
    $rows = Save-AppReport $app 'deleted'
    $names = Get-StorageDeletionNames $rows $target
    $survivors = @('folder/after-scan.txt')
    if ($protocol -eq 'webdav') { $survivors += 'folder/replaced.txt' }
    Assert-Sequence @($names | Where-Object { $_ -clike 'folder/*' -or $_ -clike 'bulk/*' }) $survivors `
        'The selected folders retain files added or replaced after scanning'
    Assert-True ('folderSibling.txt' -cin $names -and 'keep.txt' -cin $names) 'Unselected sibling objects remain'
    if ($protocol -eq 'webdav') {
        Assert-True ((Find-AppRow $list 'bulk' -Optional) -lt 0 -and (Find-AppRow $list 'folder' -Optional) -ge 0) `
            'An emptied WebDAV collection is removed while one holding unscanned files remains'
    }
    Set-TestSettings $runner @{}
    $fresh = Get-StorageDeletionNames (Invoke-ScanReport $runner @($target) 'unfiltered') $target
    Assert-True ('folder/filtered.bin' -cin $fresh) 'The service retains the filtered file'
    Assert-Sequence @($fresh | Where-Object { $_ -cne 'folder/filtered.bin' }) $names `
        'A fresh service scan confirms every other displayed file'
}
