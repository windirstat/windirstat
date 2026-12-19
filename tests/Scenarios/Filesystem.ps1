function Test-EnumerationContract {
    param($Context, $Case)
    $root = New-TestTree
    $deep = $root
    foreach ($level in 1..9) { $deep = Join-Path $deep ("level-$level-" + ('x' * 20)) }
    New-TestFile (Join-Path $deep 'deep-é.txt') 5003 31 | Out-Null
    $snapshot = Get-DiskSnapshot $root
    $runner = New-TestRunner
    foreach ($spelling in @($root, ($root.ToUpperInvariant() + '\'), "\\?\$root", "$root\alpha\..")) {
        $name = 'alias-' + [guid]::NewGuid().ToString('N').Substring(0, 6)
        $rows = Invoke-ScanReport $runner @($spelling) $name
        Assert-ScanSnapshot $rows $snapshot $root -Physical
    }
}

function Test-SpecialNameScanRoots {
    param($Context, $Case)
    $base = '\\?\' + $Context.Fixture
    $ordinary = "$base\folder"
    $dotted = "$base\folder."
    $spaced = "$base\folder "
    $orphan = "$base\orphan."
    $alias = "$base\alias"
    $roots = @($ordinary, $dotted, $spaced, $orphan, $alias)
    try {
        foreach ($path in $roots) { [IO.Directory]::CreateDirectory($path) | Out-Null }
        [IO.File]::WriteAllBytes("$ordinary\ordinary.txt", [byte[]]::new(9))
        [IO.File]::WriteAllBytes("$dotted\dotted.txt", [byte[]]::new(4))
        [IO.File]::WriteAllBytes("$spaced\spaced.txt", [byte[]]::new(5))
        [IO.File]::WriteAllBytes("$orphan\orphan.txt", [byte[]]::new(6))
        [IO.File]::WriteAllBytes("$alias\wrong.txt", [byte[]]::new(8))
        $runner = New-TestRunner
        $missingReport = Join-Path $Context.Root 'missing-special-root.csv'
        $missing = Invoke-TestProcess $runner @('/saveto', $missingReport, "$($Context.Fixture)\alias.")
        Assert-Equal $missing.ExitCode 1 'A missing special-name root does not scan its ordinary sibling'
        Assert-True (-not [IO.File]::Exists($missingReport)) 'A missing root does not write a successful report'
        $index = 0
        foreach ($case in @(
            @{ Path = $ordinary; Name = 'ordinary.txt'; Size = 9 },
            @{ Path = $dotted; Name = 'dotted.txt'; Size = 4 },
            @{ Path = $spaced; Name = 'spaced.txt'; Size = 5 },
            @{ Path = $orphan; Name = 'orphan.txt'; Size = 6 },
            @{ Path = "$($Context.Fixture)\folder."; Name = 'dotted.txt'; Size = 4 },
            @{ Path = "$($Context.Fixture)\folder "; Name = 'spaced.txt'; Size = 5 },
            @{ Path = "$($Context.Fixture)\orphan."; Name = 'orphan.txt'; Size = 6 },
            @{ Path = ('..\' + [IO.Path]::GetFileName($Context.Fixture) + '\folder.'); Name = 'dotted.txt'; Size = 4 }
        )) {
            $rows = Invoke-ScanReport $runner @($case.Path) ('special-root-' + $index)
            ++$index
            $files = @(Get-ReportFiles $rows)
            Assert-Equal $files.Count 1 'A direct root scans exactly its own file'
            Assert-True ($files[0].Name.EndsWith('\' + $case.Name)) 'The selected root retains its identity'
            Assert-Equal ([long]$rows[0].'Logical Size') ([long]$case.Size) `
                'The root total belongs to the selected folder'
        }
        $rows = Invoke-ScanReport $runner @("$ordinary|$dotted|$spaced") 'multiple-special-roots'
        Assert-Equal @(Get-ReportFiles $rows).Count 3 'Distinct special-name roots remain distinct in one scan'
        Assert-Equal ([long]$rows[0].'Logical Size') 18L 'A multi-root scan includes all selected files'
        $unprefixed = "$($Context.Fixture)\folder.|$($Context.Fixture)\folder "
        $rows = Invoke-ScanReport $runner @($unprefixed) 'ordinary-special-roots'
        Assert-Equal @(Get-ReportFiles $rows).Count 2 'Unprefixed special-name roots remain distinct'
        Assert-Equal ([long]$rows[0].'Logical Size') 9L 'Unprefixed special roots include their own bytes'

        foreach ($path in @("$ordinary\child", "$dotted\child")) { [IO.Directory]::CreateDirectory($path) | Out-Null }
        [IO.File]::WriteAllBytes("$ordinary\child\ordinary.txt", [byte[]]::new(7))
        [IO.File]::WriteAllBytes("$dotted\child\nested.txt", [byte[]]::new(13))
        $rows = Invoke-ScanReport $runner @("$dotted\child") 'intermediate-dotted-root'
        $files = @(Get-ReportFiles $rows)
        Assert-Equal $files.Count 1 'A special-name intermediate component remains distinct'
        Assert-True ($files[0].Name.EndsWith('\nested.txt')) 'The nested selected folder is scanned'
        Assert-Equal ([long]$rows[0].'Logical Size') 13L 'The nested folder keeps its own byte total'
        $rows = Invoke-ScanReport $runner @("$($Context.Fixture)\folder.\child") 'ordinary-intermediate-dotted-root'
        Assert-Equal ([long]$rows[0].'Logical Size') 13L 'Unprefixed intermediate names retain their identity'
    } finally {
        foreach ($path in $roots) { if ([IO.Directory]::Exists($path)) { [IO.Directory]::Delete($path, $true) } }
    }
}

function Test-OverlappingRoots {
    param($Context, $Case)
    $root = New-TestTree
    $similar = New-TestTree (Join-Path $Context.Root 'fixture extra;folder')
    $runner = New-TestRunner
    $expected = @(@(Get-DiskSnapshot $root) + @(Get-DiskSnapshot $similar) | Where-Object { -not $_.Directory } |
        ForEach-Object Path | Sort-Object)
    $variants = @(
        @($root, (Join-Path $root 'alpha'), $similar, ($root.ToUpperInvariant() + '\')),
        @((Join-Path $root 'alpha'), $similar, "$root\alpha\..", $root),
        @("$root|$similar", "\\?\$root")
    )
    for ($index = 0; $index -lt $variants.Count; ++$index) {
        $rows = Invoke-ScanReport $runner $variants[$index] "overlap-$index"
        $actual = @(Get-ReportFiles $rows | ForEach-Object { Get-NormalPath $_.Name } | Sort-Object)
        Assert-Sequence $actual $expected `
            'Ancestor, alias, and similar-prefix roots neither omit nor double-count files'
        Assert-Equal ([long]$rows[0].Files) ([long]$expected.Count) `
            'The synthetic multi-root total counts each file once'
    }
}

function Test-ReparseBoundary {
    param($Context, $Case)
    $root = New-TestTree
    $outside = Join-Path $Context.Root 'outside'
    $sentinel = New-TestFile (Join-Path $outside 'external-sentinel.dat') 7109
    $link = Join-Path $root 'redirected'
    New-TestJunction $link $outside
    $runner = New-TestRunner @{ Options = @{ ExcludeJunctions = 1 } }
    $rows = Invoke-ScanReport $runner @($root) 'excluded'
    Assert-True (@($rows | Where-Object Name -Like '*external-sentinel.dat').Count -eq 0) `
        'Excluded junctions hide target content'
    Assert-Equal @($rows | Where-Object Name -IEQ $link).Count 1 'The excluded junction remains visible as a directory'
    Set-TestSettings $runner @{ Options = @{ ExcludeJunctions = 0 } }
    $rows = Invoke-ScanReport $runner @($root) 'followed'
    $redirected = @($rows | Where-Object Name -IEQ (Join-Path $link 'external-sentinel.dat'))
    Assert-Equal $redirected.Count 1 'A followed junction enumerates through its selected path'
    Assert-Equal ([long]$redirected[0].'Logical Size') ([long](Get-Item -LiteralPath $sentinel).Length) `
        'A redirected file retains its logical size'
    $identityBefore = Get-FileIdentity $sentinel
    Remove-Item -LiteralPath $sentinel
    New-TestFile $sentinel 8209 73 | Out-Null
    $rows = Invoke-ScanReport $runner @($link) 'redirected-root'
    Assert-Equal ([long]$rows[0].'Logical Size') 8209L `
        'A junction used as the root observes the current target after replacement'
    Assert-True ((Get-FileIdentity $sentinel).Id -ne $identityBefore.Id) `
        'The fixture actually replaced the external file identity'
}

function Test-SymbolicLinks {
    param($Context, $Case)
    $target = New-TestFile (Join-Path $Context.Root 'outside\target.txt') 12347
    $directoryLink = Join-Path $Context.Fixture 'directory-link'
    $fileLink = Join-Path $Context.Fixture 'file-link.txt'
    try {
        New-Item -ItemType SymbolicLink -Path $directoryLink -Target ([IO.Path]::GetDirectoryName($target)) | Out-Null
        New-Item -ItemType SymbolicLink -Path $fileLink -Target $target | Out-Null
    } catch { Skip-Scenario 'Creating symbolic links requires Developer Mode or the symbolic-link privilege.' }
    $runner = New-TestRunner @{ Options = @{ ExcludeSymbolicLinksDirectory = 1; ExcludeSymbolicLinksFile = 1 } }
    $excluded = Invoke-ScanReport $runner @($Context.Fixture) 'excluded-links'
    Assert-Equal @(Get-ReportFiles $excluded).Count 0 'Excluded file symlinks do not become ordinary files'
    Assert-True (@($excluded | Where-Object Name -Like '*directory-link\target.txt').Count -eq 0) `
        'A directory symlink is not traversed when excluded'
    Set-TestSettings $runner @{ Options = @{ ExcludeSymbolicLinksDirectory = 0; ExcludeSymbolicLinksFile = 0 } }
    $followed = Invoke-ScanReport $runner @($Context.Fixture) 'followed-links'
    $files = Get-ReportFiles $followed
    Assert-Sequence @($files.Name | Sort-Object) @($fileLink, (Join-Path $directoryLink 'target.txt') | Sort-Object) `
        'File and directory symlinks retain distinct visible paths to the same target'
    foreach ($file in $files) {
        Assert-Equal ([long]$file.'Logical Size') ([IO.FileInfo]::new($file.Name).Length) `
            'Symlink entries and files beneath linked directories retain their native enumeration sizes'
    }
}

function Test-AllocatedSizes {
    param($Context, $Case)
    $root = New-TestTree
    New-SparseTestFile (Join-Path $root 'sparse.bin') 4MB
    $utility = [pscustomobject]@{ Exe = Join-Path $env:windir 'System32\compact.exe'; Directory = $Context.Root }
    $compressed = New-TestFile (Join-Path $root 'compressed.bin') 1MB -Zeros
    $probe = Invoke-TestProcess $utility @('/c', $compressed)
    if ($probe.ExitCode -ne 0) { throw 'Could not create the compressed fixture; see the command output.' }
    $wof = New-TestFile (Join-Path $root 'wof.bin') 2MB -Zeros
    $probe = Invoke-TestProcess $utility @('/c', '/exe:LZX', $wof)
    if ($probe.ExitCode -ne 0 -or [WdsNativeFs]::GetWofAlgorithm($wof) -ne 1) {
        throw 'Could not create a WOF-backed fixture; see the command output.'
    }
    $original = New-TestFile (Join-Path $root 'hardlink-original.bin') 12289
    New-Item -ItemType HardLink -Path (Join-Path $root 'hardlink-alias.bin') -Target $original | Out-Null
    [IO.File]::WriteAllText("${original}:Zone.Identifier", "[ZoneTransfer]`r`nZoneId=3")
    $snapshot = Get-DiskSnapshot $root
    Assert-True (($snapshot | Where-Object Relative -eq 'sparse.bin').Physical -lt 4MB) `
        'The sparse fixture has real holes'
    $runner = New-TestRunner
    $rows = Invoke-ScanReport $runner @($root) 'allocations'
    Assert-ScanSnapshot $rows $snapshot $root -Physical
    Assert-Equal @($rows | Where-Object Name -Like '*Zone.Identifier*').Count 0 `
        'Alternate streams do not become standalone files'
    $before = @($rows | ForEach-Object { "$($_.Name)|$($_.'Logical Size')|$($_.'Physical Size')" } | Sort-Object)
    Set-TestSettings $runner @{ Options = @{ ProcessHardlinks = 1 } }
    $accounted = Invoke-ScanReport $runner @($root) 'hardlink-accounting'
    $after = @($accounted | ForEach-Object { "$($_.Name)|$($_.'Logical Size')|$($_.'Physical Size')" } | Sort-Object)
    Assert-Sequence $after $before 'Exported bytes remain comparable when UI hardlink accounting is enabled'
}

function Test-RegexDirectoryFilters {
    param($Context, $Case)
    $root = $Context.Fixture
    $numeric = New-TestFile (Join-Path $root '123-abc\file.bin') 101
    $descendant = New-TestFile (Join-Path $root '123-abc\nested\file.bin') 103
    $repeated = New-TestFile (Join-Path $root 'abc-abc\file.bin') 107
    $spaced = New-TestFile (Join-Path $root 'abc xyz\file.bin') 109
    New-TestFile (Join-Path $root 'abc-123\file.bin') 113 | Out-Null
    New-TestFile (Join-Path $root 'abc-xyz\file.bin') 127 | Out-Null
    $patterns = @(
        @{ Regex = '\\(\d+)-\w+\b$'; Files = @($numeric, $descendant) },
        @{ Regex = '\\(\w+)-\1$'; Files = @($repeated) },
        @{ Regex = '\\\w+\s+\w+$'; Files = @($spaced) }
    )
    for ($index = 0; $index -lt $patterns.Count; ++$index) {
        $pattern = [regex]::Escape($root) + $patterns[$index].Regex
        $runner = New-TestRunner @{
            Options = @{ FilteringUseRegex = 1 }
            DriveSelect = @{ FilteringIncludeDirs = $pattern }
        }
        $rows = Invoke-ScanReport $runner @($root) "regex-$index"
        Assert-Sequence @(Get-ReportFiles $rows | ForEach-Object Name | Sort-Object) `
            @($patterns[$index].Files | Sort-Object) `
            'Directory regex escapes retain their meaning and include matching descendants'
    }
}

function Test-DirectoryFilterMatching {
    param($Context, $Case)
    $root = $Context.Fixture
    $included = Join-Path $root 'included'
    $inside = New-TestFile (Join-Path $included 'inside.bin') 101
    $ignored = New-TestFile (Join-Path $included 'ignored.tmp') 103
    $deep = New-TestFile (Join-Path $included 'nested\deep.bin') 107
    $sibling = New-TestFile (Join-Path $root 'included-other\sibling.bin') 109
    $outside = New-TestFile (Join-Path $root 'outside.bin') 113
    $line = New-TestFile (Join-Path $included "line$([char]0x2028)break.bin") 127
    $punctuated = New-TestFile (Join-Path $root 'punct-\file.bin') 131
    $escaped = [regex]::Escape($included)
    $extended = '\\?\' + $included
    $members = @($inside, $ignored, $deep, $line)
    $extendedFiles = @($members | ForEach-Object { '\\?\' + $_ })
    $cases = @(
        @{ Id = 'nested-anchor'; Pattern = Join-Path $included 'nested'; Regex = 0; Files = @($deep) },
        @{ Id = 'multiline-space'; Pattern = $included + '  ' + [char]0x1E + (Join-Path $root 'included-other')
            Regex = 0; Files = $members + $sibling },
        @{ Id = 'glob-case-slash'; Pattern = $included.ToUpperInvariant() + '\'; Regex = 0; Files = $members },
        @{ Id = 'glob-wildcard'; Pattern = (Join-Path $root 'include*'); Regex = 0; Files = $members + $sibling },
        @{ Id = 'glob-parent'; Pattern = Join-Path $root '*\nested'; Regex = 0; Files = @($deep) },
        @{ Id = 'regex-parent'; Pattern = '^' + [regex]::Escape($root) + '\\inc\w+\\nested$'
            Regex = 1; Files = @($deep) },
        @{ Id = 'regex-alternatives'; Pattern = '^' + [regex]::Escape($sibling) + '|^' + $escaped + '\\nested$'
            Regex = 1; Files = @($sibling, $deep) },
        @{ Id = 'regex-optional-separator'; Pattern = '^' + $escaped + '\\?-other\\sibling\.bin$'
            Regex = 1; Files = @($sibling) },
        @{ Id = 'regex'; Pattern = '^' + $escaped + '$'; Regex = 1; Files = $members },
        @{ Id = 'noncapturing-group'; Pattern = '^(?:' + $escaped + ')$'; Regex = 1; Files = $members },
        @{ Id = 'multiple'; Pattern = $included + [char]0x1E + (Join-Path $root 'included-other'); Regex = 0
            Files = $members + $sibling },
        @{ Id = 'regex-file'; Pattern = '^' + $escaped + '\\inside\.bin$'; Regex = 1; Files = @($inside) },
        @{ Id = 'end-assertion'; Pattern = '^' + $escaped + '(?=$)'; Regex = 1; Files = @() },
        @{ Id = 'negative-lookahead'; Pattern = '^' + $escaped + '(?!\\ignored\.tmp$)'; Regex = 1
            Files = @($inside, $deep, $line) },
        @{ Id = 'positive-lookahead'; Pattern = '^' + $escaped + '(?=\\inside\.bin$|$)'; Regex = 1
            Files = @($inside) },
        @{ Id = 'interior-anchor'; Pattern = '^' + $escaped + '$|^' + $escaped + '\\inside\.bin'; Regex = 1
            Files = @($inside) },
        @{ Id = 'word-boundary'; Pattern = '^' + $escaped + '\b$'; Regex = 1; Files = $members },
        @{ Id = 'non-word-boundary'; Pattern = '^' + [regex]::Escape((Join-Path $root 'punct-')) + '\B$'; Regex = 1
            Files = @($punctuated) },
        @{ Id = 'remote-alternative'; Pattern = 's3://unused|' + $escaped; Regex = 1; Files = @() },
        @{ Id = 'anchored-remote-alternative'; Pattern = '^s3://unused|^' + $escaped; Regex = 1; Files = @() },
        @{ Id = 'mixed'; Pattern = '^' + [regex]::Escape($outside) + '$' + [char]0x1E + '^' + $escaped + '(?=$)'
            Regex = 1; Files = @($outside) },
        @{ Id = 'line-terminator'; Pattern = '^' + [regex]::Escape($line) + '$'; Regex = 1; Files = @($line) },
        @{ Id = 'extended-glob'; Root = $extended; Pattern = $extended; Regex = 0; Files = $extendedFiles },
        @{ Id = 'extended-regex'; Root = $extended; Pattern = '^' + [regex]::Escape($extended) + '$'
            Regex = 1; Files = $extendedFiles },
        @{ Id = 'extended-shared-pattern'; Root = $extended; Pattern = '.*\\included'; Regex = 1
            Files = $extendedFiles }
    )
    $runner = New-TestRunner
    foreach ($entry in $cases) {
        Set-TestSettings $runner @{
            Options = @{ FilteringUseRegex = $entry.Regex }
            DriveSelect = @{ FilteringIncludeDirs = $entry.Pattern }
        }
        $scanRoot = if ($entry.ContainsKey('Root')) { $entry.Root } else { $root }
        $rows = Invoke-ScanReport $runner @($scanRoot) $entry.Id
        Assert-Sequence @(Get-ReportFiles $rows | ForEach-Object Name | Sort-Object) `
            @($entry.Files | Sort-Object) "$($entry.Id) preserves exact file membership"
        $bytes = 0L
        foreach ($path in $entry.Files) { $bytes += (Get-Item -LiteralPath $path).Length }
        Assert-Equal ([long]$rows[0].'Logical Size') $bytes 'Filtered directory totals include only matching files'
    }
    $hidden = New-TestFile (Join-Path $included 'hidden.bin') 151
    [IO.File]::SetAttributes($hidden, [IO.FileAttributes]::Hidden)
    Set-TestSettings $runner @{
        Options = @{ FilteringUseRegex = 0; FilteringSizeMinimum = 102; FilteringSizeUnits = 0
            FilteringSizeComparison = 0; ExcludeHiddenFile = 1 }
        DriveSelect = @{ FilteringIncludeDirs = $included; FilteringExcludeFiles = '*.tmp'
            FilteringExcludeDirs = (Join-Path $included 'nested') }
    }
    $rows = Invoke-ScanReport $runner @($root) 'combined'
    Assert-Sequence @(Get-ReportFiles $rows | ForEach-Object Name) @($line) `
        'Included directories still enforce hidden, size, filename, and child-directory exclusions'
    Set-TestSettings $runner @{
        Options = @{ ExcludeHiddenFile = 1 }; DriveSelect = @{ FilteringExcludeDirs = $extended + '\nested' }
    }
    $rows = Invoke-ScanReport $runner @($extended) 'extended-exclude'
    Assert-Equal ([long]$rows[0].Folders) 0 'Extended roots exclude child directories by the paths their items report'
    Assert-Sequence @(Get-ReportFiles $rows | ForEach-Object Name | Sort-Object) `
        @($inside, $ignored, $line | ForEach-Object { '\\?\' + $_ } | Sort-Object) `
        'Extended roots retain unexcluded files'
}

function Test-EmptyScan {
    param($Context, $Case)
    $runner = New-TestRunner
    foreach ($format in 'csv', 'json') {
        Assert-ScanSnapshot (Invoke-ScanReport $runner @($Context.Fixture) "empty-$format" -Format $format) `
            @() $Context.Fixture -Physical
    }
    [IO.Directory]::CreateDirectory((Join-Path $Context.Fixture 'empty\nested')) | Out-Null
    New-TestFile (Join-Path $Context.Fixture 'zero.bin') 0 | Out-Null
    Assert-ScanSnapshot (Invoke-ScanReport $runner @($Context.Fixture) 'zero-only') `
        (Get-DiskSnapshot $Context.Fixture) $Context.Fixture -Physical
}

function Test-LargeFileSizes {
    param($Context, $Case)
    $root = $Context.Fixture
    foreach ($size in @((2GB + 17L), (4GB + 31L))) {
        New-SparseTestFile (Join-Path $root "sparse-$size.bin") $size -FirstByte 0x37 -LastByte 0x71
    }
    $snapshot = Get-DiskSnapshot $root
    $runner = New-TestRunner
    foreach ($format in 'csv', 'json') {
        $rows = Invoke-ScanReport $runner @($root) "large-$format" -Format $format
        Assert-ScanSnapshot $rows $snapshot $root -Physical
        Assert-Equal ([long]$rows[0].'Logical Size') (6GB + 48L) `
            'File and recursive sizes preserve bits above both signed and unsigned 32-bit limits'
    }
}

function Test-FilterBoundaries {
    param($Context, $Case)
    foreach ($unit in 0, 1, 2) {
        $root = Join-Path $Context.Fixture "unit-$unit"
        $threshold = 1 -shl (10 * $unit)
        $below = New-TestFile (Join-Path $root 'below.bin') ($threshold - 1)
        $equal = New-TestFile (Join-Path $root 'equal.bin') $threshold
        $above = New-TestFile (Join-Path $root 'above.bin') ($threshold + 1)
        New-TestFile (Join-Path $root 'excluded.bin') $threshold | Out-Null
        New-TestFile (Join-Path $root 'not-included.txt') $threshold | Out-Null
        $snapshot = Get-DiskSnapshot $root
        foreach ($comparison in 0, 1) {
            $runner = New-TestRunner @{
                Options = @{ FilteringSizeMinimum = 1; FilteringSizeUnits = $unit
                    FilteringSizeComparison = $comparison }
                DriveSelect = @{ FilteringIncludeFiles = "*.bin`r`n`r`n"; FilteringExcludeFiles = 'excluded.bin' }
            }
            $expected = if ($comparison) { @($below, $equal) } else { @($equal, $above) }
            $expectedPaths = @($expected | ForEach-Object { Get-NormalPath $_ })
            $rows = Invoke-ScanReport $runner @($root) "size-$unit-$comparison"
            Assert-ScanSnapshot $rows @($snapshot | Where-Object { $_.Path -in $expectedPaths }) $root -Physical
        }
    }
    # Persisted limits follow the same bounds as the filter dialog.
    $runner = New-TestRunner @{ Options = @{ FilteringSizeMinimum = 16777216; FilteringSizeUnits = 4 } }
    $rows = Invoke-ScanReport $runner @($root) 'oversized-filter'
    Assert-Equal @(Get-ReportFiles $rows).Count 0 'A size threshold beyond the byte range does not wrap to zero'
    $runner = New-TestRunner @{ Options = @{ FilteringSizeMinimum = -1; FilteringSizeUnits = -1
        FilteringMaxAgeDays = [int]::MaxValue; FilteringMaxAgeComparison = 1 } }
    $rows = Invoke-ScanReport $runner @($root) 'invalid-filter'
    Assert-ScanSnapshot $rows $snapshot $root -Physical

    $root = Join-Path $Context.Fixture 'age'
    $recent = New-TestFile (Join-Path $root 'recent.bin') 17
    $old = New-TestFile (Join-Path $root 'old.bin') 31
    [IO.File]::SetLastWriteTimeUtc($recent, [datetime]::UtcNow.AddHours(-1))
    [IO.File]::SetLastWriteTimeUtc($old, [datetime]::UtcNow.AddDays(-2))
    foreach ($comparison in 0, 1) {
        $runner = New-TestRunner @{ Options = @{ FilteringMaxAgeDays = 1; FilteringMaxAgeComparison = $comparison } }
        $expected = if ($comparison) { $recent } else { $old }
        $rows = Invoke-ScanReport $runner @($root) "age-$comparison"
        Assert-Sequence @(Get-ReportFiles $rows | ForEach-Object Name) @($expected) `
            'Age filters select recent or old files using their real modification times'
    }
}

function Test-AttributeExclusions {
    param($Context, $Case)
    $root = $Context.Fixture
    foreach ($kind in 'visible', 'hidden', 'protected', 'ignored') {
        $file = New-TestFile (Join-Path $root "$kind.bin") 317
        $folder = Join-Path $root "$kind-folder"
        New-TestFile (Join-Path $folder 'child.bin') 331 | Out-Null
        foreach ($path in $file, $folder) {
            if ($kind -in @('hidden', 'protected')) {
                $attributes = [IO.File]::GetAttributes($path) -bor [IO.FileAttributes]::Hidden
                if ($kind -eq 'protected') { $attributes = $attributes -bor [IO.FileAttributes]::System }
                [IO.File]::SetAttributes($path, $attributes)
            } elseif ($kind -eq 'ignored') { [IO.File]::WriteAllText("${path}:com.dropbox.ignored", '1') }
        }
    }
    $snapshot = Get-DiskSnapshot $root
    foreach ($case in @(
        @{ Id = 'hidden'; Options = @{ ExcludeHiddenFile = 1; ExcludeHiddenDirectory = 1 }
            Omitted = @('hidden', 'protected') },
        @{ Id = 'protected'; Options = @{ ExcludeProtectedFile = 1; ExcludeProtectedDirectory = 1 }
            Omitted = @('protected') },
        @{ Id = 'ignored'; Options = @{ ExcludeDropboxIgnored = 1 }; Omitted = @('ignored') }
    )) {
        $runner = New-TestRunner @{ Options = $case.Options }
        $expected = @($snapshot | Where-Object {
            $component = ($_.Relative -split '\\', 2)[0] -replace '(?:-folder|\.bin)$', ''
            $component -notin $case.Omitted
        })
        Assert-ScanSnapshot (Invoke-ScanReport $runner @($root) $case.Id) $expected $root -Physical
    }
}

function Test-FilterWorkerFailure {
    param($Context, $Case)
    $name = 'a-very-long-file-name-with-dashes-and-suffixes-and-a-version-2026-12-19-01-00-00-12345-98765.txt'
    New-TestFile (Join-Path $Context.Fixture $name) 0 | Out-Null
    New-TestFile (Join-Path $Context.Fixture 'test.txt') 0 | Out-Null
    foreach ($threads in 1, 4) {
        # A valid wildcard can exceed the runtime's regex complexity limit during enumeration.
        $runner = New-TestRunner @{
            Options = @{ ScanningThreads = $threads; FilteringUseRegex = 0 }
            DriveSelect = @{ FilteringExcludeFiles = '*-*-*-*-*-*-*-*-*.log' }
        }
        $report = Join-Path $Context.Root "worker-$threads.csv"
        $result = Invoke-TestProcess $runner @('/saveto', $report, $Context.Fixture) -Seconds 10
        $rows = Read-ScanReport $report
        if ($result.ExitCode -eq 0) {
            Assert-Equal @(Get-ReportFiles $rows).Count 2 'A successful match excludes neither text file'
        } else {
            Assert-Equal $result.ExitCode 1 'A matcher failure terminates the scan'
            Assert-True (Test-ReportIncomplete $rows[0]) 'The failed worker leaves an incomplete report'
        }
    }
}

function Test-DeniedDirectory {
    param($Context, $Case)
    $visible = New-TestFile (Join-Path $Context.Fixture 'a-good\visible.txt') 317
    $blocked = Join-Path $Context.Fixture 'z-denied'
    New-TestFile (Join-Path $blocked 'private.txt') 331 | Out-Null
    $empty = Join-Path $Context.Fixture 'empty'
    [IO.Directory]::CreateDirectory($empty) | Out-Null
    $acl = Protect-DeniedDirectory $blocked
    $runner = New-TestRunner
    $report = Join-Path $Context.Root "access-denied.$($Case.Format)"
    $result = Invoke-TestProcess $runner @('/saveto', $report, $Context.Fixture)
    Assert-Equal $result.ExitCode 1 'An unreadable branch makes the saved scan incomplete'
    $rows = Read-ScanReport $report
    Assert-Sequence @(Get-ReportFiles $rows | ForEach-Object Name) @($visible) `
        'An unreadable directory neither hangs enumeration nor hides readable siblings'
    Assert-Equal @($rows | Where-Object Name -IEQ $blocked).Count 1 'The inaccessible directory remains visible'
    $failed = @($rows | Where-Object Name -IEQ $blocked)[0]
    Assert-True (Test-ReportIncomplete $failed) `
        'The unreadable branch carries the shared scan-error flag'
    Assert-True (Test-ReportIncomplete $rows[0]) `
        'The ancestor reflects incomplete descendants'
    Assert-True (-not (Test-ReportIncomplete @($rows | Where-Object Name -IEQ $empty)[0])) `
        'An empty directory is a successful enumeration'

    $directReport = Join-Path $Context.Root "denied-root.$($Case.Format)"
    $result = Invoke-TestProcess $runner @('/saveto', $directReport, $blocked)
    Assert-Equal $result.ExitCode 1 'An inaccessible root still produces an incomplete report'
    Assert-True (Test-ReportIncomplete (Read-ScanReport $directReport)[0]) 'The failed root is marked incomplete'
    $filteredRunner = New-TestRunner @{ DriveSelect = @{ FilteringExcludeDirs = $blocked } }
    $filtered = Invoke-ScanReport $filteredRunner @($Context.Fixture) 'excluded-denied' -Format $Case.Format
    Assert-Equal @($filtered | Where-Object {
        Test-ReportIncomplete $_
    }).Count 0 'An intentional directory exclusion does not mark the scan incomplete'

    # Inspect and refresh the loaded model through targeted messages while its main window stays hidden.
    $app = Start-TestApp -Runner $runner -Report $report -Hidden
    $list = Get-AppListWithRow $app 'z-denied (Scan Incomplete)' 'The loaded model preserves the failed branch label'
    Select-AppRows $app $list 'z-denied (Scan Incomplete)'
    Wait-Until { (Get-AppCommandState $app 'ID_REFRESH_SELECTED').Enabled } `
        'The loaded branch is ready for refresh' | Out-Null
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Assert-True ('z-denied (Scan Incomplete)' -in [NativeListViewHelper]::GetItemTexts($list)) `
        'Refreshing an inaccessible branch retains it with its error state'
    Assert-Equal @(Get-AppDialog $app).Count 0 'Local scan failures do not open a blocking error dialog'
    Select-AppRows $app $list 'a-good'
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Assert-True ('z-denied (Scan Incomplete)' -in [NativeListViewHelper]::GetItemTexts($list)) `
        'Refreshing a healthy sibling preserves the failed branch'
    Assert-True ([NativeListViewHelper]::GetItemTexts($list)[0].EndsWith(' (Scan Incomplete)')) `
        'Refreshing a healthy sibling preserves ancestor incompleteness'

    Set-Acl -LiteralPath $blocked -AclObject $acl
    Select-AppRows $app $list 'z-denied (Scan Incomplete)'
    Invoke-AppCommand $app 'ID_REFRESH_SELECTED' -Wait
    Assert-True ('z-denied' -in [NativeListViewHelper]::GetItemTexts($list)) `
        'A successful branch refresh clears its error label'
    Assert-True (-not [NativeListViewHelper]::GetItemTexts($list)[0].EndsWith(' (Scan Incomplete)')) `
        'A successful branch refresh clears ancestor incompleteness'
    Assert-Equal ([NativeListViewHelper]::GetItemTexts($list, 6)[(Find-AppRow $list 'z-denied')]) '1' `
        'The refreshed branch includes its previously unreadable file'
}

Register-Scenario fs.paths.basic Filesystem 'Long paths, Unicode, aliases, and exact enumeration' `
    Test-EnumerationContract -Tags Filesystem,Smoke
Register-Scenario fs.roots.special-names Filesystem 'Scan roots preserve trailing dots, spaces, and intermediate names' `
    Test-SpecialNameScanRoots -Tags Filesystem -Requires Windows,Ntfs
Register-Scenario fs.roots.basic Filesystem 'Overlapping and similarly named multi-root targets' `
    Test-OverlappingRoots -Tags Filesystem
Register-Scenario fs.junctions.basic Filesystem 'Reparse boundaries and externally replaced targets' `
    Test-ReparseBoundary -Tags Filesystem,External -Requires Windows,Ntfs
Register-Scenario fs.allocation.basic Filesystem 'Sparse, compressed, WOF, ADS, and hardlink accounting' `
    Test-AllocatedSizes -Tags Filesystem -Requires Windows,Ntfs,Compression
Register-Scenario fs.regex.basic Filesystem 'Regex escapes and backreferences in directory filters' `
    Test-RegexDirectoryFilters -Tags Filesystem
Register-Scenario fs.filters.matching Filesystem 'Directory filters preserve exact membership and byte totals' `
    Test-DirectoryFilterMatching -Tags Filesystem
Register-Scenario fs.symlinks Filesystem 'File and directory symlinks share targets without losing their paths' `
    Test-SymbolicLinks -Tags Filesystem -Requires Windows,Ntfs
Register-Scenario fs.filter-worker-failure Filesystem 'A runtime filter failure releases idle scan workers' `
    Test-FilterWorkerFailure -Tags Filesystem
Register-Scenario fs.access-denied Filesystem 'Access-denied enumeration preserves visible siblings' `
    Test-DeniedDirectory -Tags Filesystem -Requires Windows,Ntfs,NativeLists -Data @{ Format = 'csv' }
Register-Scenario fs.access-denied.json Filesystem 'Incomplete folders survive JSON reload and recover on refresh' `
    Test-DeniedDirectory -Tags Filesystem -Requires Windows,Ntfs,NativeLists -Data @{ Format = 'json' }
Register-Scenario fs.empty Filesystem 'Empty roots, empty ancestry, and zero-byte files retain known sizes' `
    Test-EmptyScan -Tags Filesystem,Smoke
Register-Scenario fs.large-sizes Filesystem 'Sparse files and recursive totals cross 32-bit size boundaries' `
    Test-LargeFileSizes -Tags Filesystem -Requires Windows,Ntfs
Register-Scenario fs.filter-boundaries Filesystem 'Size equality, byte units, age direction, and filename precedence' `
    Test-FilterBoundaries -Tags Filesystem,Smoke
Register-Scenario fs.attribute-exclusions Filesystem 'Hidden, protected, and ignored files and directories filter independently' `
    Test-AttributeExclusions -Tags Filesystem -Requires Windows,Ntfs
