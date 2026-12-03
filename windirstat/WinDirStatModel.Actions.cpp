// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "CsvLoader.h"
#include "FileTreeView.h"
#include "FileTopControl.h"
#include "FileSearchControl.h"
#include "FilePermsControl.h"
#include "FinderBasic.h"
#include "FinderMtp.h"
#include "FinderRemote.h"
#include "FinderNtfs.h"
#include "FinderWsl.h"
#include "SearchDlg.h"
#include "ProgressDlg.h"
#include "Filtering.h"

static std::optional<std::wstring> ChooseReportPath(const CLSID& picker)
{
    // Preserve the shell's open and save defaults, including overwrite confirmation.
    const auto reports = std::format(L"{} (*.csv;*.json)", Localization::Lookup(IDS_FILE_FILTER));
    const auto all = std::format(L"{} (*.*)", Localization::Lookup(IDS_ALL_FILES));
    const COMDLG_FILTERSPEC filters[]{ { reports.c_str(), L"*.csv;*.json" }, { all.c_str(), L"*.*" } };
    CComPtr<IFileDialog> dialog;
    DWORD options = 0;
    CComPtr<IShellItem> result;
    CComHeapPtr<wchar_t> path;
    if (FAILED(dialog.CoCreateInstance(picker)) || FAILED(dialog->GetOptions(&options)) ||
        FAILED(dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_DONTADDTORECENT)) ||
        FAILED(dialog->SetFileTypes(ARRAYSIZE(filters), filters)) || FAILED(dialog->SetDefaultExtension(L"csv")) ||
        FAILED(dialog->Show(GetDialogOwner())) || FAILED(dialog->GetResult(&result)) ||
        FAILED(result->GetDisplayName(SIGDN_FILESYSPATH, &path)) || !path) return {};
    return std::wstring(path);
}

void CWinDirStatModel::OnUpdateCentralHandler(CCmdUI* pCmdUI)
{
    struct commandFilter
    {
        bool allowNone = false; // allow display when nothing is selected
        bool allowMany = false; // allow display when multiple items are selected
        bool allowEarly = false; // allow display before processing is finished
        LOGICAL_FOCUS focus = LF_NONE; // restrict which views support this selection
        ITEMTYPE typesAllow = ITF_ANY; // only display if these types are allowed (bitmask)
        bool (*extra)(CItem*) = nullptr; // extra checks
    };

    // special conditions
    static auto model = this;
    static bool (*isZoomed)(CItem*) = [](CItem*) { return Get()->IsZoomed(); };
    static bool (*canZoomIn)(CItem*) = [](CItem* i) { return i != nullptr && (i = i->IsLeaf() ? i->GetParent() : i) != nullptr && i != model->GetZoomItem() && i->TmiGetSize() > 0; };
    static bool (*canZoomOut)(CItem*) = [](CItem*) { return model->GetZoomItem() != model->GetRootItem(); };
    static bool (*parentNotNull)(CItem*) = [](CItem* i) { return i != nullptr && i->GetParent() != nullptr; };
    static bool (*reselectAvail)(CItem*) = [](CItem*) { return model->IsReselectChildAvailable(); };

    // Define item capability checks for shell and filesystem-specific commands.
    static bool (*isShellChild)(CItem*) = [](CItem* item)
    {
        // A WSL root stands for a whole distribution, like a drive, so it is never deleted or moved as a folder
        return item != nullptr && !item->IsRootItem() && !item->IsMtpRoot() && !item->IsWslRoot() &&
            item->HasShellIdentity();
    };
    static bool (*isDeletable)(CItem*) = [](CItem* item)
    {
        if (item != nullptr && item->IsTypeOrFlag(ITF_REMOTE)) return !item->IsScanRoot();
        return isShellChild(item);
    };
    static bool (*canEmptyFolder)(CItem*) = [](CItem* item)
    {
        return isDeletable(item) && !item->IsTypeOrFlag(ITRP_SYMLINK, ITRP_MOUNT, ITRP_JUNCTION) &&
            !(item->IsTypeOrFlag(ITF_WSL) && item->GetIndex() == FinderWsl::MountIndex);
    };
    static bool (*hasShellIdentity)(CItem*) = [](CItem* item)
    {
        return item != nullptr && item->HasShellIdentity();
    };
    static bool (*filesystemOnly)(CItem*) = [](CItem* item)
    {
        if (item == nullptr) item = model->GetRootItem();
        return item != nullptr && item->SupportsFilesystemApis();
    };
    static bool (*isRefreshable)(CItem*) = [](CItem* item)
    {
        if (item != nullptr && item->IsTypeOrFlag(ITF_REMOTE)) return !item->IsTypeOrFlag(IT_FILE);
        return item != nullptr && (!item->IsTypeOrFlag(ITF_MTP) ||
            (item->HasShellIdentity() && !item->IsTypeOrFlag(IT_FILE)));
    };
    static bool (*hasRecycleBin)(CItem*) = [](CItem* i)
    {
        return i != nullptr && i->SupportsFilesystemApis() && !i->IsRootItem() && IsLocalDrive(i->GetPath());
    };
    static bool (*isResumable)(CItem*) = [](CItem*) { return CMainFrame::Get()->IsScanSuspended(); };
    static bool (*isSuspendable)(CItem*) = [](CItem*) { return model->HasRootItem() && !model->IsRootDone() && !CMainFrame::Get()->IsScanSuspended(); };
    static bool (*isStoppable)(CItem*) = [](CItem*) { return model->HasRootItem() && !model->IsRootDone(); };
    static bool (*isHibernate)(CItem*) = [](CItem*) { return IsElevationActive() && IsHibernateEnabled(); };
    static bool (*isElevated)(CItem*) = [](CItem*) { return IsElevationActive(); };
    static bool (*isElevationPossible)(CItem*) = [](CItem*) { return IsElevationPossible(); };
    static bool (*isDupeTabVisible)(CItem*) = [](CItem*)
    {
        return CMainFrame::Get()->GetFileTabbedView()->IsTabVisible(FileTab::Duplicates);
    };
    static bool (*isPermsTabVisible)(CItem*) = [](CItem*)
    {
        return CMainFrame::Get()->GetFileTabbedView()->IsTabVisible(FileTab::Permissions);
    };
    static bool (*hasSearchResults)(CItem*) = [](CItem*) { return CFileSearchControl::Get()->HasResults(); };
    static bool (*isDriveOrDirOrFile)(CItem*) = [](CItem* i) { return i != nullptr && i->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY, IT_FILE); };
    static bool (*isVhdFile)(CItem*) = [](CItem* i)
    {
        return i != nullptr && i->SupportsFilesystemApis() && !i->IsTypeOrFlag(ITF_WSL) && IsElevationActive() &&
            (!i->IsTypeOrFlag(IT_FILE) || i->HasExtension(L".vhdx"));
    };
    static bool (*isWslDisk)(CItem*) = [](CItem* i)
    {
        return i != nullptr && i->SupportsFilesystemApis() && !i->IsTypeOrFlag(ITF_WSL) &&
            i->HasExtension(L".vhdx") && FinderWsl::FindDistroByVhd(i->GetPath()).has_value();
    };
    static bool (*isStorageSenseAvailable)(CItem*) = [](CItem*) { return IsStorageSenseAvailable(); };
    static constexpr ITEMTYPE shellTypes = IT_MYCOMPUTER | IT_DRIVE | IT_DIRECTORY | IT_FILE;

    // Map each command to its selection rules and shell or filesystem capability requirements.
    static std::unordered_map<UINT, const commandFilter> filters
    {
        // ID                           none   many   early  focus        types
        { ID_CLEANUP_DELETE,          { false, true,  false, LF_NONE,     IT_DIRECTORY | IT_FILE, isDeletable } },
        { ID_CLEANUP_DELETE_BIN,      { false, true,  false, LF_NONE,     IT_DIRECTORY | IT_FILE, hasRecycleBin } },
        { ID_CLEANUP_DISK_CLEANUP,    { true,  true,  false, LF_NONE,     ITF_ANY, isElevationPossible } },
        { ID_CLEANUP_STORAGE_SENSE,   { true,  true,  false, LF_NONE,     ITF_ANY, isStorageSenseAvailable } },
        { ID_CLEANUP_MOVE_TO,         { false, true,  false, LF_NONE,     IT_DIRECTORY | IT_FILE, isShellChild } },
        { ID_CLEANUP_REMOVE_PROGRAMS, { true,  true,  false, LF_NONE,     ITF_ANY } },
        { ID_CLEANUP_DISM_ANALYZE,    { true,  true,  true,  LF_NONE,     ITF_ANY, isElevationPossible } },
        { ID_CLEANUP_DISM_NORMAL,     { true,  true,  false, LF_NONE,     ITF_ANY, isElevationPossible } },
        { ID_CLEANUP_DISM_RESET,      { true,  true,  false, LF_NONE,     ITF_ANY, isElevationPossible } },
        { ID_CLEANUP_EMPTY_BIN,       { true,  true,  false, LF_NONE,     ITF_ANY } },
        { ID_CLEANUP_EMPTY_FOLDER,    { true,  true,  false, LF_NONE,     IT_DIRECTORY, canEmptyFolder } },
        { ID_CLEANUP_REMOVE_EMPTY,    { false, true,  false, LF_FILETREE, IT_DRIVE | IT_DIRECTORY, filesystemOnly } },
        { ID_CLEANUP_SEARCH_EMPTY,    { false, true,  false, LF_FILETREE, IT_DRIVE | IT_DIRECTORY, filesystemOnly } },
        { ID_CLEANUP_EXPLORER_SELECT, { false, true,  true,  LF_NONE,     IT_DIRECTORY | IT_FILE, hasShellIdentity } },
        { ID_CLEANUP_HIBERNATE,       { true,  true,  false, LF_NONE,     ITF_ANY, isHibernate } },
        { ID_CLEANUP_OPEN_IN_CONSOLE, { false, true,  true,  LF_NONE,     IT_DRIVE | IT_DIRECTORY | IT_FILE, filesystemOnly } },
        { ID_CLEANUP_OPEN_IN_PWSH,    { false, true,  true,  LF_NONE,     IT_DRIVE | IT_DIRECTORY | IT_FILE, filesystemOnly } },
        { ID_CLEANUP_OPEN_NEW_INSTANCE, { false, true,  true,  LF_NONE,     IT_DRIVE | IT_DIRECTORY, filesystemOnly } },
        { ID_CLEANUP_OPEN_SELECTED,   { false, true,  true,  LF_NONE,     shellTypes, hasShellIdentity } },
        { ID_CLEANUP_PROPERTIES,      { false, true,  true,  LF_NONE,     shellTypes, hasShellIdentity } },
        { ID_CLEANUP_OPTIMIZE_VHD,    { false, true,  false, LF_NONE,     IT_DRIVE | IT_DIRECTORY | IT_FILE, isVhdFile } },
        { ID_CLEANUP_REMOVE_LOCAL,    { true,  true,  false, LF_NONE,     ITF_ANY, isElevated } },
        { ID_CLEANUP_REMOVE_MOTW,     { false, true,  false, LF_NONE,     IT_DRIVE | IT_DIRECTORY | IT_FILE, filesystemOnly } },
        { ID_CLEANUP_SPARSIFY_FILE,   { false, true,  false, LF_NONE,     IT_FILE, filesystemOnly } },
        { ID_CLEANUP_REMOVE_ROAMING,  { true,  true,  false, LF_NONE,     ITF_ANY, isElevated } },
        { ID_CLEANUP_REMOVE_SHADOW,   { true,  true,  false, LF_NONE,     ITF_ANY, isElevated } },
        { ID_COMPRESS_LZNT1,          { false, true,  false, LF_NONE,     IT_DIRECTORY | IT_FILE, filesystemOnly } },
        { ID_COMPRESS_LZX,            { false, true,  false, LF_NONE,     IT_DIRECTORY | IT_FILE, filesystemOnly } },
        { ID_COMPRESS_NONE,           { false, true,  false, LF_NONE,     IT_DIRECTORY | IT_FILE, filesystemOnly } },
        { ID_COMPRESS_XPRESS16K,      { false, true,  false, LF_NONE,     IT_DIRECTORY | IT_FILE, filesystemOnly } },
        { ID_COMPRESS_XPRESS4K,       { false, true,  false, LF_NONE,     IT_DIRECTORY | IT_FILE, filesystemOnly } },
        { ID_COMPRESS_XPRESS8K,       { false, true,  false, LF_NONE,     IT_DIRECTORY | IT_FILE, filesystemOnly } },
        { ID_COMPUTE_HASH,            { false, false, true,  LF_NONE,     IT_FILE, hasShellIdentity } },
        { ID_EDIT_COPY_CLIPBOARD,     { false, true,  true,  LF_NONE,     IT_DRIVE | IT_DIRECTORY | IT_FILE } },
        { ID_FILTER,                  { true,  true,  true,  LF_NONE,     ITF_ANY } },
        { ID_FILTER_EXCLUDE_ITEM,     { false, true,  false, LF_NONE,     ITF_ANY, isDriveOrDirOrFile } },
        { ID_POPUP_CANCEL,            { true,  true,  true,  LF_NONE,     ITF_ANY } },
        { ID_REFRESH_ALL,             { true,  true,  false, LF_NONE,     ITF_ANY } },
        { ID_REFRESH_SELECTED,        { false, true,  false, LF_NONE,     shellTypes, isRefreshable } },
        { ID_SAVE_DUPLICATES,         { true,  true,  false, LF_NONE,     ITF_ANY, isDupeTabVisible } },
        { ID_SAVE_PERMISSIONS,        { true,  true,  false, LF_NONE,     ITF_ANY, isPermsTabVisible } },
        { ID_SAVE_RESULTS,            { true,  true,  false, LF_NONE,     ITF_ANY } },
        { ID_SCAN_RESUME,             { true,  true,  true,  LF_NONE,     ITF_ANY, isResumable } },
        { ID_SCAN_STOP,               { true,  true,  true,  LF_NONE,     ITF_ANY, isStoppable } },
        { ID_SCAN_WSL_DISK,           { false, true,  false, LF_NONE,     IT_FILE, isWslDisk } },
        { ID_SCAN_SUSPEND,            { true,  true,  true,  LF_NONE,     ITF_ANY, isSuspendable } },
        { ID_SEARCH,                  { true,  true,  false, LF_NONE,     ITF_ANY } },
        { ID_SEARCH_SELECT_ALL,       { true,  true,  false, LF_NONE,     ITF_ANY, hasSearchResults } },
        { ID_TOOLS_SET_DATES,         { true,  true,  false, LF_FILETREE, IT_DRIVE | IT_DIRECTORY, filesystemOnly } },
        { ID_TREEMAP_RESELECT_CHILD,  { true,  true,  false, LF_FILETREE, ITF_ANY, reselectAvail } },
        { ID_TREEMAP_SELECT_PARENT,   { false, false, false, LF_FILETREE, ITF_ANY, parentNotNull } },
        { ID_TREEMAP_ZOOMRESET,       { true,  true,  false, LF_FILETREE, ITF_ANY, isZoomed } },
        { ID_TREEMAP_ZOOMIN,          { false, false, false, LF_FILETREE, IT_MYCOMPUTER | IT_DRIVE | IT_DIRECTORY | IT_FILE, canZoomIn } },
        { ID_TREEMAP_ZOOMOUT,         { true,  true,  false, LF_FILETREE, ITF_ANY, canZoomOut } },
        { ID_VIEW_SHOWFREESPACE,      { true,  true,  false, LF_NONE,     ITF_ANY } },
        { ID_VIEW_SHOWUNKNOWN,        { true,  true,  false, LF_NONE,     ITF_ANY } }
    };

    const auto it = filters.find(pCmdUI->m_nID);
    if (it == filters.end())
    {
        assert(false);
        return;
    }

    const auto& [allowNone, allowMany, allowEarly, focus, typesAllow, extra] = it->second;
    bool allow = focus == LF_NONE || CMainFrame::Get()->GetLogicalFocus() == focus;
    allow &= allowEarly || IsScanSettled();
    if (!allow) { pCmdUI->Enable(false); return; }

    const auto items = !allowNone || extra != nullptr ?
        GetSelectedItemsView() : std::span<CItem* const>{};
    allow &= allowNone || !items.empty();

    // File tree commands count rows, so a <Files> row counts once however many files it lists
    allow &= allowMany || (focus == LF_FILETREE ? CFileTreeControl::Get()->GetSelectedCount() : items.size()) <= 1;
    if (items.empty() && extra != nullptr) allow &= extra(nullptr);
    for (const auto& item : items)
    {
        if (!allow) break;
        allow &= typesAllow == ITF_ANY || (!item->IsTypeOrFlag(ITF_RESERVED) && item->IsTypeOrFlag(typesAllow));
        allow &= extra == nullptr || extra(item);
    }
    pCmdUI->Enable(allow);
}

void CWinDirStatModel::OnUpdateCompressionHandler(CCmdUI* pCmdUI)
{
    // Defer to standard update handler for initial value
    OnUpdateCentralHandler(pCmdUI);
    if (!pCmdUI->enabled) return;

    // See if each selected volume supports available compression options; resolving a volume is slow per item
    std::unordered_set<const CItem*> volumes;
    for (const auto& item : GetSelectedItemsView())
    {
        if (const CItem* volume = item->GetVolumeRoot(); volumes.insert(volume).second &&
            !CompressFileAllowed(volume->GetPath(), CompressionIdToAlg(pCmdUI->m_nID))) return pCmdUI->Enable(false);
    }
}

void CWinDirStatModel::OnFilterExcludeItem()
{
    StopScanningEngine();
    const auto& selected = GetAllSelected();
    for (const auto* item : selected)
    {
        const bool isFile = item->IsTypeOrFlag(IT_FILE);
        std::wstring value = isFile ? item->GetName() : item->GetPath();

        // Regex filters must read the selected name literally.
        value = EscapeGlobLiteral(value);
        if (COptions::FilteringUseRegex) value = GlobToRegex(value);
        std::wstring& current = isFile ?
            COptions::FilteringExcludeFiles.Obj() : COptions::FilteringExcludeDirs.Obj();
        if (!current.empty() && current.back() != L'\n') current += L"\r\n";
        current += value;
    }

    CFiltering::CompileFilters();
    RefreshItem(selected);
}

void CWinDirStatModel::OnCleanupSparsifyFile()
{
    // Only sparsify files (no recursion)
    const auto& itemsSelected = GetAllSelected();

    // Calculate total progress aligned to MiB for progress dialog
    ULONGLONG totalProgress = 0;
    for (const auto* item : itemsSelected)
    {
        totalProgress += (item->GetSizeLogical() + wds::Mi - 1) / wds::Mi;
    }

    CProgressDlg(totalProgress, CProgressDlg::Flags::PercentageOnly, GetMainWindow(), [&](CProgressDlg* pdlg)
    {
        for (const auto* item : itemsSelected)
        {
            if (pdlg->IsCancelled()) break;

            if (!SparsifyFile(item->GetPathLong(), pdlg))
            {
                if (!pdlg->IsCancelled()) DisplayError(TranslateError());
            }
        }
    }).ShowModal();

    RefreshItem(itemsSelected);
}

void CWinDirStatModel::OnRefreshSelected()
{
    // Optimize refresh selected when done on root item
    const auto& selected = GetAllSelected();
    if (selected.size() == 1 && selected.front() == GetRootItem() && !SearchListHasFocus()) OnRefreshAll();
    else RefreshItem(selected);
}

void CWinDirStatModel::OnRefreshAll()
{
    StartScan(Get()->GetScanPathSpec());
}

static bool WriteReport(const UINT commandId, const std::wstring& path, const bool quiet)
{
    auto* root = CWinDirStatModel::Get()->GetRootItem();
    if (!root) return false;

    // Interactive exports use the displayed rows. Quiet scans must first finish collecting them.
    switch (commandId)
    {
        case ID_SAVE_RESULTS:
            return SaveResults(path, root);
        case ID_SAVE_DUPLICATES:
        {
            if (quiet) CMainFrame::Get()->InvokeInMessageThread([] { CFileDupeControl::Get()->SortItems(); });
            const auto* duplicates = CFileDupeControl::Get()->GetRootItem();
            return duplicates && SaveDuplicates(path, duplicates);
        }
        case ID_SAVE_PERMISSIONS:
        {
            if (!quiet) return SavePermissions(path, CFilePermsControl::Get()->GetPermItems());
            const auto rows = CFilePermsControl::ScanTree(root);
            const auto items = rows | std::views::transform(&std::unique_ptr<CItemPerm>::get)
                | std::ranges::to<std::vector>();
            return SavePermissions(path, items);
        }
        default:
            return false;
    }
}

void CWinDirStatModel::OnSaveReport(const UINT commandId) const
{
    const auto path = ChooseReportPath(CLSID_FileSaveDialog);
    if (!path) return;
    bool saved = false;
    const auto result = CProgressDlg(0, CProgressDlg::Flags::NoCancel, GetMainWindow(), [&](CProgressDlg*)
    {
        saved = WriteReport(commandId, *path, false);
    }).ShowModal();
    if (result == IDOK && !saved) DisplayError(*path + L"\n\n" + TranslateError(ERROR_WRITE_FAULT));
}

void CWinDirStatModel::OnLoadResults()
{
    // Request the file path from the user
    const auto path = ChooseReportPath(CLSID_FileOpenDialog);
    if (!path) return;

    CItem* newroot = nullptr;
    CProgressDlg(0, CProgressDlg::Flags::NoCancel, GetMainWindow(), [&](CProgressDlg*)
    {
        newroot = LoadResults(*path);
    }).ShowModal();

    if (newroot != nullptr) Get()->OpenLoadedScan(newroot);
}

void CWinDirStatModel::OnEditCopy()
{
    // create concatenated paths
    std::wstring paths;
    for (const auto & item : GetAllSelected())
    {
        if (!paths.empty()) paths += L"\r\n";
        paths += item->GetPath();
    }

    if (!CMainFrame::Get()->CopyTextToClipboard(paths)) DisplayError(TranslateError());
}

void CWinDirStatModel::OnCleanupEmptyRecycleBin() const
{
    if (!ConfirmOperation(IDS_MENU_EMPTY_BIN, COptions::ShowEmptyRecycleBinPrompt)) return;

    CProgressDlg(0, CProgressDlg::Flags::NoCancel, GetMainWindow(), [](CProgressDlg*)
    {
        SHEmptyRecycleBin(GetMainWindowHandle(), nullptr,
            SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI | SHERB_NOSOUND);
    }).ShowModal();

    // Refresh the Recycle Bin folders visible in the scan.
    CItem* root = GetRootItem();
    if (root == nullptr) return;
    const auto roots = root->IsTypeOrFlag(IT_MYCOMPUTER) ? std::span(root->GetChildren()) :
        std::span<CItem* const>(&root, 1);
    std::vector<CItem*> refresh;
    for (const CItem* item : roots)
    {
        if (CItem* bin = item->FindRecyclerItem()) refresh.push_back(bin);
    }
    if (!refresh.empty()) Get()->StartScanningEngine(std::move(refresh));
}

void CWinDirStatModel::OnRemoveShadowCopies() const
{
    ULONGLONG count = 0, bytesUsed = 0;
    QueryShadowCopies(count, bytesUsed);
    if (count == 0 || !ConfirmOperation(IDS_MENU_REMOVE_SHADOW, COptions::ShowRemoveShadowCopiesPrompt)) return;

    CProgressDlg(count, CProgressDlg::Flags::None, GetMainWindow(), [](CProgressDlg* pdlg)
    {
        RemoveWmiInstances(L"Win32_ShadowCopy", pdlg);
    }).ShowModal();

    GetRootItem()->UpdateSpaceItems();
}

void CWinDirStatModel::OnUpdateViewSpaceItem(CCmdUI* pCmdUI)
{
    OnUpdateCentralHandler(pCmdUI);
    pCmdUI->SetCheck(pCmdUI->m_nID == ID_VIEW_SHOWFREESPACE ? COptions::ShowFreeSpace : COptions::ShowUnknown);
}

void CWinDirStatModel::OnViewSpaceItem(const UINT commandId)
{
    const bool freeSpace = commandId == ID_VIEW_SHOWFREESPACE;
    auto& visible = freeSpace ? COptions::ShowFreeSpace : COptions::ShowUnknown;
    const ITEMTYPE type = freeSpace ? IT_FREESPACE : IT_UNKNOWN;
    for (CItem* root : GetRootItem()->GetSpaceItems())
    {
        if (!visible) root->CreateSpaceItem(type);
        else if (auto child = root->FindChildByType(type))
        {
            if (GetZoomItem() == child) m_zoomItem = root;
            root->RemoveSpaceItem(child);
        }
    }

    // Recalculate totals and refresh the graph with the new setting.
    visible = !visible;
    StartScanningEngine({});
}

void CWinDirStatModel::OnTreeMapZoomIn()
{
    // A <Files> row zooms to its folder, as its files do
    auto* item = CFileTreeControl::Get()->GetFirstSelectedItem<CItem>();
    if (item != nullptr && !item->IsTypeOrFlag(IT_FILES_NODE)) item = item->GetLinkedItem();
    if (item != nullptr)
    {
        SetZoomItem(item->IsRootItem() ? GetRootItem() :
            item->IsTypeOrFlag(IT_FILE, IT_FILES_NODE) ? item->GetParent() : item);
        if (!CMainFrame::Get()->IsVisualizationShown())
            CMainFrame::Get()->RestoreVisualizationPane(true);
    }
}

void CWinDirStatModel::OnTreeMapZoomOut()
{
    const CItem* zoomItem = GetZoomItem();
    if (zoomItem != nullptr && zoomItem->GetParent() != nullptr)
    {
        SetZoomItem(zoomItem->GetParent());
        if (!CMainFrame::Get()->IsVisualizationShown())
            CMainFrame::Get()->RestoreVisualizationPane(true);
    }
}

void CWinDirStatModel::OnTreeMapZoomReset()
{
    if (IsZoomed())
    {
        SetZoomItem(GetRootItem());
    }
}

const CItem* CWinDirStatModel::GetTreeSelectionTarget() const
{
    auto* source = GetFocusControl();
    if (source == CFileTreeControl::Get() || !source->IsWindowVisible() || !IsScanSettled()) return nullptr;
    auto* row = source->GetFirstSelectedItem();
    if (row == nullptr) return nullptr;

    // Watcher events can refer to paths missing from the scan.
    const auto* item = source == CFileWatcherControl::Get() ?
        GetRootItem()->FindItemByPath(static_cast<CWatcherItem*>(row)->GetPath()) : row->GetLinkedItem();
    return item && item->IsTypeOrFlag(IT_DIRECTORY, IT_FILE) && !item->IsTypeOrFlag(ITF_RESERVED) ? item : nullptr;
}

void CWinDirStatModel::OnTreeListSelect()
{
    const auto* item = GetTreeSelectionTarget();
    if (item == nullptr) return;

    // Reveal the selected result and start a new navigation path.
    ClearReselectChildStack();
    CMainFrame::Get()->MoveFocus(LF_FILETREE);
    auto* tree = CFileTreeControl::Get();
    tree->ExpandPathToItem(item);
    tree->SelectItem(item, true, true, true);
    NotifyPanes(MODEL_CHANGE_SELECTION_REFRESH);
}

void CWinDirStatModel::OnExplorerSelect()
{
    // Group child PIDLs by shell parent so each containing folder opens once.
    using PidlHolder = SmartPointer<PIDLIST_ABSOLUTE, decltype(&CoTaskMemFree)>;
    struct SelectionGroup
    {
        PCIDLIST_ABSOLUTE parent;
        std::vector<PCUITEMID_CHILD> children;
    };

    std::vector<PidlHolder> pidls;
    std::vector<SelectionGroup> groups;

    // Resolve each selected item and retain its parent and child PIDLs through shell invocation.
    for (const auto* item : GetAllSelected())
    {
        PidlHolder absolute(CoTaskMemFree, CreateShellPidl(item));
        PidlHolder parent(CoTaskMemFree, absolute != nullptr ? ILCloneFull(absolute) : nullptr);
        if (parent == nullptr || !ILRemoveLastID(parent)) continue;

        auto group = std::ranges::find_if(groups, [&](const SelectionGroup& candidate)
        {
            return ILIsEqual(candidate.parent, parent);
        });
        if (group == groups.end())
        {
            groups.push_back({ parent, {} });
            pidls.emplace_back(CoTaskMemFree, parent.Detach());
            group = std::prev(groups.end());
        }

        group->children.push_back(ILFindLastID(absolute));
        pidls.emplace_back(CoTaskMemFree, absolute.Detach());
    }

    // Open every resolved parent folder with all of its selected children highlighted.
    for (auto& group : groups)
    {
        (void) SHOpenFolderAndSelectItems(group.parent, static_cast<UINT>(group.children.size()),
            group.children.data(), 0);
    }
}

void CWinDirStatModel::OnCommandPromptHere()
{
    // accumulate a unique set of paths
    const auto& items = GetAllSelected();
    std::unordered_set<std::wstring>paths;
    for (const auto& item : items)
    {
        paths.insert(item->GetFolderPath());
    }

    // launch a command prompt for each path
    const std::wstring cmd = GetCOMSPEC();
    for (const auto& path : paths)
    {
        // If using command prompt, use pushd to force a drive mount
        std::wstring uncmod = path.starts_with(L"\\\\") ? std::format(L"&& PUSHD \"{}\" && CLS", path) : L"";
        std::wstring params = std::format(L"/K TITLE {} - \"{}\" {}", wds::strWinDirStat, path, uncmod);

        // Launch command prompt
        ShellExecuteWrapper(cmd, params, L"open", GetMainWindowHandle(), path);
    }
}

void CWinDirStatModel::OnPowerShellHere()
{
    // locate PWSH
    static std::wstring pwsh(MAX_PATH, L'\0');
    if (!pwsh.front()) for (const auto exe : { L"pwsh.exe", L"powershell.exe" })
    {
        if (SearchPath(nullptr, exe, nullptr,
            static_cast<DWORD>(pwsh.size()), pwsh.data(), nullptr) > 0)
        {
            pwsh.resize(wcslen(pwsh.data()));
            break;
        }
    }

    // accumulate a unique set of paths
    const auto& items = GetAllSelected();
    std::unordered_set<std::wstring>paths;
    for (const auto& item : items)
    {
        paths.insert(item->GetFolderPath());
    }

    // launch a command prompt for each path
    for (const auto& path : paths)
    {
        ShellExecuteWrapper(pwsh, L"", L"open", GetMainWindowHandle(), path);
    }
}

void CWinDirStatModel::OnOpenNewInstance()
{
    // Pass each distinct folder as a separate argument to a single process.
    std::wstring params;
    std::unordered_set<std::wstring> seen;
    for (const auto* item : GetSelectedItemsView())
    {
        if (!item->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY) || item->IsTypeOrFlag(ITF_RESERVED) ||
            !item->SupportsFilesystemApis()) return;

        const auto [path, inserted] = seen.insert(item->GetPath());
        if (!inserted) continue;
        if (!params.empty()) params += L' ';
        params += QuoteArgument(*path);
    }
    if (params.empty()) return;

    PersistedSetting::WritePersistedProperties();
    ShellExecuteWrapper(GetAppFileName(), params, L"open", GetMainWindowHandle());
}

void CWinDirStatModel::OnCleanupMoveTo()
{
    const auto& items = GetAllSelected();
    if (items.empty()) return;

    // Show folder browser dialog to get destination directory
    const auto destination = CDialog::PickFolder();
    if (!destination) return;
    const std::wstring& destFolder = *destination;

    // Verify destination exists
    if (!FolderExists(destFolder)) return;

    // Queue the move of the whole selection; our dialog can cancel while the items resolve
    const auto prepare = [&](const HWND owner, const DWORD flags, CProgressDlg* progress) -> CComPtr<IFileOperation>
    {
        CComPtr<IShellItem> target;
        auto operation = CreateFileOperation(owner, flags);
        const auto selection = operation ? CreateShellItemArray(items, progress) : nullptr;
        if (selection == nullptr || FAILED(SHCreateItemFromParsingName(destFolder.c_str(), nullptr,
            IID_PPV_ARGS(&target))) || FAILED(operation->MoveItems(selection, target))) return {};
        return operation;
    };
    constexpr DWORD flags = FOFX_SHOWELEVATIONPROMPT | FOF_NOCONFIRMATION;
    if (COptions::ShowMicrosoftProgress)
    {
        // Microsoft's dialogs show the move; the shell pumps messages meanwhile, so block commands until refreshed
        const HWND mainWindow = GetMainWindowHandle();
        EnableWindow(mainWindow, false);
        if (const auto operation = prepare(mainWindow, flags, nullptr)) operation->PerformOperations();
        EnableWindow(mainWindow, true);
    }
    else CProgressDlg(0, CProgressDlg::Flags::None, GetMainWindow(), [&](CProgressDlg* pdlg)
    {
        // Initialize an STA for the shell file operation on this worker thread
        const ComApartmentScope com;
        constexpr DWORD silent = flags | FOF_NO_UI;
        if (const auto operation = com ? prepare(*pdlg, silent, pdlg) : nullptr)
            PerformFileOperation(operation, silent, *pdlg);
    }).ShowModal();

    // Refresh the parent items of the moved files
    std::vector<CItem*> refresh;
    for (const auto& item : items)
    {
        if (item->GetParent() != nullptr &&
            !std::ranges::contains(refresh, item->GetParent()))
        {
            refresh.push_back(item->GetParent());
        }
    }

    // Add in destination directory as a refresh location if present
    if (const auto destItem = GetRootItem()->FindItemByPath(destFolder); destItem != nullptr)
    {
        refresh.push_back(destItem);
    }

    if (!refresh.empty())
    {
        RefreshItem(refresh);
    }
}

void CWinDirStatModel::OnSearch()
{
    SearchDlg search;
    search.ShowModal();
}

void CWinDirStatModel::OnSearchSelectAll()
{
    // Skip when there are no results
    if (!CFileSearchControl::Get()->HasResults()) return;

    // Focus the results for Delete and Recycle
    CMainFrame::Get()->GetFileTabbedView()->SetActiveTab(FileTab::Search);
    CMainFrame::Get()->MoveFocus(LF_SEARCHLIST);
    CFileSearchControl::Get()->SelectAllResults();
}

void CWinDirStatModel::OnDisableHibernateFile()
{
    if (!ConfirmOperation(IDS_MENU_DISABLE_HIBERNATE, COptions::ShowDisableHibernatePrompt)) return;

    DisableHibernate();

    // See if there is a hibernate file on any drive to refresh
    std::vector<CItem*> refresh;
    for (const auto& drive : GetRootItem()->GetDriveItems())
    {
        for (const auto& child : drive->GetChildren())
        {
            if (_wcsicmp(child->GetNameView().data(), L"hiberfil.sys") == 0)
            {
                refresh.push_back(child);
            }
        }
    }
    if (!refresh.empty()) StartScanningEngine(std::move(refresh));
}

void CWinDirStatModel::OnRemoveRoamingProfiles() const
{
    RemoveLocalProfiles(L"RoamingConfigured = TRUE");
}

void CWinDirStatModel::OnRemoveLocalProfiles()
{
    RemoveLocalProfiles(L"RoamingConfigured = FALSE AND Loaded = FALSE AND Special = FALSE");
}

void CWinDirStatModel::RemoveLocalProfiles(const std::wstring_view whereClause) const
{
    auto paths = QueryWmiStringProperty(L"Win32_UserProfile", L"LocalPath", whereClause.data());
    if (paths.empty()) return;

    const auto profileCount = paths.size();
    const auto result = CMessageBoxDlg::Show(Localization::Lookup(IDS_DELETE_WARNING), std::move(paths),
        {}, false, MB_YESNO | MB_ICONWARNING, GetMainWindow(), { 600, 400 },
        Localization::Lookup(IDS_DELETE_TITLE));
    if (result.nID != IDYES) return;

    CProgressDlg(profileCount, CProgressDlg::Flags::None, GetMainWindow(), [&](CProgressDlg* pdlg)
    {
        RemoveWmiInstances(L"Win32_UserProfile", pdlg, whereClause.data());
    }).ShowModal();

    GetRootItem()->UpdateSpaceItems();
    CComHeapPtr<wchar_t> profilePath;
    if (SHGetKnownFolderPath(FOLDERID_UserProfiles, 0, nullptr, &profilePath) == S_OK && profilePath)
    {
        if (CItem* profileItem = GetRootItem()->FindItemByPath(static_cast<wchar_t*>(profilePath));
            profileItem != nullptr)
        {
            RefreshItem(profileItem);
        }
    }
}

void CWinDirStatModel::OnExecuteDiskCleanupUtility()
{
    ShellExecuteWrapper(L"CLEANMGR.EXE");
}

void CWinDirStatModel::OnLaunchStorageSense()
{
    ShellExecuteWrapper(L"ms-settings:storagesense");
}

void CWinDirStatModel::OnExecuteProgramsFeatures()
{
    ShellExecuteWrapper(L"appwiz.cpl");
}

void CWinDirStatModel::OnExecuteDismAnalyze()
{
    ExecuteCommandInConsole(L"DISM.EXE /Online /Cleanup-Image /AnalyzeComponentStore", L"DISM");
}

void CWinDirStatModel::OnExecuteDismReset()
{
    if (!ConfirmOperation(IDS_MENU_DISM, COptions::ShowDismResetPrompt, L"/StartComponentCleanup /ResetBase")) return;

    ExecuteCommandInConsole(L"DISM.EXE /Online /Cleanup-Image /StartComponentCleanup /ResetBase", L"DISM");
}

void CWinDirStatModel::OnExecuteDism()
{
    if (!ConfirmOperation(IDS_MENU_DISM, COptions::ShowDismCleanupPrompt, L"/StartComponentCleanup")) return;

    ExecuteCommandInConsole(L"DISM.EXE /Online /Cleanup-Image /StartComponentCleanup", L"DISM");
}

void CWinDirStatModel::OnUpdateUserDefinedCleanup(CCmdUI* pCmdUI)
{
    pCmdUI->Enable(CanRunUserDefinedCleanup(pCmdUI->m_nID - ID_USERDEFINEDCLEANUP0));
}

void CWinDirStatModel::OnUserDefinedCleanup(const UINT id)
{
    RunUserDefinedCleanup(id - ID_USERDEFINEDCLEANUP0);
}

void CWinDirStatModel::RunUserDefinedCleanup(const size_t index)
{
    if (!CanRunUserDefinedCleanup(index)) return;

    auto* udc = &COptions::UserDefinedCleanups[index];
    const auto items = GetAllSelected();
    std::wstring detail = udc->Title.Obj();
    if (udc->RecurseIntoSubdirectories)
        detail = std::format(L"{}; {}", detail, GetLocalizedMenuText(IDS_PAGE_CLEANUPS_RECURSE));
    if (!ConfirmOperation(IDS_USER_DEFINED_CLEANUP, udc->AskForConfirmation, items, detail)) return;

    std::vector<CItem*> refreshQueue;
    for (const auto & item : items)
    {
        try
        {
            PerformUserDefinedCleanup(udc, item);
            RefreshAfterUserDefinedCleanup(udc, item, refreshQueue);
        }
        catch (...)
        {
            // error would have been displayed already
        }
    }

    // process refresh queue
    if (!refreshQueue.empty()) RefreshItem(refreshQueue);
}

void CWinDirStatModel::OnTreeMapSelectParent()
{
    // A <Files> row selects its folder and is the child to reselect
    auto* item = CFileTreeControl::Get()->GetFirstSelectedItem<CItem>();
    if (item != nullptr && !item->IsTypeOrFlag(IT_FILES_NODE)) item = item->GetLinkedItem();
    if (item == nullptr || item->GetParent() == nullptr) return;

    PushReselectChild(item);
    CFileTreeControl::Get()->SelectItem(item->GetParent(), true, true, true);
    NotifyPanes(MODEL_CHANGE_SELECTION_REFRESH);
}

void CWinDirStatModel::OnTreeMapReselectChild()
{
    const CItem* item = PopReselectChild();
    if (item == nullptr) return;

    CFileTreeControl::Get()->ExpandPathToItem(item); // ensure item is visible before selecting
    CFileTreeControl::Get()->SelectItem(item, true, true, true);
    NotifyPanes(MODEL_CHANGE_SELECTION_REFRESH);
}

void CWinDirStatModel::OnCleanupOpenTarget()
{
    // A <Files> row opens its folder rather than every file it lists
    if (GetFocusControl() == CFileTreeControl::Get())
    {
        for (CItem* row : CFileTreeControl::Get()->GetAllSelected<CItem>(true))
            OpenItem(row->IsTypeOrFlag(IT_FILES_NODE) ? row->GetParent() : row->GetLinkedItem());
        return;
    }

    for (const auto & item : GetAllSelected())
    {
        OpenItem(item);
    }
}

void CWinDirStatModel::OnCleanupProperties()
{
    const auto& selected = GetAllSelected();

    // Open every property sheet individually when the selection contains virtual This PC and MTP items.
    if (std::ranges::any_of(selected, [](const CItem* item) { return item->IsTypeOrFlag(IT_MYCOMPUTER, ITF_MTP); }))
    {
        for (const auto& item : selected) OpenItem(item, L"properties");
        return;
    }

    // Show one shared property sheet for selections that support shell aggregation.
    const CComPtr<IShellItemArray> psia = CreateShellItemArray(selected);
    CComPtr<IDataObject> pDataObj;
    if (psia && SUCCEEDED(psia->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&pDataObj))) &&
        SUCCEEDED(SHMultiFileProperties(pDataObj, 0))) return;

    // Fall back to opening a property sheet for each item when aggregation fails.
    for (const auto& item : selected) OpenItem(item, L"properties");
}

void CWinDirStatModel::OnComputeHash()
{
    // Compute the hashes in a worker thread
    std::wstring hashResult;
    CItem* const item = GetAllSelected().front();
    const ULONGLONG logicalSize = item->GetSizeLogical();
    const ULONGLONG totalBlocks = logicalSize / wds::Mi + (logicalSize % wds::Mi != 0);
    CProgressDlg(totalBlocks, CProgressDlg::Flags::PercentageOnly, GetMainWindow(), [&](CProgressDlg* pdlg)
    {
        hashResult = ComputeFileHashes(item, pdlg);
    }).ShowModal();

    if (!hashResult.empty())
    {
        // Display result in message box
        CMessageBoxDlg dlg(hashResult, wds::strWinDirStat, MB_OK | MB_ICONINFORMATION);
        dlg.SetWidthAuto();
        dlg.ShowModal();
    }
}

CompressionAlgorithm CWinDirStatModel::CompressionIdToAlg(const UINT id)
{
    switch (id)
    {
        case ID_COMPRESS_NONE: return NONE;
        case ID_COMPRESS_LZNT1: return LZNT1;
        case ID_COMPRESS_XPRESS4K: return XPRESS4K;
        case ID_COMPRESS_XPRESS8K: return XPRESS8K;
        case ID_COMPRESS_XPRESS16K: return XPRESS16K;
        case ID_COMPRESS_LZX: return LZX;
        default: return NONE;
    }
}

void CWinDirStatModel::OnCleanupCompress(const UINT id)
{
    CWaitCursor wc;
    const auto& itemsSelected = GetAllSelected();
    const auto& items = CItem::GetItemsRecursive(itemsSelected);

    // Show progress dialog and compress files
    const auto alg = CompressionIdToAlg(id);
    CProgressDlg(items.size(), CProgressDlg::Flags::None, GetMainWindow(), [&](CProgressDlg* pdlg)
    {
        for (const auto & item : items)
        {
            if (pdlg->IsCancelled()) break;
            CompressFile(item->GetPathLong(), alg);
            pdlg->Increment();
        }
    }).ShowModal();

    // Refresh items after compression
    RefreshItem(itemsSelected);
}

void CWinDirStatModel::OnCleanupOptimizeVhd()
{
    CWaitCursor wc;
    const auto& itemsSelected = GetAllSelected();
    const auto& items = CItem::GetItemsRecursive(itemsSelected, [](const CItem* item) {
        return item->IsTypeOrFlag(IT_FILE) && item->HasExtension(L".vhdx"); });

    // Show progress dialog and optimize VHD files
    CProgressDlg(items.size(), CProgressDlg::Flags::None, GetMainWindow(), [&](CProgressDlg* pdlg)
    {
        for (const auto item : items)
        {
            if (pdlg->IsCancelled()) break;
            OptimizeVhd(item->GetPathLong());
            pdlg->Increment();
        }
    }).ShowModal();

    // Refresh items after optimization
    RefreshItem(itemsSelected);
}

void CWinDirStatModel::OnScanWslDisk()
{
    // Rescan each disk's folder so the scan meets the disk again and shows it as the distribution's files;
    // a distribution that is not running is started by the helper.
    std::vector<CItem*> folders;
    for (const CItem* item : GetAllSelected())
    {
        const auto distro = item->IsTypeOrFlag(IT_FILE) ? FinderWsl::FindDistroByVhd(item->GetPath()) : std::nullopt;
        if (!distro || item->GetParent() == nullptr) continue;
        m_requestedWslDisks.emplace_back(distro->name);
        if (!std::ranges::contains(folders, item->GetParent())) folders.emplace_back(item->GetParent());
    }
    if (!folders.empty()) RefreshItem(folders);
}

void CWinDirStatModel::OnScanSuspend()
{
    // Wait for system to fully shut down
    for (auto& queue : m_queues | std::views::values)
        RunTaskWithUiUpdates([&queue] { queue.SuspendExecution(); });

    // Freeze the shared item clock only after every scan worker is idle.
    CItem::SuspendScanClock();

    // Mark as suspended
    if (CMainFrame::Get() != nullptr)
        CMainFrame::Get()->SuspendState(true);
}

void CWinDirStatModel::OnScanResume()
{
    // Resume the shared clock before allowing any scan worker to continue.
    CItem::ResumeScanClock();

    for (auto& queue : m_queues | std::views::values)
        queue.ResumeExecution();

    if (CMainFrame::Get() != nullptr)
        CMainFrame::Get()->SuspendState(false);
}

void CWinDirStatModel::OnScanStop()
{
    StopScanningEngine(Stop);
}

void CWinDirStatModel::StopScanningEngine(StopReason stopReason)
{
    // Cancel pending and active work before joining the coordinator.
    for (auto& queue : m_queues | std::views::values)
        RunTaskWithUiUpdates([&queue, &stopReason] { queue.CancelExecution(stopReason); });

    // Wait for wrapper thread to complete
    if (m_thread.joinable())
    {
        CWaitCursor waitCursor;
        RunTaskWithUiUpdates([this] { m_thread.join(); });
        m_thread = {};
        m_queues.clear();
    }

    // Resume the shared clock if a scan is stopped or replaced while suspended.
    CItem::ResumeScanClock();
}

void CWinDirStatModel::OnContextMenuExplore(const UINT nID)
{
    const auto selected = GetAllSelected();
    if (selected.empty()) return;

    // Keep OLE alive on this thread so shell clipboard verbs can use delayed rendering.
    if (thread_local SmartPointer oleInit([](PVOID) noexcept { OleUninitialize(); }, PVOID{});
        oleInit == nullptr && SUCCEEDED(OleInitialize(nullptr))) oleInit = reinterpret_cast<PVOID>(1);

    // Query the shell context menu for the selected filesystem or MTP items.
    const CComPtr contextMenu = GetContextMenu(selected);
    if (contextMenu == nullptr) return;

    // create placeholder menu
    const CMenu menu = CMenu::CreatePopup();
    if (!menu) return;
    if (FAILED(contextMenu->QueryContextMenu(menu.Handle(), 0,
        CONTENT_MENU_MINCMD, CONTENT_MENU_MAXCMD, CMF_NORMAL))) return;

    // Open files from the Explorer submenu with the same credentials as the main Open command.
    const UINT offset = nID - CONTENT_MENU_MINCMD;
    if (IsElevationActive() && selected.size() == 1)
    {
        WCHAR verb[64]{};
        if (SUCCEEDED(contextMenu->GetCommandString(offset, GCS_VERBW, nullptr,
            reinterpret_cast<LPSTR>(verb), std::size(verb) - 1)) &&
            _wcsicmp(verb, L"open") == 0 && TryOpenFileInExplorer(selected.front(), verb)) return;
    }

    // Invoke the shell command by its offset in the populated menu.
    CMINVOKECOMMANDINFOEX info = {};
    info.cbSize = sizeof(CMINVOKECOMMANDINFOEX);
    info.fMask = CMIC_MASK_UNICODE;
    info.hwnd = CMainFrame::Get()->Handle();
    info.lpVerb = MAKEINTRESOURCEA(offset);
    info.lpVerbW = MAKEINTRESOURCEW(offset);
    info.nShow = SW_SHOWNORMAL;
    contextMenu->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&info));
}

void CWinDirStatModel::StartScanningEngine(std::vector<CItem*> items)
{
    // Stop any previous executions; a request to open virtual disks belongs to this scan alone
    CWaitCursor wc;
    StopScanningEngine();
    auto requestedWslDisks = std::exchange(m_requestedWslDisks, {});

    // Watcher entries are detached snapshots; refresh the matching scan item or its nearest scanned ancestor.
    if (!HasRootItem()) return;
    for (auto*& item : items)
        if (item != nullptr && item != GetRootItem() && item->GetParent() == nullptr)
            item = GetRootItem()->FindItemByPath(item->GetPath(), true);
    std::erase(items, nullptr);

    // Resolve hardlink references before their derived snapshot can be discarded.
    for (auto*& item : items)
        if (item != nullptr && item->IsTypeOrFlag(IT_HLINKS_FILE)) item = item->GetLinkedItem();

    // Native WSL metadata comes from the containing folder; changing engines must replace the whole tree's identities.
    for (auto*& item : items)
    {
        if (item == nullptr || !item->IsTypeOrFlag(ITF_WSL)) continue;
        CItem* const root = item->GetEnumRoot();
        const bool native = COptions::UseFastScanEngine || !root->IsScanRoot();
        if (native != (root->GetIndex() != 0)) item = root;
        else if (item->IsTypeOrFlag(IT_FILE)) item = item->GetParent();
    }
    std::erase_if(items, [](const CItem* item)
    {
        return item != nullptr && item->IsTypeOrFlag(IT_HLINKS, IT_HLINKS_SET, IT_HLINKS_IDX);
    });
    std::unordered_set<const CItem*> missingRemote;
    if (!FinderRemote::PrepareRefresh(items, missingRemote)) return;

    // Only the outermost refreshed branches survive child removal.
    if (std::ranges::contains(items, nullptr)) return;
    CItem::PruneNested(items);
    for (auto* item : items)
        if (item->IsAncestorOf(GetZoomItem())) SetZoomItem(item);

    // Clear any reselection options since they may be invalidated
    ClearReselectChildStack();

    // Do not attempt to update visualizations while scanning
    CMainFrame::Get()->GetVisualizationPane()->SuspendRecalculationDrawing(true);

    // If scanning drive(s) just rescan the child nodes
    if (items.size() == 1 && items.front()->IsTypeOrFlag(IT_MYCOMPUTER))
    {
        items.front()->ResetScanStartTime();
        items = items.front()->GetChildren();
    }

    const std::unordered_set<CItem*> selectedItems(std::from_range, GetAllSelected());
    std::unordered_set<CItem*> affectedWslRoots;
    for (CItem* item : items)
        if (item->IsTypeOrFlag(ITF_WSL) && !item->IsWslRoot()) affectedWslRoots.insert(item->GetEnumRoot());
    std::unordered_set<CItem*> doneItems;
    for (auto* item : items)
        if (item->IsDone()) doneItems.insert(item);

    // Paint scan feedback before pruning results and keep it visible through final sorting.
    if (!items.empty())
    {
        GetRootItem()->UpwardSetUndone();
        CMainFrame::Get()->UpdateProgress();
        CMainFrame::Get()->RedrawWindow(RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    }

    auto* searchRoot = CFileSearchControl::Get()->GetRootItem();
    searchRoot->SetTotalsPending(true);
    if (!items.empty()) searchRoot->SetLimitExceeded(true);

    // Hardlink results are a derived snapshot and cannot outlive mutations to their target drive.
    std::unordered_set<CItem*> affectedDrives;
    for (auto* item : items)
        if (CItem* drive = item->GetParentDrive(); drive != nullptr) affectedDrives.insert(drive);
    for (auto* drive : affectedDrives)
    {
        if (const CItem* hardlinks = drive->FindHardlinksItem();
            hardlinks != nullptr && hardlinks->IsAncestorOf(GetZoomItem())) SetZoomItem(drive);
        drive->RemoveHardlinksItem();
    }

    // Remove items in UI thread so we do not conflict with the timer updates
    CFileDupeControl::Get()->RemoveItems(items);
    for (CItem* root : affectedWslRoots) root->AdjustWslHardlinks(true);
    CFileTopControl::Get()->UpdateItems(items);
    CFileSearchControl::Get()->RemoveItems(items);

    using VisualInfo = struct { bool wasExpanded; bool isSelected; };
    std::unordered_map<CItem*, VisualInfo> visualInfo;

    // Refresh the time-dependent cutoff without recompiling unchanged patterns.
    CFiltering::UpdateAgeCutoff();

    // Volume details do not change during one refresh, so the lookups below share them per volume
    std::unordered_map<const CItem*, FinderBasicContext> volumeContexts;
    const auto volumeContext = [&](const CItem* item)
    {
        const CItem* volumeRoot = item->GetVolumeRoot();
        return &volumeContexts.try_emplace(volumeRoot, volumeRoot).first->second;
    };

    // Listing a folder once is cheaper than looking up many of its refreshed items one by one; each listing maps
    // the upper-cased names of those items to the first name on disk that upper-cases the same
    constexpr size_t listingRatio = 20;
    const auto fold = [](const std::wstring_view name)
    {
        std::wstring folded(name);
        if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, name.data(), static_cast<int>(name.size()),
            folded.data(), static_cast<int>(folded.size()), nullptr, nullptr, 0) == 0) folded.clear();
        return folded;
    };
    struct ListedEntry
    {
        std::wstring name;
        DWORD attributes, reparseTag;
        FILETIME modified;
        ULONGLONG physical, logical, index;
        bool ignored;
    };
    const auto snapshot = [](const FinderBasic& finder)
    {
        return ListedEntry{ std::wstring(finder.GetFileName()), finder.GetAttributes(), finder.GetReparseTag(),
            finder.GetLastWriteTime(), finder.GetFileSizePhysical(), finder.GetFileSizeLogical(), finder.GetIndex(),
            COptions::ExcludeDropboxIgnored && finder.HasIgnoredStream() };
    };
    std::unordered_map<const CItem*, std::unordered_map<std::wstring, ListedEntry>> listings;
    for (CItem* item : items)
    {
        const CItem* parent = item->GetParent();
        if (!doneItems.contains(item) || parent == nullptr || parent->IsTypeOrFlag(IT_MYCOMPUTER) ||
            !item->IsTypeOrFlag(IT_FILE, IT_DIRECTORY, IT_DRIVE) || item->IsTypeOrFlag(ITF_REMOTE, ITF_MTP) ||
            item->IsWslRoot()) continue;
        if (std::wstring folded = fold(item->GetNameView()); !folded.empty())
            listings[parent].try_emplace(std::move(folded));
    }
    std::erase_if(listings, [&](auto& listing)
    {
        // The disk may hold far more entries than the model shows, so a listing stops where single lookups
        // would have been cheaper; an incomplete listing leaves its items to the single lookups
        auto& [parent, names] = listing;
        const size_t limit = names.size() * listingRatio;
        if (limit < parent->GetChildren().size()) return true;

        FinderBasic finder(volumeContext(parent));
        bool found = finder.FindFile(parent->GetPath());
        for (size_t entries = 0; found && entries < limit; found = finder.FindNext(), ++entries)
        {
            const std::wstring folded = fold(finder.GetFileName());
            if (folded.empty()) return true;
            if (const auto name = names.find(folded); name != names.end() && name->second.name.empty())
                name->second = snapshot(finder);
        }
        return found || finder.GetResult().outcome != ScanOutcome::Complete;
    });

    // Use the same directory record for filtering and accounting.
    std::vector<std::pair<CItem*, CItem*>> replacements;
    const auto applyEntry = [&](CItem* item, const ListedEntry& entry)
    {
        const bool directory = (entry.attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        const bool hidden = (entry.attributes & FILE_ATTRIBUTE_HIDDEN) != 0;
        const bool system = (entry.attributes & FILE_ATTRIBUTE_SYSTEM) != 0;
        if (!item->IsScanRoot() && (entry.ignored ||
            hidden && (directory ? COptions::ExcludeHiddenDirectory : COptions::ExcludeHiddenFile) ||
            hidden && system && (directory ? COptions::ExcludeProtectedDirectory : COptions::ExcludeProtectedFile) ||
            !directory && COptions::ExcludeSymbolicLinksFile && entry.reparseTag == IO_REPARSE_TAG_SYMLINK))
            return false;
        if (directory ? CFiltering::IsFilteredOut(item->GetPath()) : CFiltering::IsFilteredOut(entry.name,
            CFiltering::HasDirectoryIncludes() ? item->GetPath() : std::wstring{}, entry.logical, entry.modified))
            return false;

        // A directory owns inline child storage, so a change of kind needs a new item.
        if (directory != item->IsTypeOrFlag(IT_DIRECTORY))
        {
            if (item->IsScanRoot()) return false;
            auto* replacement = CItem::Create(directory ? IT_DIRECTORY : IT_FILE, entry.name, entry.modified,
                directory ? 0 : entry.physical, directory ? 0 : entry.logical, entry.index, entry.attributes, 0, 0);
            replacement->SetReparseTag(entry.reparseTag);
            replacements.emplace_back(item->GetParent(), replacement);
            return false;
        }
        if (!item->IsScanRoot() && entry.name != item->GetNameView()) item->UpdateNameCase(entry.name);
        item->SetReparseType(ITRP_NONE);
        item->SetReparseTag(entry.reparseTag);
        item->SetAttributes(entry.attributes);
        if (entry.index) item->SetIndex(entry.index);
        if (directory) return true;

        item->ExtensionDataRemove();
        item->UpwardSubtractSizePhysical(item->GetSizePhysicalRaw());
        item->UpwardSubtractSizeLogical(item->GetSizeLogical());
        item->UpwardAddSizePhysical(entry.physical);
        item->UpwardAddSizeLogical(entry.logical);
        item->SetLastChange(entry.modified);
        item->ExtensionDataAdd();
        return true;
    };
    const auto keepItem = [&](CItem* item)
    {
        if (missingRemote.contains(item)) return false;
        if (!item->SupportsFilesystemApis() || item->IsWslRoot() || !item->IsTypeOrFlag(IT_FILE, IT_DIRECTORY))
        {
            if (CFiltering::IsFilteredOut(item)) return false;
            if (item->IsTypeOrFlag(ITF_MTP)) return FinderMtp::DoesFileExist(item);
            if (!item->IsTypeOrFlag(IT_DRIVE)) return true;
        }

        // A drive root has no entry of its own to look up, so open the root and keep it unless it is gone.
        if (item->IsTypeOrFlag(IT_DRIVE))
        {
            FinderBasic root(volumeContext(item));
            return root.FindFile(item->GetPath()) || root.GetResult().outcome != ScanOutcome::Missing;
        }

        // A listing settles exact and missing names; a name found only in another case is looked up below
        if (const auto listing = listings.find(item->GetParent()); listing != listings.end())
        {
            if (const auto name = listing->second.find(fold(item->GetNameView())); name != listing->second.end())
            {
                if (name->second.name == item->GetNameView()) return applyEntry(item, name->second);
                if (name->second.name.empty()) return false;
            }
        }

        // Retain inaccessible filesystem items so enumeration can report their failure.
        FinderBasic finder(true, volumeContext(item));
        if (finder.FindFile(item->GetPath())) return applyEntry(item, snapshot(finder));
        return finder.GetResult().outcome != ScanOutcome::Missing;
    };

    // Vanished items are detached together after the loop
    std::unordered_set<CItem*> vanished;
    std::unordered_set<CItem*> recalcParents;
    for (CItem* item : items)
    {
        // Record current visual arrangement to reapply afterward
        if (item->IsVisible())
            visualInfo[item] = { item->IsExpanded(), selectedItems.contains(item) };

        // Skip pruning if it is a new element
        if (!doneItems.contains(item)) continue;

        // Reconcile surviving local timestamps after enumeration, including changes to older times.
        if (item->SupportsFilesystemApis())
        {
            if (!item->IsLeaf()) recalcParents.insert(item);
            else if (auto* parent = item->GetParent(); parent != nullptr) recalcParents.insert(parent);
        }

        // Evaluate filters before removing the item's contribution to the tree.
        const bool retain = keepItem(item);

        // File metadata is replaced only after a successful lookup.
        if (retain && item->IsTypeOrFlag(IT_FILE)) continue;
        item->ExtensionDataProcessChildren(true);
        item->UpwardSubtractSizePhysical(item->GetSizePhysicalRaw());
        item->UpwardSubtractSizeLogical(item->GetSizeLogical());
        item->UpwardSubtractCounts(item->GetFilesCount(), item->GetFoldersCount());
        item->RemoveAllChildren();
        item->UpwardSetUndone();

        // Child removal will collapse the item, so re-expand it
        if (const auto iter = visualInfo.find(item);
            iter != visualInfo.end() && item->IsVisible())
            item->SetExpanded(iter->second.wasExpanded);

        // Detach vanished or filtered items before launching the workers.
        if (!retain)
        {
            if (item->IsRootItem())
            {
                Get()->UnlinkRoot();
                // No worker is launched to release this scan's suspension.
                CMainFrame::Get()->GetVisualizationPane()->SuspendRecalculationDrawing(false);
                return;
            }

            // Handle non-root item by removing from parent
            CItem* const parent = item->GetParent();
            if (GetZoomItem() == item) SetZoomItem(parent);
            // Direct multi-root branches are not included in the synthetic root's folder count.
            if (!parent->IsTypeOrFlag(IT_MYCOMPUTER))
            {
                const bool file = item->IsTypeOrFlag(IT_FILE);
                parent->UpwardSubtractCounts(file, !file);
            }
            visualInfo.erase(item);
            vanished.insert(item);
            recalcParents.erase(item);
            if (!item->IsTypeOrFlag(ITF_REMOTE)) recalcParents.insert(parent);
        }
    }

    // Include the parents of vanished items when reconciling incomplete scans.
    auto parents = CItem::CollectParents(items);

    // Remove vanished items from the list so we do not rescan them.
    std::erase_if(items, [&](CItem* item) { return vanished.contains(item); });
    CItem::RemoveChildren(vanished);
    for (auto [parent, child] : replacements)
    {
        parent->AddChild(child);
        parent->UpwardAddCounts(child->IsLeaf(), !child->IsLeaf());
        child->ExtensionDataAdd();
        items.push_back(child);
    }
    InvalidateSelectionCache();

    std::unordered_map<const CItem*, FinderBasicContext> folderContexts;

    // Publish every queue before the coordinator starts so Stop and Suspend see a stable collection.
    for (const auto & item : items)
    {
        item->SetFlag(ITF_SCANERROR, true);
        item->SetScanResult({});

        // Skip any items we should not follow
        if (item->IsTypeOrFlag(IT_DIRECTORY) && !item->IsScanRoot() &&
            !CDirStatApp::Get()->IsFollowingAllowed(item->GetReparseTag()))
        {
            item->SetScanResult({ ScanOutcome::Complete, {} });
            continue;
        }

        item->UpwardAddReadJobs(1);
        item->UpwardSetUndone();

        // Share a bounded worker pool for folder roots while keeping volume metadata separate.
        const CItem* volumeRoot = item->GetVolumeRoot();
        const bool basicFolder = volumeRoot->IsTypeOrFlag(IT_DIRECTORY) && volumeRoot->SupportsFilesystemApis() &&
            !volumeRoot->IsTypeOrFlag(ITF_WSL);
        if (basicFolder) folderContexts.try_emplace(volumeRoot, volumeRoot);
        m_queues[basicFolder ? std::wstring{} : volumeRoot->GetPath()].Push(item);
    }

    // Discover WSL disks and start the workers off the UI thread.
    m_thread = std::jthread([this, items = std::move(items), parents = std::move(parents),
        visualInfo = std::move(visualInfo),
        recalcParents = std::move(recalcParents), affectedWslRoots = std::move(affectedWslRoots),
        requestedWslDisks = std::move(requestedWslDisks), folderContexts = std::move(folderContexts)] () mutable
    {
        // Virtual disks of running WSL distributions are shown as their files when met during the scan
        std::vector<WslDistro> wslDisks;
        if (COptions::ScanWslDisks || !requestedWslDisks.empty())
        {
            // Only disks below the scanned folders matter, which spares other scans a call to wsl.exe
            std::vector<std::wstring> folders;
            for (const CItem* item : items)
            {
                if (item->IsLeaf() || !item->SupportsFilesystemApis() || item->IsTypeOrFlag(ITF_WSL)) continue;
                std::wstring& folder = folders.emplace_back(FinderWsl::ExpandShortNames(item->GetPath()));
                if (!folder.ends_with(L'\\')) folder += L'\\';
            }
            for (auto& distro : FinderWsl::GetDistros())
            {
                if (std::ranges::any_of(folders, [&](const std::wstring& folder)
                {
                    return distro.vhdPath.size() > folder.size() &&
                        _wcsnicmp(distro.vhdPath.c_str(), folder.c_str(), folder.size()) == 0;
                })) wslDisks.emplace_back(std::move(distro));
            }

            // Starting a stopped distribution takes seconds and memory, so only a request opens one
            auto shown = std::move(requestedWslDisks);
            if (COptions::ScanWslDisks && !wslDisks.empty())
            {
                auto running = FinderWsl::GetRunningDistros();
                shown.append_range(running | std::views::as_rvalue);
            }
            std::erase_if(wslDisks, [&](const WslDistro& distro) { return !std::ranges::any_of(shown,
                [&](const auto& name) { return _wcsicmp(name.c_str(), distro.name.c_str()) == 0; }); });
        }

        // The last worker on each queue releases its enumeration caches.
        struct QueueContext
        {
            explicit QueueContext(const std::wstring& path) : basic(path) {}
            FinderBasicContext basic;
            FinderNtfsContext ntfs;
            FinderWslContext wsl;
        };
        for (auto& [path, queue] : m_queues)
        {
            const auto context = std::make_shared<QueueContext>(path);
            auto* folders = path.empty() ? &folderContexts : nullptr;

            // Workers on this queue share one connection and credential scope.
            const bool remote = StorageSource::IsPath(path);
            const auto remoteSource = remote ? StorageSource::Open(path) : nullptr;
            const unsigned int threads = remote ? std::clamp(COptions::ScanningThreads.Obj(), 1, 4) :
                FinderMtp::IsPath(path) ? 1 : COptions::ScanningThreads.Obj();
            queue.StartThreads(threads, [&queue, context, folders, remoteSource, &wslDisks]
            {
                CItem::ScanItems(&queue, context->ntfs, context->basic, context->wsl,
                    folders, remoteSource, &wslDisks);
            });
        }

        // Ensure toolbar buttons reflect scanning status
        CMainFrame::Get()->InvokeInMessageThread([]
        {
            CMainFrame::Get()->UpdateToolBarCommands();
            CMainFrame::Get()->Invalidate();
        });

        // Wait for all threads to run out of work
        StopReason stopReason = Default;
        for (auto& queue : m_queues | std::views::values)
            stopReason = std::max(stopReason, static_cast<StopReason>(queue.WaitForCompletion().value_or(Failed)));
        for (auto& queue : m_queues | std::views::values) queue.JoinThreads();

        // If new scan or closing, complete scan UI cleanup before the old
        // tree is torn down.
        if (stopReason == Abort)
        {
            CMainFrame::Get()->InvokeInMessageThread([]
            {
                CMainFrame::Get()->SetProgressComplete();
                // Preserve the current layout. A replacement scan expands All Files
                // before aborting this worker and must remain expanded.
                CMainFrame::Get()->GetVisualizationPane()->SuspendRecalculationDrawing(false);
            });
            return;
        }

        // Recalculate each refreshed folder after workers have supplied the final child timestamps.
        for (CItem* parent : recalcParents) parent->UpwardRecalcLastChange(folderContexts);

        // Account for virtual disk space that no WSL file uses
        const bool adjustedWsl = CItem::UpdateWslDiskItems(items, std::move(affectedWslRoots), !wslDisks.empty());

        // Restore unknown and freespace items
        for (const auto& item : items)
        {
            if (!item->SupportsSpaceItems()) continue;

            if (COptions::ShowFreeSpace)
            {
                item->CreateSpaceItem(IT_FREESPACE);
            }
            if (COptions::ShowUnknown)
            {
                item->CreateSpaceItem(IT_UNKNOWN);
            }
        }

        // Handle hardlink counting for the drive
        auto drives = GetRootItem()->GetDriveItems();
        if (COptions::ProcessHardlinks) std::for_each(std::execution::par, drives.begin(), drives.end(), [](auto* drive)
        {
            // Existing snapshots belong to drives untouched by this scan.
            if (drive->FindHardlinksItem() != nullptr) return;
            drive->CreateHardlinksItem();
            drive->DoHardlinkAdjustment();
        });
        else std::for_each(std::execution::par, drives.begin(), drives.end(), [](auto* drive)
        {
            // Remove hardlink item if processing is disabled
            if (drive->FindHardlinksItem() != nullptr)
            {
                drive->RemoveHardlinksItem();
            }
        });
        // After hardlink adjustment GetProgressPos() holds the corrected scan-based size.
        // Resync the progress range to this value so position and range share exactly the
        // same calculation basis — they will converge to 100%, not drop to 99%.
        // Using GetProgressRange() (GetFreeDiskSpace) here would still be a mismatch.
        {
            const ULONGLONG correctedRange = GetRootItem()->GetProgressPos();
            CMainFrame::Get()->InvokeInMessageThread([correctedRange]
            {
                CMainFrame::Get()->UpdateProgressRange(correctedRange);
            });
        }

        // Recompute ancestor completeness after branch refreshes without hiding untouched failures.
        for (auto* item : items)
            for (auto* folder : CItem::CollectFolders(item) | std::views::reverse)
                folder->ReconcileScanResult(stopReason == Stop);
        for (auto* parent : parents) parent->ReconcileScanResult();
        if (stopReason == Failed) GetRootItem()->SetFlag(ITF_SCANERROR);
        constexpr size_t maxReported = 10;
        std::wstring scanErrors;
        std::unordered_set<std::wstring> reported;
        std::vector<CItem*> pending = items.empty() ? std::vector{ GetRootItem() } : items;
        while (!pending.empty() && reported.size() <= maxReported)
        {
            auto* item = pending.back(); pending.pop_back();
            const auto& result = item->GetScanResult();
            if (item->IsTypeOrFlag(ITF_REMOTE) && !result.error.empty())
            {
                const auto& message = result.error;
                if (reported.insert(message).second)
                    scanErrors += (scanErrors.empty() ? L"" : L"\n") +
                        (reported.size() > maxReported ? L"..." : message);
            }
            if (!item->IsLeaf()) for (auto* child : item->GetChildren())
                if (!child->IsLeaf() && child->IsTypeOrFlag(ITF_REMOTE)) pending.push_back(child);
        }

        // Sorting and other finalization tasks
        CItem::ScanItemsFinalize(GetRootItem());

        // Export partial results too, but return failure for an incomplete scan.
        if (const auto& report = CDirStatApp::Get()->GetReportCommand(); report.IsExport())
        {
            bool saved = false;
            try { saved = WriteReport(report.id, report.path, true); }
            catch (...) { ExitProcess(1); }
            ExitProcess(saved && !GetRootItem()->IsTypeOrFlag(ITF_SCANERROR) ? 0 : 1);
        }

        // Prepare extension colors only when the scan will be displayed.
        Get()->RebuildExtensionData();
        CMainFrame::Get()->InvokeInMessageThread([adjustedWsl]
        {
            // WSL moves the allocation between links. Pending groups will read the settled sizes when published.
            if (adjustedWsl && COptions::ScanForDuplicates)
                for (auto* group : CFileDupeControl::Get()->GetRootItem()->GetChildren())
                    group->RecalculatePhysicalSize();
            CFileSearchControl::Get()->RestoreItems();
        });
        const auto searchTotals = CFileSearchControl::Get()->GetRootItem()->CalculateTotals();

        // Invoke a UI thread to do updates
        CMainFrame::Get()->InvokeInMessageThread([&]
        {
            CMainFrame::Get()->LockWindowUpdate();
            CFileSearchControl::Get()->GetRootItem()->SetTotals(searchTotals);
            Get()->NotifyPanes();
            CMainFrame::Get()->SetProgressComplete();
            CMainFrame::Get()->ApplyPaneVisibility(true);
            CMainFrame::Get()->GetVisualizationPane()->SuspendRecalculationDrawing(false);
            CMainFrame::Get()->UnlockWindowUpdate();

            // Restore pre-scan visual orientation
            for (const auto& item : visualInfo | std::views::keys)
            {
                if (GetFocusControl()->FindTreeItem(item) == -1 || !item->IsVisible()) continue;

                // Restore selection if previously set
                if (visualInfo[item].isSelected) GetFocusControl()->SelectItem(item, false, true);
            }
        });

        // Present remote failures after the scan UI has settled.
        if (!scanErrors.empty()) CMainFrame::Get()->InvokeInMessageThread([&]
        {
            DisplayError(Localization::Lookup(IDS_SCAN_INCOMPLETE) + L"\n\n" + scanErrors);
        });

        // Defer heap cleanup until the timer observes that this thread has exited.
        m_heapMinPending.store(true, std::memory_order_relaxed);
    });
}

void CWinDirStatModel::OnRemoveMarkOfTheWebTags()
{
    if (!ConfirmOperation(IDS_MENU_REMOVE_MOTW, COptions::ShowRemoveMotwPrompt)) return;

    CWaitCursor wc;
    const auto& itemsSelected = GetAllSelected();
    const auto& items = CItem::GetItemsRecursive(itemsSelected);

    CProgressDlg(items.size(), CProgressDlg::Flags::None, GetMainWindow(), [&](CProgressDlg* pdlg)
    {
        for (const auto item : items)
        {
            if (pdlg->IsCancelled()) break;
            DeleteFile((item->GetPathLong() + L":Zone.Identifier").c_str());
            pdlg->Increment();
        }
    }).ShowModal();
}

static std::vector<CItemDupe*> GetHardlinkSelection()
{
    // Preserve visual order and expand groups only when no individual files are selected.
    const auto rows = CFileDupeControl::Get()->GetAllSelected<CItemDupe>(true);
    std::vector<CItemDupe*> files;
    for (auto* row : rows)
    {
        if (row->IsSampled()) return {};
        if (!row->GetLinkedItem()) continue;
        if (static_cast<CItemDupe*>(row->GetParent())->IsSampled()) return {};
        files.push_back(row);
    }
    if (files.empty())
        for (auto* row : rows)
            if (row->GetParent()) files.append_range(row->GetChildren());
    return files;
}

void CWinDirStatModel::OnUpdateCreateHardlink(CCmdUI* pCmdUI)
{
    if (!IsScanSettled() || !DupeListHasFocus()) return pCmdUI->Enable(false);
    const auto selected = GetHardlinkSelection();
    if (selected.size() < 2) return pCmdUI->Enable(false);

    // Validate all items are on the same logical volume.
    std::wstring volume;
    for (auto* row : selected)
    {
        const auto* item = row->GetLinkedItem();
        // Exclude virtual items because hard links require filesystem files.
        if (!item->SupportsFilesystemApis() || !item->IsTypeOrFlag(IT_FILE)) return pCmdUI->Enable(false);

        std::array<WCHAR, MAX_PATH> volumePath;
        if (!GetVolumePathName(item->GetPathLong().c_str(), volumePath.data(), static_cast<DWORD>(volumePath.size())) ||
            (!volume.empty() && _wcsicmp(volume.c_str(), volumePath.data()) != 0)) return pCmdUI->Enable(false);
        volume = volumePath.data();
    }

    pCmdUI->Enable(true);
}

void CWinDirStatModel::OnCreateHardlink()
{
    if (!IsScanSettled() || !DupeListHasFocus()) return;

    // Keep the first selected file in each group as its source.
    std::unordered_map<const CTreeListItem*, CItem*> sources;
    std::vector<std::pair<CItem*, CItem*>> hardlinks;
    std::vector<CItem*> selected, targets;
    for (auto* row : GetHardlinkSelection())
    {
        auto* item = row->GetLinkedItem();
        selected.push_back(item);
        const auto [source, first] = sources.try_emplace(row->GetParent(), item);
        if (first) continue;
        hardlinks.emplace_back(source->second, item);
        targets.push_back(item);
    }

    // Confirm only replacement targets, excluding the source retained in each group.
    if (targets.empty() || !ConfirmOperation(IDS_MENU_CREATE_HARDLINK,
        COptions::ShowCreateHardlinkPrompt, targets)) return;

    // Report targets that changed or could not be replaced after comparing their current contents.
    std::vector<std::wstring> failures;
    CProgressDlg(hardlinks.size(), CProgressDlg::Flags::None, GetMainWindow(), [&](CProgressDlg* progress)
    {
        for (const auto& [source, target] : hardlinks)
        {
            if (progress->IsCancelled()) break;
            const DWORD error = CreateHardlinkFromFile(source->GetPathLong(), target->GetPathLong(), *progress);
            if (error == ERROR_CANCELLED) break;
            if (error) failures.push_back(target->GetPath() + L" — " + TranslateError(error));
            progress->Increment();
        }
    }).ShowModal();
    if (!failures.empty())
        CMessageBoxDlg::Show(GetLocalizedMenuText(IDS_MENU_CREATE_HARDLINK), std::move(failures),
            {}, false, MB_OK | MB_ICONWARNING, GetMainWindow(), { 600, 400 });

    // Refresh the target item to reflect the change
    RefreshItem(selected);
}

static void SetFolderLastWriteTime(CItem* item, const FILETIME newestFile, const FILETIME newestFolder)
{
    // Read and update the directory itself, leaving files and link targets untouched.
    const SmartPointer handle(CloseHandle, CreateFile(item->GetPathLong().c_str(),
        FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!handle.IsValid() || !GetFileInformationByHandle(handle, &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return;

    // The folder's own creation time is a local fallback. Last Change also includes subfolder dates.
    const FILETIME date = item->GetFilesCount() == 0 ? info.ftCreationTime : newestFile;
    if (date == FILETIME{} || (date != info.ftLastWriteTime && !SetFileTime(handle, nullptr, nullptr, &date))) return;
    item->SetLastChange(std::max(date, newestFolder));
}

void CWinDirStatModel::OnToolsSetDates()
{
    if (!ConfirmOperation(IDS_MENU_SET_DATES, COptions::ShowSetDatesPrompt)) return;

    // Count selected subtrees once and leave virtual sources out of the filesystem operation.
    auto roots = GetAllSelected();
    if (roots.empty()) roots.push_back(GetRootItem());
    CItem::PruneNested(roots);
    if (roots.size() == 1 && roots.front()->IsTypeOrFlag(IT_MYCOMPUTER)) roots = roots.front()->GetChildren();
    std::erase_if(roots, [](const CItem* item) { return !item->SupportsFilesystemApis() || item->IsLeaf(); });

    ULONGLONG total = 0;
    for (const CItem* root : roots) total += root->GetFoldersCount() + root->IsTypeOrFlag(IT_DIRECTORY);
    if (!total) return;

    CProgressDlg(total, CProgressDlg::Flags::None, GetMainWindow(), [&](CProgressDlg* pdlg)
    {
        // Walk bottom up, keeping only the current path and separating file dates from the Last Change column.
        struct Folder
        {
            explicit Folder(CItem* dir) : item(dir) {}
            CItem* item;
            DeletionHandle pin = OpenScannedEntry(item, item->GetPathLong(), false, FILE_SHARE_READ);
            size_t nextChild = 0;
            FILETIME newestFile{};
            FILETIME newestFolder{};
        };
        std::vector<Folder> stack;
        std::unordered_set<CItem*> recalcParents;
        for (CItem* root : roots)
        {
            stack.emplace_back(root);
            while (!stack.empty() && !pdlg->IsCancelled())
            {
                auto& folder = stack.back();
                CItem* item = folder.item;
                const auto& children = item->GetChildren();
                if (folder.pin.IsValid() && folder.nextChild < children.size())
                {
                    CItem* child = children[folder.nextChild++];
                    if (child->IsTypeOrFlag(IT_FILE))
                        folder.newestFile = std::max(folder.newestFile, child->GetLastChange());
                    else if (child->IsTypeOrFlag(IT_DIRECTORY) && child->SupportsFilesystemApis() &&
                        !child->IsWslRoot())
                        stack.emplace_back(child);
                    continue;
                }

                if (folder.pin.IsValid() && item->IsTypeOrFlag(IT_DIRECTORY))
                {
                    SetFolderLastWriteTime(item, folder.newestFile, folder.newestFolder);
                    pdlg->Increment();
                }

                // Propagate file dates even when the folder itself could not be updated.
                const FILETIME newestFile = folder.newestFile;
                stack.pop_back();
                if (!stack.empty())
                {
                    auto& parent = stack.back();
                    parent.newestFile = std::max(parent.newestFile, newestFile);
                    parent.newestFolder = std::max(parent.newestFolder, item->GetLastChange());
                }
            }

            // Include unfinished ancestors when cancellation interrupts a branch.
            if (root->IsTypeOrFlag(IT_DRIVE)) recalcParents.insert(root);
            else if (root->GetParent()) recalcParents.insert(root->GetParent());
            if (pdlg->IsCancelled())
            {
                for (const auto& folder : stack) recalcParents.insert(folder.item);
                break;
            }
        }

        // Reconcile shared parents once without rescanning the selected subtrees.
        std::unordered_map<const CItem*, FinderBasicContext> folderContexts;
        for (CItem* parent : recalcParents) parent->UpwardRecalcLastChange(folderContexts);
    }).ShowModal();
    CFileTreeControl::Get()->SortItems();
}

// Detect links, guest mounts and folders that are gone
bool CWinDirStatModel::IsUnsafeDirectory(const CItem* item) noexcept
{
    if (!item->IsTypeOrFlag(IT_DIRECTORY)) return false;

    const DWORD attributes = item->GetAttributes();
    return attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (item->IsTypeOrFlag(ITF_WSL) && item->GetIndex() == FinderWsl::MountIndex);
}

std::vector<CItem*> CWinDirStatModel::CollectEmptyFolders(const std::vector<CItem*>& roots)
{
    // Collect every filesystem directory whose entire subtree contains no files (GetFilesCount() == 0).
    // Do not enter reparse-point branches: excluded links have no modeled files, while followed
    // links expose directories outside the selected physical tree. Each item is recorded before
    // its children are pushed, so reversing the result yields the required bottom-up order.
    std::vector<CItem*> emptyDirs;
    std::vector<CItem*> stack;
    for (CItem* root : roots)
    {
        if (!root->SupportsFilesystemApis()) continue;
        const CItem* ancestor = root;
        while (ancestor != nullptr && !IsUnsafeDirectory(ancestor)) ancestor = ancestor->GetParent();
        if (ancestor == nullptr) stack.push_back(root);
    }
    std::unordered_set<CItem*> visited;
    for (CWaitCursor wc; !stack.empty();)
    {
        CItem* item = stack.back();
        stack.pop_back();
        if (!visited.insert(item).second || IsUnsafeDirectory(item)) continue;
        if (item->IsTypeOrFlag(IT_DIRECTORY) && !item->IsRootItem() && !item->IsWslRoot() && item->GetFilesCount() == 0)
            emptyDirs.push_back(item);

        // A distribution displayed in place of a virtual disk lies outside its host directory.
        if (item->GetFoldersCount() == 0) continue;
        for (CItem* child : item->GetChildren())
        {
            if (!child->IsLeaf() && (!child->IsWslRoot() || child->IsScanRoot())) stack.push_back(child);
        }
    }
    return emptyDirs;
}

void CWinDirStatModel::OnCleanupSearchEmpty()
{
    const auto& items = GetAllSelected();
    if (items.empty()) return;
    CFileSearchControl::Get()->SearchEmptyFolders(items);
}

void CWinDirStatModel::OnCleanupRemoveEmpty()
{
    auto emptyDirs = CollectEmptyFolders(GetAllSelected());
    if (emptyDirs.empty()) return;
    if (!ConfirmOperation(IDS_MENU_REMOVE_EMPTY, COptions::ShowRemoveEmptyFoldersPrompt, emptyDirs)) return;

    std::vector<CItem*> refresh;
    std::ranges::reverse(emptyDirs);
    CProgressDlg(emptyDirs.size(), CProgressDlg::Flags::None, GetMainWindow(), [&](CProgressDlg* pdlg)
    {
        ScannedDirectoryPins pins;
        for (CItem* item : emptyDirs)
        {
            if (pdlg->IsCancelled()) break;
            if (!PinScannedDirectory(item->GetParent(), pins, refresh)) continue;

            // Release the pin acquired for its children before removing the verified empty directory.
            pins.erase(item);
            const auto handle = OpenScannedEntry(item, item->GetPathLong(), true, FILE_SHARE_READ);
            if (!handle.IsValid())
            {
                if (CItem* parent = item->GetParent()) refresh.push_back(parent);
                continue;
            }
            if (DeleteEntry(handle)) pdlg->Increment();
            else if (GetLastError() != ERROR_DIR_NOT_EMPTY) continue;
            refresh.push_back(item);
        }
    }).ShowModal();

    // Refresh the attempted branches so a folder that acquired files shows what survived.
    if (!refresh.empty()) StartScanningEngine(std::move(refresh));
}
