function New-EmptyTestFiles {
    param([string] $Directory, [int] $Count)
    # Create many empty files in one directory, enough to keep a deletion busy
    $path = [IO.Directory]::CreateDirectory($Directory).FullName
    for ($index = 0; $index -lt $Count; ++$index) { [IO.File]::Create((Join-Path $path "item-$index")).Dispose() }
}

function Test-SelectedDeletion {
    param($Context, $Case)
    $root = New-TestTree
    $removed = Join-Path $root 'alpha'
    $single = Join-Path $root 'beta\untouched.txt'
    $protectedAttributes = [IO.FileAttributes]'Hidden, System, ReadOnly'
    [IO.File]::SetAttributes($single, $protectedAttributes)
    $outside = New-TestFile (Join-Path $Context.Root 'outside\sentinel.txt') 256
    $empty = [IO.Directory]::CreateDirectory((Join-Path $root 'to-empty')).FullName
    $known = New-TestFile (Join-Path $empty 'known\scanned.bin') 128
    $filtered = New-TestFile (Join-Path $empty 'filtered.bin') 99
    $replacement = New-TestFile (Join-Path $removed 'replaced.bin') 63
    $sameName = New-TestFile (Join-Path $removed 'same-name.bin') 55
    New-TestFile (Join-Path $removed ('nested\' + (('long-' + ('y' * 50) + '\') * 5) + 'leaf.bin')) 5 | Out-Null
    $before = Get-DiskSnapshot $root
    $hashes = @($before | Where-Object { -not $_.Directory -and
        -not $_.Path.StartsWith((Get-NormalPath $removed) + '\') -and $_.Path -ne (Get-NormalPath $single) -and
        -not $_.Path.StartsWith((Get-NormalPath $empty) + '\') } |
        ForEach-Object Path | Get-FileHash | Sort-Object Path)
    $app = Start-TestApp @($root) -Settings @{ Options = @{ ShowMicrosoftProgress = $Case.Microsoft }
        DriveSelect = @{ FilteringExcludeFiles = 'filtered.bin' } }
    $list = Get-AppList $app -AllFiles
    Expand-AppDirectory $app $list 'beta' 'untouched.txt'
    Select-AppRows $app $list @('alpha', 'untouched.txt')
    $late = New-TestFile (Join-Path $removed 'created-after-scan.txt') 353
    [IO.File]::SetAttributes($late, $protectedAttributes)
    [IO.File]::Move($replacement, (Join-Path $Context.Root 'original.bin'))
    $newChild = New-TestFile (Join-Path $replacement 'new-child.txt') 79
    [IO.File]::Move($sameName, (Join-Path $Context.Root 'previous-file.bin'))
    New-TestFile $sameName 55 | Out-Null
    Invoke-AppCommand $app 'ID_CLEANUP_DELETE' -Wait
    Assert-True ([IO.File]::Exists($sameName)) 'A new file with the same name and size survives deletion'
    Assert-True ([IO.File]::Exists($late) -and [IO.File]::Exists($newChild)) `
        'Permanent deletion preserves new entries and a replacement directory with its contents'
    Assert-True (-not [IO.File]::Exists($single) -and -not [IO.File]::Exists((Join-Path $removed 'selected-a.bin')) -and
        -not [IO.Directory]::Exists((Join-Path $removed 'nested'))) 'Scanned files and emptied directories are removed'
    $hidden = New-TestFile (Join-Path $empty 'hidden-after-scan.bin') 128
    [IO.File]::SetAttributes($hidden, $protectedAttributes)
    $deep = (('long-' + ('x' * 50) + '\') * 5) + 'leaf.bin'
    New-TestFile (Join-Path $empty $deep) 1 | Out-Null
    New-TestJunction (Join-Path $empty 'junction') ([IO.Path]::GetDirectoryName($outside))
    Select-AppRows $app $list @('to-empty')
    Invoke-AppCommand $app 'ID_CLEANUP_EMPTY_FOLDER' -Wait
    Assert-True (-not [IO.File]::Exists($known) -and -not [IO.Directory]::Exists((Split-Path $known))) `
        'Empty Folder removes scanned children and their emptied folders'
    Assert-True ([IO.File]::Exists($filtered) -and [IO.File]::Exists($hidden) -and
        [IO.File]::Exists((Join-Path $empty $deep)) -and
        ([IO.File]::GetAttributes((Join-Path $empty 'junction')) -band [IO.FileAttributes]::ReparsePoint)) `
        'Filtered files, newly added files and a newly added junction survive Empty Folder'
    Assert-True ([IO.File]::Exists($outside)) 'Empty Folder leaves the junction target intact'
    $after = @($hashes.Path | Get-FileHash | Sort-Object Path)
    Assert-Sequence @($after.Hash) @($hashes.Hash) 'Permanent deletion preserves every unselected payload'
    if (-not $Case.Microsoft) {
        Expand-AppDirectory $app $list 'dupes' 'first.wdsdupe'
        $locked = [IO.File]::OpenRead((Join-Path $root 'dupes\first.wdsdupe'))
        try {
            Select-AppRows $app $list @('first.wdsdupe', 'second.wdsdupe', 'zero-length')
            Invoke-AppCommand $app 'ID_CLEANUP_DELETE' -Wait
            Assert-True ([IO.File]::Exists($locked.Name) -and
                -not [IO.File]::Exists((Join-Path $root 'zero-length')) -and
                -not [IO.File]::Exists((Join-Path $root 'dupes\second.wdsdupe'))) 'Only the locked selection survives'
        } finally { $locked.Dispose() }
    }
    $visible = @(Get-DiskSnapshot $root | Where-Object { $_.Path -ne (Get-NormalPath $filtered) })
    Assert-ScanSnapshot (Save-AppReport $app 'deleted-local') $visible $root -Physical
}

function Test-QueuedDeletion {
    param($Context, $Case)
    $root = $Context.Fixture
    $removed = Join-Path $root 'bulk'
    $queued = Join-Path $root 'queued'
    New-EmptyTestFiles $removed 30000
    $file = New-TestFile (Join-Path $queued 'later.bin') 64
    $app = Start-TestApp @($root) -Settings @{
        Options = @{ ShowMicrosoftProgress = 0 }
        Cleanups = @{ Count = 1 }
        'Cleanups\UserDefinedCleanup00' = @{ Enable = 1; WorksForDirectories = 1; WorksForFiles = 1; Title = 'Action' }
    }
    $list = Get-AppList $app -AllFiles

    # Dynamic cleanups are dispatched by menu position, without a command ID.
    $menu = Find-MenuCommand ([TestDesktop]::GetMenu($app.Window)) (Get-ResourceId 'ID_CLEANUP_EMPTY_BIN')
    $cleanupEnabled = {
        [void][TestDesktop]::Message($app.Window, 0x0117, $menu.ToInt64(), 0)
        for ($i = 0; $i -lt [TestDesktop]::GetMenuItemCount($menu); ++$i) {
            $sub = [TestDesktop]::GetSubMenu($menu, $i)
            if ($sub -ne [IntPtr]::Zero -and [TestDesktop]::GetMenuItemID($sub, 0) -eq 0) {
                $enabled = ([TestDesktop]::GetMenuState($sub, 0, 0x0400) -band 3) -eq 0
                $parent = ([TestDesktop]::GetMenuState($menu, $i, 0x0400) -band 3) -eq 0
                Assert-Equal $parent $enabled 'The cleanup submenu matches its only action'
                return $enabled
            }
        }
        throw 'The configured cleanup is missing'
    }
    Invoke-AppCommand $app 'ID_VIEW_LARGEST_FILES'
    Select-AppRows $app (Get-AppList $app) $file
    Assert-True (& $cleanupEnabled) 'Largest Files allows the configured file cleanup'

    Invoke-AppCommand $app 'ID_VIEW_ALL_FILES'
    Select-AppRows $app $list 'bulk'
    $queuedRow = Find-AppRow $list 'queued'
    Assert-True (& $cleanupEnabled) 'The folder accepts the configured cleanup'

    # The scanned item count is the total from the first reading; nothing is discovered beforehand. The progress
    # leaves keyboard focus with the main window, where further deletions can be selected.
    [TestDesktop]::Activate($app.Window)
    $active = [TestDesktop]::GetForegroundWindow() -eq $app.Window
    $dialog = Open-AppDialog $app 'ID_CLEANUP_DELETE' 'IDC_PROGRESS_BAR'
    if ($active) {
        Assert-True ([TestDesktop]::GetForegroundWindow() -eq $app.Window) `
            'The deletion progress leaves the main window active'
    }
    Assert-True (-not (Get-AppCommandState $app 'ID_REFRESH_ALL').Enabled) 'Other operations wait for the deletion'
    Assert-True (-not (Get-AppCommandState $app 'ID_VIEW_SHOWFILETYPES').Enabled) 'Pane toggles wait for the deletion'
    $bar = [TestDesktop]::GetDlgItem($dialog, (Get-ResourceId 'IDC_PROGRESS_BAR'))
    $message = [TestDesktop]::GetDlgItem($dialog, (Get-ResourceId 'IDC_PROGRESS_MESSAGE'))
    $reading = Wait-Until {
        if (-not [TestDesktop]::IsWindow($dialog)) { throw 'Deletion finished without displaying a percentage.' }
        $text = [TestDesktop]::ControlText($message)
        if ($text -match '^Scanning') { throw "Native deletion displayed a discovery phase: '$text'" }
        if ($text -match '% \([\d,]+ / (?<total>[\d,]+)\)$' -and [long]($Matches.total -replace ',') -gt 30000 -and
            [TestDesktop]::Message($bar, 0x0408).ToInt32() -in 1..99) { $text }
    } 'Deletion counts down the scanned items and advances the progress bar'

    # Only further deletions are allowed meanwhile; one joins the running deletion and grows its total
    $total = [long]($reading -replace '.*/ ([\d,]+)\)$', '$1' -replace ',')
    Assert-True ([NativeListViewHelper]::SelectItems($list, [int[]]$queuedRow)) 'Select the next folder during deletion'
    Assert-True (-not (& $cleanupEnabled)) 'User-defined cleanups wait for the deletion'
    Invoke-AppCommand $app 'ID_CLEANUP_DELETE'
    $joined = Wait-Until {
        if (-not [TestDesktop]::IsWindow($dialog)) { throw 'Deletion finished before the queued folder joined it.' }
        $text = [TestDesktop]::ControlText($message)
        if ($text -match '/ (?<total>[\d,]+)\)$' -and [long]($Matches.total -replace ',') -gt $total) { $text }
    } 'A deletion queued meanwhile joins the running one'
    Write-TestNote "Observed deletion progress: $reading"
    Write-TestNote "Observed queued deletion progress: $joined"
    Wait-AppIdle $app
    Assert-True (-not [IO.Directory]::Exists($removed) -and -not [IO.Directory]::Exists($queued)) `
        'The original and queued deletions both complete'
    Assert-True (Get-AppCommandState $app 'ID_VIEW_SHOWFILETYPES').Enabled 'Pane toggles are available after deletion'
}

function Test-RecycleCancel {
    param($Context, $Case)
    $root = $Context.Fixture
    [IO.Directory]::CreateDirectory((Join-Path $root 'folder')) | Out-Null
    $payload = [byte[]]@(1)
    for ($index = 0; $index -lt 8192; ++$index) {
        [IO.File]::WriteAllBytes((Join-Path $root "file-$index.bin"), $payload)
    }
    $app = Start-TestApp @($root) -Settings @{ FileTreeView = @{ GroupFiles = 1 }
        Options = @{ ShowMicrosoftProgress = 0; ShowDeleteToRecycleBinWarning = 0 } }
    $list = Get-AppList $app -AllFiles
    Select-AppRows $app $list @('<Files>')
    [void][TestDesktop]::PostMessage($list, 0x0100, [IntPtr]0x2E, [IntPtr]::Zero)
    $dialog = Wait-Until { Get-AppDialog $app 'IDC_PROGRESS_BAR' } 'The Delete key opens the recycle progress dialog'

    # The shell resolves thousands of items before recycling any, so an immediate cancel stops it first. Escape
    # cancels from the main window, which keeps the keyboard focus.
    if ($Case.Escape) { [void][TestDesktop]::PostMessage($list, 0x0100, [IntPtr]0x1B, [IntPtr]::Zero) }
    else { Close-AppDialog $dialog 2 }
    Wait-AppIdle $app
    Assert-Equal ([IO.Directory]::GetFiles($root).Length) 8192 'Cancelling a recycle preserves the whole selection'
}

function Get-RecycledEntries {
    param([string[]] $From)
    # The user's Recycle Bin entries deleted from the given folders
    $bin = (New-Object -ComObject Shell.Application).NameSpace(10)
    return @($bin.Items() | Where-Object { $_.ExtendedProperty('System.Recycle.DeletedFrom') -in $From })
}

function Remove-RecycledEntries {
    param([object[]] $Items)
    # Purge the test's entries from the user's Recycle Bin, both payloads and restore records
    foreach ($data in @($Items | ForEach-Object Path)) {
        $info = Join-Path (Split-Path $data) ('$I' + (Split-Path $data -Leaf).Substring(2))
        foreach ($entry in $data, $info) {
            if (Test-Path -LiteralPath $entry) { Remove-Item -LiteralPath $entry -Recurse -Force }
        }
    }
}

function Test-RecycleRestore {
    param($Context, $Case)
    $root = New-TestTree
    $folder = Join-Path $root 'alpha'
    $file = Join-Path $root 'beta\untouched.txt'
    $whole = Join-Path $root 'whole'
    New-TestFile (Join-Path $whole 'inner\deep.txt') 41 | Out-Null
    New-TestFile (Join-Path $whole 'top.txt') 43 | Out-Null
    $hollow = [IO.Directory]::CreateDirectory((Join-Path $root 'hollow')).FullName
    $before = @(Get-ChildItem -LiteralPath $folder, $file, $whole -Recurse -Force -File | Get-FileHash |
        Sort-Object Path)

    # Spell the scan root in another case than the shell reports for the paths beneath it
    $app = Start-TestApp @($root.ToUpperInvariant()) -Settings @{
        Options = @{ ShowMicrosoftProgress = 0; ShowDeleteToRecycleBinWarning = 0 } }
    $list = Get-AppList $app -AllFiles
    Expand-AppDirectory $app $list 'beta' 'untouched.txt'
    $late = New-TestFile (Join-Path $folder 'new-after-scan.txt') 75
    Select-AppRows $app $list @('alpha', 'untouched.txt', 'whole', 'hollow')
    Invoke-AppCommand $app 'ID_CLEANUP_DELETE_BIN' -Wait

    # Silent recycling still lands in the Recycle Bin; a folder holding only scanned entries goes as one item
    $recycled = @(Get-RecycledEntries @($root, $folder, (Split-Path $file)))
    try {
        Assert-Sequence @([IO.Directory]::GetFileSystemEntries($folder)) @($late) `
            'Recycling a folder with a new file leaves only that file, without emptied subfolders'
        Assert-True (-not [IO.File]::Exists($file) -and -not [IO.Directory]::Exists($whole) -and
            -not [IO.Directory]::Exists($hollow)) 'Recycling removes scanned files and whole folders, even empty ones'
        Assert-ScanSnapshot (Save-AppReport $app 'recycled') (Get-DiskSnapshot $root) $root
        Assert-Sequence @($recycled | Where-Object IsFolder | ForEach-Object Name | Sort-Object) `
            @('hollow', 'nested', 'whole') 'Each whole folder is a single Recycle Bin entry'
        foreach ($item in $recycled) { $item.InvokeVerb('undelete') }
        Wait-Until { [IO.Directory]::Exists($hollow) -and
            -not @($before.Path | Where-Object { -not [IO.File]::Exists($_) }).Count } `
            'The shell restores the scanned files and folders' | Out-Null
        $after = @($before.Path | Get-FileHash | Sort-Object Path)
        Assert-Sequence @($after.Hash) @($before.Hash) 'Restored items keep their contents'
    } finally { Remove-RecycledEntries $recycled }
}

function Test-RecycleUnresolvable {
    param($Context, $Case)
    $root = $Context.Fixture
    $odd = [IO.Directory]::CreateDirectory((Join-Path $root 'odd')).FullName
    $plain = New-TestFile (Join-Path $odd 'plain.txt') 23
    $dotted = '\\?\' + (Join-Path $odd 'trailing-dot.')
    [IO.File]::WriteAllBytes($dotted, [byte[]]@(7))
    Add-Cleanup 'Remove the file named with a trailing dot' {
        param($Path)
        if ([IO.File]::Exists($Path)) { [IO.File]::Delete($Path) }
    } @($dotted)
    $app = Start-TestApp @($root) -Settings @{
        Options = @{ ShowMicrosoftProgress = 0; ShowDeleteToRecycleBinWarning = 0 } }
    $list = Get-AppList $app -AllFiles
    $late = New-TestFile (Join-Path $odd 'later.txt') 29
    Select-AppRows $app $list @('odd')
    Invoke-AppCommand $app 'ID_CLEANUP_DELETE_BIN' -Wait

    # The shell cannot parse a name ending in a dot, yet the other scanned file of the folder is recycled
    $recycled = @(Get-RecycledEntries @($odd))
    try {
        Assert-True (-not [IO.File]::Exists($plain) -and [IO.File]::Exists($dotted) -and [IO.File]::Exists($late)) `
            'A file the shell cannot resolve stays while the rest of its folder is recycled'
        Assert-Equal $recycled.Count 1 'Only the resolvable scanned file reaches the Recycle Bin'
    } finally { Remove-RecycledEntries $recycled }
}

function Test-RecycleShortRoot {
    param($Context, $Case)
    $folder = [IO.Directory]::CreateDirectory((Join-Path $Context.Fixture 'Long Folder Name')).FullName
    $file = New-TestFile (Join-Path $folder 'plain.txt') 23
    $short = (New-Object -ComObject Scripting.FileSystemObject).GetFolder($folder).ShortPath
    if ($short -eq $folder) { Skip-Scenario 'The test volume does not create 8.3 names.' }

    # A scan started from 8.3 aliases names its root by the long path that the shell reports
    $app = Start-TestApp @($short) -Settings @{
        Options = @{ ShowMicrosoftProgress = 0; ShowDeleteToRecycleBinWarning = 0 } }
    $app.Roots = @($folder)
    $list = Get-AppList $app -AllFiles
    Select-AppRows $app $list @('plain.txt')
    Invoke-AppCommand $app 'ID_CLEANUP_DELETE_BIN' -Wait
    $recycled = @(Get-RecycledEntries @($folder))
    try {
        Assert-True (-not [IO.File]::Exists($file)) 'Recycling works below a scan root given by 8.3 aliases'
        Assert-Equal $recycled.Count 1 'The file reaches the Recycle Bin'
    } finally { Remove-RecycledEntries $recycled }
}

function Test-DeletionPromptRace {
    param($Context, $Case)
    $root = $Context.Fixture
    $slow = Join-Path $root 'slow'
    $leaf = New-TestFile (Join-Path $slow 'child\leaf.bin') 31
    New-EmptyTestFiles (Join-Path $slow 'bulk') 30000
    $keep = New-TestFile (Join-Path $root 'keep\kept.bin') 37
    $app = Start-TestApp @($root) -Settings @{
        Options = @{ ShowMicrosoftProgress = 0; ShowDeletePermanentlyWarning = 1 } }
    $list = Get-AppList $app -AllFiles
    Expand-AppDirectory $app $list 'slow' 'child'

    # Confirm deleting the large folder, then ask to delete its subfolder while that deletion runs
    Select-AppRows $app $list @('slow')
    $childRow = Find-AppRow $list 'child'
    Invoke-AppCommand $app 'ID_CLEANUP_DELETE'
    Close-AppDialog (Wait-Until { Get-AppDialog $app 'IDC_MESSAGE_LISTVIEW' } 'The deletion asks for confirmation') `
        -ButtonName 'Yes'
    $progress = Wait-Until { Get-AppDialog $app 'IDC_PROGRESS_BAR' } 'The deletion runs'
    Assert-True ([NativeListViewHelper]::SelectItems($list, [int[]]$childRow)) 'Select the child during deletion'
    Invoke-AppCommand $app 'ID_CLEANUP_DELETE'
    $prompt = Wait-Until { Get-AppDialog $app 'IDC_MESSAGE_LISTVIEW' } 'The second deletion asks for confirmation'
    Assert-True ([TestDesktop]::IsWindow($progress)) 'The first deletion still runs while the second is confirmed'

    # The first deletion ends behind the prompt; its refresh must wait rather than free the subfolder being confirmed
    Wait-Until { -not [TestDesktop]::IsWindow($progress) } 'The first deletion ends behind the prompt' | Out-Null
    Close-AppDialog $prompt -ButtonName 'Yes'
    Wait-AppIdle $app
    Assert-True (-not $app.Process.HasExited) 'The application survives a deletion that ends during confirmation'
    Assert-True (-not [IO.Directory]::Exists($slow) -and -not [IO.File]::Exists($leaf) -and [IO.File]::Exists($keep)) `
        'Only the confirmed folder is deleted'
    Assert-ScanSnapshot (Save-AppReport $app 'prompt-race') (Get-DiskSnapshot $root) $root
}

function Test-LinkedRootDeletion {
    param($Context, $Case)
    $target = New-TestTree (Join-Path $Context.Root 'link-target')
    $held = New-TestFile (Join-Path $target 'held\open.bin') 61
    $link = Join-Path $Context.Root 'linked-root'
    New-TestJunction $link $target
    $app = Start-TestApp @($link) -Settings @{ Options = @{ ShowMicrosoftProgress = 0 } }
    $list = Get-AppList $app -AllFiles

    # Another program holds a file open with deletion sharing; its folder still leaves at once
    $stream = [IO.File]::Open($held, 'Open', 'Read', [IO.FileShare]'ReadWrite, Delete')
    try {
        Select-AppRows $app $list @('alpha', 'held')
        Invoke-AppCommand $app 'ID_CLEANUP_DELETE' -Wait
    } finally { $stream.Dispose() }
    Assert-True (-not [IO.Directory]::Exists((Join-Path $target 'alpha')) -and
        -not [IO.Directory]::Exists((Split-Path $held))) 'Deletion works below a scan root reached through a junction'
    Select-AppRows $app $list @('empty')
    Invoke-AppCommand $app 'ID_CLEANUP_EMPTY_FOLDER' -Wait
    Assert-Equal ([IO.Directory]::GetFileSystemEntries((Join-Path $target 'empty')).Length) 0 `
        'Empty Folder works below a scan root reached through a junction'
    Assert-ScanSnapshot (Save-AppReport $app 'linked-root') (Get-DiskSnapshot $link) $link
}

foreach ($microsoft in 0, 1) {
    Register-Scenario "interaction.delete.$microsoft" Interaction `
        'Permanent deletion reconciles selected folders and files without changing surviving payloads' `
        Test-SelectedDeletion -Tags Filesystem,External -Requires Windows,Desktop `
        -Data @{ Microsoft = $microsoft }
}
Register-Scenario interaction.delete.queued Interaction 'A second deletion joins an active native progress dialog' `
    Test-QueuedDeletion -Tags Filesystem,Race,Extended -Requires Windows,Desktop
foreach ($escape in $false, $true) {
    Register-Scenario "interaction.recycle-cancel.$(if ($escape) { 'escape' } else { 'button' })" Interaction `
        'Cancelling a large recycle preserves the selection' Test-RecycleCancel -Tags Filesystem,External,Extended `
        -Requires Windows,Desktop -Data @{ Escape = $escape }
}
Register-Scenario interaction.recycle Interaction 'Recycling moves the selection into restorable Recycle Bin entries' `
    Test-RecycleRestore -Tags Filesystem,External -Requires Windows,Desktop
Register-Scenario interaction.recycle-unresolvable Interaction 'An unresolvable file does not stop recycling' `
    Test-RecycleUnresolvable -Tags Filesystem,External -Requires Windows,Desktop
Register-Scenario interaction.recycle-short-root Interaction 'Recycling below a scan root given by 8.3 aliases' `
    Test-RecycleShortRoot -Tags Filesystem,External -Requires Windows,Desktop
Register-Scenario interaction.delete-prompt-race Interaction 'A deletion ending during another deletion prompt' `
    Test-DeletionPromptRace -Tags Filesystem,Race,Extended -Requires Windows,Desktop
Register-Scenario interaction.delete-linked-root Interaction 'Deletion below a scan root reached through a junction' `
    Test-LinkedRootDeletion -Tags Filesystem -Requires Windows,Desktop
