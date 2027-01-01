function Test-DuplicateContent {
    param($Context, $Case)
    $root = New-TestTree
    foreach ($size in 0, 4096, 4097, 1MB, (1MB + 1)) {
        $first = New-TestFile (Join-Path $root "boundaries\$size-a.bin") $size (71 + $size)
        Copy-Item -LiteralPath $first -Destination (Join-Path $root "boundaries\$size-b.bin")
    }
    $first = New-TestFile (Join-Path $root 'full-hash\first.bin') 2MB 319
    $second = Join-Path $root 'full-hash\second.bin'
    $different = Join-Path $root 'full-hash\same-prefix-different-middle.bin'
    Copy-Item -LiteralPath $first -Destination $second
    Copy-Item -LiteralPath $first -Destination $different
    $locked = Join-Path $root 'full-hash\unreadable.bin'
    Copy-Item -LiteralPath $first -Destination $locked
    $stream = [IO.File]::Open($different, 'Open', 'ReadWrite')
    try { $stream.Position = 1MB + 211; $stream.WriteByte(0x17); $stream.WriteByte(0x25) }
    finally { $stream.Dispose() }
    $before = @(Get-ChildItem -LiteralPath $root -File -Recurse | Get-FileHash | Sort-Object Path)
    $groups = @($before | Group-Object Hash | Where-Object Count -GT 1)
    $expected = @($groups.Group.Path | Where-Object { $_ -ine $locked } | Sort-Object)
    $runner = New-TestRunner @{ Options = @{ FileHashAlgorithm = $Case.Algorithm; SampleLargeFiles = 0 } }
    $unreadable = [IO.File]::Open($locked, 'Open', 'ReadWrite', [IO.FileShare]::Write)
    try {
        $rows = Invoke-ScanReport $runner @($root) 'duplicates' -Kind Duplicates -Format $Case.Format
        Assert-Sequence @($rows.Name | Sort-Object) $expected `
            'Whole-file verification handles size boundaries and excludes unreadable members'
        foreach ($group in $groups) {
            $members = @($rows | Where-Object Name -In $group.Group.Path)
            $prefixes = @($members.'Hash Prefix' | Sort-Object -Unique)
            Assert-Equal $prefixes.Count 1 'Members of a duplicate group share their exported hash'
            if ($Case.Algorithm -eq 2) {
                Assert-Equal $prefixes[0].ToUpperInvariant() $group.Name.Substring(0, 32) `
                    'The exported prefix matches the independently computed SHA-256 digest'
            }
        }
    } finally { $unreadable.Dispose() }
    $after = @(Get-ChildItem -LiteralPath $root -File -Recurse | Get-FileHash | Sort-Object Path)
    Assert-Sequence @($after.Hash) @($before.Hash) 'Duplicate scanning preserves every source payload'
}

function Test-DuplicateBatchBoundaries {
    param($Context, $Case)
    $root = $Context.Fixture
    foreach ($count in 1, 127, 128, 129, 257) {
        for ($index = 0; $index -lt $count; ++$index) {
            New-TestFile (Join-Path $root ('files-{0:d3}\member-{1:d3}.bin' -f $count, $index)) `
                8193 (77 + $index % 5) | Out-Null
        }
    }
    foreach ($index in 1..7) { New-TestFile (Join-Path $root "unique-$index.bin") 8193 (4000 + $index) | Out-Null }
    $before = @(Get-ChildItem -LiteralPath $root -File -Recurse | Get-FileHash | Sort-Object Path)
    $groups = @($before | Group-Object Hash | Where-Object Count -GT 1)
    $expected = @($groups.Group.Path | Sort-Object)
    $runner = New-TestRunner @{ Options = @{
        ScanningThreads = $Case.Threads; FileHashAlgorithm = 2; SampleLargeFiles = 0
    } }
    $rows = Invoke-ScanReport $runner @($root) 'batch-boundaries' -Kind Duplicates
    Assert-Sequence @($rows.Name | Sort-Object) $expected `
        'Full and partial batches retain every matching file across directory and worker boundaries'
    foreach ($group in $groups) {
        $members = @($rows | Where-Object Name -In $group.Group.Path)
        $prefixes = @($members.'Hash Prefix' | ForEach-Object { $_.ToUpperInvariant() } | Sort-Object -Unique)
        Assert-Sequence $prefixes @($group.Name.Substring(0, 32)) 'Each group agrees with its independent digest'
    }
    $rows = Invoke-ScanReport $runner @($root) 'batch-scan-results'
    Assert-Sequence @((Get-ReportFiles $rows).Name | Sort-Object) @($before.Path | Sort-Object) `
        'Batch publication includes each duplicate and unique file exactly once'
    Assert-Equal ([long]$rows[0].'Logical Size') ([long]$before.Count * 8193) `
        'Batch publication preserves recursive byte totals'
    Assert-Equal ([long]$rows[0].Folders) 5 'Batch publication preserves every directory'
}

function Test-SampledDuplicates {
    param($Context, $Case)
    $root = $Context.Fixture
    $exact = New-TestFile (Join-Path $root 'threshold-a.bin') 64MB -Zeros
    Copy-Item -LiteralPath $exact -Destination (Join-Path $root 'threshold-b.bin')
    $large = New-TestFile (Join-Path $root 'large-a.bin') (64MB + 1) -Zeros
    Copy-Item -LiteralPath $large -Destination (Join-Path $root 'large-b.bin')
    $different = Join-Path $root 'large-different-middle.bin'
    Copy-Item -LiteralPath $large -Destination $different
    $stream = [IO.File]::Open($different, 'Open', 'ReadWrite')
    try { $stream.Position = 3MB; $stream.WriteByte(0x71); $stream.Flush($true) }
    finally { $stream.Dispose() }
    $hashes = @(Get-ChildItem -LiteralPath $root -File | Get-FileHash | Sort-Object Path)
    $full = @($hashes | Group-Object Hash | Where-Object Count -GT 1 | ForEach-Object { $_.Group.Path } |
        Sort-Object)
    $runner = New-TestRunner @{ Options = @{ FileHashAlgorithm = 2; SampleLargeFiles = 1 } }
    foreach ($format in 'csv', 'json') {
        $rows = Invoke-ScanReport $runner @($root) "sampled-$format" -Kind Duplicates -Format $format
        Assert-Sequence @($rows.Name | Sort-Object) @($hashes.Path) `
            'Sampled scanning also reports the file that differs only outside the sampled regions'
        foreach ($row in $rows) {
            Assert-Equal ([string]$row.'Sampled Hash').ToLowerInvariant() `
                $(if ([long]$row.'Logical Size' -gt 64MB) { 'true' } else { 'false' }) `
                'Only files above the sampling threshold carry the sampled-match warning'
        }
    }
    Set-TestSettings $runner @{ Options = @{ FileHashAlgorithm = 2; SampleLargeFiles = 0 } }
    $rows = Invoke-ScanReport $runner @($root) 'fully-verified' -Kind Duplicates
    Assert-Sequence @($rows.Name | Sort-Object) $full `
        'Whole-file verification rejects the apparent duplicate with different unsampled bytes'
    Assert-Equal @($rows | Where-Object { [string]$_.'Sampled Hash' -ine 'false' }).Count 0 `
        'Whole-file matches carry no sampled-match warning'
}

function Test-ReportSerialization {
    param($Context, $Case)
    $root = New-TestTree
    for ($index = 0; $index -lt 1025; ++$index) {
        $path = Join-Path $root ('unicode-雪-é-😀\branch-{0}\file-{1:d4},日本語.bin' -f ($index % 8), $index)
        New-TestFile $path ($index + 1) $index | Out-Null
    }
    $runner = New-TestRunner @{ FileTreeView = @{ ColumnVisibility = '1,1,1,1,1,1,1,1,1,1,1' } }
    $csv = Invoke-ScanReport $runner @($root) 'large'
    $json = Invoke-ScanReport $runner @($root) 'large' -Format json
    Assert-ScanSnapshot $csv (Get-DiskSnapshot $root) $root -Physical
    Assert-Equal @($csv | Where-Object { [string]::IsNullOrEmpty($_.Owner) }).Count 0 `
        'Owner columns remain populated throughout a large report'
    $fields = @('Name', 'Files', 'Folders', 'Logical Size', 'Physical Size', 'Attributes', 'Last Change',
        'WinDirStat Attributes', 'Index', 'Owner')
    Assert-Sequence $csv[0].PSObject.Properties.Name $fields 'CSV exports the scan columns in order'
    Assert-Sequence $json[0].PSObject.Properties.Name $fields 'JSON exports the same scan fields'
    Assert-Sequence (Get-ReportSignature $json $fields) (Get-ReportSignature $csv $fields) `
        'Large CSV and JSON exports retain identical Unicode paths, owners, and metadata'
}

function Test-ReportRoundTrip {
    param($Context, $Case)
    $root = New-TestTree
    $splitFile = New-TestFile (Join-Path $root 'split-雪.bin') 125
    [IO.File]::SetLastWriteTimeUtc($splitFile, [datetime]::new(2000, 2, 29, 1, 2, 3, [DateTimeKind]::Utc))
    $snapshot = Get-DiskSnapshot $root
    $runner = New-TestRunner
    $source = Invoke-ScanReport $runner @($root) 'saved' -Format $Case.Format
    Assert-ScanSnapshot $source $snapshot $root -Physical
    New-TestFile (Join-Path $root 'unscanned-after-export.txt') 7829 | Out-Null
    [IO.File]::WriteAllBytes((Join-Path $root 'alpha\selected-a.bin'), [byte[]]::new(3))
    $app = Start-TestApp -Runner $runner -Report "saved.$($Case.Format)" -Roots @($root)
    Assert-True ('Owner' -notin $source[0].PSObject.Properties.Name) 'Hiding the owner column omits it from the export'
    $otherFormat = if ($Case.Format -eq 'csv') { 'json' } else { 'csv' }
    $converted = Save-AppReport $app 'converted' -Format $otherFormat
    $fields = $source[0].PSObject.Properties.Name
    Assert-Sequence (Get-ReportSignature $converted $fields) (Get-ReportSignature $source $fields) `
        'Converting a saved report preserves its metadata even after the live files change'
    Get-AppList $app -AllFiles | Out-Null
    Invoke-AppCommand $app 'ID_VIEW_LARGEST_FILES'
    $largest = Get-AppListPaths (Get-AppList $app -TabName 'Largest Files')
    Assert-Sequence @($largest | Sort-Object) @((Get-ReportFiles $source).Name | Sort-Object) `
        'Loading a report lists its saved files as the largest files'
    Invoke-AppCommand $app 'ID_REFRESH_ALL' -Wait
    $refreshed = Save-AppReport $app 'refreshed'
    Assert-ScanSnapshot $refreshed (Get-DiskSnapshot $root) $root -Physical

    # Split the UTF-8 name across input blocks and exercise a FILETIME year beyond DateTime's range.
    $path = Join-Path $Context.Root "saved.$($Case.Format)"
    $futureStamp = '12000-02-29T01:02:03Z'
    $text = [IO.File]::ReadAllText($path).Replace('2000-02-29T01:02:03Z', $futureStamp)
    ($source | Where-Object Name -eq $splitFile).'Last Change' = $futureStamp
    $offset = [Text.Encoding]::UTF8.GetByteCount($text.Substring(0, $text.IndexOf('雪.bin')))
    [IO.File]::WriteAllText($path, ("`n" * (1MB - $offset - 1)) + $text)
    Select-AppReportPath $app 'ID_LOAD_RESULTS' $path
    $reopened = Save-AppReport $app 'reopened' -Format $Case.Format
    Assert-Sequence (Get-ReportSignature $reopened $fields) (Get-ReportSignature $source $fields) `
        'The file picker restores the saved snapshot and its five-digit year'
}

function Test-QuietFailure {
    param($Context, $Case)
    $root = New-TestTree
    $runner = New-TestRunner
    $missing = Join-Path $Context.Root 'nonexistent'
    $output = Join-Path $Context.Root 'must-not-exist.csv'
    $invalid = @(
        @('/saveto', $output, $missing),
        @('/saveto', "$output\", $root),
        @('/saveto', $output, '/unknown', $root),
        @($root, '/saveto', $output, '/loadfrom', $missing),
        @('/loadfrom', '-', '/saveto', $output, $root),
        @('/saveto', $output, (Join-Path $root 'alpha\selected-a.bin')),
        @('/saveto', (Join-Path $missing 'report.csv'), $root),
        @('/saveto', $output, '/savedupesto', (Join-Path $Context.Root 'also-missing.csv'), $root)
    )
    foreach ($arguments in $invalid) {
        $probe = Invoke-TestProcess $runner $arguments -Seconds 10
        Assert-Equal $probe.ExitCode 1 `
            'An invalid quiet invocation terminates with a normal error rather than a hidden dialog or crash'
        Assert-True (-not (Test-Path -LiteralPath $output)) `
            'A rejected quiet invocation does not leave a misleading output report'
    }
    Set-TestSettings $runner @{ Options = @{ FilteringUseRegex = 1 }; DriveSelect = @{ FilteringIncludeFiles = '[' } }
    $probe = Invoke-TestProcess $runner @('/saveto', $output, $root) -Seconds 10
    Assert-Equal $probe.ExitCode 1 'A malformed saved regex fails a quiet export without prompting'
    Assert-True (-not [IO.File]::Exists($output)) 'A bad filter does not produce an unfiltered report'
    Set-TestSettings $runner
    $rows = Invoke-ScanReport $runner @($root) 'after-rejection'
    Assert-ScanSnapshot $rows (Get-DiskSnapshot $root) $root
}

function Test-ReportOverwrite {
    param($Context, $Case)
    $root = New-TestTree
    $runner = New-TestRunner
    Invoke-ScanReport $runner @($root) 'previous' | Out-Null
    $path = Join-Path $Context.Root 'previous.csv'
    $hash = (Get-FileHash -LiteralPath $path).Hash
    $smaller = Join-Path $root 'alpha'
    # Exercise multiple buffered writes before the locked destination rejects replacement.
    foreach ($number in 1..400) {
        [IO.File]::WriteAllText((Join-Path $root "replacement-$number.txt"), '')
    }
    $before = @([IO.Directory]::GetFiles($Context.Root) | Sort-Object)
    $lock = [IO.File]::Open($path, 'Open', 'Read', 'Read')
    try {
        $result = Invoke-TestProcess $runner @('/saveto', $path, $root)
        Assert-Equal $result.ExitCode 1 'Saving over a report held open for reading fails'
        Assert-Equal (Get-FileHash -LiteralPath $path).Hash $hash 'The failed save preserves the existing report'
        Assert-Sequence @([IO.Directory]::GetFiles($Context.Root) | Sort-Object) $before 'No partial report remains'
    } finally { $lock.Dispose() }
    $result = Invoke-TestProcess $runner @('/saveto', $path, $smaller)
    Assert-Equal $result.ExitCode 0 'Retrying after the reader closes succeeds'
    Assert-ScanSnapshot (Read-ScanReport $path) (Get-DiskSnapshot $smaller) $smaller -Physical
}

function Test-ReorderedReportColumns {
    param($Context, $Case)
    $root = New-TestTree
    $runner = New-TestRunner
    $source = Invoke-ScanReport $runner @($root) 'columns-source'
    $names = @($source[0].PSObject.Properties.Name)
    [Array]::Reverse($names)
    $rows = @(foreach ($row in $source) {
        $fields = [ordered]@{}
        foreach ($index in 0..299) { $fields["Extra-$index"] = 'ignored' }
        foreach ($name in $names) { $fields[$name] = $row.$name }
        [pscustomobject]$fields
    })
    $path = Join-Path $Context.Root 'reordered.csv'
    $rows | Export-Csv -LiteralPath $path -Encoding utf8
    $app = Start-TestApp -Runner $runner -Report $path -Hidden
    $list = Get-AppListWithRow $app 'alpha' 'The reordered CSV restores the saved directory tree'
    $row = Find-AppRow $list 'alpha'
    $expected = Get-ChildItem -LiteralPath (Join-Path $root 'alpha') -Recurse -File
    Assert-Equal ([NativeListViewHelper]::GetItemTexts($list, 6)[$row]) ([string]$expected.Count) `
        'The importer reads the file count by header name beyond column 255'
}

function Test-ForcedPortableSettings {
    param($Context, $Case)
    $keep = New-TestFile (Join-Path $Context.Fixture 'keep.txt') 23
    New-TestFile (Join-Path $Context.Fixture 'filtered.drop') 29 | Out-Null
    $runner = New-TestRunner @{ DriveSelect = @{ FilteringExcludeFiles = '*.drop' } }
    $portableExe = Join-Path $runner.Directory 'WinDirStat-PoRtAbLe.exe'
    [IO.File]::Move($runner.Exe, $portableExe)
    $portableIni = [IO.Path]::ChangeExtension($portableExe, 'ini')
    [IO.File]::Move($runner.Ini, $portableIni)
    $runner.Exe = $portableExe
    $runner.Ini = $portableIni
    [IO.File]::SetAttributes($portableIni, [IO.FileAttributes]::ReadOnly)
    $rows = Invoke-ScanReport $runner @($Context.Fixture) 'readonly-portable'
    Assert-Sequence @((Get-ReportFiles $rows).Name) @($keep) `
        'A forced portable executable reads its read-only INI instead of registry settings'

    [IO.File]::SetAttributes($portableIni, [IO.FileAttributes]::Normal)
    [IO.File]::Delete($portableIni)
    $rows = Invoke-ScanReport $runner @($Context.Fixture) 'new-portable'
    Assert-Equal @(Get-ReportFiles $rows).Count 2 'A forced portable executable starts with fresh settings'
    Assert-True ([IO.File]::Exists($portableIni)) 'A forced portable executable creates its missing INI'
}

function Assert-ReportImport {
    param($Runner, [string] $Name, [string] $Content, [string] $Root, [switch] $Reject)
    $path = Join-Path $script:Context.Root $Name
    [IO.File]::WriteAllText($path, $Content)
    $app = Start-TestApp -Runner $Runner -Report $path -Hidden
    if ($Reject) {
        Assert-True ($app.Process.WaitForInputIdle(5000) -and
            -not (Get-AppCommandState $app 'ID_SAVE_RESULTS').Enabled -and
            -not [TestDesktop]::Text($app.Window).Contains($Root)) "The importer rejects $Name"
    } else {
        Wait-Until { (Get-AppCommandState $app 'ID_SAVE_RESULTS').Enabled } "Load the control report $Name" | Out-Null
        Assert-True ([TestDesktop]::Text($app.Window).Contains($Root)) "The control $Name restores $Root"
    }
    Stop-TestApp $app
}

function ConvertTo-TestReport {
    param([object[]] $Rows, [string] $Format)
    if ($Format -eq 'json') { return ConvertTo-Json -InputObject $Rows }
    # Exercise the optional trailing physical-size field, including an empty final column.
    $columns = @($Rows[0].PSObject.Properties.Name -ne 'Physical Size') + 'Physical Size'
    $csv = ($Rows | Select-Object -Property $columns | ConvertTo-Csv) -replace ',""$', ','
    return $csv -join "`r`n"
}

function Test-MalformedReportType {
    param($Context, $Case)
    $format = $Case.Format
    $runner = New-TestRunner
    New-TestFile (Join-Path $Context.Fixture 'file.txt') 123 | Out-Null
    $local = Invoke-ScanReport $runner @($Context.Fixture) 'source' -Format $format
    $root = $local[0].PSObject.Copy()
    $uri = 's3://fixture/'
    $root.Name = $uri + '?region=us-east-1&endpoint=http%3A%2F%2F127.0.0.1%3A9'
    $root.'WinDirStat Attributes' = '0x30008004'
    $file = $local[1].PSObject.Copy()
    $file.Name = $root.Name.Replace('/?', '/file.txt?')
    $file.'WinDirStat Attributes' = '0x20008008'
    $root.'Physical Size' = $file.'Physical Size' = ''
    $remote = @($root, $file)

    # Both readers share item validation. Cover each invalid type once with a matching loadable tree.
    $valid = ConvertTo-TestReport $local $format
    $validRemote = ConvertTo-TestReport $remote $format
    Assert-ReportImport $runner "valid.$format" $valid $Context.Fixture
    Assert-ReportImport $runner "valid-remote.$format" $validRemote $uri
    foreach ($tree in @(
        @{ Root = $Context.Fixture; Rows = $local; Types = $Case.Local }
        @{ Root = $uri; Rows = $remote; Types = $Case.Remote }
    )) {
        foreach ($type in $tree.Types) {
            $badRoot = $tree.Rows[0].PSObject.Copy()
            $badRoot.'WinDirStat Attributes' = $type
            $content = ConvertTo-TestReport @($badRoot, $tree.Rows[1]) $format
            Assert-ReportImport $runner "invalid-type-$type.$format" $content $tree.Root -Reject
        }
    }

    # Reader-specific failures use the same control reports.
    if ($format -eq 'json') {
        Assert-ReportImport $runner 'interrupted.json' $valid.TrimEnd().TrimEnd(']') $Context.Fixture -Reject

        # A required field must not carry over from the previous object.
        $missingIndex = $local[1].PSObject.Copy()
        $missingIndex.PSObject.Properties.Remove('Index')
        $incomplete = ConvertTo-TestReport @($local[0], $missingIndex) $format
        Assert-ReportImport $runner 'missing-index.json' $incomplete $Context.Fixture -Reject
    } else {
        $badRoot = $local[0].PSObject.Copy()
        $badRoot.Name = ''
        $unnamed = ConvertTo-TestReport @($badRoot, $local[1]) $format
        $interrupted = $valid.Insert($valid.LastIndexOf([char]13), [string][char]26)
        Assert-ReportImport $runner 'interrupted.csv' $interrupted $Context.Fixture -Reject
        Assert-ReportImport $runner 'empty-name.csv' $unnamed $Context.Fixture -Reject
        Assert-ReportImport $runner 'missing-comma.csv' ($validRemote -replace ',$', ' ') $uri -Reject
    }
}

function Test-MalformedLayoutSettings {
    param($Context, $Case)
    $root = New-TestTree
    $snapshot = Get-DiskSnapshot $root
    $invalid = @('10,,20', '10x,20', '2147483648', '-2147483649')
    for ($index = 0; $index -lt $invalid.Count; ++$index) {
        $value = $invalid[$index]
        $runner = New-TestRunner @{
            FileTreeView = @{ ColumnWidths = $value; ColumnOrder = $value; ColumnVisibility = $value }
            TreeMapView = @{ TreeMapCustomPreset = $value }
        }
        $app = Start-TestApp @($root) -Runner $runner
        Get-AppList $app -AllFiles | Out-Null
        Assert-True ([TestDesktop]::Message($app.TreeList, 0x101D).ToInt32() -gt 0) `
            'Malformed column settings recover to a visible name column'
        Assert-GraphRendered $app | Out-Null
        Assert-ScanSnapshot (Save-AppReport $app "malformed-layout-$index") $snapshot $root -Physical
        Stop-TestApp $app
    }
}

function Test-PermissionExport {
    param($Context, $Case)
    $root = New-TestTree
    $explicit = Join-Path $root 'explicit'
    $inherited = Join-Path $explicit 'inherited'
    [IO.Directory]::CreateDirectory($inherited) | Out-Null
    $acl = Get-Acl -LiteralPath $explicit
    $sid = [Security.Principal.SecurityIdentifier]::new('S-1-5-7')
    $rule = [Security.AccessControl.FileSystemAccessRule]::new($sid, [Security.AccessControl.FileSystemRights]::Read,
        [Security.AccessControl.InheritanceFlags]'ContainerInherit, ObjectInherit',
        [Security.AccessControl.PropagationFlags]::None, [Security.AccessControl.AccessControlType]::Allow)
    $acl.AddAccessRule($rule)
    Set-Acl -LiteralPath $explicit -AclObject $acl
    $runner = New-TestRunner
    $csv = Invoke-ScanReport $runner @($root) 'permissions-csv' -Kind Permissions
    $json = Invoke-ScanReport $runner @($root) 'permissions-json' -Kind Permissions -Format json
    $fields = @('Name', 'Account', 'Access', 'Rights', 'Applies To', 'Inherited', 'Access Mask')
    Assert-Sequence (Get-ReportSignature $csv $fields) (Get-ReportSignature $json $fields) `
        'CSV and JSON describe the same real ACLs and inheritance scopes'
    Assert-True (@($csv | Where-Object Name -IEQ $explicit).Count -gt 0) 'An explicit child ACL is exported'
    Assert-Equal @($csv | Where-Object Name -IEQ $inherited).Count 0 `
        'Inherited-only descendants do not duplicate parent ACL entries'
    $expectedAccount = $sid.Translate([Security.Principal.NTAccount]).Value
    Assert-True (@($csv | Where-Object { $_.Name -ieq $explicit -and $_.Account -ieq $expectedAccount }).Count -gt 0) `
        'The exported account resolves the SID actually applied to the fixture'
    $entry = @($csv | Where-Object { $_.Name -ieq $explicit -and $_.Account -ieq $expectedAccount })[0]
    Assert-Equal ([Convert]::ToUInt32($entry.'Access Mask', 16)) ([uint32]$rule.FileSystemRights) `
        'The permission export preserves the access mask applied to the directory'
    Assert-Equal $entry.Access 'Allow' 'The permission export preserves the applied access type'
}

function Test-StdoutCsv {
    param($Context, $Case)
    $root = New-TestTree
    $runner = New-TestRunner
    Invoke-ScanReport $runner @($root) 'file' | Out-Null
    $expected = [IO.File]::ReadAllBytes((Join-Path $Context.Root 'file.csv'))
    $process = Start-TestProcess $runner @('/saveto', '-', $root) -Redirect
    $stdout = [IO.MemoryStream]::new()
    $copy = $process.StandardOutput.BaseStream.CopyToAsync($stdout)
    Assert-True $process.WaitForExit($TimeoutSeconds * 1000) 'A dash save to a pipe terminates'
    $null = $copy.GetAwaiter().GetResult()
    Assert-Equal $process.ExitCode 0 'A dash save to a pipe exits successfully'
    Assert-Sequence $stdout.ToArray() $expected 'Standard output carries the same bytes as the csv file'
    $closed = Start-TestProcess $runner @('/saveto', '-', $root) -Redirect
    $closed.StandardOutput.Close()
    Assert-True $closed.WaitForExit($TimeoutSeconds * 1000) 'A dash save to a closed pipe terminates'
    Assert-Equal $closed.ExitCode 1 'A closed pipe fails the save'
}

foreach ($algorithm in @(@{ Name = 'sha256'; Algorithm = 2; Format = 'csv' },
    @{ Name = 'xxhash'; Algorithm = 5; Format = 'json' })) {
    Register-Scenario "reports.duplicates.$($algorithm.Name)" `
        Reports 'Full-file duplicate verification across staged hashing' `
        Test-DuplicateContent -Tags Filesystem -Data $algorithm
}
foreach ($mode in @(@{ Name = 'serial'; Threads = 1 }, @{ Name = 'parallel'; Threads = 8 })) {
    Register-Scenario "reports.duplicates.batch-boundaries.$($mode.Name)" Reports `
        'Duplicate hashing and scan totals across full and partial publication batches' `
        Test-DuplicateBatchBoundaries -Tags Filesystem,Race -Data @{ Threads = $mode.Threads }
}
Register-Scenario reports.duplicates.sampling Reports 'Sampled matches remain distinguishable from whole-file duplicates' `
    Test-SampledDuplicates -Tags Filesystem
Register-Scenario reports.serialization Reports 'Large Unicode reports preserve metadata and owners' `
    Test-ReportSerialization -Tags Filesystem
foreach ($format in 'csv', 'json') {
    Register-Scenario "reports.roundtrip.$format" Reports `
        'Saved models survive external changes and refresh to current disk state' `
        Test-ReportRoundTrip -Tags Persistence,External -Requires Windows,Desktop -Data @{ Format = $format }
}
foreach ($report in @(
    @{ Format = 'csv'; Local = '0x30000200', '0x30000008', '0x30000010'; Remote = '0x30008002' }
    @{ Format = 'json'; Local = '0x30000204', '0x30000020'; Remote = '0xB0008004', '0x30008001' }
)) {
    Register-Scenario "reports.malformed-type.$($report.Format)" Reports 'Reject invalid types and malformed reports' `
        Test-MalformedReportType -Tags External -Data $report
}
Register-Scenario reports.quiet-failure Reports `
    'Invalid external CLI requests terminate and leave the next scan usable' `
    Test-QuietFailure -Tags External
Register-Scenario reports.overwrite Reports 'Locked reports survive a failed save and a retry replaces stale rows' `
    Test-ReportOverwrite -Tags Filesystem,External,Smoke
Register-Scenario reports.stdout-csv Reports `
    'A dash save path writes the csv report to standard output' `
    Test-StdoutCsv -Tags External,Smoke
Register-Scenario reports.forced-portable Reports 'Forced portable settings remain local on read-only media' `
    Test-ForcedPortableSettings -Tags Filesystem,Persistence
Register-Scenario reports.reordered-columns Reports 'CSV imports resolve reordered fields beyond 255 extra columns' `
    Test-ReorderedReportColumns -Tags Persistence,External,Smoke -Requires Windows,NativeLists
Register-Scenario reports.malformed-layout Reports 'Malformed persisted integer lists recover to usable defaults' `
    Test-MalformedLayoutSettings -Tags Persistence,External -Requires Windows,Desktop
Register-Scenario reports.permissions Reports 'Real ACL inheritance agrees across CSV and JSON exports' `
    Test-PermissionExport -Tags Filesystem -Requires Windows,Ntfs
