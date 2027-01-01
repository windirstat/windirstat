function Test-ExplorerMultiSelect {
    param($Context, $Case)
    # Elevated instances register machine-wide; others only while no machine-wide entry exists
    $elevated = -not (Get-CapabilityReason Elevated)
    if (-not $elevated -and (Test-Path -LiteralPath 'HKLM:\Software\Classes\Drive\shell\WinDirStat')) {
        Skip-Scenario 'A machine-wide WinDirStat context menu can only be replaced from an elevated session.'
    }

    # Replace existing context menu registrations for the test and restore them afterwards
    $keys = @(foreach ($hive in @('HKCU') + @('HKLM' | Where-Object { $elevated })) {
        foreach ($class in 'Drive', 'Directory', 'Directory\Background') {
            "${hive}:\Software\Classes\$class\shell\WinDirStat"
        }
        "${hive}:\Software\Classes\CLSID\{2F25718A-11B5-424B-9079-1241A540A4AF}"
    })
    $saved = @(for ($index = 0; $index -lt $keys.Count; ++$index) {
        $file = Join-Path $Context.Root "registration-$index.reg"
        if (Test-Path -LiteralPath $keys[$index]) {
            & reg.exe export $keys[$index].Replace(':', '') $file /y | Out-Null
            if ($LASTEXITCODE) { throw "Could not back up $($keys[$index])" }
            $file
        }
    })
    Add-Cleanup 'Restore the context menu' {
        param([string[]] $Keys, [string[]] $Saved)
        Remove-Item -LiteralPath $Keys -Recurse -Force -ErrorAction SilentlyContinue
        foreach ($file in $Saved) {
            & reg.exe import $file 2>$null
            if ($LASTEXITCODE) { throw "Could not restore $file" }
        }
    } @($keys, $saved)
    Remove-Item -LiteralPath $keys -Recurse -Force -ErrorAction SilentlyContinue

    # Register through the settings page, then close so only the verb can start WinDirStat
    $first = New-TestTree (Join-Path $Context.Fixture 'first')
    $second = New-TestTree (Join-Path $Context.Fixture 'second')
    $app = Start-TestApp @($first)
    $settings = Open-AppDialog $app 'ID_CONFIGURE'
    Select-SettingsPage $settings 'General'
    Set-DialogCheck $settings 'IDC_CONTEXT_MENU' $true
    Close-AppDialog $settings 1
    Stop-TestApp $app

    # Explorer invokes the verb once for the whole selection through the folder's context menu
    Assert-Equal ([WdsShellVerb]::Invoke(@($first, $second), 'WinDirStat')) 0 `
        'The shell runs the WinDirStat verb on a two-folder selection'
    $find = { @(Get-Process -Name WinDirStat -ErrorAction SilentlyContinue | Where-Object Path -eq $app.Runner.Exe) }
    Wait-Until { @(& $find).Count } 'The selection starts WinDirStat' -StableMilliseconds 2000 | Out-Null
    $started = @(& $find)
    # Hold a handle so the exit code of a process the shell started stays readable after shutdown
    foreach ($process in $started) { [void] $process.Handle; $Context.Processes.Add($process) }
    Assert-Equal $started.Count 1 'A two-folder selection starts one WinDirStat process'
    $selection = Start-TestApp -Process $started[0] -Runner $app.Runner -Roots @($first, $second)
    $rows = Save-AppReport $selection 'explorer-selection'
    foreach ($root in $first, $second) {
        Assert-Equal @($rows | Where-Object { $_.Name.TrimEnd('\') -ieq $root }).Count 1 `
            "The single window scans $root"
    }
}

function Test-LocalTargetHistory {
    param($Context, $Case)
    $root = New-TestTree
    $first = Join-Path $root 'alpha'
    $recent = Join-Path $root 'beta'
    $runner = New-TestRunner @{ DriveSelect = @{ SelectDrivesRadio = 2; SelectDrivesFolder = "$first|$recent" } }
    $app = Start-TestApp -Runner $runner
    $dialog = Wait-Until { Get-AppDialog $app 'IDC_BROWSE_FOLDER' } 'The local target picker opens'
    $folder = Get-DialogControl $dialog 'IDC_BROWSE_FOLDER'
    [void][TestDesktop]::Message($folder, 0x014E, 1)
    Close-AppDialog $dialog 1
    Wait-AppIdle $app
    Assert-ScanSnapshot (Save-AppReport $app 'chosen') (Get-DiskSnapshot $recent) $recent
    Stop-TestApp $app

    $app = Start-TestApp -Runner $runner
    $dialog = Wait-Until { Get-AppDialog $app 'IDC_BROWSE_FOLDER' } 'The picker reopens after relaunch'
    $folder = Get-DialogControl $dialog 'IDC_BROWSE_FOLDER'
    Assert-Equal ([TestDesktop]::Message($folder, 0x0147).ToInt32()) 0 'The most recent entry is selected'
    Assert-Equal ([TestDesktop]::ControlText($folder)) $recent 'The selected folder survives relaunch'

    $radio = Get-DialogControl $dialog 'IDC_RADIO_TARGET_FOLDER'
    $fast = Get-DialogControl $dialog 'IDC_FAST_SCAN_CHECKBOX'
    $duplicates = Get-DialogControl $dialog 'IDC_SCAN_DUPLICATES'
    $remote = 's3://fixture/?region=us-east-1&endpoint=http%3A%2F%2F127.0.0.1%3A9'
    foreach ($target in $remote, "$recent|$remote") {
        [TestDesktop]::SetText($folder, $target)
        [void][TestDesktop]::Message($radio, 0x00F5)
        foreach ($option in $fast, $duplicates) {
            Assert-Equal ([TestDesktop]::IsWindowVisible($option)) ($target -ne $remote) `
                'Filesystem options appear only when the selection contains a local target'
        }
    }
    Close-AppDialog $dialog
}

function Test-FolderHistoryMultiSelect {
    param($Context, $Case)
    $root = New-TestTree
    $first = Join-Path $root 'alpha'
    $second = Join-Path $root 'beta'
    $third = Join-Path $root 'dupes'
    $runner = New-TestRunner @{ DriveSelect = @{ SelectDrivesRadio = 2; SelectDrivesFolder = "$first|$second|$third" } }
    $app = Start-TestApp -Runner $runner
    $dialog = Wait-Until { Get-AppDialog $app 'IDC_BROWSE_FOLDER' } 'The local target picker opens'
    $folder = Get-DialogControl $dialog 'IDC_BROWSE_FOLDER'
    [TestDesktop]::Activate($dialog)
    [TestDesktop]::Expose($dialog)

    function Open-HistoryDropdown {
        [void][NativeListViewHelper]::FocusWindow($folder)
        [void][TestDesktop]::Message($folder, 0x014F, 1)
        Wait-Until {
            [TestDesktop]::Windows($app.Process.Id) |
                Where-Object { [TestDesktop]::Class($_) -eq 'ComboLBox' -and [TestDesktop]::IsWindowVisible($_) } |
                Select-Object -First 1
        } 'The folder history dropdown opens'
    }

    function Invoke-DropdownItemClick {
        param([IntPtr] $Dropdown, [int] $Index, [bool] $Control = $false, [switch] $Gutter)
        $rect = [TestDesktop]::ClientRectangle($Dropdown)
        $height = [TestDesktop]::Message($Dropdown, 0x01A1, 0).ToInt32()
        $x = if ($Gutter) { $rect[0] + [Math]::Max(4, [int]($height / 2)) } else { [int](($rect[0] + $rect[2]) / 2) }
        $y = $rect[1] + ($Index * $height) + [int]($height / 2)
        [TestDesktop]::ClickPoint($Dropdown, $x, $y, $Control)
    }

    Assert-Equal ([TestDesktop]::ControlText($folder)) $first 'The most recent history entry starts in the folder field'

    $dropdown = Open-HistoryDropdown
    Invoke-DropdownItemClick $dropdown 1 -Gutter
    Wait-Until { [TestDesktop]::ControlText($folder) -eq "$first|$second" } `
        'Clicking a history checkbox gutter appends the entry without Ctrl' | Out-Null
    Assert-Equal ([TestDesktop]::Message($folder, 0x0157).ToInt32()) 1 'Clicking the checkbox gutter keeps the dropdown open'

    Invoke-DropdownItemClick $dropdown 1 -Gutter
    Wait-Until { [TestDesktop]::ControlText($folder) -eq $first } `
        'Clicking a checked history checkbox gutter removes the entry without Ctrl' | Out-Null
    Assert-Equal ([TestDesktop]::Message($folder, 0x0157).ToInt32()) 1 'Unchecking the gutter keeps the dropdown open'

    Invoke-DropdownItemClick $dropdown 1 $true
    Wait-Until { [TestDesktop]::ControlText($folder) -eq "$first|$second" } `
        'Ctrl-clicking a history entry appends it to the folder field' | Out-Null
    Assert-Equal ([TestDesktop]::Message($folder, 0x0157).ToInt32()) 1 'Ctrl-clicking keeps the history dropdown open'

    Invoke-DropdownItemClick $dropdown 2 $true
    Wait-Until { [TestDesktop]::ControlText($folder) -eq "$first|$second|$third" } `
        'Ctrl-clicking another history entry appends it while keeping the dropdown open' | Out-Null

    Invoke-DropdownItemClick $dropdown 1 $true
    Wait-Until { [TestDesktop]::ControlText($folder) -eq "$first|$third" } `
        'Ctrl-clicking an already selected history entry removes it' | Out-Null
    Assert-Equal ([TestDesktop]::Message($folder, 0x0157).ToInt32()) 1 'Toggling an entry off keeps the history dropdown open'

    Invoke-DropdownItemClick $dropdown 0 $false
    Wait-Until { [TestDesktop]::Message($folder, 0x0157).ToInt32() -eq 0 } 'Plain clicking a history entry closes the dropdown' | Out-Null
    Wait-Until { [TestDesktop]::ControlText($folder) -eq $first } 'Plain clicking replaces the folder field with the chosen entry' | Out-Null

    $null = Open-HistoryDropdown
    Invoke-AppKeys $app '{DOWN} ' -Window $dialog
    Wait-Until { [TestDesktop]::ControlText($folder) -eq "$first|$second" } 'Space appends the highlighted history entry' | Out-Null
    Assert-Equal ([TestDesktop]::Message($folder, 0x0157).ToInt32()) 1 'Space keeps the history dropdown open'

    Invoke-AppKeys $app '{DOWN}' -Window $dialog
    Assert-Equal ([TestDesktop]::ControlText($folder)) "$first|$second" 'Arrow navigation preserves the multi-folder selection'

    Invoke-AppKeys $app '^{ENTER}' -Window $dialog
    Wait-Until { [TestDesktop]::ControlText($folder) -eq "$first|$second|$third" } 'Ctrl+Enter appends the highlighted history entry' | Out-Null
    Assert-Equal ([TestDesktop]::Message($folder, 0x0157).ToInt32()) 1 'Ctrl+Enter keeps the history dropdown open'

    Invoke-AppKeys $app '{UP} ' -Window $dialog
    Wait-Until { [TestDesktop]::ControlText($folder) -eq "$first|$third" } 'Space removes an already selected history entry' | Out-Null
    Assert-Equal ([TestDesktop]::Message($folder, 0x0157).ToInt32()) 1 'Toggling off with Space keeps the history dropdown open'

    Invoke-AppKeys $app '{ENTER}' -Window $dialog
    Wait-Until { [TestDesktop]::Message($folder, 0x0157).ToInt32() -eq 0 } 'Enter closes the dropdown' | Out-Null
    Assert-Equal ([TestDesktop]::ControlText($folder)) "$first|$third" 'Enter keeps the toggled selection'
    Assert-True ([TestDesktop]::IsWindow($dialog)) 'Enter does not submit the dialog while closing the dropdown'

    $null = Open-HistoryDropdown
    Invoke-AppKeys $app '{DOWN} ' -Window $dialog
    Wait-Until { [TestDesktop]::ControlText($folder) -eq $third } 'Space toggles the first entry off after reopening the dropdown' | Out-Null
    Invoke-AppKeys $app '{ESC}' -Window $dialog
    Wait-Until { [TestDesktop]::Message($folder, 0x0157).ToInt32() -eq 0 } 'Escape closes the dropdown' | Out-Null
    Wait-Until { [TestDesktop]::ControlText($folder) -eq "$first|$third" } 'Escape reverts to the pre-dropdown selection' | Out-Null
    Assert-True ([TestDesktop]::IsWindow($dialog)) 'Escape does not close the dialog while closing the dropdown'

    Assert-Equal ([TestDesktop]::Message((Get-DialogControl $dialog 'IDC_RADIO_TARGET_FOLDER'), 0x00F0).ToInt32()) 1 `
        'Multi-selecting folder history keeps the folder target radio active'
    Assert-True ([TestDesktop]::IsWindowEnabled([TestDesktop]::GetDlgItem($dialog, 1))) `
        'OK remains enabled for a valid multi-folder selection'

    Close-AppDialog $dialog
}

function Test-FolderPastePaths {
    param($Context, $Case)
    Preserve-TestClipboard
    $root = New-TestTree
    $first = Join-Path $root 'alpha'
    $second = Join-Path $root 'beta'
    $third = Join-Path $root 'dupes'
    $file = Join-Path $root 'alpha\selected-a.bin'
    $runner = New-TestRunner @{ DriveSelect = @{ SelectDrivesRadio = 2; SelectDrivesFolder = $first } }
    $app = Start-TestApp -Runner $runner
    $dialog = Wait-Until { Get-AppDialog $app 'IDC_BROWSE_FOLDER' } 'The local target picker opens'
    $folder = Get-DialogControl $dialog 'IDC_BROWSE_FOLDER'
    $edit = @([TestDesktop]::Children($folder) | Where-Object { [TestDesktop]::Class($_) -eq 'Edit' })[0]
    Assert-True ($edit -ne [IntPtr]::Zero) 'The folder selector exposes its editable text control'
    $assertPaste = {
        param([string] $Expected, [string] $Because, [string] $Initial = $first, [int] $Start = 0, [int] $End = -1)
        # Retry briefly if a clipboard listener holds the clipboard right after SetText/SetFileDropList
        for ($attempt = 0; $attempt -lt 5; ++$attempt) {
            [TestDesktop]::SetText($folder, $Initial)
            [void][TestDesktop]::Message($edit, 0x00B1, $Start, $End)
            [void][TestDesktop]::Message($edit, 0x0302)
            if ([TestDesktop]::ControlText($folder) -eq $Expected) { break }
            Start-Sleep -Milliseconds 25
        }
        Assert-Equal ([TestDesktop]::ControlText($folder)) $Expected $Because
    }

    [System.Windows.Forms.Clipboard]::SetText("  `"$first`"`r`n`r`n `"$second`"  ")
    & $assertPaste "$first|$second" 'Multi-line quoted paths paste as pipe-separated targets'

    [System.Windows.Forms.Clipboard]::SetText(" `"$third`" ")
    $end = "$first|".Length
    & $assertPaste "$first|$third" 'A single quoted path unquotes and inserts at the caret' "$first|" $end $end

    [System.Windows.Forms.Clipboard]::SetText($second)
    & $assertPaste $second 'Plain single-line paths keep default edit paste behavior'

    $drop = [System.Collections.Specialized.StringCollection]::new()
    $drop.AddRange([string[]]@($first, $file, $second))
    [System.Windows.Forms.Clipboard]::SetFileDropList($drop)
    & $assertPaste "$first|$second" 'Clipboard file drops paste only directories separated by pipes'

    Assert-True ([TestDesktop]::IsWindowEnabled([TestDesktop]::GetDlgItem($dialog, 1))) `
        'OK is enabled after pasting valid folder targets'
    Close-AppDialog $dialog
}

function Test-CloudSelectionDialog {
    param($Context, $Case)
    $root = New-TestTree
    $savedRect = [byte[]](@(100, 100, 433, 331) | ForEach-Object { [BitConverter]::GetBytes([int]$_) })
    $app = Start-TestApp @($root) -Settings @{
        Options = @{ DarkMode = $Case.Dark; FontSizePercent = $Case.Font }
        DriveSelect = @{
            CloudConnectionsRect = [Convert]::ToHexString($savedRect)
            SelectDrivesRadio = 2; SelectDrivesFolder = $root
        }
    }
    $dialog = Open-AppDialog $app 'ID_FILE_SELECT' 'IDC_TARGET_DRIVES_LIST'
    $bounds = [TestDesktop]::Rectangle($dialog)
    [TestDesktop]::Position($dialog, $bounds[0], $bounds[1],
        $bounds[2] - $bounds[0] + 80, $bounds[3] - $bounds[1] + 30)
    $localSize = [TestDesktop]::ClientSize($dialog)
    Close-AppDialog $dialog 1
    Wait-AppIdle $app

    $picker = Open-AppDialog $app 'ID_FILE_SELECT_CLOUD' 'IDC_REMOTE_RECENT'
    $bounds = [TestDesktop]::Rectangle($picker)
    [TestDesktop]::Position($picker, $bounds[0], $bounds[1],
        $bounds[2] - $bounds[0] + 80, $bounds[3] - $bounds[1] + 30)
    $pickerSize = [TestDesktop]::ClientSize($picker)
    $dialog = Open-CloudConnection $app $picker
    Assert-True (-not [TestDesktop]::IsWindowEnabled($picker)) 'The editor owns input until OK or Cancel'
    $heights = @{}
    foreach ($provider in 'S3', 'Azure Blob', 'WebDAV') {
        Select-CloudProvider $dialog $provider
        Assert-True (-not [TestDesktop]::IsWindowEnabled([TestDesktop]::GetDlgItem($dialog, 1))) `
            'Incomplete settings cannot be saved'
        [TestDesktop]::SetText((Get-DialogControl $dialog 'IDC_REMOTE_ENDPOINT'), "https://$provider.example.invalid/")
        $heights[$provider] = [TestDesktop]::ClientSize($dialog)[1]
    }
    Assert-True ($heights.WebDAV -lt $heights.S3) 'The WebDAV form does not inherit the S3 form height'
    Select-CloudProvider $dialog 'S3'
    $field = Get-DialogControl $dialog 'IDC_REMOTE_ENDPOINT'
    Assert-Equal ([TestDesktop]::ControlText($field)) 'https://S3.example.invalid/' `
        'Each provider preserves unfinished input'
    $remember = Get-DialogControl $dialog 'IDC_REMOTE_REMEMBER'
    $page = @([TestDesktop]::Children($dialog) | Where-Object {
        [TestDesktop]::Class($_) -eq '#32770' -and [TestDesktop]::IsChild($_, $remember)
    })[0]
    $confirm = [TestDesktop]::Rectangle([TestDesktop]::GetDlgItem($dialog, 1))
    Assert-True ([TestDesktop]::Rectangle($page)[3] -lt $confirm[1]) 'The form fits above OK at the current text size'
    Assert-True ($confirm[3] -le [System.Windows.Forms.Screen]::FromHandle($dialog).WorkingArea.Bottom) `
        'OK stays within the work area'
    $height = [TestDesktop]::ClientSize($dialog)[1]
    $rememberTop = [TestDesktop]::Rectangle($remember)[1]
    Set-DialogCheck $dialog 'IDC_S3_TOKEN_TOGGLE' $true
    # A dialog already as tall as the screen keeps its height and scrolls the longer form instead
    $bounds = [TestDesktop]::Rectangle($dialog)
    $capped = $bounds[3] - $bounds[1] -ge [System.Windows.Forms.Screen]::FromHandle($dialog).WorkingArea.Height
    Assert-True ([TestDesktop]::ClientSize($dialog)[1] -gt $height -or
        ($capped -and [TestDesktop]::Rectangle($remember)[1] -gt $rememberTop)) `
            'Optional session-token input expands the form'
    Assert-True ([TestDesktop]::Rectangle([TestDesktop]::GetDlgItem($dialog, 1))[3] -le
        [System.Windows.Forms.Screen]::FromHandle($dialog).WorkingArea.Bottom) `
            'The expanded form keeps OK within the work area'
    [void](Get-DialogControl $dialog 'IDC_S3_TOKEN')
    $bounds = [TestDesktop]::Rectangle($dialog)
    $width = [TestDesktop]::ClientSize($field)[0]
    $editorWidth = [TestDesktop]::ClientSize($dialog)[0]
    [TestDesktop]::Position($dialog, $bounds[0], $bounds[1],
        $bounds[2] - $bounds[0] + 160, $bounds[3] - $bounds[1] + 60)
    # A small screen limits how much wider the editor can get
    $grown = [TestDesktop]::ClientSize($dialog)[0] - $editorWidth
    Assert-True ($grown -gt 0) 'The editor can be widened'
    Assert-Equal ([TestDesktop]::ClientSize($field)[0]) ($width + $grown) 'Fields grow with the editor'
    $bucket = [TestDesktop]::Rectangle((Get-DialogControl $dialog 'IDC_S3_BUCKET'))
    $region = [TestDesktop]::Rectangle((Get-DialogControl $dialog 'IDC_S3_REGION'))
    Assert-True ($bucket[2] -lt $region[0]) 'Paired fields stay separated when resizing'
    Close-AppDialog $dialog
    Wait-Until { [TestDesktop]::IsWindowEnabled($picker) } 'Cancel returns control to the connection list' | Out-Null
    Assert-Equal ([NativeListViewHelper]::GetItemTexts((Get-DialogControl $picker 'IDC_REMOTE_RECENT')).Count) 0 `
        'Cancel discards the draft without creating a connection'
    Assert-Sequence ([TestDesktop]::ClientSize($picker)) $pickerSize 'Resizing the editor leaves the picker size intact'
    $dialog = Open-CloudConnection $app $picker
    Select-CloudProvider $dialog 'S3'
    Assert-Equal ([TestDesktop]::ControlText((Get-DialogControl $dialog 'IDC_REMOTE_ENDPOINT'))) '' `
        'New Connection clears canceled drafts'
    $values = @{
        IDC_S3_BUCKET = 'preview-bucket'; IDC_S3_REGION = 'us-east-1'; IDC_REMOTE_PREFIX = 'reports/'
        IDC_REMOTE_ENDPOINT = 'https://storage.example.invalid'; IDC_S3_ACCESS = 'preview-user'
        IDC_REMOTE_SECRET = 'preview-secret'
    }
    foreach ($entry in $values.GetEnumerator()) {
        [TestDesktop]::SetText((Get-DialogControl $dialog $entry.Key), $entry.Value)
    }
    Close-AppDialog $dialog 1
    Wait-Until { [TestDesktop]::IsWindowEnabled($picker) } 'OK returns control to the connection list' | Out-Null
    Assert-Sequence ([NativeListViewHelper]::GetItemTexts((Get-DialogControl $picker 'IDC_REMOTE_RECENT'))) `
        @('preview-bucket/reports/') 'OK adds the connection to the picker without starting a scan'
    Assert-True ([TestDesktop]::IsWindowEnabled([TestDesktop]::GetDlgItem($picker, 1))) `
        'The new connection is selected and ready to scan'
    $dialog = Open-CloudConnection $app $picker
    [void][TestDesktop]::PostMessage($dialog, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    Wait-Until { -not [TestDesktop]::IsWindow($dialog) -and [TestDesktop]::IsWindowEnabled($picker) } `
        'The editor close button returns to the connection list' | Out-Null
    Close-AppDialog $picker
    Assert-ScanSnapshot (Save-AppReport $app 'connection-saved') (Get-DiskSnapshot $root) $root

    $dialog = Open-AppDialog $app 'ID_FILE_SELECT' 'IDC_TARGET_DRIVES_LIST'
    Assert-Sequence ([TestDesktop]::ClientSize($dialog)) $localSize 'The local picker retains its own window size'
    Assert-Equal ([TestDesktop]::ControlText((Get-DialogControl $dialog 'IDC_BROWSE_FOLDER'))) $root `
        'Cloud editing leaves local selection intact'
    Close-AppDialog $dialog
    $dialog = Open-AppDialog $app 'ID_FILE_SELECT_CLOUD' 'IDC_REMOTE_RECENT'
    Assert-Sequence ([TestDesktop]::ClientSize($dialog)) $pickerSize 'The recent picker retains its own window size'
    $recent = Get-DialogControl $dialog 'IDC_REMOTE_RECENT'
    Select-CloudRecent $dialog 0
    [void][NativeListViewHelper]::FocusWindow($recent)
    Invoke-AppKeys $app '{DELETE}' $dialog
    Wait-Until { [NativeListViewHelper]::GetItemTexts($recent).Count -eq 0 } 'Delete removes the last connection' |
        Out-Null
    foreach ($id in 1, (Get-ResourceId 'IDC_REMOTE_EDIT'), (Get-ResourceId 'IDC_REMOTE_REMOVE')) {
        $button = [TestDesktop]::GetDlgItem($dialog, $id)
        Assert-True ([TestDesktop]::IsWindow($button) -and -not [TestDesktop]::IsWindowEnabled($button)) `
            'The empty picker disables actions that require a connection'
    }
    [void][TestDesktop]::PostMessage($dialog, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    Wait-Until { -not [TestDesktop]::IsWindow($dialog) } `
        'The window close button cancels the entire selection' | Out-Null
}

function Test-CloudFormScrolling {
    param($Context, $Case)
    $app = Start-TestApp @((New-TestTree)) -Settings @{
        Options = @{ FontSizePercent = $Case.Font; DarkMode = $Case.Dark }
    }
    $picker = Open-AppDialog $app 'ID_FILE_SELECT_CLOUD' 'IDC_REMOTE_RECENT'
    $dialog = Open-CloudConnection $app $picker
    Select-CloudProvider $dialog 'S3'
    Set-DialogCheck $dialog 'IDC_S3_TOKEN_TOGGLE' $true
    $first = Get-DialogControl $dialog 'IDC_S3_BUCKET'
    $last = Get-DialogControl $dialog 'IDC_REMOTE_REMEMBER'
    $page = @([TestDesktop]::Children($dialog) | Where-Object {
        [TestDesktop]::Class($_) -eq '#32770' -and [TestDesktop]::IsChild($_, $last)
    })[0]

    # Constrain the page so scrolling is exercised even on a large desktop.
    $bounds = [TestDesktop]::Rectangle($page)
    $width = $bounds[2] - $bounds[0]
    $height = $bounds[3] - $bounds[1]
    [TestDesktop]::Resize($page, $width, [int]($height / 2))
    [void][TestDesktop]::Message($page, 0x0115, 6)
    $top = [TestDesktop]::Rectangle($first)[1]
    [void][TestDesktop]::Message($page, 0x020A, (-120 -shl 16))
    $wheelTop = [TestDesktop]::Rectangle($first)[1]
    Assert-True ($wheelTop -lt $top) "Wheel input scrolls an overflowing form"
    [void][TestDesktop]::Message($page, 0x0115, 6)
    for ($i = 0; $i -lt 120; ++$i) { [void][TestDesktop]::Message($page, 0x020A, (-1 -shl 16)) }
    Assert-Equal ([TestDesktop]::Rectangle($first)[1]) $wheelTop `
        "The form preserves movement when a wheel tick arrives in small deltas"
    [void][TestDesktop]::Message($page, 0x020A, (120 -shl 16))
    Assert-Equal ([TestDesktop]::Rectangle($first)[1]) $top "Wheel input scrolls back to the top"
    [void][TestDesktop]::Message($page, 0x0115, 3)
    Assert-True ([TestDesktop]::Rectangle($first)[1] -lt $top) "The scrollbar pages down"
    [void][TestDesktop]::Message($page, 0x0115, 2)
    Assert-Equal ([TestDesktop]::Rectangle($first)[1]) $top "The scrollbar pages back up"
    [void][TestDesktop]::Message($page, 0x0115, 7)
    Assert-True ([TestDesktop]::Rectangle($last)[3] -le [TestDesktop]::ClientRectangle($page)[3]) `
        "The scrollbar reveals the complete last row"
    foreach ($symbol in 'IDC_S3_BUCKET', 'IDC_REMOTE_SECRET', 'IDC_REMOTE_REMEMBER') {
        $control = Get-DialogControl $dialog $symbol
        Assert-Equal ([NativeListViewHelper]::FocusWindow($control)) $control "The form focuses $symbol"
        $bounds = [TestDesktop]::Rectangle($control)
        $viewport = [TestDesktop]::ClientRectangle($page)
        Assert-True ($bounds[1] -ge $viewport[1] -and $bounds[3] -le $viewport[3]) `
            "The form keeps the focused $symbol fully visible"
    }
    Close-AppDialog $dialog
    Close-AppDialog $picker
}

function Test-CloudSelectionKeyboard {
    param($Context, $Case)
    $app = Start-TestApp @((New-TestTree))
    $picker = Open-AppDialog $app 'ID_FILE_SELECT_CLOUD' 'IDC_REMOTE_RECENT'
    $dialog = Open-CloudConnection $app $picker
    $provider = Get-DialogControl $dialog 'IDC_REMOTE_PROVIDER'
    [TestDesktop]::Activate($dialog)
    [void][NativeListViewHelper]::FocusWindow($provider)
    Invoke-AppKeys $app '{TAB}' -Window $dialog
    Assert-Equal ([TestDesktop]::Focus($dialog)) (Get-DialogControl $dialog 'IDC_S3_BUCKET') `
        'Tab enters the active provider form'
    [void][NativeListViewHelper]::FocusWindow($provider)
    Invoke-AppKeys $app '{DOWN}' -Window $dialog
    Assert-Equal ([TestDesktop]::Message($provider, 0x0147).ToInt32()) 1 'Arrow keys select another provider'
    Invoke-AppKeys $app '{TAB}' -Window $dialog
    Assert-Equal ([TestDesktop]::Focus($dialog)) (Get-DialogControl $dialog 'IDC_REMOTE_ACCOUNT') `
        'Hidden provider fields are skipped in keyboard navigation'
    Invoke-AppKeys $app '{ESC}' -Window $dialog
    Wait-Until { -not [TestDesktop]::IsWindow($dialog) -and [TestDesktop]::IsWindowEnabled($picker) } `
        'Escape closes the editor and restores the connection list' | Out-Null
    Invoke-AppKeys $app '{ESC}' -Window $picker
    Wait-Until { -not [TestDesktop]::IsWindow($picker) } 'Escape closes the connection list' | Out-Null
}

Register-Scenario interaction.target-history Interaction `
    'The local picker restores the last folder and its scan options' `
    Test-LocalTargetHistory -Tags Persistence -Requires Windows,Desktop
Register-Scenario interaction.folder-history-multiselect Interaction `
    'Ctrl-clicking and keyboard navigation toggle multiple entries from the folder history dropdown' `
    Test-FolderHistoryMultiSelect -Requires Windows,Desktop
Register-Scenario interaction.folder-paste-paths Interaction `
    'Pasting multi-line text or folder drops into the folder selector normalizes pipe-separated targets' `
    Test-FolderPastePaths -Requires Windows,Desktop
Register-Scenario interaction.cloud-selection.100 Interaction `
    'Local and cloud pickers preserve separate choices and sizes' `
    Test-CloudSelectionDialog -Requires Windows,Desktop -Data @{ Dark = 0; Font = 100 }
Register-Scenario interaction.cloud-scroll.200 Interaction 'Large cloud forms scroll and keep keyboard focus visible' `
    Test-CloudFormScrolling -Requires Windows,Desktop -Data @{ Dark = 1; Font = 200 }

Register-Scenario interaction.cloud-keyboard Interaction `
    'Cloud connection editing supports keyboard traversal and cancellation' `
    Test-CloudSelectionKeyboard -Requires Windows,Desktop

Register-Scenario interaction.explorer-multiselect Interaction `
    'An Explorer verb on several folders opens one window scanning all of them' `
    Test-ExplorerMultiSelect -Tags Persistence,Integration -Requires Windows,Desktop
