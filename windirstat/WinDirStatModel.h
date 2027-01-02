// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include "TreeListControl.h"

class CItem;
class CItemDupe;
class CItemTop;
class CItemSearch;
class CWinDirStatPane;
class CProgressDlg;
enum LOGICAL_FOCUS : uint8_t;

// -----------------------------------------------------------------------------
// SExtensionRecord - Per-extension statistics and color data
// -----------------------------------------------------------------------------
struct alignas(std::hardware_destructive_interference_size) SExtensionRecord
{
    std::atomic<ULONGLONG> files = 0;
    std::atomic<ULONGLONG> bytes = 0;
    COLORREF color = 0;

    // Use relaxed memory ordering for simple accumulation operations
    void AddFile(const ULONGLONG size) noexcept
    {
        files.fetch_add(1, std::memory_order_relaxed);
        bytes.fetch_add(size, std::memory_order_relaxed);
    }

    void RemoveFile(const ULONGLONG size) noexcept
    {
        files.fetch_sub(1, std::memory_order_relaxed);
        bytes.fetch_sub(size, std::memory_order_relaxed);
    }

    ULONGLONG GetFiles() const noexcept { return files.load(std::memory_order_relaxed); }
    ULONGLONG GetBytes() const noexcept { return bytes.load(std::memory_order_relaxed); }
};

// Maps an extension to an SExtensionRecord.
using CExtensionData = std::unordered_map<std::wstring, SExtensionRecord>;

struct SExtensionGroup
{
    std::wstring label;
    std::unordered_set<std::wstring> members;
    SExtensionRecord totals;
};

using CExtensionGroups = std::unordered_map<std::wstring, SExtensionGroup>;

// Model changes that panes can respond to.
enum MODEL_CHANGE : std::uint8_t
{
    MODEL_CHANGE_NONE,                // General update
    MODEL_CHANGE_NEW_ROOT,            // Root item has changed - clear everything.
    MODEL_CHANGE_SELECTION_ACTION,    // Inform central selection handler to update selection (uses item)
    MODEL_CHANGE_SELECTION_REFRESH,   // Inform all views to redraw based on current selections
    MODEL_CHANGE_SELECTION_STYLE,     // Update selection styling in the active graph view
    MODEL_CHANGE_EXTENSION_SELECTION, // Type list selected a new extension
    MODEL_CHANGE_ZOOM,                // Only zoom item has changed (item is the previous one)
    MODEL_CHANGE_LIST_STYLE,          // Options: List style (grid/stripes) or treelist colors changed
    MODEL_CHANGE_TREEMAP_STYLE,       // Options: Graph/extension style (grid, colors, overlays, grouping) changed
    MODEL_CHANGE_SIZE_MODE            // Options: Size mode (logical vs physical) changed
};

// -----------------------------------------------------------------------------
// CWinDirStatModel - Root tree owner and application model
// -----------------------------------------------------------------------------
class CWinDirStatModel final : public MessageTarget<CWinDirStatModel, CCmdTarget>
{
    friend class CWinDirStatPane;

public:
    static CWinDirStatModel* Get() { return s_singleton; }
    CWinDirStatModel();
    ~CWinDirStatModel() override;

    void ClearScanState();
    void ResetScan();
    bool StartScan(const std::wstring& pathSpec);
    bool OpenLoadedScan(CItem* loadedRoot);
    const std::wstring& GetScanPathSpec() const { return m_scanPathSpec; }
    void SetScanTitlePrefix(const std::wstring& prefix) const;

    COLORREF GetCushionColor(const std::wstring& ext) const;
    COLORREF GetZoomColor() const { return RGB(0, 0, 255); }

    CExtensionData* GetExtensionData() { return &m_extensionData; }
    SExtensionRecord* GetExtensionDataRecord(const std::wstring& ext);
    bool IsExtensionDataReady() const { return m_extensionDataReady && IsRootDone(); }
    const CExtensionGroups& GetExtensionGroups() const { return m_grouping.groups; }
    ULONGLONG GetRootLogicalSize() const;

    bool HasRootItem() const { return m_rootItem != nullptr; }
    bool IsRootDone() const;
    bool IsScanRunning() const;
    bool IsScanSettled() const;
    void RunPendingHeapCleanup();
    CItem* GetRootItem() const { return m_rootItem; }
    CItem* GetZoomItem() const { return m_zoomItem; }
    bool IsZoomed() const { return GetZoomItem() != GetRootItem(); }

    // Group keys are independent of their translated labels and never begin with a dot.
    inline static const std::wstring UnregisteredGroupKey = L"⋯";
    const std::wstring& GetGroupKey(const std::wstring& ext) const;

    void SetHighlightExtension(std::optional<std::wstring> key);
    const auto& GetHighlightExtension() const { return m_highlightExtension; }
    const SExtensionGroup* GetHighlightGroup() const { return m_highlightGroup; }

    void UnlinkRoot();
    bool CanRunUserDefinedCleanup(size_t index);
    void RunUserDefinedCleanup(size_t index);
    void StartScanningEngine(std::vector<CItem*> items);
    enum StopReason : uint8_t { Default, Stop, Failed, Abort };
    void StopScanningEngine(StopReason stopReason = Stop);
    void RefreshItem(std::vector<CItem*> items) const;
    void RefreshItem(CItem* item) const { RefreshItem(std::vector{ item }); }

    static void OpenItem(const CItem* item, const std::wstring& verb = {});

    void RebuildExtensionData();
    bool IsDeleting() const noexcept { return m_deleting; }
    void CancelDeletions(bool abandon);
    void SetZoomItem(CItem* item);
    void PerformUserDefinedCleanup(USERDEFINEDCLEANUP* udc, const CItem* item);
    void RefreshAfterUserDefinedCleanup(const USERDEFINEDCLEANUP* udc, CItem* item, std::vector<CItem*> & refreshQueue) const;
    void RecursiveUserDefinedCleanup(USERDEFINEDCLEANUP* udc, const std::wstring& rootPath, const std::wstring& currentPath);
    static void CallUserDefinedCleanup(bool isDirectory, const std::wstring& format, const std::wstring& rootPath, const std::wstring& currentPath, bool showConsoleWindow, bool wait);
    static std::wstring BuildUserDefinedCleanupCommandLine(const std::wstring& format, const std::wstring& rootPath, const std::wstring& currentPath);
    void PushReselectChild(CItem* item);
    CItem* PopReselectChild();
    void ClearReselectChildStack() { m_reselectChildStack.clear(); }
    bool IsReselectChildAvailable() const { return !m_reselectChildStack.empty(); }
    static CompressionAlgorithm CompressionIdToAlg(UINT id);
    static bool FileTreeHasFocus();
    static bool DupeListHasFocus();
    static bool TopListHasFocus();
    static bool SearchListHasFocus();
    std::span<CItem* const> GetSelectedItemsView();
    std::vector<CItem*> GetAllSelected();
    void InvalidateSelectionCache() { m_selectionCacheValid = false; }
    static CTreeListControl* GetFocusControl();
    const CItem* GetTreeSelectionTarget() const;
    void NotifyPanes(MODEL_CHANGE change = MODEL_CHANGE_NONE, CItem* item = nullptr);

private:
    static bool TryOpenFileInExplorer(const CItem* item, const std::wstring& verb);
    static bool ConfirmOperation(std::wstring_view operationId, Setting<bool>& prompt,
        std::wstring_view detail = {});
    static bool ConfirmOperation(std::wstring_view operationId, Setting<bool>& prompt,
        std::span<CItem* const> affectedItems, std::wstring_view detail = {});
    void RemoveLocalProfiles(std::wstring_view whereClause) const;
    void NotifyPanesExcept(CWnd* sender, MODEL_CHANGE change = MODEL_CHANGE_NONE, CItem* item = nullptr);

    // One worker runs queued deletion batches in order; the tree updates once the last batch finishes.
    enum class DeletionKind : std::uint8_t { Remote, Shell, Native };
    struct DeletionBatch
    {
        DeletionKind kind = DeletionKind::Native;
        bool toTrashBin = false;
        bool emptyOnly = false;
        ULONGLONG estimate = 0;
        std::vector<CItem*> items;
    };
    void RunDeletions(CProgressDlg& progress);
    void FinishDeletions(DWORD workerError = ERROR_SUCCESS);
    std::mutex m_deletionMutex;
    std::deque<DeletionBatch> m_deletions;
    std::vector<CItem*> m_deletionRefresh;
    std::wstring m_deletionErrors;
    std::unordered_set<const CItem*> m_deletionItems;
    std::unique_ptr<CProgressDlg> m_deletionProgress;
    bool m_deletionAborted = false;
    bool m_deletionAbandoned = false;
    bool m_deletionConfirming = false;
    bool m_deleting = false;

    // The UI snapshots the settings before a scan and publishes the completed groups together.
    struct ExtensionGrouping
    {
        CExtensionGroups groups;
        std::unordered_map<std::wstring, std::wstring> categoryKeys;
    };
    static ExtensionGrouping PrepareExtensionGroups();
    void RebuildRegisteredExtensions();
    void RebuildExtensionData(ExtensionGrouping& grouping);
    void PublishExtensionGroups(ExtensionGrouping&& grouping);

    static CWinDirStatModel* s_singleton;

    std::wstring m_scanPathSpec; // A single scan target or a pipe-separated list of roots

    CItem* m_rootItem = nullptr; // The very root item
    CItem* m_zoomItem = nullptr;   // Current "zoom root"
    std::optional<std::wstring> m_highlightExtension; // An empty extension selects files without a suffix
    const SExtensionGroup* m_highlightGroup = nullptr;
    ExtensionGrouping m_grouping;
    bool m_extensionDataReady = false;
    std::unordered_set<std::wstring> m_registeredExtensions; // Snapshot of HKEY_CLASSES_ROOT extensions

    std::mutex m_extensionMutex;
    CExtensionData m_extensionData;    // Base for the extension view and cushion colors

    std::vector<CItem*> m_reselectChildStack; // Stack for the "Re-select Child"-Feature

    std::unordered_map<std::wstring, BlockingQueue<CItem*>> m_queues; // The scanning and thread queue
    std::atomic_bool m_heapMinPending = false;
    std::future<void> m_heapMinTask; // Heap cleanup that does not extend scan state
    std::jthread m_thread; // Wrapper thread so we do not occupy the UI thread
    std::vector<std::wstring> m_requestedWslDisks; // Distributions whose virtual disks the next scan opens

    // Cache selected items so command-update handlers can use a non-owning view without copies.
    LOGICAL_FOCUS m_cachedFocus{};
    std::vector<CItem*> m_cachedSelection;
    bool m_selectionCacheValid = false;

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnRefreshSelected();
    void OnRefreshAll();
    void OnSaveReport(UINT commandId) const;
    void OnLoadResults();
    void OnEditCopy();
    void OnCleanupEmptyRecycleBin() const;
    void OnUpdateCentralHandler(CCmdUI* pCmdUI);
    void OnUpdateCompressionHandler(CCmdUI* pCmdUI);
    void OnUpdateViewSpaceItem(CCmdUI* pCmdUI);
    void OnViewSpaceItem(UINT commandId);
    void OnTreeMapZoomIn();
    void OnTreeMapZoomOut();
    void OnTreeMapZoomReset();
    void OnTreeListSelect();
    void OnRemoveRoamingProfiles() const;
    void OnRemoveLocalProfiles();
    void OnDisableHibernateFile();
    void OnExecuteDiskCleanupUtility();
    void OnLaunchStorageSense();
    void OnExecuteProgramsFeatures();
    void OnExecuteDismAnalyze();
    void OnExecuteDismReset();
    void OnExecuteDism();
    void OnExplorerSelect();
    void OnCommandPromptHere();
    void OnPowerShellHere();
    void OnOpenNewInstance();
    void OnCleanupDelete(UINT id);
    void OnSearch();
    void OnUpdateUserDefinedCleanup(CCmdUI* pCmdUI);
    void OnUserDefinedCleanup(UINT id);
    void OnTreeMapSelectParent();
    void OnTreeMapReselectChild();
    void OnCleanupOpenTarget();
    void OnCleanupProperties();
    void OnComputeHash();
    void OnCleanupCompress(UINT id);
    void OnCleanupOptimizeVhd();
    void OnScanWslDisk();
    void OnCleanupSparsifyFile();
    void OnCleanupRemoveEmpty();
    void OnToolsSetDates();
    void OnScanSuspend();
    void OnScanResume();
    void OnScanStop();
    void OnContextMenuExplore(UINT nID);
    void OnRemoveShadowCopies() const;
    void OnCleanupMoveTo();
    void OnRemoveMarkOfTheWebTags();
    void OnUpdateCreateHardlink(CCmdUI* pCmdUI);
    void OnCreateHardlink();
    void OnFilterExcludeItem();
};

inline std::span<const RouteEntry> CWinDirStatModel::Routes()
{
    static constexpr std::array entries
    {
        Route::Command<&OnRefreshSelected>(ID_REFRESH_SELECTED),
        Route::Update<&OnUpdateCentralHandler>(ID_REFRESH_SELECTED),
        Route::Command<&OnRefreshAll>(ID_REFRESH_ALL),
        Route::Update<&OnUpdateCentralHandler>(ID_REFRESH_ALL),
        Route::Command<&OnLoadResults>(ID_LOAD_RESULTS),
        Route::Command<&OnSaveReport>(ID_SAVE_DUPLICATES, ID_SAVE_RESULTS),
        Route::Update<&OnUpdateCentralHandler>(ID_SAVE_DUPLICATES, ID_SAVE_RESULTS),
        Route::Command<&OnEditCopy>(ID_EDIT_COPY_CLIPBOARD),
        Route::Update<&OnUpdateCentralHandler>(ID_EDIT_COPY_CLIPBOARD),
        Route::Command<&OnCleanupEmptyRecycleBin>(ID_CLEANUP_EMPTY_BIN),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_EMPTY_BIN),
        Route::Command<&OnCleanupMoveTo>(ID_CLEANUP_MOVE_TO),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_MOVE_TO),
        Route::Update<&OnUpdateViewSpaceItem>(ID_VIEW_SHOWFREESPACE, ID_VIEW_SHOWUNKNOWN),
        Route::Command<&OnViewSpaceItem>(ID_VIEW_SHOWFREESPACE, ID_VIEW_SHOWUNKNOWN),
        Route::Command<&OnTreeMapZoomIn>(ID_TREEMAP_ZOOMIN),
        Route::Update<&OnUpdateCentralHandler>(ID_TREEMAP_ZOOMIN),
        Route::Command<&OnTreeMapZoomOut>(ID_TREEMAP_ZOOMOUT),
        Route::Update<&OnUpdateCentralHandler>(ID_TREEMAP_ZOOMOUT),
        Route::Command<&OnTreeMapZoomReset>(ID_TREEMAP_ZOOMRESET),
        Route::Update<&OnUpdateCentralHandler>(ID_TREEMAP_ZOOMRESET),
        Route::Command<&OnExplorerSelect>(ID_CLEANUP_EXPLORER_SELECT),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_EXPLORER_SELECT),
        Route::Command<&OnTreeListSelect>(ID_TREELIST_SELECT),
        Route::Command<&OnCommandPromptHere>(ID_CLEANUP_OPEN_IN_CONSOLE),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_OPEN_IN_CONSOLE),
        Route::Command<&OnPowerShellHere>(ID_CLEANUP_OPEN_IN_PWSH),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_OPEN_IN_PWSH),
        Route::Command<&OnOpenNewInstance>(ID_CLEANUP_OPEN_NEW_INSTANCE),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_OPEN_NEW_INSTANCE),
        Route::Command<&OnCleanupDelete>(ID_CLEANUP_DELETE_BIN),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_DELETE_BIN),
        Route::Command<&OnCleanupDelete>(ID_CLEANUP_DELETE),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_DELETE),
        Route::Command<&OnCleanupDelete>(ID_CLEANUP_EMPTY_FOLDER),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_EMPTY_FOLDER),
        Route::Command<&OnCleanupRemoveEmpty>(ID_CLEANUP_REMOVE_EMPTY),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_REMOVE_EMPTY),
        Route::Command<&OnRemoveShadowCopies>(ID_CLEANUP_REMOVE_SHADOW),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_REMOVE_SHADOW),
        Route::Command<&OnSearch>(ID_SEARCH),
        Route::Update<&OnUpdateCentralHandler>(ID_SEARCH),
        Route::Command<&OnExecuteDismAnalyze>(ID_CLEANUP_DISM_ANALYZE),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_DISM_ANALYZE),
        Route::Command<&OnExecuteDism>(ID_CLEANUP_DISM_NORMAL),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_DISM_NORMAL),
        Route::Command<&OnExecuteDismReset>(ID_CLEANUP_DISM_RESET),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_DISM_RESET),
        Route::Command<&OnDisableHibernateFile>(ID_CLEANUP_HIBERNATE),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_HIBERNATE),
        Route::Command<&OnRemoveRoamingProfiles>(ID_CLEANUP_REMOVE_ROAMING),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_REMOVE_ROAMING),
        Route::Command<&OnRemoveLocalProfiles>(ID_CLEANUP_REMOVE_LOCAL),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_REMOVE_LOCAL),
        Route::Command<&OnExecuteDiskCleanupUtility>(ID_CLEANUP_DISK_CLEANUP),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_DISK_CLEANUP),
        Route::Command<&OnLaunchStorageSense>(ID_CLEANUP_STORAGE_SENSE),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_STORAGE_SENSE),
        Route::Command<&OnExecuteProgramsFeatures>(ID_CLEANUP_REMOVE_PROGRAMS),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_REMOVE_PROGRAMS),
        Route::Command<&OnRemoveMarkOfTheWebTags>(ID_CLEANUP_REMOVE_MOTW),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_REMOVE_MOTW),
        Route::Update<&OnUpdateCreateHardlink>(ID_CLEANUP_CREATE_HARDLINK),
        Route::Command<&OnCreateHardlink>(ID_CLEANUP_CREATE_HARDLINK),
        Route::Update<&OnUpdateUserDefinedCleanup>(ID_USERDEFINEDCLEANUP0, ID_USERDEFINEDCLEANUP9),
        Route::Command<&OnUserDefinedCleanup>(ID_USERDEFINEDCLEANUP0, ID_USERDEFINEDCLEANUP9),
        Route::Command<&OnTreeMapSelectParent>(ID_TREEMAP_SELECT_PARENT),
        Route::Update<&OnUpdateCentralHandler>(ID_TREEMAP_SELECT_PARENT),
        Route::Command<&OnTreeMapReselectChild>(ID_TREEMAP_RESELECT_CHILD),
        Route::Update<&OnUpdateCentralHandler>(ID_TREEMAP_RESELECT_CHILD),
        Route::Command<&OnCleanupOpenTarget>(ID_CLEANUP_OPEN_SELECTED),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_OPEN_SELECTED),
        Route::Command<&OnCleanupProperties>(ID_CLEANUP_PROPERTIES),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_PROPERTIES),
        Route::Command<&OnComputeHash>(ID_COMPUTE_HASH),
        Route::Update<&OnUpdateCentralHandler>(ID_COMPUTE_HASH),
        Route::Update<&OnUpdateCompressionHandler>(ID_COMPRESS_NONE, ID_COMPRESS_LZX),
        Route::Command<&OnCleanupCompress>(ID_COMPRESS_NONE, ID_COMPRESS_LZX),
        Route::Command<&OnCleanupOptimizeVhd>(ID_CLEANUP_OPTIMIZE_VHD),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_OPTIMIZE_VHD),
        Route::Command<&OnScanWslDisk>(ID_SCAN_WSL_DISK),
        Route::Update<&OnUpdateCentralHandler>(ID_SCAN_WSL_DISK),
        Route::Command<&OnCleanupSparsifyFile>(ID_CLEANUP_SPARSIFY_FILE),
        Route::Update<&OnUpdateCentralHandler>(ID_CLEANUP_SPARSIFY_FILE),
        Route::Command<&OnToolsSetDates>(ID_TOOLS_SET_DATES),
        Route::Update<&OnUpdateCentralHandler>(ID_TOOLS_SET_DATES),
        Route::Command<&OnScanResume>(ID_SCAN_RESUME),
        Route::Update<&OnUpdateCentralHandler>(ID_SCAN_RESUME),
        Route::Command<&OnScanSuspend>(ID_SCAN_SUSPEND),
        Route::Update<&OnUpdateCentralHandler>(ID_SCAN_SUSPEND),
        Route::Command<&OnScanStop>(ID_SCAN_STOP),
        Route::Update<&OnUpdateCentralHandler>(ID_SCAN_STOP),
        Route::Update<&OnUpdateCentralHandler>(ID_POPUP_CANCEL),
        Route::Command<&OnFilterExcludeItem>(ID_FILTER_EXCLUDE_ITEM),
        Route::Update<&OnUpdateCentralHandler>(ID_FILTER_EXCLUDE_ITEM),
        Route::Command<&OnContextMenuExplore>(CONTENT_MENU_MINCMD, CONTENT_MENU_MAXCMD),
    };
    return entries;
}
