function Get-ValidationDialog {
    param([object] $App, [IntPtr] $Origin)
    return Wait-Until {
        @([TestDesktop]::Windows($App.Process.Id) | Where-Object {
            $_ -ne $Origin -and [TestDesktop]::Class($_) -eq '#32770' -and [TestDesktop]::IsWindowVisible($_)
        } | Select-Object -First 1)
    } 'Invalid input produces an owned validation dialog' -Seconds 10
}

function Test-SettingsRoundTrip {
    param($Context, $Case)
    $root = New-TestTree
    $threadLimit = [Math]::Max(16, [Environment]::ProcessorCount)
    $app = Start-TestApp @($root) -Settings @{
        TreeMapView = @{ TreeMapHeightFactor = 38 }
        Options = @{ ConfigPage = 3; ScanningThreads = $threadLimit; FileHashAlgorithm = 0 }
    }
    $settings = Open-AppDialog $app 'ID_CONFIGURE'
    $height = Get-DialogControl $settings 'IDC_HEIGHT'
    $pages = @([TestDesktop]::Children($settings) | Where-Object { [TestDesktop]::Class($_) -eq '#32770' })
    Assert-Equal $pages.Count 1 'Restoring Graphs initializes only that page'
    $label = Get-DialogControl $settings 'IDC_STATICHEIGHT'
    Assert-Equal ([TestDesktop]::Text($label)) '38' 'The height label matches the active treemap factor'
    [void] [TestDesktop]::Message($height, 0x0405, 1, 159)
    [void] [NativeListViewHelper]::FocusWindow($height)
    Invoke-AppKeys $app '{RIGHT}' -Window $settings
    Wait-Until { [TestDesktop]::Text($label) -eq '160' } 'The slider label follows its actual value' | Out-Null
    Select-SettingsPage $settings 'Filtering'
    $filter = "first`r`n`r`nthird"
    [TestDesktop]::SetText((Get-DialogControl $settings 'IDC_FILTERING_EXCLUDE_FILES'), $filter)
    Select-SettingsPage $settings 'Advanced'
    $threads = Get-DialogControl $settings 'IDC_COMBO_THREADS'
    $hash = Get-DialogControl $settings 'IDC_HASH_ALGORITHM'
    Assert-Equal ([TestDesktop]::Message($threads, 0x0146).ToInt32()) $threadLimit `
        'All scanning thread choices are populated'
    Assert-Equal ([TestDesktop]::Message($hash, 0x0146).ToInt32()) 6 'All hash algorithms are populated'
    Assert-Equal ([TestDesktop]::ControlText($threads)) "$threadLimit" `
        'The upper thread limit loads its matching choice'
    Assert-Equal ([TestDesktop]::ControlText($hash)) 'MD5' 'The persisted hash index loads its matching algorithm'
    [void][TestDesktop]::Message($hash, 0x014E, 5)
    [void][NativeListViewHelper]::FocusWindow($threads)
    Invoke-AppKeys $app '{HOME}' -Window $settings
    Close-AppDialog $settings 1
    Stop-TestApp $app
    $app = Start-TestApp @($root) -Runner $app.Runner
    $settings = Open-AppDialog $app 'ID_CONFIGURE'
    [void](Get-DialogControl $settings 'IDC_COMBO_THREADS')
    $pages = @([TestDesktop]::Children($settings) | Where-Object { [TestDesktop]::Class($_) -eq '#32770' })
    Assert-Equal $pages.Count 1 'Reopening on Advanced leaves other pages uninitialized'
    Select-SettingsPage $settings 'Graphs'
    Assert-Equal ([TestDesktop]::Text((Get-DialogControl $settings 'IDC_STATICHEIGHT'))) '160' `
        'Height values above 100 survive a fresh process with matching display values'
    Assert-Equal ([TestDesktop]::Message((Get-DialogControl $settings 'IDC_HEIGHT'), 0x0400).ToInt32()) 160 `
        'The loaded slider position matches the applied height factor'
    Select-SettingsPage $settings 'Filtering'
    Assert-Equal ([TestDesktop]::ControlText((Get-DialogControl $settings 'IDC_FILTERING_EXCLUDE_FILES'))) $filter `
        'Saving and restarting preserves blank lines in filter text'
    Select-SettingsPage $settings 'Advanced'
    Assert-Equal ([TestDesktop]::ControlText((Get-DialogControl $settings 'IDC_COMBO_THREADS'))) '1' `
        'The first scanning thread choice persists as one thread'
    Assert-Equal ([TestDesktop]::ControlText((Get-DialogControl $settings 'IDC_HASH_ALGORITHM'))) 'xxHash' `
        'The final hash algorithm survives a fresh process'

    # Cycle from the last page and close with an unapplied edit.
    [void][NativeListViewHelper]::FocusWindow((Get-DialogControl $settings 'IDC_COMBO_THREADS'))
    Invoke-AppKeys $app '^{TAB}' -Window $settings
    $suffixes = Get-DialogControl $settings 'IDC_SIZE_SUFFIXES'
    Assert-Equal ([TestDesktop]::Focus($settings)) $suffixes 'Cycling into General focuses its first control'
    $original = [TestDesktop]::Message($suffixes, 0x00F0)
    [void][TestDesktop]::Message($suffixes, 0x00F5)
    [void][TestDesktop]::PostMessage($settings, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    Wait-Until { -not [TestDesktop]::IsWindow($settings) } 'The title bar closes Settings' | Out-Null
    $settings = Open-AppDialog $app 'ID_CONFIGURE'
    $suffixes = Get-DialogControl $settings 'IDC_SIZE_SUFFIXES'
    Assert-Equal ([TestDesktop]::Message($suffixes, 0x00F0)) $original `
        'Closing from the title bar remembers the page and discards its draft'
    Close-AppDialog $settings
}

function Test-SettingsTransaction {
    param($Context, $Case)
    $root = $Context.Fixture
    $first = New-TestFile (Join-Path $root 'timestamp-first.txt') 103
    $second = New-TestFile (Join-Path $root 'timestamp-second.txt') 107
    [IO.File]::SetLastWriteTimeUtc($second, [IO.File]::GetLastWriteTimeUtc($first).AddSeconds(25))
    $app = Start-TestApp @($root) -Settings @{ Options = @{ ShowTimeSeconds = 0 } }
    $list = Get-AppList $app -AllFiles
    $indexOne = Find-AppRow $list 'timestamp-first.txt'
    $indexTwo = Find-AppRow $list 'timestamp-second.txt'
    $times = [NativeListViewHelper]::GetItemTexts($list, 8)
    Assert-Equal $times[$indexOne] $times[$indexTwo] 'The initial timestamp format omits seconds'
    $unscanned = New-TestFile (Join-Path $root 'must-not-be-rescanned.txt') 109
    $settings = Open-AppDialog $app 'ID_CONFIGURE'
    Select-SettingsPage $settings 'General'
    $apply = [TestDesktop]::GetDlgItem($settings, 0x3021)
    Assert-True (-not [TestDesktop]::IsWindowEnabled($apply)) 'Opening Settings leaves Apply disabled'
    Set-DialogCheck $settings 'IDC_SHOW_TIME_SECONDS' $true
    Assert-True ([TestDesktop]::IsWindowEnabled($apply)) 'Editing a page enables Apply'
    Select-SettingsPage $settings 'Advanced'
    [TestDesktop]::SetText((Get-DialogControl $settings 'IDC_LARGEST_FILE_COUNT'), '10001')
    [void] [TestDesktop]::PostMessage([TestDesktop]::GetDlgItem($settings, 1), 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero)
    $errorDialog = Get-ValidationDialog $app $settings
    $unchanged = [NativeListViewHelper]::GetItemTexts($list, 8)
    Assert-Equal $unchanged[$indexOne] $times[$indexOne] `
        'Validation on another page does not partially apply display changes'
    Assert-True ([IO.File]::ReadAllText($app.Runner.Ini) -match '(?m)^ShowTimeSeconds=0\r?$') `
        'Failed settings validation leaves portable settings unchanged'
    Close-AppDialog $errorDialog -ButtonName 'OK'
    [TestDesktop]::SetText((Get-DialogControl $settings 'IDC_LARGEST_FILE_COUNT'), '50')
    [void][TestDesktop]::PostMessage($apply, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero)
    Wait-Until { [TestDesktop]::IsWindow($apply) -and -not [TestDesktop]::IsWindowEnabled($apply) } `
        'Apply commits all valid pages and stays disabled until the next edit' | Out-Null
    Close-AppDialog $settings
    Wait-AppIdle $app
    $withSeconds = [NativeListViewHelper]::GetItemTexts($list, 8)
    Assert-True ($withSeconds[$indexOne] -ne $withSeconds[$indexTwo]) `
        'A valid transaction updates the existing timestamp rows'
    Assert-Equal (Find-AppRow $list 'must-not-be-rescanned.txt' -Optional) `
        -1 'A display-only change does not rescan the filesystem'
    Assert-True ([IO.File]::ReadAllText($app.Runner.Ini) -match '(?m)^ShowTimeSeconds=1\r?$') `
        'A valid transaction persists its display choice'
    Stop-TestApp $app
    $again = Start-TestApp @($root) -Runner $app.Runner
    $dialog = Open-AppDialog $again 'ID_CONFIGURE'
    Select-SettingsPage $dialog 'General'
    Assert-Equal ([TestDesktop]::Message((Get-DialogControl $dialog 'IDC_SHOW_TIME_SECONDS'), 0x00F0).ToInt32()) 1 `
        'The choice survives a normal app shutdown and relaunch'
    Close-AppDialog $dialog
}

function Test-LocalTimestamps {
    param($Context, $Case)
    # Standard and daylight saving time give the same local time different UTC offsets.
    $dates = @(1, 7 | ForEach-Object { [datetime]::new(2024, $_, 15, 12, 34, 0, [DateTimeKind]::Local) })
    if ([TimeZoneInfo]::Local.GetUtcOffset($dates[0]) -eq [TimeZoneInfo]::Local.GetUtcOffset($dates[1])) {
        Skip-Scenario 'The local time zone does not change UTC offset between January and July.'
    }
    foreach ($date in $dates) {
        $path = New-TestFile (Join-Path $Context.Fixture "month-$($date.Month).txt") 101
        [IO.File]::SetLastWriteTime($path, $date)
    }
    $app = Start-TestApp @($Context.Fixture) -Hidden
    $list = Get-AppListWithRow $app 'month-1.txt' 'The hidden list exposes the timestamped files'
    $names = [NativeListViewHelper]::GetItemTexts($list)
    $times = [NativeListViewHelper]::GetItemTexts($list, 8)
    foreach ($date in $dates) {
        $shown = $times[(Find-AppRow $list "month-$($date.Month).txt" -Texts $names)]
        Assert-True ($shown -match '\b12\D+34\b') `
            "A file from month $($date.Month) keeps its local time (observed '$shown')"
    }
}

function Test-SettingsReparseRefresh {
    param($Context, $Case)
    $other = Join-Path $Context.Root 'other'
    $outside = Join-Path $Context.Root 'outside'
    New-TestFile (Join-Path $other 'excluded.txt') 47 | Out-Null
    New-TestFile (Join-Path $outside 'linked.bin') 53 | Out-Null
    New-TestJunction (Join-Path $Context.Fixture 'junction') $outside
    $app = Start-TestApp @($Context.Fixture, $other) -Settings @{ Options = @{ ExcludeJunctions = 1 } }

    # A change on Advanced alone must reach the top-level junction under a synthetic root.
    $settings = Open-AppDialog $app 'ID_CONFIGURE'
    Select-SettingsPage $settings 'Advanced'
    Set-DialogCheck $settings 'IDC_EXCLUDE_JUNCTIONS' $false
    Close-AppDialog $settings 1
    Wait-AppIdle $app
    $rows = Save-AppReport $app 'followed'
    Assert-Equal @(Get-ReportFiles $rows).Count 2 'Both roots include their selected files'

    $settings = Open-AppDialog $app 'ID_CONFIGURE'
    Select-SettingsPage $settings 'Filtering'
    [TestDesktop]::SetText((Get-DialogControl $settings 'IDC_FILTERING_EXCLUDE_FILES'), 'excluded.txt')
    Select-SettingsPage $settings 'Advanced'
    Set-DialogCheck $settings 'IDC_EXCLUDE_JUNCTIONS' $true
    Close-AppDialog $settings 1
    Wait-AppIdle $app
    $rows = Save-AppReport $app 'excluded'
    Assert-Equal @(Get-ReportFiles $rows).Count 0 'Both filtering and junction changes apply across the roots'
}

function Test-ScaledDialogLayout {
    param($Context, $Case)
    function Assert-DialogButtonVisible([IntPtr] $Dialog, [int] $Id, [string] $Name) {
        $client = [TestDesktop]::ClientRectangle($Dialog)
        $work = [System.Windows.Forms.Screen]::FromHandle($Dialog).WorkingArea
        $button = [TestDesktop]::GetDlgItem($Dialog, $Id)
        $rect = [TestDesktop]::Rectangle($button)
        Assert-True ([TestDesktop]::IsWindowVisible($button) -and
            $rect[0] -ge [Math]::Max($client[0], $work.Left) -and $rect[2] -le [Math]::Min($client[2], $work.Right) -and
            $rect[1] -ge [Math]::Max($client[1], $work.Top) -and $rect[3] -le [Math]::Min($client[3], $work.Bottom)) `
            "$Name keeps its action inside both the dialog and the working area"
    }
    $app = Start-TestApp @((New-TestTree)) -Settings @{ Options = @{ FontSizePercent = 200; DarkMode = 1 } }
    $search = Open-AppDialog $app 'ID_SEARCH' 'IDC_SEARCH_TERM'
    Assert-DialogButtonVisible $search 2 'Search'
    $client = [TestDesktop]::ClientRectangle($search)
    foreach ($control in [TestDesktop]::Children($search)) {
        if (-not [TestDesktop]::IsWindowVisible($control) -or
            [TestDesktop]::Class($control) -notin 'Edit', 'Button', 'ComboBox') { continue }
        $bounds = [TestDesktop]::Rectangle($control)
        Assert-True ($bounds[0] -ge $client[0] -and $bounds[2] -le $client[2] -and
            $bounds[1] -ge $client[1] -and $bounds[3] -le $client[3]) `
            'Scaled search inputs remain inside the client area'
    }
    $leftOption = [TestDesktop]::Rectangle((Get-DialogControl $search 'IDC_SEARCH_REGEX'))
    $rightOption = [TestDesktop]::Rectangle((Get-DialogControl $search 'IDC_SEARCH_FILES'))
    Assert-True ($leftOption[2] -lt $rightOption[0]) 'Search option columns remain separated'
    Close-AppDialog $search

    $about = Open-AppDialog $app 'ID_APP_ABOUT'
    Assert-DialogButtonVisible $about 1 'About'
    Close-AppDialog $about 1
    if ((Get-AppCommandState $app 'ID_TOOLS_RECOVERY').Enabled) {
        $recovery = Open-AppDialog $app 'ID_TOOLS_RECOVERY'
        Assert-DialogButtonVisible $recovery 2 'Recover Deleted Files'
        Close-AppDialog $recovery
    }

    $settings = Open-AppDialog $app 'ID_CONFIGURE'
    Assert-DialogButtonVisible $settings 1 'Settings'
    Select-SettingsPage $settings 'Advanced'
    [TestDesktop]::SetText((Get-DialogControl $settings 'IDC_LARGEST_FILE_COUNT'), '')
    [void][TestDesktop]::PostMessage([TestDesktop]::GetDlgItem($settings, 1), 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero)
    $warning = Get-ValidationDialog $app $settings
    $client = [TestDesktop]::ClientRectangle($warning)
    $button = [TestDesktop]::Rectangle((Get-DialogControl $warning 'IDC_MESSAGE_BUTTONRIGHT'))
    $message = [TestDesktop]::Rectangle((Get-DialogControl $warning 'IDC_MESSAGE_TEXT'))
    Assert-True ($button[0] -ge $client[0] -and $button[2] -le $client[2] -and
        $button[1] -ge $client[1] -and $button[3] -le $client[3]) `
        'A scaled validation warning keeps OK fully inside the window'
    Assert-True ($message[3] -lt $button[1]) 'The warning text remains above OK'
    $workArea = [System.Windows.Forms.Screen]::FromHandle($warning).WorkingArea
    Assert-True ($button[2] -le $workArea.Right -and $button[3] -le $workArea.Bottom) `
        'A scaled validation warning keeps OK within the work area'
    Close-AppDialog $warning -ButtonName 'OK'
    Close-AppDialog $settings
}

Register-Scenario interaction.settings-roundtrip Interaction `
    'Height factors and blank lines survive settings persistence' `
    Test-SettingsRoundTrip -Tags Persistence -Requires Windows,Desktop
Register-Scenario interaction.settings-transaction Interaction `
    'Cross-page validation applies display settings atomically and persists them' `
    Test-SettingsTransaction -Tags Persistence -Requires Windows,Desktop

Register-Scenario interaction.local-timestamps Interaction `
    'File dates use the daylight saving time of their own season' `
    Test-LocalTimestamps -Requires Windows,NativeLists

Register-Scenario interaction.settings-reparse Interaction `
    'Reparse preferences and filters refresh all selected roots' `
    Test-SettingsReparseRefresh -Requires Windows,Desktop,Ntfs

Register-Scenario interaction.scaled-dialogs Interaction `
    'Scaled search and validation dialogs preserve control bounds and spacing' `
    Test-ScaledDialogLayout -Requires Windows,Desktop
