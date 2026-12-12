function Start-StorageFixture {
    param([string] $Protocol, [string] $AzureEndpoint, [string] $DavEndpoint)
    $directory = Join-Path ([IO.Path]::GetTempPath()) ('WinDirStatStorage-' + [guid]::NewGuid().ToString('N'))
    [IO.Directory]::CreateDirectory($directory) | Out-Null
    $ready = Join-Path $directory 'ready.json'
    $info = [Diagnostics.ProcessStartInfo]::new()
    $info.FileName = Join-Path $PSHOME 'pwsh.exe'
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    foreach ($argument in @('-NoProfile', '-NonInteractive', '-File',
        (Join-Path $PSScriptRoot '../Fixtures/StorageServer.ps1'), '-Protocol', $Protocol, '-ReadyFile', $ready)) {
        $info.ArgumentList.Add($argument)
    }
    if ($AzureEndpoint) {
        foreach ($argument in '-AzureEndpoint', $AzureEndpoint, '-DavEndpoint', $DavEndpoint) {
            $info.ArgumentList.Add($argument)
        }
    }
    $fixture = [pscustomobject]@{
        Process = $null; Directory = $directory; Output = $null; Errors = $null; Endpoint = ''
    }
    try {
        $fixture.Process = [Diagnostics.Process]::Start($info)
        $fixture.Output = $fixture.Process.StandardOutput.ReadToEndAsync()
        $fixture.Errors = $fixture.Process.StandardError.ReadToEndAsync()
        $deadline = [datetime]::UtcNow.AddSeconds(90)
        do {
            if ($fixture.Process.WaitForExit(100)) {
                throw ('The storage fixture exited during startup. ' + $fixture.Errors.GetAwaiter().GetResult())
            }
            if (Test-Path -LiteralPath $ready) {
                $fixture.Endpoint = (Get-Content -LiteralPath $ready -Raw | ConvertFrom-Json).endpoint
                if ($fixture.Endpoint -notmatch '^http://127\.0\.0\.1:\d+$') {
                    throw 'The storage fixture did not bind to loopback.'
                }
                return $fixture
            }
        } until ([datetime]::UtcNow -ge $deadline)
        throw 'The storage fixture did not become ready.'
    } catch {
        Stop-StorageFixture $fixture
        throw
    }
}

function Stop-StorageFixture {
    param([object] $Fixture)
    if (-not $Fixture) { return }
    if ($Fixture.Process) {
        if (-not $Fixture.Process.HasExited) {
            $Fixture.Process.Kill($true)
            [void]$Fixture.Process.WaitForExit(5000)
        }
        $Fixture.Process.Dispose()
    }
    foreach ($name in 'ready.json', 'ready.json.tmp') {
        Remove-Item -LiteralPath (Join-Path $Fixture.Directory $name) -Force -ErrorAction SilentlyContinue
    }
    [IO.Directory]::Delete($Fixture.Directory, $false)
}

function Start-StorageFixtures {
    param([hashtable] $Fixtures, [string[]] $Requires)
    $fixtures.Previous = @{}
    $fixtures.Containers = [Collections.Generic.List[string]]::new()
    if ('S3' -in $Requires -and -not $env:WDS_S3_TEST_ENDPOINT) {
        $fixtures.S3 = Start-StorageFixture S3
        $fixtures.Previous['WDS_S3_TEST_ENDPOINT'] = $env:WDS_S3_TEST_ENDPOINT
        $env:WDS_S3_TEST_ENDPOINT = $fixtures.S3.Endpoint
    }
    if ('Remote' -notin $Requires -or $env:WDS_REMOTE_TEST_ENDPOINT) { return }
    if (-not (Get-Command docker -ErrorAction SilentlyContinue)) { return }
    docker version --format '{{.Server.Version}}' 2>$null | Out-Null
    if ($LASTEXITCODE -ne 0) { return }

    $network = 'windirstat-remote-' + [guid]::NewGuid().ToString('N')
    docker network create $network | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Could not create the isolated fixture network.' }
    $fixtures.Network = $network
    $key = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes('WinDirStat fixture key only' * 2))
    $azure = "$network-azure"
    $image = 'mcr.microsoft.com/azure-storage/azurite@sha256:' +
        '830430c1da1a2d537e08f3e6764dd1f5ae00cf0346bcaf625b968ec3f0971fd5'
    docker run --detach --rm --name $azure --network $network --network-alias azurite --publish 127.0.0.1::10000 `
        --env "AZURITE_ACCOUNTS=windirstat:$key" $image azurite-blob `
        --blobHost 0.0.0.0 --disableProductStyleUrl | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Could not start Azurite.' }
    $fixtures.Containers.Add($azure)
    $dav = "$network-dav"
    $configuration = Join-Path $PSScriptRoot '../Fixtures/WebDav.conf'
    $startDav = 'mkdir -p /usr/local/apache2/htdocs/dav /usr/local/apache2/htdocs/delete && ' +
        'chmod 777 /usr/local/apache2/htdocs/dav /usr/local/apache2/htdocs/delete && ' +
        'htpasswd -bc /tmp/dav-passwords fixture windirstat-test-password && exec httpd-foreground'
    docker run --detach --rm --name $dav --network $network --network-alias dav --publish 127.0.0.1::80 `
        --mount "type=bind,source=$configuration,target=/usr/local/apache2/conf/httpd.conf,readonly" `
        --entrypoint sh httpd@sha256:03f858efb82c25cb0f9962946615cdcdaf26927cb971722149b563197cfd0fdd `
        -c $startDav | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Could not start Apache WebDAV.' }
    $fixtures.Containers.Add($dav)
    foreach ($entry in @(
        @{ Name = 'WDS_REMOTE_AZURE_ENDPOINT'; Container = $azure; Port = '10000/tcp'; Suffix = '/windirstat' },
        @{ Name = 'WDS_REMOTE_DAV_ENDPOINT'; Container = $dav; Port = '80/tcp'; Suffix = '/dav/' }
    )) {
        $binding = docker port $entry.Container $entry.Port
        if ($LASTEXITCODE -ne 0 -or $binding -notmatch '^127\.0\.0\.1:\d+$') {
            throw 'Missing loopback fixture binding.'
        }
        $fixtures.Previous[$entry.Name] = [Environment]::GetEnvironmentVariable($entry.Name)
        [Environment]::SetEnvironmentVariable($entry.Name, "http://$binding" + $entry.Suffix)
    }
    $fixtures.Remote = Start-StorageFixture Remote $env:WDS_REMOTE_AZURE_ENDPOINT $env:WDS_REMOTE_DAV_ENDPOINT
    $fixtures.Previous['WDS_REMOTE_TEST_ENDPOINT'] = $env:WDS_REMOTE_TEST_ENDPOINT
    $env:WDS_REMOTE_TEST_ENDPOINT = $fixtures.Remote.Endpoint
}

function Stop-StorageFixtures {
    param([hashtable] $Fixtures)
    foreach ($entry in $fixtures.Previous.GetEnumerator()) {
        [Environment]::SetEnvironmentVariable($entry.Key, $entry.Value)
    }
    try {
        Stop-StorageFixture $fixtures['S3']
        Stop-StorageFixture $fixtures['Remote']
    } finally {
        foreach ($container in $fixtures.Containers) { docker stop --time 1 $container | Out-Null }
        if ($fixtures['Network']) {
            docker network rm $fixtures.Network | Out-Null
            if ($LASTEXITCODE -ne 0) { throw 'Could not remove the isolated storage network.' }
        }
    }
}

function Invoke-StorageScenario {
    param($Context)
    $s3 = 'S3' -in $Context.Scenario.Requires
    $endpoint = if ($s3) { $env:WDS_S3_TEST_ENDPOINT } else { $env:WDS_REMOTE_TEST_ENDPOINT }
    $before = Invoke-RestMethod "$endpoint/__stats"
    $since = [datetime]::UtcNow.ToString('o')
    & $Context.Scenario.Body $Context $Context.Scenario.Data
    $after = Invoke-RestMethod "$endpoint/__stats"
    Assert-Equal ($after.downloads - $before.downloads) 0 'Scanning does not download objects'
    if ($s3) {
        Assert-True ($after.signed -gt $before.signed) 'The fixture verified this scan with AWS Signature Version 4'
    } elseif ($script:StorageFixtures['Network']) {
        foreach ($container in $script:StorageFixtures.Containers) {
            $log = docker logs --since $since $container 2>&1 | Out-String
            if ($LASTEXITCODE -ne 0) { throw "Could not read storage service logs for $container" }
            Assert-True ($log -notmatch '"GET /(?:dav|delete)/|"(?:GET|HEAD) /windirstat/(?:objects|deleteobjects)/') `
                'Enumeration requests neither file content nor per-object metadata'
        }
    }
}

function Invoke-StorageSuite {
    param([string] $Scenario, [string] $ExePath, [string] $OutputPath, [switch] $KeepArtifacts, [int] $Repeat = 1)
    $arguments = @('-NoProfile', '-NonInteractive', '-STA', '-File', (Join-Path $PSScriptRoot '../Test-WinDirStat.ps1'),
        '-Scenario', $Scenario, '-RequireAll', '-Repeat', $Repeat)
    if ($ExePath) { $arguments += @('-ExePath', $ExePath) }
    if ($OutputPath) { $arguments += @('-OutputPath', $OutputPath) }
    if ($KeepArtifacts) { $arguments += '-KeepArtifacts' }
    & (Join-Path $PSHOME 'pwsh.exe') @arguments
}

function Set-StorageTestCredential {
    param([string] $Target, [string] $User, [string] $Secret, [string] $Token = '')
    $endpoint = $Target
    if ($Target -match '^(s3://windirstat-[a-z-]+/\?region=us-east-1&|azure://windirstat/[^/?]+/\?)endpoint=') {
        $endpoint = [Uri]::UnescapeDataString(($Target -split 'endpoint=', 2)[1])
    }
    if ($endpoint -notmatch '^http://127\.0\.0\.1:\d+(?:/|$)' -or -not $User -or -not $Secret) {
        throw 'Only loopback fixture credentials can be saved.'
    }
    $name = 'WinDirStat/' + $Target
    Add-Cleanup 'Remove fixture-only storage credential' {
        param($name); [WdsNativeCredentials]::Remove($name)
    } @($name)
    if ($Token) { $Secret += "`n$Token" }
    [WdsNativeCredentials]::Save($name, $User, $Secret)
}

function New-S3Runner {
    param([hashtable] $Settings = @{}, [switch] $NoCredentials)
    $runner = New-TestRunner $Settings
    $empty = Join-Path $runner.Directory 'empty-credentials'
    [IO.File]::WriteAllText($empty, '')
    $runner | Add-Member Environment @{
        AWS_ACCESS_KEY_ID = 'ignored-access'; AWS_SECRET_ACCESS_KEY = 'ignored-secret'
        AWS_SESSION_TOKEN = 'ignored-token'; AWS_PROFILE = 'ignored-profile'; AWS_REGION = 'ignored-region'
        AWS_CONFIG_FILE = $empty; AWS_SHARED_CREDENTIALS_FILE = $empty
        AWS_ENDPOINT_URL = ''; AWS_ENDPOINT_URL_S3 = ''
    }
    if (-not $NoCredentials) {
        foreach ($bucket in 'test', 'other', 'denied', 'malformed', 'missing-metadata', 'loop',
            'partial', 'retry', 'slow', 'token', 'wide', 'branch', 'entities', 'duplicate-metadata', 'missing-token') {
            Set-StorageTestCredential (Get-S3Target -Bucket "windirstat-$bucket") 'windirstat-test' `
                'windirstat-test-secret' 'temporary-test-token'
        }
    }
    return $runner
}

function Get-S3Target {
    param([string] $Bucket = 'windirstat-test', [string] $Prefix = '')
    return "s3://$Bucket/" + [Uri]::EscapeDataString($Prefix).Replace('%2F', '/') +
        '?region=us-east-1&endpoint=' + [Uri]::EscapeDataString($env:WDS_S3_TEST_ENDPOINT)
}

function New-RemoteRunner {
    param([hashtable] $Settings = @{}, [string] $Protocol = 'webdav', [switch] $NoCredentials)
    $runner = New-TestRunner $Settings
    $runner | Add-Member Environment @{}
    if (-not $NoCredentials) {
        $credentials = Invoke-RestMethod "$env:WDS_REMOTE_TEST_ENDPOINT/__settings"
        $user = if ($Protocol -eq 'azure') { 'windirstat' } else { 'fixture' }
        $secret = if ($Protocol -eq 'azure') { $credentials.key } else { 'windirstat-test-password' }
        foreach ($mode in '', 'denied', 'malformed', 'missing-metadata', 'entities', 'loop', 'partial',
            'retry', 'encoded', 'slow', 'foreign', 'escape', 'oversize', 'oversize-queued',
            'oversize-escaped', 'empty-date', 'delete-partial', 'parallel') {
            Set-StorageTestCredential (Get-RemoteTarget $Protocol -Mode $mode) $user $secret
        }
        if ($Protocol -eq 'webdav') {
            Set-StorageTestCredential (Get-RemoteTarget webdav 'unicode/') $user $secret
        }
    }
    return $runner
}

function Get-RemoteTarget {
    param([string] $Protocol, [string] $Prefix = '', [string] $Mode)
    if ($Protocol -eq 'webdav') {
        if ($Mode) { return "$env:WDS_REMOTE_TEST_ENDPOINT/$Mode/" }
        return $env:WDS_REMOTE_DAV_ENDPOINT + [Uri]::EscapeDataString($Prefix).Replace('%2F', '/')
    }
    $endpoint = if ($Mode) { $env:WDS_REMOTE_TEST_ENDPOINT } else { $env:WDS_REMOTE_AZURE_ENDPOINT }
    $container = if ($Mode) { $Mode } else { 'objects' }
    return "azure://windirstat/$container/" + [Uri]::EscapeDataString($Prefix).Replace('%2F', '/') +
        '?endpoint=' + [Uri]::EscapeDataString($endpoint)
}

function Assert-StorageObjectSizes {
    param([object[]] $Files, [string] $Base, $Manifest, [string[]] $Names)
    Assert-Equal $Files.Count $Names.Count 'Every remote file is enumerated exactly once'
    $actual = [Collections.Generic.Dictionary[string,long]]::new([StringComparer]::Ordinal)
    foreach ($file in $Files) {
        Assert-True ($file.Name.StartsWith($Base, [StringComparison]::Ordinal)) "Source identity for $($file.Name)"
        $name = [Uri]::UnescapeDataString(($file.Name -split '\?', 2)[0].Substring($Base.Length))
        $actual.Add($name, [long]$file.'Logical Size')
    }
    foreach ($name in $Names) {
        Assert-True $actual.ContainsKey($name) "Exact name is preserved: $name"
        Assert-Equal $actual[$name] ([long]$Manifest[$name]) "Metadata size matches the server: $name"
    }
}

function Assert-S3Objects {
    param([object[]] $Rows, [string] $Prefix = '', [string] $Bucket = 'windirstat-test')
    $manifest = (Invoke-WebRequest "$env:WDS_S3_TEST_ENDPOINT/__manifest").Content | ConvertFrom-Json -AsHashtable
    $names = @($manifest.Keys | Where-Object { $_.StartsWith($Prefix, [StringComparison]::Ordinal) })
    $objects = @(Get-ReportFiles $Rows | Where-Object Name -Like 's3://*')
    Assert-StorageObjectSizes $objects "s3://$Bucket/" $manifest $names
    if ($Rows[0].Name -like 's3://*') {
        $total = [long]($names | ForEach-Object { $manifest[$_] } | Measure-Object -Sum).Sum
        Assert-Equal ([long]$Rows[0].'Logical Size') $total 'Prefix aggregation preserves the total object size'
        Assert-Equal ([long]$Rows[0].Files) ([long]$names.Count) 'Prefix aggregation preserves the object count'
    }
}

function Assert-RemoteObjects {
    param([object[]] $Rows, [string] $Protocol, [string] $Prefix = '')
    $manifest = (Invoke-WebRequest "$env:WDS_REMOTE_TEST_ENDPOINT/__manifest").Content | ConvertFrom-Json -AsHashtable
    $expected = $manifest[$Protocol]
    $base = (Get-RemoteTarget $Protocol) -split '\?', 2 | Select-Object -First 1
    $files = @(Get-ReportFiles $Rows | Where-Object Name -Match '^\w+://')
    $names = @($expected.Keys | Where-Object { $_.StartsWith($Prefix, [StringComparison]::Ordinal) })
    Assert-StorageObjectSizes $files $base $expected $names
    Assert-True (-not ($Rows | Where-Object Name -Match 'windirstat-test-password|AccountKey=|[?&]sig=')) `
        'Reports contain connection identities without credentials'
}

function Suspend-StorageTestScan {
    param([string] $Endpoint, $Runner, [string] $Target)
    Invoke-RestMethod "$Endpoint/__control?slow=1" | Out-Null
    Add-Cleanup 'Reset delayed storage response' {
        param($url); Invoke-RestMethod "$url/__control?slow=0" | Out-Null
    } @($Endpoint)
    $before = (Invoke-RestMethod "$Endpoint/__stats").slow
    $app = Start-TestApp -Runner $Runner -Roots @($Target) -DuringScan
    Wait-Until { (Invoke-RestMethod "$Endpoint/__stats").slow -gt $before } 'A listing is delayed' | Out-Null
    $timer = [Diagnostics.Stopwatch]::StartNew()
    Invoke-AppCommand $app 'ID_SCAN_SUSPEND'
    Wait-Until { (Get-AppCommandState $app 'ID_SCAN_RESUME').Enabled } 'Pause interrupts I/O' -Seconds 5 | Out-Null
    Assert-True ($timer.Elapsed.TotalSeconds -lt 5) 'Pause responds before the delayed server response arrives'
    return $app
}

function Get-StorageDeletionNames {
    param([object[]] $Rows, [string] $Target)
    $base = ($Target -split '\?', 2)[0]
    return @(Get-ReportFiles $Rows | Where-Object { $_.Name.StartsWith($base, [StringComparison]::Ordinal) } |
        ForEach-Object { [Uri]::UnescapeDataString(($_.Name -split '\?', 2)[0].Substring($base.Length)) } |
        Sort-Object -CaseSensitive)
}

function Get-StorageDeletionError {
    param([object] $App, [switch] $AnyError)
    foreach ($dialog in [TestDesktop]::Windows($App.Process.Id)) {
        if ([TestDesktop]::Class($dialog) -ne '#32770' -or -not [TestDesktop]::IsWindowVisible($dialog)) { continue }
        $children = [TestDesktop]::Children($dialog)
        $message = ($children | ForEach-Object { [TestDesktop]::Text($_) }) -join "`n"
        $hasOk = @($children | Where-Object {
            [TestDesktop]::Class($_) -eq 'Button' -and [TestDesktop]::Text($_).Replace('&', '').Trim() -eq 'OK'
        }).Count -gt 0
        if ($message -match 'HTTP \d+' -or $AnyError -and $hasOk) {
            return [pscustomobject]@{ Dialog = $dialog; Message = $message }
        }
    }
}

function New-StorageDeletionRunner {
    param([string] $Protocol, [hashtable] $Settings = @{}, [switch] $Sas, [switch] $ReadOnly)
    $endpoint = if ($Protocol -eq 's3') { $env:WDS_S3_TEST_ENDPOINT } else { $env:WDS_REMOTE_TEST_ENDPOINT }
    Invoke-RestMethod "$endpoint/__control?seed=delete&delete=" | Out-Null
    if ($Protocol -eq 's3') {
        $runner = New-S3Runner $Settings -NoCredentials
        $target = Get-S3Target -Bucket 'windirstat-delete'
        Set-StorageTestCredential $target 'windirstat-test' 'windirstat-test-secret' 'temporary-test-token'
        Add-Cleanup 'Reset S3 deletion fault' { param($url); Invoke-RestMethod "$url/__control?delete=" | Out-Null } `
            @($endpoint)
    } else {
        $runner = New-RemoteRunner $Settings -Protocol $Protocol -NoCredentials
        if ($Protocol -eq 'azure') {
            $target = (Get-RemoteTarget azure).Replace('/objects/', '/deleteobjects/')
            $credentials = Invoke-RestMethod "$endpoint/__settings"
            $secret = if ($ReadOnly) { $credentials.sas }
                elseif ($Sas) { $credentials.deleteSas }
                else { $credentials.key }
            Set-StorageTestCredential $target 'windirstat' $secret
        } else {
            $target = $env:WDS_REMOTE_DAV_ENDPOINT -replace '/dav/$', '/delete/'
            Set-StorageTestCredential $target 'fixture' 'windirstat-test-password'
        }
    }
    return $runner, $target
}

function Invoke-StorageRetry {
    param($Runner, [string] $Endpoint, [string] $Target)
    Invoke-RestMethod "$Endpoint/__control?retry=reset" | Out-Null
    $before = (Invoke-RestMethod "$Endpoint/__stats").retries
    $rows = Invoke-ScanReport $Runner @($Target) 'retry'
    $after = (Invoke-RestMethod "$Endpoint/__stats").retries
    Assert-True ($after -gt $before) 'The server throttled this scan before it recovered'
    return ,$rows
}
