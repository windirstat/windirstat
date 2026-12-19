function Invoke-TestDiskPart {
    param([string[]] $Lines, [string] $Name)
    $path = Join-Path $script:Context.Root "$Name.diskpart"
    # DiskPart reads scripts in the OEM code page; reject unrepresentable paths before attaching an image.
    $encoding = [Text.Encoding]::GetEncoding([int][WdsNativeFs]::GetOEMCP(),
        [Text.EncoderFallback]::ExceptionFallback, [Text.DecoderFallback]::ExceptionFallback)
    [IO.File]::WriteAllLines($path, $Lines, $encoding)
    $runner = [pscustomobject]@{ Exe = Join-Path $env:windir 'System32\diskpart.exe'; Directory = $script:Context.Root }
    $result = Invoke-TestProcess $runner @('/s', $path)
    [IO.File]::WriteAllText((Join-Path $script:Context.Root "$Name.log"), $result.Stdout + $result.Stderr)
    return $result
}

function New-DisposableVolume {
    param([string] $FileSystem)
    $image = Assert-OwnedPath (Join-Path $script:Context.Root 'scratch.vhd')
    $used = @([IO.Directory]::GetLogicalDrives() | ForEach-Object { $_.Substring(0, 1) })
    $letter = 90..68 | ForEach-Object { [string][char]$_ } | Where-Object { $_ -notin $used } | Select-Object -First 1
    if (-not $letter) { Skip-Scenario 'No unused drive letter is available for the disposable volume.' }
    $volumeRoot = "${letter}:\"
    Add-Cleanup 'Detach owned virtual disk' {
        param($ImageFile)
        $owned = Assert-OwnedPath $ImageFile
        if (-not [IO.File]::Exists($owned)) { return }
        $result = Invoke-TestDiskPart @("SELECT VDISK FILE=`"$owned`"", 'DETACH VDISK') 'detach'
        $imageState = Get-DiskImage -ImagePath $owned -ErrorAction SilentlyContinue
        if ($result.ExitCode -ne 0 -or ($imageState -and $imageState.Attached)) {
            throw 'Could not detach the test-created virtual disk; see detach.log.'
        }
    } @($image)
    Invoke-TestDiskPart @(
        "CREATE VDISK FILE=`"$image`" MAXIMUM=2048 TYPE=EXPANDABLE",
        "SELECT VDISK FILE=`"$image`"", 'ATTACH VDISK', 'CREATE PARTITION PRIMARY',
        "FORMAT FS=$FileSystem QUICK LABEL=WdsTest", "ASSIGN LETTER=$letter"
    ) 'create' | Out-Null
    $imageState = Get-DiskImage -ImagePath $image -ErrorAction SilentlyContinue
    $partitions = @($imageState | Get-Disk -ErrorAction SilentlyContinue | Get-Partition -ErrorAction SilentlyContinue)
    $volume = @($partitions | Get-Volume -ErrorAction SilentlyContinue | Where-Object FileSystem -eq $FileSystem)
    if (-not $imageState -or -not $imageState.Attached -or -not $volume.Count -or
        $volumeRoot -notin @($partitions | ForEach-Object AccessPaths)) {
        if ($FileSystem -ne 'ReFS') { throw 'Could not create the disposable volume; see create.log.' }
        Skip-Scenario 'ReFS could not be created on this Windows installation; see create.log with -KeepArtifacts.'
    }
    return $volumeRoot
}

function Test-VolumeRecovery {
    param($Context, $Case)
    $volumeRoot = New-DisposableVolume $Case.FileSystem
    $runner = [pscustomobject]@{ Exe = Join-Path $PSHOME 'pwsh.exe'; Directory = $Context.Root }
    $result = Invoke-TestProcess $runner @('-NoProfile', '-NonInteractive', '-File',
        (Join-Path $PSScriptRoot '..\Test-Recovery.ps1'), '-DisposableVolumeRoot', $volumeRoot,
        '-OutputFolder', (Join-Path $Context.Root 'recovered'))
    Assert-Equal $result.ExitCode 0 "Recovery verifies deleted content and metadata on $($Case.FileSystem)"
}

function Test-DisposableFileSystem {
    param($Context, $Case)
    $volumeRoot = New-DisposableVolume $Case.FileSystem
    $root = New-TestTree (Join-Path $volumeRoot 'fixture')
    if ($Case.FileSystem -eq 'NTFS') {
        New-Item -ItemType HardLink -Path (Join-Path $root 'hardlink-alias.bin') `
            -Target (Join-Path $root 'alpha\selected-a.bin') | Out-Null
        $blocked = Join-Path $root 'denied'
        New-TestFile (Join-Path $blocked 'private.bin') 347 | Out-Null
        $deep = $root
        foreach ($level in 1..9) { $deep = Join-Path $deep ("level-$level-" + ('x' * 20)) }
        New-TestFile (Join-Path $deep 'deep-é.txt') 5003 31 | Out-Null
        New-SparseTestFile (Join-Path $root 'wide-sparse.bin') (4GB + 17L) -FirstByte 0x71
    }
    $snapshot = @([pscustomobject]@{ Path = Get-NormalPath $root; Directory = $true; Link = $false }) +
        @(Get-DiskSnapshot $root)
    $runner = New-TestRunner @{ Options = @{ UseFastScanEngine = 1 }; DriveSelect = @{ FilteringIncludeDirs = $root } }
    if ($Case.FileSystem -eq 'NTFS') {
        Protect-DeniedDirectory $blocked | Out-Null
        $basic = New-TestRunner @{ DriveSelect = @{ FilteringIncludeDirs = $root } }
        $report = Join-Path $Context.Root 'basic.csv'
        $result = Invoke-TestProcess $basic @('/saveto', $report, $volumeRoot)
        Assert-Equal $result.ExitCode 1 'The basic engine reports a directory it cannot enumerate'
        $privateFile = Get-NormalPath (Join-Path $blocked 'private.bin')
        Assert-ScanSnapshot (Read-ScanReport $report) @($snapshot | Where-Object Path -ne $privateFile) $volumeRoot -Physical
    }
    $rows = Invoke-ScanReport $runner @($volumeRoot) 'volume'
    Assert-Equal ([Convert]::ToUInt32($rows[0].'WinDirStat Attributes', 16) -band 15) 2 'The scan root is a drive'
    if ($Case.FileSystem -eq 'NTFS') {
        $index = (Get-FileIdentity $volumeRoot).Id.Split(':')[1]
        Assert-Equal $rows[0].Index "0x$index" 'The MFT scan reports the same drive identity as a cleanup handle'
    }
    Assert-ScanSnapshot $rows $snapshot $volumeRoot -Physical
}

function Test-UncShare {
    param($Context, $Case)
    $root = New-TestTree
    $unc = New-TestShare $root
    $snapshot = @(Get-DiskSnapshot $root)
    $rootNormal = Get-NormalPath $root
    $uncNormal = Get-NormalPath $unc
    foreach ($entry in $snapshot) { $entry.Path = $uncNormal + $entry.Path.Substring($rootNormal.Length) }
    $runner = New-TestRunner
    foreach ($spelling in @($unc, ($unc + '\'), ('\\?\UNC\' + $unc.TrimStart('\')))) {
        $name = 'unc-' + [guid]::NewGuid().ToString('N').Substring(0, 6)
        Assert-ScanSnapshot (Invoke-ScanReport $runner @($spelling) $name) $snapshot $unc
    }
}

function Test-MtpRoundTrip {
    param($Context, $Case)
    $app = Start-TestApp
    $dialog = Wait-Until { Get-AppDialog $app 'IDC_BROWSE_FOLDER' } 'The initial target picker opens'
    $list = @([NativeListViewHelper]::GetVisibleListViewsIncludingEmpty($dialog) | Select-Object -First 1)
    if (-not $list.Count) { throw 'The target picker does not expose its native device list.' }
    $list = [IntPtr]$list[0]
    Wait-Until { [NativeListViewHelper]::GetItemCount($list) -gt 0 } 'Device enumeration populates the picker' `
        -StableMilliseconds 500 | Out-Null
    $index = Find-AppRow $list $MtpDevice -Optional
    if ($index -lt 0) { Skip-Scenario "The configured device '$MtpDevice' is not connected." }
    [void] [TestDesktop]::Message((Get-DialogControl $dialog 'IDC_RADIO_TARGET_DRIVES_SUBSET'), 0x00F5)
    Assert-True ([NativeListViewHelper]::SelectSingleItem($list, $index)) `
        'The explicitly configured MTP device is selected'
    Close-AppDialog $dialog 1
    Wait-AppIdle $app
    $rows = Save-AppReport $app 'mtp-saved'
    Assert-True ($rows.Count -gt 1) 'The device scan exports its contents'
    foreach ($row in $rows) {
        Assert-True (([Convert]::ToUInt32($row.'WinDirStat Attributes', 16) -band 0x80000000L) -ne 0) `
            'MTP exports retain their virtual-item flags'
        Assert-Equal ([Convert]::ToUInt64($row.Index, 16)) 0UL `
            'Process-local MTP registrations are not serialized as disk identities'
    }
    Stop-TestApp $app
    $loaded = Start-TestApp -Report 'mtp-saved.csv'
    $roundTrip = Save-AppReport $loaded 'mtp-loaded'
    $fields = @('Name', 'Files', 'Folders', 'Logical Size', 'Physical Size', 'WinDirStat Attributes', 'Index')
    Assert-Sequence (Get-ReportSignature $roundTrip $fields) (Get-ReportSignature $rows $fields) `
        'Device reports round trip through a fresh process without relying on stale shell registrations'
}

function Test-MonitorDpiTransition {
    param($Context, $Case)
    $screens = @([System.Windows.Forms.Screen]::AllScreens)
    if ($screens.Count -lt 2) { Skip-Scenario 'Two attached monitors with different DPI settings are required.' }
    $root = New-TestTree
    $app = Start-TestApp @($root)
    $origin = [TestDesktop]::Rectangle($app.Window)
    $firstDpi = [TestDesktop]::GetDpiForWindow($app.Window)
    $baseline = Get-StableFrame (Get-GraphWindow $app)
    foreach ($screen in $screens | Where-Object { -not $_.Primary }) {
        [TestDesktop]::Position($app.Window, $screen.WorkingArea.Left + 20, $screen.WorkingArea.Top + 20, 800, 600)
        if ([TestDesktop]::GetDpiForWindow($app.Window) -ne $firstDpi) { break }
    }
    if ([TestDesktop]::GetDpiForWindow($app.Window) -eq $firstDpi) { Skip-Scenario 'All monitors use the same DPI.' }
    Assert-GraphRendered $app | Out-Null
    [TestDesktop]::Position($app.Window, $origin[0], $origin[1], $origin[2] - $origin[0], $origin[3] - $origin[1])
    Assert-FrameEqual $baseline (Get-StableFrame (Get-GraphWindow $app)) `
        'A real monitor DPI round trip restores equivalent layout and cached painting' 'dpi'
}

foreach ($fileSystem in 'NTFS', 'FAT32', 'exFAT', 'ReFS') {
    Register-Scenario "devices.volume.$($fileSystem.ToLowerInvariant())" `
        Devices 'Drive-root scans exercise MFT traversal or filesystem fallback on a disposable image' `
        Test-DisposableFileSystem -Tags Hardware,Filesystem -Requires Windows,Elevated `
        -Data @{ FileSystem = $fileSystem }
    if ($fileSystem -ne 'ReFS') {
        Register-Scenario "devices.recovery.$($fileSystem.ToLowerInvariant())" Devices `
            'Deleted files and metadata are recovered from a disposable volume' `
            Test-VolumeRecovery -Tags Hardware,Filesystem -Requires Windows,Elevated -Data @{ FileSystem = $fileSystem }
    }
}
Register-Scenario devices.unc Devices `
    'Share roots and extended UNC aliases enumerate without a drive-letter assumption' `
    Test-UncShare -Tags Hardware,Filesystem,External -Requires Windows,Elevated
Register-Scenario devices.mtp Devices `
    'An explicitly selected device scan exports and reloads its virtual item metadata' `
    Test-MtpRoundTrip -Tags Hardware,Persistence -Requires Windows,Desktop,Mtp
Register-Scenario devices.monitor-dpi Devices `
    'Moving between real DPI configurations invalidates and rebuilds graphics' `
    Test-MonitorDpiTransition -Tags Hardware,Rendering -Requires Windows,Desktop
