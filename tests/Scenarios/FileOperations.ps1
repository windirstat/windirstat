function Test-ExcludeExtension {
    param($Context, $Case)
    $root = $Context.Fixture
    foreach ($name in 'match.c++', 'keep.cpp') { New-TestFile (Join-Path $root $name) 128 | Out-Null }
    foreach ($regex in 0, 1) {
        $app = Start-TestApp @($root) -Settings @{ Options = @{ FilteringUseRegex = $regex } }
        $tree = Get-AppList $app -AllFiles
        Select-AppRows $app $app.ExtensionList @('.c++')
        [void][TestDesktop]::PostMessage($app.ExtensionList, 0x0111, [IntPtr](Get-ResourceId 'ID_FILTER_EXCLUDE_ITEM'),
            [IntPtr]::Zero)
        Wait-Until { (Find-AppRow $tree 'match.c++' -Optional) -lt 0 } 'The literal suffix is excluded' | Out-Null
        Wait-AppIdle $app
        Assert-True ((Find-AppRow $tree 'keep.cpp' -Optional) -ge 0) 'A neighboring extension remains visible'
        Stop-TestApp $app
    }
}

function Test-VerifiedFileOperation {
    param($Context, $Case)
    $root = $Context.Fixture
    $paths = @(foreach ($name in 'single.bin', 'multiple-a.bin', 'multiple-b.bin', 'untouched.bin') {
        New-TestFile (Join-Path $root $name) 2MB -Zeros
    })
    if ($Case.Kind -eq 'Motw') {
        foreach ($path in $paths) { [IO.File]::WriteAllText("${path}:Zone.Identifier", "[ZoneTransfer]`r`nZoneId=3") }
    }
    $hashes = @($paths | Get-FileHash | ForEach-Object Hash)
    $app = Start-TestApp @($root)
    $list = Get-AppList $app -AllFiles
    if ($Case.Kind -eq 'Sparse') {
        $writer = [IO.File]::Open((Join-Path $root 'untouched.bin'), 'Open', 'ReadWrite', 'ReadWrite, Delete')
        try {
            Select-AppRows $app $list @('untouched.bin')
            Invoke-AppCommand $app $Case.Command
            $errorDialog = Wait-Until {
                foreach ($dialog in [TestDesktop]::Windows($app.Process.Id)) {
                    if ([TestDesktop]::Class($dialog) -ne '#32770') { continue }
                    foreach ($control in [TestDesktop]::Children($dialog)) {
                        if ([TestDesktop]::Class($control) -eq 'Button' -and
                            [TestDesktop]::ControlText($control).Replace('&', '') -eq 'OK') { return $dialog }
                    }
                }
            } 'Sparsify reports the active writer'
            Close-AppDialog $errorDialog -ButtonName 'OK'
            Wait-AppIdle $app
        } finally { $writer.Dispose() }
    }
    foreach ($names in @(@('single.bin'), @('multiple-a.bin', 'multiple-b.bin'))) {
        Select-AppRows $app $list $names
        Invoke-AppCommand $app $Case.Command -Wait
        foreach ($name in $names) {
            $path = Join-Path $root $name
            switch ($Case.Kind) {
                Compress {
                    Assert-True (([IO.File]::GetAttributes($path) -band [IO.FileAttributes]::Compressed) -ne 0) `
                        'Every selected file becomes NTFS-compressed'
                }
                Sparse {
                    Assert-True (([IO.File]::GetAttributes($path) -band [IO.FileAttributes]::SparseFile) -ne 0) `
                        'Every selected file acquires sparse-file metadata'
                    Assert-True ([WdsNativeFs]::GetAllocationSize($path) -lt 2MB) `
                        'Sparsification frees allocated zero ranges'
                }
                Motw {
                    $streams = @(Get-Item -LiteralPath $path -Stream Zone.Identifier -ErrorAction SilentlyContinue)
                    Assert-Equal $streams.Count 0 `
                        'Every selected file loses its real Mark-of-the-Web stream'
                }
            }
        }
    }
    Assert-Sequence @($paths | Get-FileHash | ForEach-Object Hash) $hashes `
        'Single and multiple file operations preserve source contents'
    $untouched = Join-Path $root 'untouched.bin'
    if ($Case.Kind -eq 'Motw') {
        Assert-Equal @(Get-Item -LiteralPath $untouched -Stream Zone.Identifier).Count 1 `
            'An unselected file retains its Mark-of-the-Web stream'
    } else {
        Assert-Equal ([IO.File]::GetAttributes($untouched) -band
            ([IO.FileAttributes]::Compressed -bor [IO.FileAttributes]::SparseFile)) ([IO.FileAttributes]0) `
            'The operation does not alter unselected file attributes'
    }
    Assert-ScanSnapshot (Save-AppReport $app 'after-operation') (Get-DiskSnapshot $root) $root -Physical
}

function Test-DeduplicateGroups {
    param($Context, $Case)
    $root = $Context.Fixture
    $paths = @(foreach ($group in 1..6) {
        foreach ($member in 'a', 'b') { New-TestFile (Join-Path $root "group-$group-$member.bin") 32768 $group }
    })
    foreach ($i in 2, 3, 10, 11) { [IO.File]::WriteAllText(($paths[$i] + ':notes'), 'shared') }
    foreach ($i in 6, 7) { [IO.File]::WriteAllText(($paths[$i] + ':notes'), "note-$i") }
    $app = Start-TestApp @($root) -Settings @{ DupeView = @{ ScanForDuplicates = 1 } }
    Get-AppList $app -AllFiles | Out-Null
    Invoke-AppCommand $app 'ID_VIEW_DUPLICATE_FILES'
    $list = Get-AppList $app
    Expand-AppGroups $app $list $paths
    Select-AppRows $app $list @($paths[0])
    Assert-True (-not (Get-AppCommandState $app 'ID_CLEANUP_CREATE_HARDLINK').Enabled) `
        'A single duplicate cannot trigger hardlink replacement'
    Select-AppRows $app $list $paths
    $edited = [IO.File]::ReadAllBytes($paths[5])
    $edited[-1] = $edited[-1] -bxor 1
    [IO.File]::WriteAllBytes($paths[5], $edited)
    $hashes = @($paths | Get-FileHash | ForEach-Object Hash)
    $writer = [IO.File]::Open($paths[9], 'Open', 'ReadWrite', 'ReadWrite, Delete')
    $streamWriter = [IO.File]::Open(($paths[11] + ':notes'), 'Open', 'ReadWrite', 'ReadWrite, Delete')
    try {
        Invoke-AppCommand $app 'ID_CLEANUP_CREATE_HARDLINK'
        $warning = Wait-Until { Get-AppDialog $app 'IDC_MESSAGE_LISTVIEW' } 'Unverified duplicate pairs are reported'
        $failed = Get-DialogControl $warning 'IDC_MESSAGE_LISTVIEW'
        Assert-Equal ([NativeListViewHelper]::GetItemCount($failed)) 4 'Four unverified pairs are skipped'
        Close-AppDialog $warning -ButtonName 'OK'
    } finally { $streamWriter.Dispose(); $writer.Dispose() }
    Wait-AppIdle $app
    $identities = @($paths | ForEach-Object { Get-FileIdentity $_ })
    Assert-Equal $identities[0].Id $identities[1].Id 'The first hash group shares a physical file after deduplication'
    Assert-Equal $identities[2].Id $identities[3].Id 'The second hash group shares a separate physical file'
    Assert-True ($identities[0].Id -ne $identities[2].Id) `
        'Selecting multiple hash groups does not cross-link different contents'
    Assert-True ($identities[4].Id -ne $identities[5].Id -and $identities[6].Id -ne $identities[7].Id) `
        'Differing contents and named streams keep independent files'
    Assert-True ($identities[8].Id -ne $identities[9].Id) 'An active writer keeps its original file'
    Assert-True ($identities[10].Id -ne $identities[11].Id) 'An active named-stream writer keeps its original file'
    foreach ($i in 6, 7) {
        Assert-Equal ([IO.File]::ReadAllText(($paths[$i] + ':notes'))) "note-$i" 'Named stream survives'
    }
    Assert-Sequence @($paths | Get-FileHash | ForEach-Object Hash) $hashes `
        'Hardlink deduplication preserves each group payload'
    Assert-ScanSnapshot (Save-AppReport $app 'after-dedup') (Get-DiskSnapshot $root) $root -Physical
}

function Test-SetFolderDates {
    param($Context, $Case)
    $root = $Context.Fixture
    $folder = Join-Path $root 'selected'
    $middle = Join-Path $folder 'middle'
    $deep = Join-Path $middle 'deep'
    $empty = Join-Path $folder 'empty'
    $leaf = [IO.Directory]::CreateDirectory((Join-Path $empty 'leaf')).FullName
    $sibling = Join-Path $root 'sibling'
    $direct = New-TestFile (Join-Path $folder 'direct.txt')
    $nested = New-TestFile (Join-Path $deep 'newest.txt') 0
    $older = New-TestFile (Join-Path $sibling 'older.txt')
    $original = [IO.File]::GetLastWriteTimeUtc($direct)
    $newest = $original.AddDays(1).AddTicks(1234)
    [IO.File]::SetLastWriteTimeUtc($nested, $newest)
    [IO.Directory]::SetCreationTimeUtc($empty, $original.AddDays(2))
    [IO.Directory]::SetCreationTimeUtc($leaf, $original.AddDays(3))
    foreach ($path in $folder, $middle, $deep, $empty, $leaf, $sibling) {
        [IO.Directory]::SetLastWriteTimeUtc($path, $original.AddDays(4))
    }
    [IO.Directory]::SetLastWriteTimeUtc($root, $original)

    $app = Start-TestApp @($root) -Hidden
    $list = Get-AppListWithRow $app 'selected' 'The scanned folder is available for date changes'
    Select-AppRows $app $list @('selected', 'sibling')
    Invoke-AppCommand $app 'ID_TOOLS_SET_DATES' -Wait
    foreach ($path in $folder, $middle, $deep) {
        Assert-Equal ([IO.Directory]::GetLastWriteTimeUtc($path)) $newest "Newest nested file sets the date of $path"
    }
    Assert-Equal ([IO.Directory]::GetLastWriteTimeUtc($sibling)) $original 'Sibling uses only its own files'
    Assert-Equal ([IO.Directory]::GetLastWriteTimeUtc($empty)) $original.AddDays(2) 'Parent uses its creation time'
    Assert-Equal ([IO.Directory]::GetLastWriteTimeUtc($leaf)) $original.AddDays(3) 'Empty leaf uses its creation time'
    Assert-Equal ([IO.Directory]::GetLastWriteTimeUtc($root)) $original 'Unselected parent keeps its date'
    foreach ($path in $direct, $older) {
        Assert-Equal ([IO.File]::GetLastWriteTimeUtc($path)) $original "File date is unchanged for $path"
    }
    Assert-Equal ([IO.File]::GetLastWriteTimeUtc($nested)) $newest 'Newest file keeps its date'
    Assert-RefreshTimestamps $app $list $root $folder 'Last Change matches a fresh scan after setting folder dates'
}

function Test-CleanupReparseReplacement {
    param($Context, $Case)
    $root = New-TestTree
    $replacedEmpty = [IO.Directory]::CreateDirectory((Join-Path $root 'changes\replaced-empty')).FullName
    $stale = Join-Path $root 'changes\ordinary-before-scan'
    [IO.Directory]::CreateDirectory($stale) | Out-Null
    $readOnly = [IO.Directory]::CreateDirectory((Join-Path $root 'read-only'))
    $readOnly.Attributes = $readOnly.Attributes -bor [IO.FileAttributes]::ReadOnly
    $empty = [IO.DirectoryInfo]::new((Join-Path $root 'empty'))
    $empty.Attributes = $empty.Attributes -bor [IO.FileAttributes]::ReadOnly
    $target = Join-Path $Context.Root 'external-target\empty-sentinel'
    [IO.Directory]::CreateDirectory($target) | Out-Null
    $outside = [IO.Path]::GetDirectoryName($target)
    New-TestJunction (Join-Path $root 'known-junction') $outside
    $app = Start-TestApp @($root) -Settings @{ Options = @{ ExcludeJunctions = 1 } }
    $list = Get-AppList $app -AllFiles
    [IO.File]::WriteAllText((Join-Path $readOnly.FullName 'new.txt'), 'keep')
    Expand-AppDirectory $app $list 'beta' 'untouched.txt'
    Select-AppRows $app $list @('known-junction')
    Assert-True (-not (Get-AppCommandState $app 'ID_CLEANUP_EMPTY_FOLDER').Enabled) `
        'Empty Folder is disabled on a scanned junction'
    [IO.Directory]::Move($replacedEmpty, (Join-Path $Context.Root 'old-empty'))
    [IO.Directory]::CreateDirectory($replacedEmpty) | Out-Null
    [IO.Directory]::Delete($stale)
    New-TestJunction $stale $outside
    Select-AppRows $app $list @($root)
    Invoke-AppCommand $app 'ID_CLEANUP_REMOVE_EMPTY' -Wait
    Assert-True (-not [IO.Directory]::Exists((Join-Path $root 'empty'))) `
        'Empty read-only directories are removed'
    Assert-True ([IO.Directory]::Exists($replacedEmpty)) 'Cleanup preserves a replacement empty directory'
    Assert-True ([IO.Directory]::Exists($target)) `
        'Cleanup does not traverse an ordinary directory replaced with a junction after scanning'
    Assert-True (([IO.File]::GetAttributes($stale) -band [IO.FileAttributes]::ReparsePoint) -ne 0) `
        'The replacement junction is preserved'
    Assert-True ((Find-AppRow $list 'untouched.txt' -Optional) -ge 0) 'Cleanup keeps unrelated folders expanded'
    Expand-AppDirectory $app $list 'read-only' 'new.txt'
    $readOnly.Refresh()
    try {
        Assert-True (($readOnly.Attributes -band [IO.FileAttributes]::ReadOnly) -ne 0) `
            'A directory that acquired a file keeps its read-only attribute'
    } finally { $readOnly.Attributes = $readOnly.Attributes -band (-bnot [IO.FileAttributes]::ReadOnly) }
}

foreach ($operation in @(
    @{ Id = 'compress'; Kind = 'Compress'; Command = 'ID_COMPRESS_LZNT1';
        Requires = @('Windows', 'Desktop', 'Ntfs', 'Compression') },
    @{ Id = 'sparsify'; Kind = 'Sparse'; Command = 'ID_CLEANUP_SPARSIFY_FILE';
        Requires = @('Windows', 'Desktop', 'Ntfs') },
    @{ Id = 'motw'; Kind = 'Motw'; Command = 'ID_CLEANUP_REMOVE_MOTW'; Requires = @('Windows', 'Desktop', 'Ntfs') }
)) {
    Register-Scenario "interaction.$($operation.Id)" Interaction `
        'Single and multiple file actions update disk and UI, preserving unselected files' `
        Test-VerifiedFileOperation -Tags Filesystem -Requires $operation.Requires -Data $operation
}
Register-Scenario interaction.exclude-extension Interaction 'Extension exclusion respects wildcard and regex settings' `
    Test-ExcludeExtension -Tags Persistence -Requires Windows,Desktop
Register-Scenario interaction.dedup-groups Interaction `
    'Hardlink deduplication retains independent sources within multiple hash groups' `
    Test-DeduplicateGroups -Tags Filesystem -Requires Windows,Desktop,Ntfs
Register-Scenario interaction.set-folder-dates Interaction `
    'Folder dates follow the newest file in each subtree or the folder creation time' `
    Test-SetFolderDates -Tags Filesystem -Requires Windows,NativeLists,Ntfs
Register-Scenario interaction.cleanup-reparse Interaction `
    'Empty-folder cleanup rechecks reparse boundaries after external replacement' `
    Test-CleanupReparseReplacement -Tags Filesystem,External -Requires Windows,Desktop,Ntfs
