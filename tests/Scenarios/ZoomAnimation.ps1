$script:ZoomLength = 2000

function Start-ZoomApp {
    param([string] $Folder = 'alpha', [string] $File, [string] $Command = 'ID_VIEW_TREEMAP_ROWS',
        [int] $Length = $script:ZoomLength)
    Add-Cleanup 'Windows animation setting' { param($value) [void] [TestDesktop]::ClientAreaAnimation($value) } `
        @([TestDesktop]::ClientAreaAnimation($true))
    $app = Start-TestApp @($script:Context.Fixture) -Settings @{ Options = @{ GraphViewZoomAnimationLength = $Length } }
    $tree = Get-AppList $app -AllFiles
    if ($File) { Expand-AppDirectory $app $tree $Folder $File }
    Select-AppRows $app $tree @($File ? $File : $Folder)
    Invoke-AppCommand $app $Command
    [TestDesktop]::ParkCursor($app.Window)
    return [pscustomobject]@{ App = $app; Tree = $tree; Graph = Get-GraphWindow $app }
}

function Invoke-Zoom {
    param($Zoom, [switch] $Out)
    Invoke-AppCommand $Zoom.App $(if ($Out) { 'ID_TREEMAP_ZOOMOUT' } else { 'ID_TREEMAP_ZOOMIN' })
    Wait-Until { (Get-AppCommandState $Zoom.App 'ID_TREEMAP_ZOOMOUT').Enabled -ne $Out } 'The zoom level changes' |
        Out-Null
}

function Get-SettledZoomFrame {
    # The last moments of a transition barely move, so let it run out before looking for stable pixels.
    param($Zoom)
    Start-Sleep -Milliseconds $script:ZoomLength
    return Get-StableFrame $Zoom.Graph
}

function Assert-ZoomAnimates {
    param($Zoom, [TestFrame] $Before, [switch] $Out)
    Invoke-Zoom $Zoom -Out:$Out
    Wait-Until { [TestDesktop]::Difference($Before, [TestDesktop]::Capture($Zoom.Graph)) -gt 0.01 } `
        'The graph starts to change' | Out-Null
    Start-Sleep -Milliseconds 100
    $during = [TestDesktop]::Capture($Zoom.Graph)
    Start-Sleep -Milliseconds ($script:ZoomLength * 0.8)
    $ending = [TestDesktop]::Capture($Zoom.Graph)
    $after = Get-SettledZoomFrame $Zoom
    $direction = if ($Out) { 'out' } else { 'in' }
    Assert-True ([TestDesktop]::Difference($Before, $during) -gt 0.01) "Zooming $direction leaves the old graph"
    Assert-True ([TestDesktop]::Difference($after, $during) -gt 0.01) "Zooming $direction shows intermediate frames"
    # Only text is still missing when the motion ends.
    Assert-True ([TestDesktop]::Difference($after, $ending) -lt 0.05) "Zooming $direction ends on the final graph"
    return $after
}

function Assert-ZoomIsImmediate {
    param($Zoom, [string] $Because, [switch] $Out)
    Invoke-Zoom $Zoom -Out:$Out
    Start-Sleep -Milliseconds 300
    $frame = [TestDesktop]::Capture($Zoom.Graph)
    Assert-FrameEqual $frame (Get-SettledZoomFrame $Zoom) $Because 'immediate'
}

function Test-ZoomTransition {
    param($Context, $Case)
    if ($Case.Folder -eq 'shallow') {
        # Only the unzoomed flame graph is tall enough to need a scroll bar.
        New-TestFile (Join-Path $Context.Fixture ('deep' + '\d' * 60 + '\file.bin')) 65537 1 | Out-Null
        foreach ($index in 1..6) {
            New-TestFile (Join-Path $Context.Fixture "shallow\file-$index.f$index") (8192 * $index) $index | Out-Null
        }
    } else { New-TestTree | Out-Null }
    $zoom = Start-ZoomApp $Case.Folder $Case.File $Case.Command
    $baseline = Assert-GraphRendered $zoom.App
    $zoomed = Assert-ZoomAnimates $zoom $baseline
    if ($Case.Folder -eq 'shallow') {
        Assert-True ($zoomed.Width -gt $baseline.Width) 'Zooming in removes the scroll bar'
    }
    $restored = Assert-ZoomAnimates $zoom $zoomed -Out
    Assert-FrameEqual $baseline $restored 'Zooming in and out leaves no stale transition pixels' 'zoom'
}

function Test-ZoomClick {
    param($Context, $Case)
    New-TestTree | Out-Null
    $zoom = Start-ZoomApp
    Invoke-Zoom $zoom
    [TestDesktop]::CtrlClickCenter($zoom.Graph)
    Get-SettledZoomFrame $zoom | Out-Null
    Assert-Equal (Find-AppRow $zoom.Tree 'selected-a.bin' -Optional) -1 'A click during the transition selects nothing'
    [TestDesktop]::Activate($zoom.App.Window)
    [TestDesktop]::CtrlClickCenter($zoom.Graph)
    Wait-Until { (Find-AppRow $zoom.Tree 'selected-a.bin' -Optional) -ge 0 } 'The same click works afterward' | Out-Null
}

function Test-ZoomInterruption {
    param($Context, $Case)
    New-TestTree | Out-Null
    $zoom = Start-ZoomApp
    $baseline = Assert-GraphRendered $zoom.App
    Invoke-Zoom $zoom
    switch ($Case.Action) {
        'zoomout' { Invoke-Zoom $zoom -Out }
        'hide' {
            foreach ($visible in $false, $true) {
                Invoke-AppCommand $zoom.App 'ID_VIEW_SHOWVISUALIZATION'
                Wait-Until { ([TestDesktop]::ClientSize($zoom.Graph) -gt 40).Count -eq 2 -eq $visible } `
                    'The graph pane follows the visualization toggle' | Out-Null
            }
        }
        'resize' {
            $rect = [TestDesktop]::Rectangle($zoom.App.Window)
            [TestDesktop]::Position($zoom.App.Window, $rect[0], $rect[1], 900, 640)
            [TestDesktop]::Position($zoom.App.Window, $rect[0], $rect[1], $rect[2] - $rect[0], $rect[3] - $rect[1])
        }
    }
    [TestDesktop]::ParkCursor($zoom.App.Window)
    Get-SettledZoomFrame $zoom | Out-Null
    if ($Case.Action -ne 'zoomout') { Invoke-Zoom $zoom -Out }
    Assert-FrameEqual $baseline (Get-SettledZoomFrame $zoom) `
        'An interrupted transition settles to the normal graph' 'zoom'
}

function Test-ZoomToggle {
    param($Context, $Case)
    New-TestTree | Out-Null
    $zoom = Start-ZoomApp
    Assert-True (Get-AppCommandState $zoom.App 'ID_VIEW_ZOOM_ANIMATION').Checked 'Zoom Animation is on by default'
    Invoke-AppCommand $zoom.App 'ID_VIEW_ZOOM_ANIMATION'
    Assert-ZoomIsImmediate $zoom 'With Zoom Animation off, zooming goes straight to the final graph'
    Invoke-AppCommand $zoom.App 'ID_VIEW_ZOOM_ANIMATION'
    [void] [TestDesktop]::ClientAreaAnimation($false)
    Assert-ZoomIsImmediate $zoom 'With Windows animations off, zooming goes straight to the final graph' -Out
    Invoke-AppCommand $zoom.App 'ID_VIEW_ZOOM_ANIMATION'
    Stop-TestApp $zoom.App
    $app = Start-TestApp @($Context.Fixture) -Runner $zoom.App.Runner
    Get-AppList $app -AllFiles | Out-Null
    Assert-True (-not (Get-AppCommandState $app 'ID_VIEW_ZOOM_ANIMATION').Checked) 'The choice persists across restarts'
}

function Test-ZoomResources {
    param($Context, $Case)
    New-TestTree | Out-Null
    $zoom = Start-ZoomApp -Length 120
    foreach ($cycle in 0..12) {
        Invoke-Zoom $zoom; Get-StableFrame $zoom.Graph | Out-Null
        Invoke-Zoom $zoom -Out; Get-StableFrame $zoom.Graph | Out-Null
        if ($cycle -eq 0) { $baseline = [TestDesktop]::GdiObjects($zoom.App.Process.Handle) }
    }
    $after = [TestDesktop]::GdiObjects($zoom.App.Process.Handle)
    Assert-True ($after -le $baseline + 10) "Repeated zooms release GDI objects (before=$baseline, after=$after)"
}

foreach ($view in @(
    @{ Id = 'rows'; Command = 'ID_VIEW_TREEMAP_ROWS'; Folder = 'alpha'; File = 'selected-b.bin' }
    @{ Id = 'flame'; Command = 'ID_VIEW_FLAMEGRAPH'; Folder = 'alpha'; File = 'selected-b.bin' }
    @{ Id = 'flame-scrollbar'; Command = 'ID_VIEW_FLAMEGRAPH'; Folder = 'shallow'; File = 'file-3.f3' }
    @{ Id = 'sunburst'; Command = 'ID_VIEW_SUNBURST'; Folder = 'alpha'; File = 'selected-b.bin' }
)) {
    Register-Scenario "zoom.animate.$($view.Id)" Rendering 'Zooming animates between graphs and settles cleanly' `
        Test-ZoomTransition -Tags Desktop,Rendering -Requires Windows,Desktop -Data $view
}
foreach ($action in 'zoomout', 'hide', 'resize') {
    Register-Scenario "zoom.interrupt.$action" Rendering 'Interrupting a zoom transition recovers to a clean graph' `
        Test-ZoomInterruption -Tags Desktop,Rendering,Race -Requires Windows,Desktop -Data @{ Action = $action }
}
Register-Scenario zoom.click Rendering 'Clicks during a zoom transition do not reach items that are not shown' `
    Test-ZoomClick -Tags Desktop,Race -Requires Windows,Desktop
Register-Scenario zoom.toggle Rendering 'Turning off Zoom Animation applies immediately and persists' `
    Test-ZoomToggle -Tags Desktop,Persistence -Requires Windows,Desktop
Register-Scenario zoom.resources Rendering 'Repeated zoom transitions release obsolete GDI resources' `
    Test-ZoomResources -Tags Desktop,Rendering,Extended -Requires Windows,Desktop
