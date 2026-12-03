$script:ZoomViews = @(
    @{ Id = 'rows'; Command = 'ID_VIEW_TREEMAP_ROWS' }
    @{ Id = 'flame'; Command = 'ID_VIEW_FLAMEGRAPH' }
    @{ Id = 'sunburst'; Command = 'ID_VIEW_SUNBURST' }
)

function Start-ZoomApp {
    param($Root, [int] $Mode, [int] $Length = 280, [string] $Command = 'ID_VIEW_TREEMAP_ROWS')
    $app = Start-TestApp @($Root) -Settings @{ Options = @{
        GraphViewZoomAnimation = $Mode; GraphViewZoomAnimationLength = $Length
    } }
    $tree = Get-AppList $app -AllFiles
    Select-AppRows $app $tree @('alpha')
    Invoke-AppCommand $app $Command
    [TestDesktop]::ParkCursor($app.Window)
    return [pscustomobject]@{ App = $app; Tree = $tree; Graph = Get-GraphWindow $app }
}

function Invoke-ZoomIn {
    param($Zoom)
    Invoke-AppCommand $Zoom.App 'ID_TREEMAP_ZOOMIN'
}

function Invoke-ZoomOut {
    param($Zoom)
    Invoke-AppCommand $Zoom.App 'ID_TREEMAP_ZOOMOUT'
}

function Wait-ZoomState {
    param($Zoom, [bool] $Zoomed, [string] $Because)
    Wait-Until { (Get-AppCommandState $Zoom.App 'ID_TREEMAP_ZOOMOUT').Enabled -eq $Zoomed } $Because | Out-Null
}

function Test-ZoomMenuState {
    param($Context, $Case)
    foreach ($value in 0, 1, 2, 3) {
        $app = Start-TestApp @($Context.Fixture) -Settings @{ Options = @{ GraphViewZoomAnimation = $value } }
        Get-AppList $app -AllFiles | Out-Null
        Assert-Equal (Get-AppCommandState $app 'ID_VIEW_ZOOM_ANIMATION').Checked ($value -ne 0) `
            "Zoom Animation menu check reflects stored mode $value"
        Stop-TestApp $app
    }
    $app = Start-TestApp @($Context.Fixture) -Settings @{ Options = @{ GraphViewZoomAnimation = 3 } }
    $runner = $app.Runner
    Get-AppList $app -AllFiles | Out-Null
    Invoke-AppCommand $app 'ID_VIEW_ZOOM_ANIMATION'
    Assert-True (-not (Get-AppCommandState $app 'ID_VIEW_ZOOM_ANIMATION').Checked) `
        'Toggling from a fixed mode turns animation off'
    Stop-TestApp $app
    $app = Start-TestApp @($Context.Fixture) -Runner $runner
    Get-AppList $app -AllFiles | Out-Null
    Assert-True (-not (Get-AppCommandState $app 'ID_VIEW_ZOOM_ANIMATION').Checked) 'Disabled animation persists across restarts'
    Invoke-AppCommand $app 'ID_VIEW_ZOOM_ANIMATION'
    Assert-True (Get-AppCommandState $app 'ID_VIEW_ZOOM_ANIMATION').Checked 'Toggling from off turns animation on'
    Stop-TestApp $app
    $app = Start-TestApp @($Context.Fixture) -Runner $runner
    Get-AppList $app -AllFiles | Out-Null
    Assert-True (Get-AppCommandState $app 'ID_VIEW_ZOOM_ANIMATION').Checked 'Enabled animation persists across restarts'
}

function Test-ZoomCycle {
    param($Context, $Case)
    New-TestTree | Out-Null
    $zoom = Start-ZoomApp $Context.Fixture $Case.Mode $Case.Length $Case.Command
    $baseline = Assert-GraphRendered $zoom.App
    Invoke-ZoomIn $zoom
    Wait-ZoomState $zoom $true 'Zooming into alpha activates zoom state'
    $zoomed = Get-StableFrame $zoom.Graph
    Assert-True ([TestDesktop]::Difference($baseline, $zoomed) -gt 0.01) 'The settled zoomed frame differs from the unzoomed frame'
    Assert-True ([TestDesktop]::ColorCount($zoomed) -gt 24) 'The settled zoomed frame contains painted data'
    Invoke-ZoomOut $zoom
    Wait-ZoomState $zoom $false 'Zooming out clears zoom state'
    Assert-FrameEqual $baseline (Get-StableFrame $zoom.Graph) `
        'Zoom in and out leaves no stale transition pixels' 'zoom-cycle'
}

function Test-ZoomInterruption {
    param($Context, $Case)
    New-TestTree | Out-Null
    $zoom = Start-ZoomApp $Context.Fixture $Case.Mode 2000
    $baseline = Assert-GraphRendered $zoom.App
    Invoke-ZoomIn $zoom
    switch ($Case.Action) {
        'zoomout' {
            Wait-ZoomState $zoom $true 'Zoom state is entered before interrupting'
            Invoke-ZoomOut $zoom
        }
        'hide' {
            foreach ($step in 1..2) {
                Invoke-AppCommand $zoom.App 'ID_VIEW_SHOWVISUALIZATION'
                $shown = (Get-AppCommandState $zoom.App 'ID_VIEW_SHOWVISUALIZATION').Checked
                Wait-Until {
                    $size = [TestDesktop]::ClientSize($zoom.Graph)
                    if ($shown) { $size[0] -gt 40 -and $size[1] -gt 40 } else { $size[0] -eq 0 -or $size[1] -eq 0 }
                } 'The graph pane follows the visualization toggle' | Out-Null
            }
        }
        'resize' {
            $rect = [TestDesktop]::Rectangle($zoom.App.Window)
            [TestDesktop]::Position($zoom.App.Window, $rect[0], $rect[1], 900, 640)
            [TestDesktop]::Position($zoom.App.Window, $rect[0], $rect[1], $rect[2] - $rect[0], $rect[3] - $rect[1])
        }
    }
    [TestDesktop]::ParkCursor($zoom.App.Window)
    Assert-True (-not $zoom.App.Process.HasExited) 'Interrupting a running transition keeps the application alive'
    Assert-GraphRendered $zoom.App | Out-Null
    if ((Get-AppCommandState $zoom.App 'ID_TREEMAP_ZOOMOUT').Enabled) { Invoke-ZoomOut $zoom }
    Wait-ZoomState $zoom $false 'The view returns to the unzoomed root'
    # The 2 s zoom-out keeps its thick focus frame until the animation ends, so wait for the settled render first.
    Wait-Until {
        [TestDesktop]::Expose($zoom.Graph)
        [TestDesktop]::Difference($baseline, [TestDesktop]::Capture($zoom.Graph)) -le 0.001
    } 'The running transition finishes and the graph returns to the normal render' -Seconds 15 | Out-Null
    Assert-FrameEqual $baseline (Get-StableFrame $zoom.Graph) `
        'An interrupted transition settles to the normal unzoomed render' 'zoom-interrupt'
}

function Test-ZoomResources {
    param($Context, $Case)
    New-TestTree | Out-Null
    $zoom = Start-ZoomApp $Context.Fixture $Case.Mode 120
    foreach ($warm in 1..2) {
        Invoke-ZoomIn $zoom; Wait-ZoomState $zoom $true 'Warm-up zoom in'; Get-StableFrame $zoom.Graph | Out-Null
        Invoke-ZoomOut $zoom; Wait-ZoomState $zoom $false 'Warm-up zoom out'; Get-StableFrame $zoom.Graph | Out-Null
    }
    $baseline = [TestDesktop]::GdiObjects($zoom.App.Process.Handle)
    foreach ($cycle in 1..12) {
        Invoke-ZoomIn $zoom; Wait-ZoomState $zoom $true 'Cycle zoom in'; Get-StableFrame $zoom.Graph | Out-Null
        Invoke-ZoomOut $zoom; Wait-ZoomState $zoom $false 'Cycle zoom out'; Get-StableFrame $zoom.Graph | Out-Null
    }
    $after = [TestDesktop]::GdiObjects($zoom.App.Process.Handle)
    Assert-True ($after -le $baseline + 24) `
        "Repeated zoom transitions keep GDI resources bounded (before=$baseline, after=$after)"
}

Register-Scenario zoomanim.menu-state Rendering 'Zoom Animation menu state and toggle persist and follow the stored mode' `
    Test-ZoomMenuState -Tags Desktop,Persistence -Requires Windows,Desktop
foreach ($view in $script:ZoomViews) {
    foreach ($mode in @{ Id = 'morph'; Value = 2 }, @{ Id = 'wireframe'; Value = 3 }) {
        Register-Scenario "zoomanim.cycle.$($mode.Id).$($view.Id)" Rendering `
            'Animated zoom in and out settle to the same frames as the static render' `
            Test-ZoomCycle -Tags Desktop,Rendering -Requires Windows,Desktop `
            -Data @{ Mode = $mode.Value; Length = 280; Command = $view.Command }
    }
}
foreach ($off in @{ Id = 'mode'; Mode = 0; Length = 280 }, @{ Id = 'length'; Mode = 2; Length = 0 }) {
    Register-Scenario "zoomanim.off.$($off.Id)" Rendering 'Disabled animation zooms straight to the final frames' `
        Test-ZoomCycle -Tags Desktop,Rendering -Requires Windows,Desktop `
        -Data @{ Mode = $off.Mode; Length = $off.Length; Command = 'ID_VIEW_TREEMAP_ROWS' }
}
foreach ($mode in @{ Id = 'morph'; Value = 2 }, @{ Id = 'wireframe'; Value = 3 }) {
    foreach ($action in 'zoomout', 'hide', 'resize') {
        Register-Scenario "zoomanim.interrupt.$($mode.Id).$action" Rendering `
            'Interrupting a running zoom transition recovers to a clean render' `
            Test-ZoomInterruption -Tags Desktop,Rendering,Race -Requires Windows,Desktop `
            -Data @{ Mode = $mode.Value; Action = $action }
    }
    Register-Scenario "zoomanim.resources.$($mode.Id)" Rendering 'Repeated zoom transitions release obsolete GDI resources' `
        Test-ZoomResources -Tags Desktop,Rendering,Extended -Requires Windows,Desktop -Data @{ Mode = $mode.Value }
}