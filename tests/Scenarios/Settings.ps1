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

function New-CategoryFixture {
    param([string] $Root)
    foreach ($file in @(
        @{ Name = 'photo.jpg'; Size = 4096 }, @{ Name = 'scan.PNG'; Size = 2048 }, @{ Name = 'clip.mp4'; Size = 8192 },
        @{ Name = 'notes.docx'; Size = 1024 }, @{ Name = 'report.pdf'; Size = 512 }, @{ Name = 'tool.exe'; Size = 256 },
        @{ Name = 'mystery.zzq'; Size = 128 }, @{ Name = 'README'; Size = 64 })) {
        New-TestFile (Join-Path $Root $file.Name) $file.Size | Out-Null
    }
}

function Select-CategoryRow {
    param([IntPtr] $Settings, [int] $Index, [string] $Expected)
    # Select like a click would: set the row, then send the page the selection change notification
    $list = Get-DialogControl $Settings 'IDC_CATEGORY_LIST'
    $id = Get-ResourceId 'IDC_CATEGORY_LIST'
    $page = @([TestDesktop]::Children($Settings) | Where-Object {
        [TestDesktop]::Class($_) -eq '#32770' -and [TestDesktop]::IsWindowVisible($_) -and
        [TestDesktop]::GetDlgItem($_, $id) -ne [IntPtr]::Zero
    } | Select-Object -First 1)
    Assert-True ($page.Count -eq 1) 'The Categories page hosts the category list'
    [void][TestDesktop]::Message($list, 0x0186, $Index)
    [void][TestDesktop]::Message($page[0], 0x0111, (1 -shl 16) -bor $id, $list.ToInt64())
    Assert-Equal ([TestDesktop]::ControlText((Get-DialogControl $Settings 'IDC_CATEGORY_NAME'))) $Expected `
        "Selecting row $Index shows the $Expected category"
}

function Get-ExtensionRows {
    param([object] $App)
    # Expanding or regrouping can change the row count during a read.
    return Wait-Until {
        try { return ,@([NativeListViewHelper]::GetItemTexts($App.ExtensionList)) } catch { return $null }
    } 'The type list can be read' -Seconds 10
}

function Test-CategoryGrouping {
    param($Context, $Case)
    $root = $Context.Fixture
    New-CategoryFixture $root
    $app = Start-TestApp @($root)
    $tree = Get-AppList $app -AllFiles
    Assert-True ('.jpg' -in (Get-ExtensionRows $app)) 'Extensions are listed individually by default'

    # Grouping also controls the graph colors when the type list is hidden.
    Invoke-AppCommand $app 'ID_VIEW_GROUP_TYPES'
    Invoke-AppCommand $app 'ID_VIEW_SHOWFILETYPES'
    Invoke-AppCommand $app 'ID_VIEW_GROUP_CATEGORIES'
    Assert-True (Get-AppCommandState $app 'ID_VIEW_GROUP_CATEGORIES').Checked 'The graph can be grouped on its own'
    Invoke-AppCommand $app 'ID_VIEW_SHOWFILETYPES'
    Assert-True (-not (Get-AppCommandState $app 'ID_VIEW_GROUP_TYPES').Enabled) `
        'Unregistered type grouping is unavailable while categories group every type'
    Wait-Until { 'Images' -in (Get-ExtensionRows $app) } 'The type list shows category rows' | Out-Null
    $rows = Get-ExtensionRows $app
    foreach ($category in 'Images', 'Video', 'Documents', 'Programs', 'Other') {
        Assert-True ($category -in $rows) "The $category category is listed"
    }
    Assert-True ('.jpg' -notin $rows -and '.zzq' -notin $rows) 'Categorized and uncategorized extensions fold into groups'
    $images = [array]::IndexOf($rows, 'Images')
    Assert-Equal ([NativeListViewHelper]::GetItemTexts($app.ExtensionList, 5)[$images]) '2' `
        'Both image files count toward the category total'

    Select-AppRows $app $tree @('README')
    $other = [array]::IndexOf($rows, 'Other')
    Wait-Until {
        [TestDesktop]::Message($app.ExtensionList, 0x102C, $other, 2).ToInt32() -eq 2
    } 'Selecting an extensionless file first selects Other' | Out-Null

    Select-AppRows $app $app.ExtensionList @('Images')
    Assert-True (-not (Get-AppCommandState $app 'ID_FILTER_EXCLUDE_ITEM').Enabled) 'A category cannot be excluded'
    [void][TestDesktop]::Message($app.ExtensionList, 0x0100, 0x27)
    $expanded = Get-ExtensionRows $app
    Assert-Sequence @($expanded[($images + 1)..($images + 2)] | Sort-Object) @('.jpg', '.png') `
        'Images includes both the JPG and the uppercase PNG'
    Select-AppRows $app $app.ExtensionList @('.png')
    Assert-True (Get-AppCommandState $app 'ID_FILTER_EXCLUDE_ITEM').Enabled 'A member extension can be excluded'

    # Right expands a category to list its extensions beneath it, and Left collapses it again
    Select-AppRows $app $app.ExtensionList @('Documents')
    [void][TestDesktop]::PostMessage($app.ExtensionList, 0x0100, [IntPtr]0x27, [IntPtr]::Zero)
    $expanded = Wait-Until {
        $current = Get-ExtensionRows $app
        if ('.docx' -in $current) { return ,$current }
    } 'Expanding a category lists its extensions'
    $index = [array]::IndexOf($expanded, 'Documents')
    Assert-Sequence @($expanded[($index + 1)..($index + 2)] | Sort-Object) @('.docx', '.pdf') `
        'The extensions of an expanded category follow it directly'
    [void][TestDesktop]::PostMessage($app.ExtensionList, 0x0100, [IntPtr]0x25, [IntPtr]::Zero)
    Wait-Until { '.docx' -notin (Get-ExtensionRows $app) } 'Collapsing a category hides its extensions' | Out-Null

    # A category row searches every extension it holds and nothing else
    Select-AppRows $app $app.ExtensionList @('Documents')
    [void][TestDesktop]::PostMessage($app.ExtensionList, 0x0111,
        [IntPtr](Get-ResourceId 'ID_EXTLIST_SEARCH_EXTENSION'), [IntPtr]::Zero)
    $results = Get-AppList $app -TabName 'Search Results'
    $found = Wait-Until {
        $paths = Get-AppListPaths $results
        $names = @($paths | ForEach-Object { [IO.Path]::GetFileName($_) } | Sort-Object)
        if ($names.Count -eq 2) { return ,$names }
    } 'Searching a category lists its files'
    Assert-Sequence $found @('notes.docx', 'report.pdf') 'A category search matches exactly its extensions'

    # Verify persistence across a restart before switching back to the original mode.
    Stop-TestApp $app
    $app = Start-TestApp @($root) -Runner $app.Runner
    Get-AppList $app -AllFiles | Out-Null
    Assert-True ('Images' -in (Get-ExtensionRows $app)) 'The menu setting survives a restart'
    Invoke-AppCommand $app 'ID_VIEW_GROUP_CATEGORIES'
    Assert-True (Get-AppCommandState $app 'ID_VIEW_GROUP_TYPES').Checked 'The previous grouping preference returns'
    Invoke-AppCommand $app 'ID_VIEW_GROUP_TYPES'
    Wait-Until { '.jpg' -in (Get-ExtensionRows $app) } 'Turning grouping off restores extension rows' | Out-Null
    Stop-TestApp $app
    Assert-True ([IO.File]::ReadAllText($app.Runner.Ini) -match '(?m)^GroupByCategory=0\r?$') `
        'Turning grouping off persists on exit'
}

function Get-CategoryWarning {
    param([object] $App, [IntPtr] $Settings)
    [void][TestDesktop]::PostMessage([TestDesktop]::GetDlgItem($Settings, 1), 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero)
    $dialog = Get-ValidationDialog $App $Settings
    $text = [TestDesktop]::Children($dialog) | ForEach-Object { [TestDesktop]::ControlText($_) }
    Close-AppDialog $dialog -ButtonName 'OK'
    return $text -join ' '
}

function Test-CategoryEditor {
    param($Context, $Case)
    $root = $Context.Fixture
    New-CategoryFixture $root
    New-TestFile (Join-Path $root 'accent.É') 128 | Out-Null
    $app = Start-TestApp @($root)
    Get-AppList $app -AllFiles | Out-Null
    $settings = Open-AppDialog $app 'ID_CONFIGURE'
    Select-SettingsPage $settings 'Categories'
    $list = Get-DialogControl $settings 'IDC_CATEGORY_LIST'
    $defaultCount = [TestDesktop]::Message($list, 0x018B).ToInt32()
    Assert-True ($defaultCount -ge 10) 'The editor lists the default categories'
    Assert-True (-not [TestDesktop]::IsWindowEnabled((Get-DialogControl $settings 'IDC_CATEGORY_RESET'))) `
        'Reset is unavailable while the defaults are unchanged'

    # An earlier edit must not redirect the correction to the existing owner in a later row.
    $name = Get-DialogControl $settings 'IDC_CATEGORY_NAME'
    $extensions = Get-DialogControl $settings 'IDC_CATEGORY_EXTENSIONS'
    $original = [TestDesktop]::ControlText($extensions)
    [TestDesktop]::SetText($extensions, 'jpg mp4')
    $message = Get-CategoryWarning $app $settings
    Assert-True ($message -match '\.mp4.*Video') 'The duplicate extension warning names the saved owner'
    Assert-Equal ([TestDesktop]::ControlText($name)) 'Images' 'The edited category stays selected'
    [TestDesktop]::SetText($extensions, $original)
    [TestDesktop]::SetText($name, 'Video')
    Get-CategoryWarning $app $settings | Out-Null
    Assert-Equal ([TestDesktop]::ControlText($extensions)) $original 'A duplicate name keeps the renamed row selected'
    [TestDesktop]::SetText($name, 'Images')

    [void][TestDesktop]::Message((Get-DialogControl $settings 'IDC_CATEGORY_ADD'), 0x00F5)
    Assert-Equal ([TestDesktop]::Message($list, 0x018B).ToInt32()) ($defaultCount + 1) 'Adding creates a category'
    [TestDesktop]::SetText($name, 'Mysteries')
    [TestDesktop]::SetText($extensions, 'zzq, *.JPG')
    Set-DialogCheck $settings 'IDC_CATEGORY_GROUP' $true

    # An extension that another category already holds is rejected before anything is applied
    Get-CategoryWarning $app $settings | Out-Null
    Assert-True ([IO.File]::ReadAllText($app.Runner.Ini) -notmatch 'Mysteries') `
        'A rejected edit leaves the persisted categories untouched'
    [TestDesktop]::SetText($extensions, '*.tar.gz')
    $message = Get-CategoryWarning $app $settings
    Assert-True ($message.Contains('.tar.gz')) 'The editor identifies an unsupported compound extension'

    New-TestFile (Join-Path $root 'added.mp3') 512 | Out-Null
    [TestDesktop]::SetText($extensions, 'zzq é')
    Close-AppDialog $settings 1
    Wait-Until { 'Mysteries' -in (Get-ExtensionRows $app) } 'Applying regroups the loaded results without a rescan' |
        Out-Null
    $rows = Get-ExtensionRows $app
    Assert-True ('Audio' -notin $rows) 'Applying edits leaves files created after the scan out of the results'
    $index = [array]::IndexOf($rows, 'Mysteries')
    Assert-Equal ([NativeListViewHelper]::GetItemTexts($app.ExtensionList, 5)[$index]) '2' `
        'The category also includes the file with an uppercase accented extension'
    Wait-Until { [IO.File]::ReadAllText($app.Runner.Ini) -match '(?m)^Categories=.*Mysteries=\.zzq \.é' } `
        'Custom categories persist with normalized extensions' | Out-Null
    Stop-TestApp $app

    $app = Start-TestApp @($root) -Runner $app.Runner
    Get-AppList $app -AllFiles | Out-Null
    Wait-Until { 'Mysteries' -in (Get-ExtensionRows $app) } 'Custom categories survive a restart' | Out-Null
    Assert-True ('Audio' -in (Get-ExtensionRows $app)) 'A fresh scan includes the new audio file'
    $settings = Open-AppDialog $app 'ID_CONFIGURE'
    Select-SettingsPage $settings 'Categories'
    $list = Get-DialogControl $settings 'IDC_CATEGORY_LIST'
    $count = [TestDesktop]::Message($list, 0x018B).ToInt32()

    # Renaming a built-in category replaces its translatable name with the typed one
    Select-CategoryRow $settings 0 'Images'
    [TestDesktop]::SetText((Get-DialogControl $settings 'IDC_CATEGORY_NAME'), 'Pictures')

    # Removing a category returns its extensions to Other
    Select-CategoryRow $settings 5 'Programs'
    [void][TestDesktop]::Message((Get-DialogControl $settings 'IDC_CATEGORY_REMOVE'), 0x00F5)
    Assert-Equal ([TestDesktop]::Message($list, 0x018B).ToInt32()) ($count - 1) 'Removing deletes the selected category'

    # A name that another category already uses is rejected, regardless of case
    [void][TestDesktop]::Message((Get-DialogControl $settings 'IDC_CATEGORY_ADD'), 0x00F5)
    [TestDesktop]::SetText((Get-DialogControl $settings 'IDC_CATEGORY_NAME'), 'VIDEO')
    Get-CategoryWarning $app $settings | Out-Null
    Assert-True ([IO.File]::ReadAllText($app.Runner.Ini) -notmatch 'Pictures') `
        'A rejected duplicate name leaves the rename and removal unapplied'
    [TestDesktop]::SetText((Get-DialogControl $settings 'IDC_CATEGORY_NAME'), 'Clips')
    Close-AppDialog $settings 1
    Wait-Until {
        $rows = Get-ExtensionRows $app
        'Pictures' -in $rows -and 'Images' -notin $rows -and 'Programs' -notin $rows
    } 'Renaming and removing regroup the loaded results' | Out-Null
    Wait-Until { [IO.File]::ReadAllText($app.Runner.Ini) -match '(?m)^Categories=.*Pictures=\.jpg' } `
        'A renamed built-in category persists with its extensions' | Out-Null
    Assert-True ([IO.File]::ReadAllText($app.Runner.Ini) -notmatch 'IDS_CATEGORY_PROGRAMS') `
        'A removed category is no longer persisted'

    $settings = Open-AppDialog $app 'ID_CONFIGURE'
    Select-SettingsPage $settings 'Categories'
    [void][TestDesktop]::Message((Get-DialogControl $settings 'IDC_CATEGORY_RESET'), 0x00F5)
    Close-AppDialog $settings 1
    Wait-Until {
        $rows = Get-ExtensionRows $app
        'Mysteries' -notin $rows -and 'Pictures' -notin $rows -and 'Images' -in $rows -and 'Programs' -in $rows
    } 'Reset restores the default categories' | Out-Null
    Wait-Until { [IO.File]::ReadAllText($app.Runner.Ini) -match '(?m)^Categories=\r?$' } `
        'Defaults are stored as an empty list so later versions can improve them' | Out-Null
}

function Test-CategoryRescan {
    param($Context, $Case)
    $root = New-StressTree
    New-CategoryFixture $root
    $app = Start-TestApp @($root) -Settings @{
        Options = @{ UseFastScanEngine = 0; ScanningThreads = 1 }
        DupeView = @{ ScanForDuplicates = 1 }
    }
    $settings = Open-AppDialog $app 'ID_CONFIGURE'
    Select-SettingsPage $settings 'Categories'
    $group = Get-DialogControl $settings 'IDC_CATEGORY_GROUP'
    $name = Get-DialogControl $settings 'IDC_CATEGORY_NAME'
    Assert-True ([TestDesktop]::IsWindowEnabled($name)) 'The editor starts unlocked'

    # Apply a filtering change while the existing Categories page is active.
    Select-SettingsPage $settings 'Filtering'
    Set-DialogCheck $settings 'IDC_FILTERING_USE_REGEX' $true
    Select-SettingsPage $settings 'Categories'
    [void][TestDesktop]::Message([TestDesktop]::GetDlgItem($settings, 0x3021), 0x00F5)
    Assert-True (-not [TestDesktop]::IsWindowEnabled($group) -and -not [TestDesktop]::IsWindowEnabled($name)) `
        'A rescan makes both grouping and category edits read-only'
    Wait-Until {
        [TestDesktop]::IsWindowEnabled($group) -and [TestDesktop]::IsWindowEnabled($name)
    } 'The editor unlocks when the rescan finishes without reopening Settings' | Out-Null
    Close-AppDialog $settings
}

Register-Scenario interaction.category-rescan Interaction `
    'The category editor follows scan state across Apply' Test-CategoryRescan -Tags Race -Requires Windows,Desktop
Register-Scenario interaction.category-grouping Interaction `
    'Category grouping folds extensions into categories and searches a whole category' `
    Test-CategoryGrouping -Tags Persistence -Requires Windows,Desktop
Register-Scenario interaction.category-editor Interaction `
    'The category editor adds, renames, removes, validates, persists and resets categories without rescanning' `
    Test-CategoryEditor -Tags Persistence -Requires Windows,Desktop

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
