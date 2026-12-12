function Test-RemoteEnumeration {
    param($Context, $Case)
    $protocol = $Case.Protocol
    $runner = New-RemoteRunner @{ DupeView = @{ ScanForDuplicates = 1 } } -Protocol $protocol
    $uri = Get-RemoteTarget $protocol
    $rows = Invoke-ScanReport $runner @($uri) 'full'
    Assert-RemoteObjects $rows $protocol
    $rows = Invoke-ScanReport $runner @((New-TestTree), $uri, (Get-RemoteTarget $protocol 'unicode/')) 'mixed'
    Assert-RemoteObjects $rows $protocol
    Assert-Equal @((Get-ReportFiles $rows) | Where-Object Name -NotMatch '^(azure|https?)://').Count 10 `
        'Mixed scans retain local files and deduplicate overlapping remote roots'
    if ($protocol -eq 'azure') {
        Set-StorageTestCredential (Get-RemoteTarget azure) 'windirstat' `
            (Invoke-RestMethod "$env:WDS_REMOTE_TEST_ENDPOINT/__settings").sas
        Assert-RemoteObjects (Invoke-ScanReport $runner @((Get-RemoteTarget $protocol 'unicode/')) 'sas') `
            $protocol 'unicode/'
        Assert-RemoteObjects (Invoke-ScanReport $runner @((Get-RemoteTarget $protocol 'prefix-only')) 'prefix') `
            $protocol 'prefix-only'
    }
}

function Test-RemoteFiltering {
    param($Context, $Case)
    $protocol = $Case.Protocol
    foreach ($regex in 0, 1) {
        $runner = New-RemoteRunner -Protocol $protocol
        $path = (Get-RemoteTarget $protocol 'unicode/') -split '\?', 2 | Select-Object -First 1
        $pattern = if ($regex) { [regex]::Escape($path) + '$' } else { $path }
        Set-TestSettings $runner @{ Options = @{ FilteringUseRegex = $regex }
            DriveSelect = @{ FilteringIncludeDirs = $pattern } }
        Assert-RemoteObjects (Invoke-ScanReport $runner @((Get-RemoteTarget $protocol)) "filtered-$regex") `
            $protocol 'unicode/'
        Set-TestSettings $runner @{ Options = @{ FilteringUseRegex = $regex }
            DriveSelect = @{ FilteringIncludeDirs = ''; FilteringExcludeDirs = $pattern } }
        $files = @(Get-ReportFiles (Invoke-ScanReport $runner @((Get-RemoteTarget $protocol)) "excluded-$regex"))
        Assert-Equal @($files | Where-Object Name -Like '*unicode/*').Count 0 `
            'Excluded directory descendants are absent'
        Assert-True ($files.Count -gt 1000) 'Unrelated remote directories are retained'
    }
    if ($protocol -eq 'azure') {
        foreach ($regex in 0, 1) {
            $path = 'azure://windirstat/objects/prefix-only/'
            $pattern = if ($regex) { '^' + [regex]::Escape($path) + '$' } else { $path }
            $runner = New-RemoteRunner @{ Options = @{ FilteringUseRegex = $regex }
                DriveSelect = @{ FilteringIncludeDirs = $pattern } } -Protocol $protocol
            $rows = Invoke-ScanReport $runner @((Get-RemoteTarget $protocol 'prefix-on')) "partial-prefix-filter-$regex"
            $files = @(Get-ReportFiles $rows)
            Assert-Equal $files.Count 1 'Directory filters traverse roots ending within an object-key component'
            Assert-Equal ([long]$files[0].'Logical Size') 13 'Only the included descendant is retained'
        }
    }
}

function Test-RemoteFailures {
    param($Context, $Case)
    $protocol = $Case.Protocol
    $runner = New-RemoteRunner -Protocol $protocol
    $modes = @('denied', 'malformed', 'missing-metadata', 'entities')
    $modes += if ($protocol -eq 'azure') { @('loop', 'partial') } else {
        @('foreign', 'escape', 'oversize', 'oversize-queued', 'oversize-escaped')
    }
    foreach ($mode in $modes) {
        $report = Join-Path $Context.Root "$mode.csv"
        $result = Invoke-TestProcess $runner @('/saveto', $report, (Get-RemoteTarget $protocol -Mode $mode))
        Assert-Equal $result.ExitCode 1 "$mode cannot produce a successful scan"
        $rows = Read-ScanReport $report
        Assert-True (Test-ReportIncomplete $rows[0]) `
            'Incomplete results retain their error state'
        if ($mode -eq 'partial') {
            Assert-True (@(Get-ReportFiles $rows).Count -gt 0) 'Earlier pages survive a later failure'
        }
    }
    $retry = Invoke-StorageRetry $runner $env:WDS_REMOTE_TEST_ENDPOINT (Get-RemoteTarget $protocol -Mode retry)
    Assert-Equal @(Get-ReportFiles $retry).Count 1 'Transient failures retry without duplicate entries'
    if ($protocol -eq 'azure') {
        $encoded = Invoke-ScanReport $runner @((Get-RemoteTarget $protocol -Mode 'encoded')) 'encoded'
        $name = @(Get-ReportFiles $encoded)[0].Name
        Assert-True ($name.Contains('special') -and $name.Contains('%252F.txt')) `
            'Encoded XML names are decoded exactly once'
        Set-StorageTestCredential (Get-RemoteTarget azure) 'windirstat' ([Convert]::ToBase64String([byte[]]::new(32)))
    } else { Set-StorageTestCredential (Get-RemoteTarget webdav) 'fixture' 'incorrect' }
    $result = Invoke-TestProcess $runner @('/saveto', (Join-Path $Context.Root 'unauthorized.csv'),
        (Get-RemoteTarget $protocol))
    Assert-Equal $result.ExitCode 1 'Real servers reject incorrect credentials'
    [WdsNativeCredentials]::Remove('WinDirStat/' + (Get-RemoteTarget $protocol))
    if ($protocol -eq 'azure') {
        $credentials = Invoke-RestMethod "$env:WDS_REMOTE_TEST_ENDPOINT/__settings"
        $runner.Environment.AZURE_STORAGE_ACCOUNT = 'windirstat'
        $runner.Environment.AZURE_STORAGE_KEY = $credentials.key
        $runner.Environment.AZURE_STORAGE_SAS_TOKEN = $credentials.sas
    } else {
        $runner.Environment.WEBDAV_USERNAME = 'fixture'
        $runner.Environment.WEBDAV_PASSWORD = 'windirstat-test-password'
    }
    $result = Invoke-TestProcess $runner @('/saveto', (Join-Path $Context.Root 'environment.csv'),
        (Get-RemoteTarget $protocol))
    Assert-Equal $result.ExitCode 1 'Environment credentials cannot supply a missing connection credential'
    Assert-Equal @(Get-ReportFiles (Read-ScanReport (Join-Path $Context.Root 'environment.csv'))).Count 0 `
        'A scan without supplied credentials cannot return anonymous results'
}

function Test-WebDavCollectionMetadata {
    param($Context, $Case)
    $rows = Invoke-ScanReport (New-RemoteRunner) @((Get-RemoteTarget webdav -Mode empty-date)) 'empty-date'
    Assert-Equal ([long]$rows[0].Files) 0 'An empty collection remains empty'
    Assert-Equal $rows[0].'Last Change' '2025-01-01T00:00:00Z' 'The collection retains its own modification time'
}

function Test-RemoteConnection {
    param($Context, $Case)
    $protocol = $Case.Protocol
    $provider = if ($protocol -eq 'azure') { 'Azure Blob' } else { 'WebDAV' }
    $runner = New-RemoteRunner -NoCredentials
    $credentials = Invoke-RestMethod "$env:WDS_REMOTE_TEST_ENDPOINT/__settings"
    $secret = if ($Case.Sas) { $credentials.sas }
        elseif ($protocol -eq 'azure') { $credentials.key }
        else { 'windirstat-test-password' }
    if ($protocol -eq 'azure') {
        $runner.Environment.AZURE_STORAGE_ACCOUNT = 'windirstat'
        $runner.Environment.AZURE_STORAGE_KEY = $credentials.key
        $runner.Environment.AZURE_STORAGE_SAS_TOKEN = $credentials.sas
    }
    $runner.Environment.WEBDAV_PASSWORD = 'windirstat-test-password'
    $runner.Environment.WEBDAV_USERNAME = 'fixture'
    $app = Start-TestApp -Runner $runner -Roots @((New-TestTree))
    $picker = Open-AppDialog $app 'ID_FILE_SELECT_CLOUD' 'IDC_REMOTE_RECENT'
    $dialog = Open-CloudConnection $app $picker
    Select-CloudProvider $dialog $provider
    $target = Get-RemoteTarget $protocol 'unicode/'
    $values = @{ IDC_REMOTE_SECRET = $secret }
    if ($protocol -eq 'azure') {
        $values.IDC_REMOTE_ACCOUNT = 'windirstat'; $values.IDC_REMOTE_CONTAINER = 'objects'
        $values.IDC_REMOTE_PREFIX = 'unicode/'; $values.IDC_REMOTE_ENDPOINT = $env:WDS_REMOTE_AZURE_ENDPOINT
    } else {
        $values.IDC_REMOTE_ACCOUNT = 'fixture'; $values.IDC_REMOTE_ENDPOINT = $target
    }
    Assert-CloudConnectionFields $dialog $provider $values @(
        'IDC_REMOTE_ENDPOINT', 'IDC_REMOTE_ACCOUNT', 'IDC_REMOTE_SECRET')
    if ($Case.Remember) {
        Set-DialogCheck $dialog 'IDC_REMOTE_REMEMBER' $true
        $credential = 'WinDirStat/' + $(if ($protocol -eq 'azure') { Get-RemoteTarget $protocol } else { $target })
        Add-Cleanup 'Remove fixture-only saved credential' {
            param($name); [WdsNativeCredentials]::Remove($name)
        } @($credential)
    }
    Close-AppDialog $dialog 1
    Wait-Until { [TestDesktop]::IsWindowEnabled($picker) } 'The saved connection returns to the picker' | Out-Null
    Close-AppDialog $picker 1
    Wait-AppIdle $app
    $app.Roots = @($target)
    Assert-RemoteObjects (Save-AppReport $app 'connected') $protocol 'unicode/'
    if ($Case.Remember) {
        Assert-RemoteObjects (Invoke-ScanReport $runner @($target) 'remembered') $protocol 'unicode/'
    } else {
        $probe = Invoke-TestProcess $runner @('/saveto', (Join-Path $Context.Root 'unremembered.csv'), $target)
        Assert-Equal $probe.ExitCode 1 'A fresh process cannot reuse session-only credentials'
    }
    $select = Open-AppDialog $app 'ID_FILE_SELECT_CLOUD' 'IDC_REMOTE_RECENT'
    $recent = Get-DialogControl $select 'IDC_REMOTE_RECENT'
    Assert-True ([NativeListViewHelper]::GetItemTexts($recent)[0].Contains('unicode/')) `
        'Reopening the picker selects the most recent connection'
    Assert-True ([TestDesktop]::IsWindowEnabled([TestDesktop]::GetDlgItem($select, 1))) `
        'The recent connection restores its settings and credentials'
    Close-AppDialog $select
    Assert-True (-not [IO.File]::ReadAllText($runner.Ini).Contains($secret)) `
        'Credentials are absent from settings and history'
}

function Test-RemoteDeletionFailure {
    param($Context, $Case)
    $target = Get-RemoteTarget webdav -Mode 'delete-partial'
    $app = Start-TestApp -Runner (New-RemoteRunner) -Roots @($target)
    $list = Get-AppList $app -AllFiles
    Select-AppRows $app $list @('locked')
    Invoke-AppCommand $app 'ID_CLEANUP_DELETE'
    $errorDialog = Wait-Until { Get-StorageDeletionError $app } 'A WebDAV member failure is displayed'
    Assert-True ($errorDialog.Message.Contains('423')) `
        'A 207 multistatus exposes the failed member status'
    Close-AppDialog $errorDialog.Dialog -ButtonName 'OK'
    Wait-AppIdle $app
    Assert-True ((Find-AppRow $list 'locked' -Optional) -ge 0) 'A collection with undeleted members remains visible'
}

function Test-AzureProtectedDeletion {
    param($Context, $Case)
    $runner, $target = New-StorageDeletionRunner azure -ReadOnly:(-not $Case.Snapshot)
    $app = Start-TestApp -Runner $runner -Roots @($target)
    $list = Get-AppList $app -AllFiles
    Select-AppRows $app $list @('keep.txt')
    Invoke-AppCommand $app 'ID_CLEANUP_DELETE'
    $errorDialog = Wait-Until { Get-StorageDeletionError $app } 'The storage service rejects deletion'
    $status = if ($Case.Snapshot) { '409' } else { '403' }
    Assert-True ($errorDialog.Message.Contains($status)) 'The service reports the expected deletion failure'
    Close-AppDialog $errorDialog.Dialog -ButtonName 'OK'
    Wait-AppIdle $app
    Assert-True ('keep.txt' -cin (Get-StorageDeletionNames (Save-AppReport $app 'denied') $target)) `
        'The protected blob remains in the results'
}

Register-Scenario remote.webdav.collection-metadata Remote 'Empty WebDAV collection metadata' `
    Test-WebDavCollectionMetadata -Tags External -Requires Windows,Remote
Register-Scenario remote.webdav.deletion-failure Remote 'WebDAV partial deletion failures preserve surviving collections' `
    Test-RemoteDeletionFailure -Tags External -Requires Windows,Desktop,Remote
Register-Scenario remote.azure.deletion-permission Remote 'Read-only SAS cannot delete blobs' `
    Test-AzureProtectedDeletion -Tags External -Requires Windows,Desktop,Remote -Data @{ Snapshot = $false }
Register-Scenario remote.azure.deletion-snapshot Remote 'Deleting a blob preserves its unscanned snapshots' `
    Test-AzureProtectedDeletion -Tags External -Requires Windows,Desktop,Remote -Data @{ Snapshot = $true }

foreach ($protocol in 'webdav', 'azure') {
    Register-Scenario "remote.$protocol.recents" Remote 'Recent targets, credential isolation, removal, and persistence' `
        Test-StorageRecentTargets -Tags External,Persistence -Requires Windows,Desktop,Remote -Data @{ Protocol = $protocol }
    Register-Scenario "remote.$protocol.deletion" Remote 'Remote deletion, empty folder, exact identities, and refresh' `
        Test-StorageDeletion -Tags External -Requires Windows,Desktop,Remote `
        -Data @{ Protocol = $protocol; Microsoft = $true; Sas = $false }
    if ($protocol -eq 'azure') {
        Register-Scenario remote.azure.deletion-sas Remote 'Blob deletion using SAS credentials' `
            Test-StorageDeletion -Tags External -Requires Windows,Desktop,Remote `
            -Data @{ Protocol = $protocol; Microsoft = $false; Sas = $true }
    }
    Register-Scenario "remote.$protocol.enumeration" Remote 'Native enumeration against Apache WebDAV or Azurite' `
        Test-RemoteEnumeration -Tags External -Requires Windows,Remote -Data @{ Protocol = $protocol }
    Register-Scenario "remote.$protocol.filtering" Remote 'Remote directory filters preserve traversal and case' `
        Test-RemoteFiltering -Tags External -Requires Windows,Remote -Data @{ Protocol = $protocol }
    Register-Scenario "remote.$protocol.failures" Remote `
        'Authentication, malformed metadata, partial results, and retries' `
        Test-RemoteFailures -Tags External -Requires Windows,Remote -Data @{ Protocol = $protocol }
    $format = if ($protocol -eq 'azure') { 'json' } else { 'csv' }
    Register-Scenario "remote.$protocol.roundtrip.$format" Remote 'Save, reload, scoped refresh, and action availability' `
        Test-StorageRoundTrip -Tags External -Requires Windows,Desktop,Remote `
        -Data @{ Protocol = $protocol; Format = $format }
    Register-Scenario "remote.$protocol.cancellation" Remote 'Pause and resume interrupted network requests' `
        Test-StorageResume -Tags External -Requires Windows,Desktop,Remote -Data @{ Protocol = $protocol }
    Register-Scenario "remote.$protocol.connection" Remote 'Save a connection and scan again from a fresh process' `
        Test-RemoteConnection -Tags External -Requires Windows,Desktop,Remote `
        -Data @{ Protocol = $protocol; Remember = $true; Sas = $false }
}
Register-Scenario remote.azure.connection.sas Remote 'Scan with session-only SAS credentials' `
    Test-RemoteConnection -Tags External -Requires Windows,Desktop,Remote `
    -Data @{ Protocol = 'azure'; Remember = $false; Sas = $true }

function Test-WebDavBoundedTraversal {
    param($Context, $Case)
    Invoke-RestMethod "$env:WDS_REMOTE_TEST_ENDPOINT/__control?parallel=reset" | Out-Null
    $runner = New-RemoteRunner @{ Options = @{ ScanningThreads = 16 } }
    $rows = Invoke-ScanReport $runner @((Get-RemoteTarget webdav -Mode parallel)) 'parallel'
    Assert-Equal @(Get-ReportFiles $rows).Count 12 'Every collection completes under concurrent traversal'
    $maximum = (Invoke-RestMethod "$env:WDS_REMOTE_TEST_ENDPOINT/__stats").maxActiveDav
    Assert-True ($maximum -ge 2 -and $maximum -le 4) 'WebDAV overlaps requests within a four-worker bound'
}

Register-Scenario remote.webdav.bounded-traversal Remote 'WebDAV collection requests overlap with bounded concurrency' `
    Test-WebDavBoundedTraversal -Tags External -Requires Windows,Remote
