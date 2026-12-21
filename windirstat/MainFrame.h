// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include "PacMan.h"
#include "FileTabbedView.h"
#include "Dialogs/ProgressDlg.h"
#include "LayoutPopup.h"

class CWdsSplitterWnd;
class CMainFrame;

class CFileTreeView;
class CExtensionView;
class CVisualizationPane;

// Logical focus identifies the active view even while a dialog has keyboard focus.
enum LOGICAL_FOCUS : uint8_t
{
    LF_NONE,
    LF_FILETREE,
    LF_DUPELIST,
    LF_TOPLIST,
    LF_SEARCHLIST,
    LF_WATCHERLIST,
    LF_PERMSLIST,
    LF_EXTLIST,
    LF_STORAGEANALYTICS,
};

//
// CSettingsSheet.
//
class CSettingsSheet final : public MessageTarget<CSettingsSheet, CPropertySheet>
{
public:
    CSettingsSheet();
    void RequestRescan() { m_rescan = true; }
    void SetRestartRequired(const int darkMode, const int language)
    {
        m_restartRequest = darkMode != m_initialDarkMode || language != m_initialLanguage;
    }
    bool OnInitDialog() override;
    static bool ShowSettings(int initialPage = -1, bool refreshOnFilteringChange = true);

    bool m_restartApplication = false; // [out]
    int m_initialPage = -1;

protected:
    bool OnCommand(WPARAM wParam, LPARAM lParam) override;
    bool OnEraseBkgnd(CDC* pDC) const;
    bool ConfirmApply(UINT command) override;
    void OnApplied(UINT command) override;

    const int m_initialDarkMode = COptions::DarkMode;
    const int m_initialLanguage = COptions::LanguageId;
    bool m_rescan = false;
    bool m_restartAfterApply = false;
    bool m_restartRequest = false;
    bool m_alreadyAsked = false;

public:
    static std::span<const RouteEntry> Routes();

};

//
// CWdsSplitterWnd. A CSplitterWnd with 2 columns or rows, which
// knows about the current split ratio and retains it even when resized.
//
class CWdsSplitterWnd final : public MessageTarget<CWdsSplitterWnd, CSplitterWnd>
{
public:
    CWdsSplitterWnd(double * splitterPos);
    void StopTracking(bool bAccept) override;
    void SetSplitterPos(double pos);
    void RestoreSplitterPos(double posIfVirgin);
    void SetStorage(double* ptr) { m_userSplitterPos = ptr; m_wasTrackedByUser = (*ptr > 0.0 && *ptr < 1.0); }
    void ClearPaneTracking();
    void TrackPane(int pane, std::function<void(bool)> onToggle, std::function<void()> onMinimize);

protected:
    bool PreCreateWindow(CREATESTRUCT& cs) override;
    void OnTrackingChanged(bool tracking) override;

    struct PaneTracking
    {
        std::function<void(bool)> onToggle;
        std::function<void()> onMinimize;
    };

    double m_splitterPos{0};    // Current split ratio
    bool m_wasTrackedByUser;    // True as soon as user has modified the splitter position
    double * m_userSplitterPos; // Split ratio as set by the user
    PaneTracking m_paneTracking[2];

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnSize(UINT nType, int cx, int cy);
};

//
// CPacmanControl. Pacman on the status bar.
//
class CPacmanControl final : public MessageTarget<CPacmanControl, CWnd>
{
public:
    CPacmanControl() = default;
    void Drive();
    void Start();
    void Stop();

protected:
    CPacman m_pacman;

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnPaint();
    int OnCreate(LPCREATESTRUCT lpCreateStruct);
    bool OnEraseBkgnd(CDC* pDC);
};

class CWatcherFilterEdit final : public MessageTarget<CWatcherFilterEdit, CEdit>
{
public:
    bool PreprocessMessage(MSG* message) override;
    static std::span<const RouteEntry> Routes();

private:
    void OnChange();
    void OnPaint();
    bool m_valid = true;
};

//
// CMainFrame. The main application window.
//
class CMainFrame final : public MessageTarget<CMainFrame, CWnd>
{
protected:
    static constexpr DWORD WM_CALLBACKUI = WM_APP + 1;
    HACCEL m_accelerators = nullptr;
    std::wstring m_baseTitle;

public:
    CMainFrame();
    ~CMainFrame() override;

    void InitialShowWindow();
    void InvokeInMessageThread(std::function<void()> callback) const;
    bool RouteCommand(UINT nID, int nCode, CCmdUI* state, bool execute = true) override;
    bool PreprocessMessage(MSG* pMsg) override;

    void RestoreVisualizationPane(bool force = false);
    void ExpandFileTabbedView();
    void RestoreSplitterPositions();
    void ApplyPaneVisibility(bool restoreDuringScan = false);

    // The main panes; the splitters only arrange them
    std::unique_ptr<CFileTabbedView> m_fileTabbedView;
    std::unique_ptr<CExtensionView> m_extensionView;
    std::unique_ptr<CVisualizationPane> m_visualizationPane;
    CFileTreeView* GetFileTreeView() const
    {
        return static_cast<CFileTreeView*>(m_fileTabbedView->GetPane(FileTab::Tree));
    }
    CFileTabbedView* GetFileTabbedView() const { return m_fileTabbedView.get(); }
    CExtensionView* GetExtensionView() const { return m_extensionView.get(); }
    GraphPane GetGraphPaneType() const;
    void SelectGraphPane(GraphPane pane);
    void ShowVisualization(bool show) const;
    bool IsVisualizationShown() const;
    CWinDirStatPane* GetVisualizationPane() const;
    CWinDirStatPane* GetActiveVisualization() const;

    void CreateProgress(ULONGLONG range);
    void UpdateProgressRange(ULONGLONG range);
    void SetProgressComplete();
    void SuspendState(bool suspend);
    bool IsScanSuspended() const { return m_scanSuspend; }

    void UpdateProgress();
    void UpdateDynamicMenuItems(MenuRef menu, MenuRef menuHeader = nullptr);
    std::pair<MenuRef, int> LocateNamedMenu(MenuRef menu, const std::wstring& subMenuText, bool removeItems = true) const;

    void SetLogicalFocus(LOGICAL_FOCUS lf);
    LOGICAL_FOCUS GetLogicalFocus() const { return m_logicalFocus; }
    void MoveFocus(LOGICAL_FOCUS logicalFocus);
    void UpdatePaneText();

    void CreateStatusProgress();
    void CreatePacmanProgress();
    void LayoutProgress();
    void DestroyProgress();

    void SetStatusPaneText(const CDC& cdc, CStatusBar::PaneId pane, const std::wstring& text, int minWidth = 0);
    void UpdateCleanupMenu(MenuRef menu, bool triggerAsync = true);

    UINT_PTR m_timer = 0;           // Timer for updating the display
    bool m_progressVisible = false; // True while progress must be shown (either pacman or progress bar)
    bool m_scanSuspend = false;     // True if the scan has been suspended
    bool m_placementRestored = false;
    bool m_fontChangePending = false;
    bool m_toolBarRefreshPending = false;
    bool m_shuttingDown = false;    // Marks the process is shutting down so we can exit timers
    ULONGLONG m_progressRange = 0;  // Progress range. A range of 0 means Pacman should be used.
    ULONGLONG m_progressPos = 0;    // Progress position (<= progressRange, or an item count when m_progressRange == 0)
    CItem* m_workingItem = nullptr;

    CWdsSplitterWnd m_subSplitter{ COptions::SubSplitterPos.Ptr() }; // Nested splitter holding two of the panes
    CWdsSplitterWnd m_splitter{ COptions::MainSplitterPos.Ptr() };    // Holds the nested splitter and the remaining pane
    CLayoutPopup m_layoutPopup;                                        // Floating layout-picker popup

    CStatusBar m_wndStatusBar; // Status bar
    CToolBar m_wndToolBar;     // Toolbar
    CWatcherFilterEdit m_watcherFilter;
    CSize m_defaultButtonSize;  // Toolbar button size at creation, before DPI and size scaling
    int m_watcherAutoScrollOnImage = -1;
    int m_watcherAutoScrollOffImage = -1;
    CWdsProgressCtrl m_progress;  // Progress control. Is Create()ed and Destroy()ed again every time.
    CPacmanControl m_pacman;      // Static control for Pacman
    LOGICAL_FOCUS m_logicalFocus = LF_NONE; // Which view has the logical focus

    CComPtr<ITaskbarList3> m_taskbarList;
    TBPFLAG m_taskbarButtonState = TBPF_INDETERMINATE;
    TBPFLAG m_taskbarButtonPreviousState = TBPF_INDETERMINATE;

    // Cached values for cleanup menu queries (updated asynchronously)
    ULONGLONG m_recycleBinItems = 0;
    ULONGLONG m_recycleBinBytes = 0;
    ULONGLONG m_shadowCopyCount = 0;
    ULONGLONG m_shadowCopyBytes = 0;
    std::future<std::array<ULONGLONG, 4>> m_cleanupQuery;
    std::jthread m_cleanupThread;

static std::span<const RouteEntry> Routes();

protected:
    void PostNcDestroy() override;
    void SavePersistentAttributes() const override;
    void OnEndSession(bool ending) const;
    void OnAppExit() const { SendMessage(WM_CLOSE); }
    void OnToggleViewBar(UINT id);
    void OnUpdateViewBarMenu(CCmdUI* state) const;
    int OnCreate(LPCREATESTRUCT lpCreateStruct);
    void OnSetFocus(WindowRef pOldWnd);
    void OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags);
    LRESULT OnEnterSizeMove(WPARAM, LPARAM) const;
    LRESULT OnExitSizeMove(WPARAM, LPARAM) const;
    LRESULT OnCallbackRequest(WPARAM, LPARAM lParam);
    void OnTimer(UINT_PTR nIDEvent);
    void OnClose();
    void OnInitMenuPopup(MenuRef pPopupMenu, UINT nIndex, bool bSysMenu);
    LRESULT OnMenuCommand(WPARAM position, LPARAM menuHandle);
    void OnSize(UINT nType, int cx, int cy);
    void OnUpdateViewShowVisualization(CCmdUI* pCmdUI) const;
    void OnUpdateViewTreeMapSize(CCmdUI* pCmdUI);
    void OnUpdateViewAbsolutePercentages(CCmdUI* pCmdUI);
    void OnUpdateViewShowFileTypes(CCmdUI* pCmdUI) const;
    void OnUpdateViewGroupUnregisteredTypes(CCmdUI* pCmdUI) const;
    void OnUpdateViewShowWatcher(CCmdUI* pCmdUI) const;
    void OnViewShowVisualization();
    void OnViewTreeMapStyle(UINT commandId);
    void OnUpdateViewTreeMapStyle(CCmdUI* pCmdUI) const;
    void OnViewGraphPreset(UINT commandId);
    void OnUpdateViewGraphPreset(CCmdUI* pCmdUI) const;
    void OnViewZoomAnimation() const;
    void OnUpdateViewZoomAnimation(CCmdUI* pCmdUI) const;
    void OnViewGraphPane(UINT commandId);
    void OnUpdateViewGraphPane(CCmdUI* pCmdUI) const;
    void OnViewTreeMapSize(UINT commandId);
    void OnViewAbsolutePercentages() const;
    void OnViewShowFileTypes();
    void OnViewGroupUnregisteredTypes() const;
    void OnViewTreeMapOverlay(UINT commandId) const;
    void OnUpdateViewTreeMapOverlay(CCmdUI* pCmdUI) const;
    void OnViewAllFiles() const { GetFileTabbedView()->SetActiveTab(FileTab::Tree); }
    void OnViewLargestFiles() const { GetFileTabbedView()->SetActiveTab(FileTab::Largest); }
    void OnViewDuplicateFiles() const { GetFileTabbedView()->SetActiveTab(FileTab::Duplicates); }
    void OnViewSearchResults() const { GetFileTabbedView()->SetActiveTab(FileTab::Search); }
    void OnViewToolBarSize(UINT commandId);
    void OnUpdateViewToolBarSize(CCmdUI* pCmdUI) const;
    void OnViewFontSize(UINT commandId);
    void OnUpdateViewFontSize(CCmdUI* pCmdUI) const;
    void OnAdvancedShadowCopy(UINT nID);
    void OnAdvancedDefrag(UINT nID);
    void OnAdvancedChkdsk(UINT nID);
    void OnToolsWatcher() const;
    void OnWatcherStart();
    void OnUpdateWatcherStart(CCmdUI* pCmdUI);
    void OnWatcherPause();
    void OnUpdateWatcherPause(CCmdUI* pCmdUI);
    void OnWatcherAutoScroll();
    void OnUpdateWatcherAutoScroll(CCmdUI* pCmdUI);
    void OnWatcherClear();
    void OnUpdateWatcherClear(CCmdUI* pCmdUI);
    void OnToolsRecovery();
    void OnUpdateToolsRecovery(CCmdUI* pCmdUI) const;
    void OnToolsTab(UINT commandId) const;
    void OnUpdateToolsTab(CCmdUI* pCmdUI) const;
    void UpdateToolsMenu(MenuRef menu) const;
    void OnViewWindowLayout();
    void OnConfigure();
    void OnDestroy();
    LRESULT OnTaskButtonCreated(WPARAM, LPARAM);
    UINT OnPowerBroadcast(UINT, LPARAM);
    void OnSysColorChange();
    void OnAppearanceChanged() override;
    void OnSettingChange(UINT, LPCTSTR);
    LRESULT OnUahDrawMenu(WPARAM wParam, LPARAM lParam) const;
    void OnNcPaint();
    bool OnNcActivate(bool bActive);
    bool OnEraseBkgnd(CDC* dc);
public:
    static CMainFrame* Get() { return CDirStatApp::Get()->GetMainFrame(); }
    void SetBaseTitle(std::wstring title) { m_baseTitle = std::move(title); }
    static std::wstring GetFullBaseTitle();
    void UpdateFrameTitleForScan(std::wstring_view scanName = {});
    void UpdateAllPanes(CWnd* sender, MODEL_CHANGE change, CItem* item) const;
    void RebuildToolBar(bool rebuildButtons = true);
    void SetWatcherToolBarButtons(bool visible, bool updateLayout = true);
    void RebuildLayout(bool resetPositions = false);
    void UpdateToolBarCommands() { m_wndToolBar.UpdateCommands(*this); }
    bool Create();

private:
    bool OnCreateClient();
    void UpdateLayout();
    void UpdateToolBarLayout();
    void LayoutWatcherFilter();
    void OnFontSizeChanged(int oldPercent, int newPercent) override;
    void BuildSplitterLayout();
};

inline std::span<const RouteEntry> CSettingsSheet::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
    };
    return entries;
}

inline std::span<const RouteEntry> CWdsSplitterWnd::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnSize>(WM_SIZE),
    };
    return entries;
}

inline std::span<const RouteEntry> CPacmanControl::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnPaint>(WM_PAINT),
        Route::Window<&OnCreate>(WM_CREATE),
        Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
    };
    return entries;
}

inline std::span<const RouteEntry> CWatcherFilterEdit::Routes()
{
    static constexpr std::array entries
    {
        Route::ReflectControl<&OnChange>(EN_CHANGE),
        Route::Window<&OnPaint>(WM_NCPAINT),
        Route::Window<&OnPaint>(WM_PAINT),
        Route::Window<&OnPaint>(WM_PRINT),
    };
    return entries;
}

inline std::span<const RouteEntry> CMainFrame::Routes()
{
    static const std::array entries
    {
        Route::Command<&OnAppExit>(ID_APP_EXIT),
        Route::Command<&OnToggleViewBar>(ID_VIEW_TOOLBAR, ID_VIEW_STATUS_BAR),
        Route::Update<&OnUpdateViewBarMenu>(ID_VIEW_TOOLBAR, ID_VIEW_STATUS_BAR),
        Route::Command<&OnConfigure>(ID_CONFIGURE),
        Route::Command<&OnViewShowFileTypes>(ID_VIEW_SHOWFILETYPES),
        Route::Command<&OnViewGroupUnregisteredTypes>(ID_VIEW_GROUP_TYPES),
        Route::Command<&OnViewShowVisualization>(ID_VIEW_SHOWVISUALIZATION),
        Route::Command<&OnViewTreeMapStyle>(ID_VIEW_TREEMAP_ROWS, ID_VIEW_TREEMAP_MOORE),
        Route::Command<&OnViewGraphPreset>(ID_VIEW_GRAPH_PRESET_CLASSIC, ID_VIEW_GRAPH_PRESET_CUSTOM),
        Route::Command<&OnViewZoomAnimation>(ID_VIEW_ZOOM_ANIMATION),
        Route::Command<&OnViewGraphPane>(ID_VIEW_FLAMEGRAPH),
        Route::Command<&OnViewGraphPane>(ID_VIEW_SUNBURST),
        Route::Command<&OnViewTreeMapSize>(ID_TREEMAP_LOGICAL_SIZE, ID_TREEMAP_PHYSICAL_SIZE),
        Route::Command<&OnViewAbsolutePercentages>(ID_VIEW_ABSOLUTE_PERCENTAGES),
        Route::Window<&OnEnterSizeMove>(WM_ENTERSIZEMOVE),
        Route::Window<&OnExitSizeMove>(WM_EXITSIZEMOVE),
        Route::Window<&OnCallbackRequest>(WM_CALLBACKUI),
        Route::Window<&OnUahDrawMenu>(DarkMode::WM_UAHDRAWMENU),
        Route::Window<&OnUahDrawMenu>(DarkMode::WM_UAHDRAWMENUITEM),
        Route::Window<&OnTaskButtonCreated>(RegisterWindowMessageW(L"TaskbarButtonCreated")),
        Route::Update<&OnUpdateViewShowVisualization>(ID_VIEW_SHOWVISUALIZATION),
        Route::Update<&OnUpdateViewTreeMapStyle>(ID_VIEW_TREEMAP_ROWS, ID_VIEW_TREEMAP_MOORE),
        Route::Update<&OnUpdateViewGraphPreset>(ID_VIEW_GRAPH_PRESET_CLASSIC, ID_VIEW_GRAPH_PRESET_CUSTOM),
        Route::Update<&OnUpdateViewZoomAnimation>(ID_VIEW_ZOOM_ANIMATION),
        Route::Update<&OnUpdateViewGraphPane>(ID_VIEW_FLAMEGRAPH),
        Route::Update<&OnUpdateViewGraphPane>(ID_VIEW_SUNBURST),
        Route::Update<&OnUpdateViewShowFileTypes>(ID_VIEW_SHOWFILETYPES),
        Route::Update<&OnUpdateViewGroupUnregisteredTypes>(ID_VIEW_GROUP_TYPES),
        Route::Update<&OnUpdateViewTreeMapSize>(ID_TREEMAP_LOGICAL_SIZE, ID_TREEMAP_PHYSICAL_SIZE),
        Route::Update<&OnUpdateViewAbsolutePercentages>(ID_VIEW_ABSOLUTE_PERCENTAGES),
        Route::Command<&OnViewTreeMapOverlay>(ID_TREEMAP_SHOW_EXTENSIONS, ID_TREEMAP_SHOW_FOLDER_FRAMES),
        Route::Update<&OnUpdateViewTreeMapOverlay>(ID_TREEMAP_SHOW_EXTENSIONS, ID_TREEMAP_SHOW_FOLDER_FRAMES),
        Route::Update<&OnUpdateViewShowWatcher>(ID_TOOLS_WATCHER),
        Route::Window<&OnClose>(WM_CLOSE),
        Route::Window<&OnEndSession>(WM_ENDSESSION),
        Route::Window<&OnCreate>(WM_CREATE),
        Route::Window<&OnDestroy>(WM_DESTROY),
        Route::Window<&OnInitMenuPopup>(WM_INITMENUPOPUP),
        Route::Window<&OnMenuCommand>(WM_MENUCOMMAND),
        Route::Window<&OnSize>(WM_SIZE),
        Route::Window<&OnSysColorChange>(WM_SYSCOLORCHANGE),
        Route::Window<&OnSettingChange>(WM_SETTINGCHANGE),
        Route::Window<&OnPowerBroadcast>(WM_POWERBROADCAST),
        Route::Window<&OnTimer>(WM_TIMER),
        Route::Window<&OnNcPaint>(WM_NCPAINT),
        Route::Window<&OnNcActivate>(WM_NCACTIVATE),
        Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
        Route::Window<&OnSetFocus>(WM_SETFOCUS),
        Route::Window<&OnKeyDown>(WM_KEYDOWN),
        Route::Command<&OnViewAllFiles>(ID_VIEW_ALL_FILES),
        Route::Command<&OnViewLargestFiles>(ID_VIEW_LARGEST_FILES),
        Route::Command<&OnViewDuplicateFiles>(ID_VIEW_DUPLICATE_FILES),
        Route::Command<&OnViewSearchResults>(ID_VIEW_SEARCH_RESULTS),
        Route::Command<&OnViewToolBarSize>(ID_VIEW_TOOLBAR_SIZE_100, ID_VIEW_TOOLBAR_SIZE_USE_WINDOWS),
        Route::Update<&OnUpdateViewToolBarSize>(ID_VIEW_TOOLBAR_SIZE_100, ID_VIEW_TOOLBAR_SIZE_USE_WINDOWS),
        Route::Command<&OnViewFontSize>(ID_VIEW_FONT_SIZE_100, ID_VIEW_FONT_SIZE_USE_WINDOWS),
        Route::Update<&OnUpdateViewFontSize>(ID_VIEW_FONT_SIZE_100, ID_VIEW_FONT_SIZE_USE_WINDOWS),
        Route::Command<&OnAdvancedShadowCopy>(ID_TOOLS_SHADOW_COPY_BASE,
            ID_TOOLS_SHADOW_COPY_BASE + wds::alphaSize - 1),
        Route::Command<&OnAdvancedDefrag>(ID_TOOLS_DEFRAG_BASE, ID_TOOLS_DEFRAG_BASE + wds::alphaSize - 1),
        Route::Command<&OnAdvancedChkdsk>(ID_TOOLS_CHKDSK_BASE, ID_TOOLS_CHKDSK_BASE + wds::alphaSize - 1),
        Route::Command<&OnToolsWatcher>(ID_TOOLS_WATCHER),
        Route::Command<&OnWatcherStart>(ID_WATCHER_START),
        Route::Update<&OnUpdateWatcherStart>(ID_WATCHER_START),
        Route::Command<&OnWatcherPause>(ID_WATCHER_PAUSE),
        Route::Update<&OnUpdateWatcherPause>(ID_WATCHER_PAUSE),
        Route::Command<&OnWatcherAutoScroll>(ID_WATCHER_AUTOSCROLL),
        Route::Update<&OnUpdateWatcherAutoScroll>(ID_WATCHER_AUTOSCROLL),
        Route::Command<&OnWatcherClear>(ID_WATCHER_CLEAR),
        Route::Update<&OnUpdateWatcherClear>(ID_WATCHER_CLEAR),
        Route::Command<&OnToolsRecovery>(ID_TOOLS_RECOVERY),
        Route::Update<&OnUpdateToolsRecovery>(ID_TOOLS_RECOVERY),
        Route::Command<&OnToolsTab>(ID_TOOLS_PERMISSIONS),
        Route::Update<&OnUpdateToolsTab>(ID_TOOLS_PERMISSIONS),
        Route::Command<&OnToolsTab>(ID_TOOLS_STORAGE_ANALYTICS),
        Route::Update<&OnUpdateToolsTab>(ID_TOOLS_STORAGE_ANALYTICS),
        Route::Command<&OnViewWindowLayout>(ID_VIEW_WINDOW_LAYOUT),
    };
    return entries;
}
