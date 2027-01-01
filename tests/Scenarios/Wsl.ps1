function New-WslFixture {
    # A disposable tree on the distribution's root filesystem with names Windows forbids, invalid UTF-8,
    # sparse and hard-linked files, a dangling symlink, and two mounts that a scan must not enter.
    param([string] $Distro)
    $linux = '/var/tmp/wds-test-' + [guid]::NewGuid().ToString('N').Substring(0, 12)
    Add-Cleanup 'Remove the WSL fixture and its mounts' {
        param($distro, $linux)
        Invoke-WslRoot $distro 'umount "$1/bound" "$1/tree/inner-mnt" "$1/mnt" 2>/dev/null; rm -rf "$1"' @($linux) |
            Out-Null
    } @($Distro, $linux)
    Invoke-WslRoot $Distro @'
set -e
r=$1
mkdir -p "$r/tree/deep/er" "$r/tree/empty-dir" "$r/tree/inner-mnt" "$r/mnt" "$r/bound"
head -c 5000 /dev/zero > "$r/tree/deep/er/five-thousand.bin"
printf abc > "$r/tree/colon:name"
printf q > "$r/tree/q?mark"
printf bs > "$r/tree/back\slash"
printf 1234 > "$r/tree/star*pipe|"
printf 'Grüße' > "$r/tree/Grüße.txt"
printf invalid > "$r/tree/$(printf 'bad\377name')"
printf invalid > "$r/tree/$(printf 'lead\365\200\200\342\202name')"
truncate -s 8M "$r/tree/sparse.bin"
head -c 12000 /dev/zero > "$r/tree/linked-a"
ln "$r/tree/linked-a" "$r/tree/linked-b"
ln -s missing-target "$r/tree/link"
mount -t tmpfs wds-test "$r/mnt"
printf hidden > "$r/mnt/inside"
mount -t tmpfs wds-test "$r/tree/inner-mnt"
printf hidden > "$r/tree/inner-mnt/inside"
mount --bind "$r/tree" "$r/bound"
chmod 777 "$r"
'@ @($linux) | Out-Null
    return [pscustomobject]@{ Linux = $linux; Windows = "\\wsl.localhost\$Distro" + $linux.Replace('/', '\') }
}

function Get-WslRelativeRows {
    param([object[]] $Rows, [string] $Root)
    $map = @{}
    foreach ($row in $Rows) {
        $name = [string]$row.Name
        if ($name -ieq $Root) { $map[''] = $row; continue }
        if ($name.StartsWith($Root + '\', [StringComparison]::OrdinalIgnoreCase)) { $map[$name.Substring($Root.Length + 1)] = $row }
    }
    return $map
}

function Test-WslScan {
    param($Context, $Case)
    $distro = Get-WslTestDistro
    $fixture = New-WslFixture $distro
    $runner = New-TestRunner @{ Options = @{ UseFastScanEngine = 1; ExcludeSymbolicLinksFile = 0 } }
    Invoke-WslRoot $distro 'mount -o remount,noexec "$1/mnt"' @($fixture.Linux) | Out-Null
    $previousTmp = $env:TMPDIR
    $previousWsl = $env:WSLENV
    try {
        $env:TMPDIR = $fixture.Linux + '/mnt'
        $env:WSLENV = 'TMPDIR/u'
        $rows = Get-WslRelativeRows (Invoke-ScanReport $runner @($fixture.Windows) 'helper') $fixture.Windows
        Invoke-WslRoot $distro 'test -z "$(find "$1/mnt" -name "wds-wsl-scan.*" -print)"' @($fixture.Linux) | Out-Null
    }
    finally { $env:TMPDIR = $previousTmp; $env:WSLENV = $previousWsl }

    # Forbidden characters appear in the private-use range and invalid UTF-8 as U+FFFD, as on the share: one
    # for each invalid byte and one for a truncated sequence
    $files = [ordered]@{
        'tree\deep\er\five-thousand.bin' = 5000; "tree\colon$([char]0xF03A)name" = 3; "tree\q$([char]0xF03F)mark" = 1
        "tree\back$([char]0xF05C)slash" = 2; "tree\star$([char]0xF02A)pipe$([char]0xF07C)" = 4
        'tree\Grüße.txt' = 7; "tree\bad$([char]0xFFFD)name" = 7; 'tree\sparse.bin' = 8MB
        "tree\lead$(([string][char]0xFFFD) * 4)name" = 7
        'tree\linked-a' = 12000; 'tree\linked-b' = 12000; 'tree\link' = 14
    }
    $folders = @('tree', 'tree\deep', 'tree\deep\er', 'tree\empty-dir', 'tree\inner-mnt', 'mnt', 'bound')
    Assert-Sequence @($rows.Keys | Where-Object { $_ } | Sort-Object) @(@($files.Keys) + $folders | Sort-Object) `
        'The helper retries noexec storage, lists every entry with share names, and does not enter mounts'
    foreach ($file in $files.GetEnumerator()) {
        Assert-Equal ([long]$rows[$file.Key].'Logical Size') ([long]$file.Value) "Logical size of $($file.Key)"
    }
    foreach ($mount in 'mnt', 'bound', 'tree\inner-mnt') {
        Assert-Equal "$($rows[$mount].Files)/$($rows[$mount].Folders)" '0/0' "The $mount mount point stays empty"
    }
    Assert-True ([long]$rows['tree\sparse.bin'].'Physical Size' -lt 8MB) 'A sparse file counts only allocated blocks'
    $linked = @([long]$rows['tree\linked-a'].'Physical Size', [long]$rows['tree\linked-b'].'Physical Size')
    Assert-True (($linked | Measure-Object -Minimum).Minimum -eq 0 -and ($linked | Measure-Object -Maximum).Maximum -ge 12000) `
        'Blocks shared by hard links are counted once'
    $allocated = ($files.Keys | ForEach-Object { [long]$rows[$_].'Physical Size' } | Measure-Object -Sum).Sum
    Assert-Equal ([long]$rows[''].'Physical Size') ([long]$allocated) 'The root totals the allocation of its files'
    Assert-Equal ([long]$rows[''].Files) ([long]$files.Count) 'The root counts every file once'
    Assert-True (-not (Test-ReportIncomplete $rows[''])) 'The helper scan completes'

    # Inodes from different filesystems can coincide, including files mounted inside the scanned tree.
    Add-Cleanup 'Unmount the WSL file fixtures' {
        param($distro, $linux)
        Invoke-WslRoot $distro 'umount "$1/tree/mounted-a" "$1/tree/mounted-b"' @($linux) | Out-Null
    } @($distro, $fixture.Linux)
    Invoke-WslRoot $distro @'
set -e
touch "$1/tree/mounted-a" "$1/tree/mounted-b"
mount --bind "$1/mnt/inside" "$1/tree/mounted-a"
mount --bind "$1/tree/inner-mnt/inside" "$1/tree/mounted-b"
test "$(stat -c %i "$1/tree/mounted-a")" = "$(stat -c %i "$1/tree/mounted-b")"
'@ @($fixture.Linux) | Out-Null
    $mounted = Get-WslRelativeRows (Invoke-ScanReport $runner @($fixture.Windows) 'mounted-files') $fixture.Windows
    $extra = [long]$mounted['tree\mounted-a'].'Physical Size' + [long]$mounted['tree\mounted-b'].'Physical Size'
    Assert-True ($extra -ge 8192) 'Files on distinct mounts keep their separate allocations'
    Assert-Equal ([long]$mounted[''].'Physical Size') ([long]$rows[''].'Physical Size' + $extra) `
        'Equal inode numbers on distinct mounts are not counted as hardlinks'
}

function Test-WslRefresh {
    param($Context, $Case)
    $distro = Get-WslTestDistro
    $fixture = New-WslFixture $distro
    $app = Start-TestApp -Roots @($fixture.Windows) -Settings @{
        Options = @{ UseFastScanEngine = 1; ExcludeSymbolicLinksFile = 0 }
    } -Hidden
    $list = Get-AppListWithRow $app 'tree' 'The scanned WSL tree is listed'
    Select-AppRows $app $list 'bound'
    Assert-True (-not (Get-AppCommandState $app 'ID_CLEANUP_EMPTY_FOLDER').Enabled) `
        'Empty Folder is disabled on a native bind mount'
    Assert-Equal ([NativeListViewHelper]::GetItemTexts($list, 6)[(Find-AppRow $list 'tree')]) '12' `
        'The tree initially holds its twelve files'

    # A refreshed folder deep inside the distribution is listed again by the helper from that folder
    Invoke-WslRoot $distro 'head -c 777 /dev/zero > "$1/tree/added.bin"; touch "$1/tree/empty-dir/scanned" "$1/tree/empty-dir/replaced"' `
        @($fixture.Linux) | Out-Null
    Select-AppRows $app $list 'tree'
    Wait-Until { (Get-AppCommandState $app 'ID_REFRESH_SELECTED').Enabled } 'The folder can be refreshed' | Out-Null
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Assert-Equal ([NativeListViewHelper]::GetItemTexts($list, 6)[(Find-AppRow $list 'tree')]) '15' `
        'Refreshing the folder sees the new files and leaves the mounted tmpfs unentered'

    # A mount protects its selected subtree. An ordinary guest folder can remove its scanned files.
    Select-AppRows $app $list 'tree'
    Invoke-AppCommand $app 'ID_CLEANUP_EMPTY_FOLDER' -Wait
    # The Plan 9 share hides nested tmpfs mounts, so verify the mounted file inside the guest.
    $nestedRetained = "$(Invoke-WslRoot $distro 'test -f "$1/tree/inner-mnt/inside" && echo yes || echo no' `
        @($fixture.Linux))".Trim()
    Assert-Equal $nestedRetained 'yes' 'The nested mount retains its file'
    Assert-True ([IO.File]::Exists($fixture.Windows + '\tree\added.bin')) 'The mounted subtree stays intact'
    [void][NativeListViewHelper]::PostRight($list)
    Wait-Until { (Find-AppRow $list 'empty-dir' -Optional) -ge 0 } 'The ordinary guest directory is listed' | Out-Null
    Invoke-WslRoot $distro 'chmod 777 "$1/tree/empty-dir"; mv "$1/tree/empty-dir/replaced" "$1/old-file";
        touch "$1/tree/empty-dir/after-scan" "$1/tree/empty-dir/replaced"' @($fixture.Linux) | Out-Null
    Select-AppRows $app $list 'empty-dir'
    Invoke-AppCommand $app 'ID_CLEANUP_EMPTY_FOLDER' -Wait
    Assert-True ([IO.File]::Exists($fixture.Windows + '\tree\empty-dir\replaced')) 'The replacement guest file survives'
    Assert-True ([IO.File]::Exists($fixture.Windows + '\tree\empty-dir\after-scan')) 'The unscanned guest file survives'
    Assert-True (-not [IO.File]::Exists($fixture.Windows + '\tree\empty-dir\scanned')) 'The scanned guest file is removed'

    # A mount point refreshed on its own stays unentered, as in the first listing
    Select-AppRows $app $list 'mnt'
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Assert-Equal ([NativeListViewHelper]::GetItemTexts($list, 6)[(Find-AppRow $list 'mnt')]) '0' `
        'Refreshing a mount point keeps it unentered'
}

function Test-WslHardlinks {
    param($Context, $Case)
    $distro = Get-WslTestDistro
    $fixture = New-WslFixture $distro
    Invoke-WslRoot $distro @'
set -e
mkdir -p "$1/links/a" "$1/links/b"
head -c 65536 /dev/zero > "$1/links/a/a.bin"
ln "$1/links/a/a.bin" "$1/links/b/b.bin"
'@ @($fixture.Linux) | Out-Null
    $root = $fixture.Windows + '\links'
    foreach ($name in 'a.bin', 'b.bin') {
        $runner = New-TestRunner @{ Options = @{ UseFastScanEngine = 1 }
            DriveSelect = @{ FilteringIncludeFiles = $name } }
        $rows = Invoke-ScanReport $runner @($root) $name
        Assert-Equal ([long]$rows[0].'Physical Size') 65536L 'A retained hardlink counts its blocks after filtering'
    }

    $app = Start-TestApp -Roots @($root) -Settings @{ Options = @{ UseFastScanEngine = 1 } }
    $list = Get-AppList $app -AllFiles
    Expand-AppDirectory $app $list 'a' 'a.bin'
    Select-AppRows $app $list @('a.bin')
    Invoke-WslRoot $distro 'truncate -s 0 "$1/links/a/a.bin"' @($fixture.Linux) | Out-Null
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    $shrunk = Save-AppReport $app 'shrunk'
    Assert-Equal ([long]$shrunk[0].'Physical Size') 0L 'Refreshing one file replaces stale allocation on its other link'

    Invoke-WslRoot $distro 'head -c 8192 /dev/zero > "$1/links/b/b.bin"' @($fixture.Linux) | Out-Null
    Select-AppRows $app $list @('b')
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    $grown = Save-AppReport $app 'grown'
    Assert-Equal ([long]$grown[0].'Physical Size') 8192L 'A partial refresh counts shared blocks once'

    $counted = @(Get-ReportFiles $grown | Where-Object { [long]$_.'Physical Size' -gt 0 })[0]
    $branch = if ($counted.Name.EndsWith('\a.bin')) { 'a' } else { 'b' }
    Invoke-WslRoot $distro 'rm "$1/links/$2/$2.bin"' @($fixture.Linux, $branch) | Out-Null
    Select-AppRows $app $list @($branch)
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    $deleted = Save-AppReport $app 'deleted'
    Assert-Equal ([long]$deleted[0].'Physical Size') 8192L 'Removing the counted link transfers allocation to its survivor'
    Stop-TestApp $app
    $survivor = if ($branch -eq 'a') { 'b' } else { 'a' }
    Invoke-WslRoot $distro 'ln "$1/links/$2/$2.bin" "$1/links/$3/$3.bin"' @($fixture.Linux, $survivor, $branch) |
        Out-Null

    # Switching engines while refreshing a saved branch replaces all identities in its WSL tree.
    $snapshot = 'grown'
    foreach ($engine in 0, 1) {
        $switched = Start-TestApp -Settings @{ Options = @{ UseFastScanEngine = $engine } } `
            -Report "$snapshot.csv" -Roots @($root)
        $switchedList = Get-AppList $switched -AllFiles
        Select-AppRows $switched $switchedList @('a')
        Invoke-AppCommand $switched 'ID_REFRESH_SELECTED' -Wait
        $snapshot = "engine-$engine"
        $rows = Save-AppReport $switched $snapshot
        Assert-Equal @($rows | Where-Object {
            ([Convert]::ToUInt64($_.Index, 16) -ne 0) -ne [bool]$engine
        }).Count 0 'A partial refresh never mixes native and share identities'
        Assert-Equal ([long]$rows[0].'Physical Size') $(if ($engine) { 8192L } else { 16384L }) `
            'The complete tree uses the selected engine accounting'
        Stop-TestApp $switched
    }
}

function Test-WslInterruption {
    param($Context, $Case)
    $distro = Get-WslTestDistro
    $fixture = New-WslFixture $distro
    Invoke-WslRoot $distro @'
set -e
cat > "$1/helper" <<'SH'
#!/bin/sh
rm -f "$0"
echo ready > "$WDS_TEST_STATE/ready"
head -c 131072 /dev/zero >&2
while [ ! -e "$WDS_TEST_STATE/release" ]; do sleep 0.1; done
SH
cat > "$1/bad-helper" <<'SH'
#!/bin/sh
rm -f "$0"
exec /bin/cat "$WDS_TEST_STATE/stream"
SH
'@ @($fixture.Linux) | Out-Null

    # A directory moved under another during traversal can be listed twice and form a cycle in the snapshot.
    $stream = [IO.MemoryStream]::new()
    $writer = [IO.BinaryWriter]::new($stream)
    $writer.Write([Convert]::FromHexString('57445357534C01000100000000000000'))
    foreach ($entry in @(@(1, 0, ''), @(2, 1, 'a'), @(1, 2, 'b'))) {
        $name = [Text.Encoding]::UTF8.GetBytes($entry[2])
        $writer.Write([byte[]]@(1, 1, 0, 0)); $writer.Write([uint16]$name.Length); $writer.Write([uint16]0)
        $writer.Write([uint32]1); $writer.Write([uint64]$entry[0]); $writer.Write([uint64]$entry[1])
        $writer.Write([uint64]0); $writer.Write([uint64]0); $writer.Write([int64]0)
        $writer.Write([uint32]0); $writer.Write([uint32]0); $writer.Write($name)
    }
    $writer.Write([byte[]]@(3, 0, 0, 0)); $writer.Write([uint32]0); $writer.Write([uint64]3)
    [IO.File]::WriteAllBytes(($fixture.Windows + '\stream'), $stream.ToArray())
    $writer.Dispose()
    $tools = Join-Path $Context.Root 'wsl-tools'
    [IO.Directory]::CreateDirectory($tools) | Out-Null
    [IO.File]::WriteAllText((Join-Path $tools 'cat'),
        "#!/bin/sh`nif [ -e `"`$WDS_TEST_STATE/native`" ]; then exec /bin/cat; fi`n" +
        "/bin/cat >/dev/null`n/bin/cat `"`$WDS_TEST_HELPER`"`n", [Text.UTF8Encoding]::new($false))
    foreach ($command in 'mktemp', 'chmod', 'cp', 'rm', 'head', 'sleep') {
        [IO.File]::WriteAllText((Join-Path $tools $command),
            "#!/bin/sh`nPATH=/usr/bin:/bin exec $command `"`$@`"`n", [Text.UTF8Encoding]::new($false))
    }
    $saved = @{}
    foreach ($name in 'PATH', 'WSLENV', 'WDS_TEST_HELPER', 'WDS_TEST_STATE') {
        $saved[$name] = [Environment]::GetEnvironmentVariable($name)
    }
    try {
        $env:PATH = $tools + ';' + $env:PATH
        $env:WSLENV = 'PATH/l:WDS_TEST_HELPER/u:WDS_TEST_STATE/u'
        $env:WDS_TEST_STATE = $fixture.Linux
        $env:WDS_TEST_HELPER = $fixture.Linux + '/bad-helper'
        $runner = New-TestRunner @{ Options = @{ UseFastScanEngine = 1 } }
        $rows = Get-WslRelativeRows (Invoke-ScanReport $runner @($fixture.Windows) 'cyclic') $fixture.Windows
        Assert-True ($rows.ContainsKey('tree\deep\er\five-thousand.bin') -and -not $rows.ContainsKey('a')) `
            'A cyclic helper snapshot falls back to the share'

        # A distribution shown in place of its disk has no share to fall back on, since the share also lists
        # /proc and the distribution's disk again under /mnt/wslg
        $disk = Get-WslTestDisk $distro
        if ($disk -and (Test-Path -LiteralPath $disk -PathType Leaf)) {
            $diskRunner = New-TestRunner @{ Options = @{ UseFastScanEngine = 1; ScanWslDisks = 1 } }
            $report = Join-Path $Context.Root 'failed-disk.csv'
            $probe = Invoke-TestProcess $diskRunner @('/saveto', $report, [IO.Path]::GetDirectoryName($disk))
            $share = "\\wsl.localhost\$distro"
            $diskRows = Read-ScanReport $report
            $distroRow = $diskRows | Where-Object Name -eq $share
            Assert-True ($probe.ExitCode -ne 0 -and $distroRow -and (Test-ReportIncomplete $distroRow)) `
                'A virtual disk that the helper cannot list is reported as incomplete'
            Assert-Sequence @($diskRows | Where-Object { $_.Name.StartsWith($share + '\') } | ForEach-Object Name) `
                @("$share\<Unused Virtual Disk Space>") `
                'A virtual disk that the helper cannot list is not read through the share'
        }
        else { Write-TestNote "The virtual disk fallback was not checked: $distro has no disk file." }

        # A failed native branch refresh cannot mix share metadata with surviving native hardlinks.
        Invoke-WslRoot $distro @'
set -e
PATH=/usr/bin:/bin
mkdir -p "$1/links/a" "$1/links/b"
head -c 65536 /dev/zero > "$1/links/a/a.bin"
ln "$1/links/a/a.bin" "$1/links/b/b.bin"
touch "$1/native"
'@ @($fixture.Linux) | Out-Null
        $linked = Start-TestApp -Roots @($fixture.Windows + '\links') -Settings @{
            Options = @{ UseFastScanEngine = 1 }
        }
        $linkedList = Get-AppList $linked -AllFiles
        Invoke-WslRoot $distro 'PATH=/usr/bin:/bin rm "$1/native"' @($fixture.Linux) | Out-Null
        Select-AppRows $linked $linkedList @('a')
        Invoke-AppCommand $linked 'ID_REFRESH_SELECTED' -Wait
        $failed = Save-AppReport $linked 'failed-links'
        Assert-Equal ([long]$failed[0].'Physical Size') 65536L 'A failed refresh does not count shared blocks twice'
        Assert-True (Test-ReportIncomplete $failed[0]) `
            'The failed refresh leaves the tree incomplete'
        $branch = $failed | Where-Object Name -EQ ($fixture.Windows + '\links\a')
        Assert-True (Test-ReportIncomplete $branch) 'The helper failure marks the native branch incomplete'

        Invoke-WslRoot $distro 'PATH=/usr/bin:/bin touch "$1/native"' @($fixture.Linux) | Out-Null
        Invoke-AppCommand $linked 'ID_REFRESH_SELECTED' -Wait
        $recovered = Save-AppReport $linked 'recovered-links'
        Assert-Equal ([long]$recovered[0].'Physical Size') 65536L 'Retrying restores the link without double counting'
        Assert-Equal ([long]$recovered[0].Files) 2L 'Retrying restores both hardlinks'
        Assert-True (-not (Test-ReportIncomplete $recovered[0])) `
            'Retrying clears the incomplete result'
        Stop-TestApp $linked
        Invoke-WslRoot $distro 'PATH=/usr/bin:/bin rm "$1/native"' @($fixture.Linux) | Out-Null

        $env:WDS_TEST_HELPER = $fixture.Linux + '/helper'
        $app = Start-TestApp -Roots @($fixture.Windows) -Settings @{
            Options = @{ UseFastScanEngine = 1 }
        } -Hidden -DuringScan
        Wait-Until { Test-Path -LiteralPath ($fixture.Windows + '\ready') } 'The stalled helper starts' | Out-Null
        Wait-AppScanning $app
        Invoke-AppCommand $app 'ID_SCAN_SUSPEND'
        Wait-Until { (Get-AppCommandState $app 'ID_SCAN_RESUME').Enabled } `
            'A silent helper with a full error pipe can be paused' -Seconds 5 | Out-Null
        Invoke-AppCommand $app 'ID_SCAN_RESUME'
        Invoke-AppCommand $app 'ID_SCAN_STOP'
        Wait-AppIdle $app -Seconds 8
        Assert-True (-not (Get-AppCommandState $app 'ID_SCAN_RESUME').Enabled) 'Stopping the stalled helper finishes'
    }
    finally {
        foreach ($name in $saved.Keys) { [Environment]::SetEnvironmentVariable($name, $saved[$name]) }
        Invoke-WslRoot $distro 'touch "$1/release"' @($fixture.Linux) | Out-Null
    }
}

function Get-WslTestDisk {
    # The virtual disk file of a registered distribution, as its registration names it
    param([string] $Distro)
    $lxss = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Lxss'
    foreach ($key in Get-ChildItem -LiteralPath $lxss -ErrorAction Ignore) {
        $entry = Get-ItemProperty -LiteralPath $key.PSPath
        $names = @($entry.PSObject.Properties.Name)
        if ('DistributionName' -notin $names -or 'BasePath' -notin $names -or $entry.DistributionName -ine $Distro) {
            continue
        }
        $file = if ('VhdFileName' -in $names -and $entry.VhdFileName) { $entry.VhdFileName } else { 'ext4.vhdx' }
        return Join-Path ($entry.BasePath -replace '^\\\\\?\\', '') $file
    }
    return ''
}

function Test-WslHostCleanup {
    param($Context, $Case)
    $root = $Context.Fixture
    $guest = [IO.Directory]::CreateDirectory((Join-Path $root 'guest'))
    [IO.Directory]::CreateDirectory((Join-Path $guest.FullName 'guest-empty')) | Out-Null
    $runner = New-TestRunner @{ Options = @{ ShowRemoveEmptyFoldersPrompt = 1 } }
    $rows = Invoke-ScanReport $runner @($root) 'host'
    $share = '\\wsl.localhost\wds-fixture-' + [guid]::NewGuid().ToString('N')
    foreach ($row in $rows) {
        if ($row.Name.StartsWith($guest.FullName, [StringComparison]::OrdinalIgnoreCase)) {
            $row.Name = $share + $row.Name.Substring($guest.FullName.Length)
            $row.'WinDirStat Attributes' = '0x00002004'
        }
    }
    $snapshot = Join-Path $Context.Root 'wsl-host.csv'
    $rows | Export-Csv -LiteralPath $snapshot -Encoding utf8
    $app = Start-TestApp -Runner $runner -Report $snapshot -Roots @($root)
    $list = Get-AppList $app -AllFiles
    Expand-AppDirectory $app $list $share 'guest-empty'
    Select-AppRows $app $list @($root)
    Invoke-AppCommand $app 'ID_CLEANUP_REMOVE_EMPTY'
    Wait-AppIdle $app -Seconds 5
    Assert-True ((Find-AppRow $list 'guest-empty' -Optional) -ge 0) `
        'Host cleanup leaves virtual directories in the loaded model'
}

Register-Scenario wsl.host-cleanup Wsl 'Host cleanup offers no directories inside a virtual disk' `
    Test-WslHostCleanup -Tags Filesystem -Requires Windows,Desktop

function Test-WslRecursiveCleanup {
    param($Context, $Case)
    $root = $Context.Fixture
    $hostFile = New-TestFile (Join-Path $root 'ordinary\host.bin')
    $guestFile = New-TestFile (Join-Path $root 'guest\nested\file.bin')
    foreach ($path in $hostFile, $guestFile) {
        [IO.File]::WriteAllText("${path}:Zone.Identifier", "[ZoneTransfer]`r`nZoneId=3")
    }

    # Mark a local folder as a distribution in the report. Its path starts at 'guest', so resolve it inside
    # the fixture to observe real stream changes without touching a live distribution.
    $runner = New-TestRunner
    $rows = Invoke-ScanReport $runner @($root) 'host'
    $guest = $rows | Where-Object Name -EQ (Join-Path $root 'guest')
    $guest.'WinDirStat Attributes' = '0x00002004'
    $snapshot = Join-Path $Context.Root 'wsl-recursive.csv'
    $rows | Export-Csv -LiteralPath $snapshot -Encoding utf8
    $runner.Directory = $root
    $app = Start-TestApp -Runner $runner -Report $snapshot -Roots @($root)
    $list = Get-AppList $app -AllFiles
    Select-AppRows $app $list @($root)
    Invoke-AppCommand $app 'ID_CLEANUP_REMOVE_MOTW' -Wait
    Assert-Equal @(Get-Item -LiteralPath $hostFile -Stream Zone.Identifier -ErrorAction Ignore).Count 0 `
        'Recursive host cleanup reaches ordinary subfolders'
    Assert-Equal @(Get-Item -LiteralPath $guestFile -Stream Zone.Identifier -ErrorAction Ignore).Count 1 `
        'Recursive host cleanup leaves files inside the distribution alone'

    Select-AppRows $app $list @('guest')
    Invoke-AppCommand $app 'ID_CLEANUP_REMOVE_MOTW' -Wait
    Assert-Equal @(Get-Item -LiteralPath $guestFile -Stream Zone.Identifier -ErrorAction Ignore).Count 0 `
        'Selecting the distribution directly reaches its nested files'
}

Register-Scenario wsl.recursive-cleanup Wsl 'Recursive file cleanup respects the selected side of a WSL disk' `
    Test-WslRecursiveCleanup -Tags Filesystem -Requires Windows,Desktop,Ntfs

function Test-WslDiskScan {
    param($Context, $Case)
    $distro = Get-WslTestDistro
    $disk = Get-WslTestDisk $distro
    if (-not $disk -or -not (Test-Path -LiteralPath $disk -PathType Leaf)) { Skip-Scenario "$distro has no disk file." }
    # Scans name folders by their long names, which can differ from a registration made through 8.3 aliases
    $disk = [WdsNativeFs]::GetLongPath($disk)
    $folder = [IO.Path]::GetDirectoryName($disk)
    $share = "\\wsl.localhost\$distro"
    $fixture = New-WslFixture $distro
    $searchName = 'wds-search-' + [guid]::NewGuid().ToString('N') + '.bin'
    Invoke-WslRoot $distro 'printf search > "$1/tree/$2"' @($fixture.Linux, $searchName) | Out-Null

    # Scanning the folder that holds a running distribution's disk lists the distribution's files in its place
    $runner = New-TestRunner @{ Options = @{ UseFastScanEngine = 1; ScanWslDisks = 1 } }
    $before = [WdsNativeFs]::GetAllocationSize($disk)
    $rows = Invoke-ScanReport $runner @($folder) 'disk'
    $after = [WdsNativeFs]::GetAllocationSize($disk)
    $byName = @{}
    foreach ($row in $rows) { $byName[[string]$row.Name] = $row }
    Assert-True (-not $byName.ContainsKey($disk)) 'The virtual disk is not listed as a file'
    Assert-True ($byName.ContainsKey($share) -and $byName.ContainsKey("$share\<Unused Virtual Disk Space>")) `
        'The distribution and the disk space its files leave unused are listed in place of the disk'
    $total = [long]$byName[$share].'Physical Size'
    Assert-True ($total -ge [Math]::Min($before, $after) -and $total -le [Math]::Max($before, $after)) `
        "The distribution totals the allocation of its disk ($total bytes; disk $before to $after bytes)"

    # The report reopens with the distribution under its folder even where the disk now lives elsewhere
    $report = Join-Path $Context.Root 'moved.csv'
    $text = [IO.File]::ReadAllText((Join-Path $Context.Root 'disk.csv'))
    [IO.File]::WriteAllText($report, $text.Replace("`"$folder", '"C:\WdsMovedDisk'), [Text.UTF8Encoding]::new($false))
    $app = Start-TestApp -Runner $runner -Report $report -Roots @('C:\WdsMovedDisk')
    $list = Get-AppList $app -AllFiles
    $row = Find-AppRow $list $share
    $files = [NativeListViewHelper]::GetItemTexts($list, 6)[$row]
    Assert-Equal ($files -replace '\D', '') ([string]$byName[$share].Files) 'The reopened distribution keeps its files'

    # Search and watcher snapshots must resolve share paths inside a virtual-disk branch after refresh.
    Wait-Until { (Get-AppCommandState $app 'ID_SEARCH').Enabled } 'The reopened report can be searched' | Out-Null
    $searchPath = $fixture.Windows + '\tree\' + $searchName
    $list = Invoke-AppSearch $app $searchName -Folders $false
    Wait-Until { $searchPath -in [NativeListViewHelper]::GetItemTexts($list) } `
        'The virtual-disk file is listed in search results' | Out-Null
    Select-AppRows $app $list @($searchPath)
    Invoke-WslRoot $distro 'printf refreshed > "$1/tree/$2"' @($fixture.Linux, $searchName) | Out-Null
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait

    # The result is restored once the refresh finishes, showing the file's new logical size
    Wait-Until {
        $row = [array]::IndexOf([NativeListViewHelper]::GetItemTexts($list), $searchPath)
        $row -ge 0 -and ([NativeListViewHelper]::GetItemTexts($list, 2)[$row] -replace '\D', '') -eq '9'
    } 'The refreshed search result shows the new file size' | Out-Null
}

function Test-WslRunnerChecks {
    param($Context, $Case)
    $distro = Get-WslTestDistro
    $arm = [Runtime.InteropServices.RuntimeInformation]::OSArchitecture -eq 'Arm64'
    $native, $other = if ($arm) { 'aarch64', 'x86_64' } else { 'x86_64', 'aarch64' }
    $runners = @{}
    foreach ($machine in $native, $other) {
        $runners[$machine] = Get-ChildItem -LiteralPath (Join-Path $RepoRoot 'Build\Temp\WSL') -Recurse -File `
            -Filter "FinderWslRunner-$machine" -ErrorAction Ignore | Sort-Object LastWriteTimeUtc -Descending |
            Select-Object -First 1
    }
    if (-not $runners[$native]) { Skip-Scenario 'Build WinDirStat to produce the WSL runners.' }

    # The runner for this processor runs directly; the other one runs under QEMU when the distribution has it
    $emulator = "$(Invoke-WslRoot $distro "command -v qemu-$other-static || command -v qemu-$other || true")".Trim()
    foreach ($machine in $native, $other) {
        if ($machine -eq $other) {
            if (-not $emulator -or -not $runners[$other]) {
                Write-TestNote "The $other runner was not run: its binary or qemu-$other is missing."
                continue
            }
            $version = "$(Invoke-WslRoot $distro '"$1" --version 2>/dev/null | head -n 1 || true' @($emulator))".Trim()
            if ($version -match 'version\s+(\d+)\.' -and [int]$Matches[1] -lt 9) {
                Write-TestNote "The $other runner was not run: $emulator ($version) lacks openat2 support."
                continue
            }
        }
        $arguments = @('-NoProfile', '-File', (Join-Path $RepoRoot 'tests\Test-WslRunner.ps1'),
            '-Runner', $runners[$machine].FullName, '-Distro', $distro)
        if ($machine -eq $other) { $arguments += @('-Emulator', $emulator) }
        $output = (& ([Environment]::ProcessPath) @arguments 2>&1 | Select-Object -Last 15) -join ' '
        Assert-Equal $LASTEXITCODE 0 "The $machine runner passes its checks: $output"
    }
}

function Test-WslDiskCleanup {
    param($Context, $Case)
    $root = $Context.Fixture
    $disk = New-TestFile (Join-Path $root 'holder\ext4.vhdx') 4096
    $runner = New-TestRunner
    $rows = Invoke-ScanReport $runner @($root) 'physical-disk'

    # Represent the disk as a distribution from a saved scan without mounting or touching a live distribution. The
    # distribution holds one file of the disk's size, so every folder total in the report matches its contents.
    $share = '\\wsl.localhost\wds-fixture-' + [guid]::NewGuid().ToString('N')
    $row = $rows | Where-Object Name -EQ $disk
    $content = $row.PSObject.Copy()
    $content.Name = "$share\content.bin"
    $content.'WinDirStat Attributes' = '0x00002008'
    $row.Name = $share
    $row.'WinDirStat Attributes' = '0x00002004'
    $row.Files = 1
    $row.Folders = 0
    foreach ($folder in @($rows | Where-Object {
        $disk.StartsWith($_.Name.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase) })) {
        $folder.Folders = [long]$folder.Folders + 1
    }
    $index = [Array]::IndexOf($rows, $row)
    $rows = @($rows[0..$index]) + $content + @($rows | Select-Object -Skip ($index + 1))
    $snapshot = Join-Path $Context.Root 'virtual-disk.csv'
    $rows | Export-Csv -LiteralPath $snapshot -Encoding utf8
    $app = Start-TestApp -Runner $runner -Report $snapshot -Roots @($root)
    $list = Get-AppList $app -AllFiles
    Expand-AppDirectory $app $list 'holder' $share
    Select-AppRows $app $list @('holder')
    Invoke-AppCommand $app 'ID_CLEANUP_EMPTY_FOLDER' -Wait
    Assert-True ([IO.File]::Exists($disk)) 'Empty Folder preserves a virtual disk absent from the physical scan'
}

Register-Scenario wsl.scan Wsl 'The WSL helper retries noexec storage and lists share names without entering mounts' `
    Test-WslScan -Tags Wsl,External -Requires Windows,Wsl
Register-Scenario wsl.refresh Wsl 'Refreshing a WSL folder lists it again through the helper' `
    Test-WslRefresh -Tags Wsl,Persistence -Requires Windows,Wsl,NativeLists
Register-Scenario wsl.hardlinks Wsl 'Filtering and partial refresh count WSL hardlinks once' `
    Test-WslHardlinks -Tags Wsl,Persistence -Requires Windows,Wsl,Desktop
Register-Scenario wsl.interruption Wsl 'Silent WSL helpers and error output do not block pause or stop' `
    Test-WslInterruption -Tags Wsl,Race -Requires Windows,Wsl,Desktop
Register-Scenario wsl.disk-cleanup Wsl 'Emptying a host folder preserves a disk represented by a guest tree' `
    Test-WslDiskCleanup -Tags Filesystem -Requires Windows,Desktop
Register-Scenario wsl.disk Wsl 'A running distribution''s disk is listed as its files and reopens from a report' `
    Test-WslDiskScan -Tags Wsl,Persistence,External -Requires Windows,Wsl,Desktop
Register-Scenario wsl.runner Wsl 'The WSL runners preserve concurrent streams, deep paths, and cleanup' `
    Test-WslRunnerChecks -Tags Wsl,External -Requires Windows,Wsl

function Test-WslCaseSensitivePaths {
    param($Context, $Case)
    $distro = Get-WslTestDistro
    $fixture = New-WslFixture $distro
    $upper = $fixture.Windows + '\paths\A'
    $lower = $fixture.Windows + '\paths\a'
    $share = "\\wsl.localhost\$distro"
    $alias = "\\WSL`$\$($distro.ToUpperInvariant())"
    $longShare = "\\?\UNC\WSL.LOCALHOST\$($distro.ToUpperInvariant())"
    $roots = @($upper, $lower, $upper.Replace($share, $alias), $lower.Replace($share, $longShare))
    $expected = @(($upper + '\same.bin'), ($lower + '\same.bin'))
    $runner = New-TestRunner @{ Options = @{ UseFastScanEngine = 1 } }

    Invoke-WslRoot $distro @'
set -e
mkdir -p "$1/paths/A" "$1/paths/a"
head -c 17 /dev/zero > "$1/paths/A/same.bin"
head -c 31 /dev/zero > "$1/paths/a/same.bin"
'@ @($fixture.Linux) | Out-Null
    $source = Invoke-ScanReport $runner $roots 'case'
    $files = @(Get-ReportFiles $source)
    Assert-Equal $files.Count 2 'Case-only Linux roots both survive while UNC aliases are deduplicated'
    foreach ($path in $expected) {
        Assert-Equal @($files | Where-Object Name -CEQ $path).Count 1 'Each exact Linux path is present once'
    }

    # Loading and searching must retain both roots before paths are rebound after a refresh.
    $app = Start-TestApp -Runner $runner -Report 'case.csv' -Roots @($upper, $lower)
    $loaded = Save-AppReport $app 'loaded'
    $fields = @('Name', 'Files', 'Folders', 'Logical Size', 'Physical Size', 'Index')
    Assert-Sequence (Get-ReportSignature $loaded $fields) (Get-ReportSignature $source $fields) `
        'Report round trips retain the exact case and ancestry of both roots'
    Get-AppList $app -AllFiles | Out-Null
    $list = Invoke-AppSearch $app 'same.bin' -Folders $false
    Wait-Until {
        $names = [NativeListViewHelper]::GetItemTexts($list)
        @($expected | Where-Object { $_ -cnotin $names }).Count -eq 0
    } 'Search lists both exact paths' | Out-Null

    Invoke-WslRoot $distro `
        'head -c 19 /dev/zero > "$1/paths/A/same.bin"; head -c 37 /dev/zero > "$1/paths/a/same.bin"' `
        @($fixture.Linux) | Out-Null
    $names = [NativeListViewHelper]::GetItemTexts($list)
    $indices = @(for ($index = 0; $index -lt $names.Length; ++$index) {
        if ($names[$index] -cin $expected) { $index }
    })
    Assert-True ([NativeListViewHelper]::FocusListView($list) -and
        [NativeListViewHelper]::SelectItems($list, [int[]]$indices)) 'Both exact search paths are selected'
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Wait-Until {
        $names = [NativeListViewHelper]::GetItemTexts($list)
        @($expected | Where-Object { $_ -cnotin $names }).Count -eq 0
    } 'Refreshing rebinds each search result to its own case-sensitive root' | Out-Null
    $refreshed = Save-AppReport $app 'refreshed'
    Assert-Equal ([long]@($refreshed | Where-Object Name -CEQ $expected[0])[0].'Logical Size') 19L `
        'Refreshing updates the upper-case branch'
    Assert-Equal ([long]@($refreshed | Where-Object Name -CEQ $expected[1])[0].'Logical Size') 37L `
        'Refreshing updates the lower-case branch'
    Stop-TestApp $app

    # Extended UNC roots must still use native metadata, regardless of the retained share spelling.
    $longRoots = @($upper.Replace($share, $longShare), $lower.Replace($share, $alias), $upper, $lower)
    $longRows = Invoke-ScanReport $runner $longRoots 'extended-roots'
    $longFiles = @(Get-ReportFiles $longRows)
    Assert-Equal $longFiles.Count 2 'Extended and ordinary UNC spellings identify the same Linux roots'
    Assert-True (@($longFiles | Where-Object { [Convert]::ToUInt64($_.Index, 16) -eq 0 }).Count -eq 0) `
        'Extended UNC roots retain native Linux inode identities'
}

Register-Scenario wsl.paths Wsl 'Case-only Linux roots survive selection, report loading, and search refresh' `
    Test-WslCaseSensitivePaths -Tags Wsl,Persistence -Requires Windows,Desktop,Wsl

function Test-WslShellDeletion {
    param($Context, $Case)
    $distro = Get-WslTestDistro
    $fixture = New-WslFixture $distro
    Invoke-WslRoot $distro 'set -e; mkdir -p "$1/only/pair"; cd "$1/only/pair"
        touch Report.txt report.txt other.txt; chmod 777 .' @($fixture.Linux) | Out-Null
    $app = Start-TestApp @($fixture.Windows + '\only') -Hidden -Settings @{
        Options = @{ UseFastScanEngine = 1; ShowMicrosoftProgress = 1 }
    }
    $list = Get-AppListWithRow $app 'pair' 'The folder with case-sensitive names is listed'
    Select-AppRows $app $list 'pair'
    Invoke-WslRoot $distro 'touch "$1/only/pair/after.txt"' @($fixture.Linux) | Out-Null
    Invoke-AppCommand $app 'ID_CLEANUP_EMPTY_FOLDER' -Wait
    $remaining = @(Invoke-WslRoot $distro 'ls -1 "$1/only/pair"' @($fixture.Linux))
    Assert-Sequence $remaining @('after.txt') 'The shell removes both spellings and leaves the unscanned file'
}

Register-Scenario wsl.shell-deletion Wsl 'Shell deletion distinguishes case-sensitive siblings' `
    Test-WslShellDeletion -Tags Wsl,Filesystem -Requires Windows,NativeLists,Wsl
