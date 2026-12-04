// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "FileTreeView.h"
#include "TreeMapView.h"
#include "FileTopControl.h"
#include "FileSearchControl.h"
#include "FileWatcherControl.h"
#include "FilePermsControl.h"
#include "FinderBasic.h"
#include "FinderMtp.h"
#include "FinderRemote.h"
#include "FinderWsl.h"
#include "ProgressDlg.h"

CWinDirStatModel::CWinDirStatModel()
{
    assert(nullptr == s_singleton);
    s_singleton = this;

    VTRACE(L"sizeof(CItem) = {}", sizeof(CItem));
    VTRACE(L"sizeof(CTreeListItem) = {}", sizeof(CTreeListItem));
    VTRACE(L"sizeof(CWdsListItem) = {}", sizeof(CWdsListItem));
}

CWinDirStatModel::~CWinDirStatModel()
{
    delete m_rootItem;
    s_singleton = nullptr;
}

CWinDirStatModel* CWinDirStatModel::s_singleton = nullptr;

void CWinDirStatModel::ClearScanState()
{
    CWaitCursor wc;

    // Wait for system to fully shut down
    StopScanningEngine(Abort);

    // Stop watchers
    if (CFileWatcherControl::Get() != nullptr) CFileWatcherControl::Get()->StopMonitoring();

    // Clean out icon queue
    GetIconHandler()->ClearAsyncShellInfoQueue();

    // Reset extension data
    GetExtensionData()->clear();
    m_registeredExtensions.clear();

    // Clean up visual artifacts - controllers manage their own root items
    if (CFileTopControl::Get() != nullptr) CFileTopControl::Get()->DeleteAllItems();
    if (CFileTreeControl::Get() != nullptr) CFileTreeControl::Get()->DeleteAllItems();
    if (CFileDupeControl::Get() != nullptr) CFileDupeControl::Get()->DeleteAllItems();
    if (CFileSearchControl::Get() != nullptr) CFileSearchControl::Get()->DeleteAllItems();
    if (CFileWatcherControl::Get() != nullptr) CFileWatcherControl::Get()->ClearResults();
    if (CFilePermsControl::Get() != nullptr) CFilePermsControl::Get()->DeleteAllItems();

    // Clean up structures
    delete m_rootItem;
    m_rootItem = nullptr;
    m_zoomItem = nullptr;
}

bool CWinDirStatModel::ResetScan()
{
    ClearScanState();
    SetScanPathSpec(wds::strEmpty);
    NotifyPanes(MODEL_CHANGE_NEW_ROOT);
    return true;
}

bool CWinDirStatModel::StartScan(const std::wstring& pathSpec)
{
    // Expand All Files view to full window during scan
    CMainFrame::Get()->ExpandFileTabbedView();

    // Decode list of folders to scan, discarding blanks and selections already covered by another root
    const std::vector<std::wstring> selections = NormalizeScanPaths(pathSpec);
    if (selections.empty()) return false;

    // Prepare for new root and delete any existing data
    ClearScanState();

    // Persist the full scan spec, which may contain pipe-separated roots.
    Get()->SetScanPathSpec(JoinString(selections));

    const auto isDrivePath = [](const std::wstring& path)
    {
        return path.size() == 3 && path[1] == L':' && path[2] == L'\\' &&
            (path[0] >= L'A' && path[0] <= L'Z' || path[0] >= L'a' && path[0] <= L'z');
    };

    // Build and register an MTP root with its display name and shell path
    const auto createMtpItem = [](const std::wstring& path, const ITEMTYPE flags)
    {
        std::wstring name = FinderMtp::GetDisplayName(path);
        if (name.empty()) name = path;
        const auto item = CItem::Create(IT_DIRECTORY | ITF_MTP | flags, name);
        item->SetIndex(FinderMtp::RegisterPath(path, path));
        return item;
    };

    // Determine if we should add multiple roots under a single node
    if (selections.size() >= 2)
    {
        // Fetch the localized string for the root computer object
        CComHeapPtr<wchar_t> ppszName;
        CComPtr<IShellItem> psi;
        if (FAILED(SHGetKnownFolderItem(FOLDERID_ComputerFolder, KF_FLAG_DEFAULT, nullptr,
            IID_PPV_ARGS(&psi))) ||
            FAILED(psi->GetDisplayName(SIGDN_NORMALDISPLAY, &ppszName)))
        {
            assert(false);
        }

        const std::wstring name = ppszName != nullptr ?
            static_cast<wchar_t*>(ppszName) : Localization::Lookup(IDS_THISPC);
        m_rootItem = CItem::Create(IT_MYCOMPUTER | ITF_ROOTITEM, name);

        // Add the selected filesystem, device, and remote roots under This PC.
        for (const auto& rootFolder : selections)
        {
            if (StorageSource::IsPath(rootFolder))
            {
                m_rootItem->AddChild(CItem::Create(IT_DIRECTORY | ITF_REMOTE, rootFolder));
                continue;
            }
            if (FinderMtp::IsPath(rootFolder))
            {
                m_rootItem->AddChild(createMtpItem(rootFolder, ITF_NONE));
                continue;
            }

            const bool isDrive = isDrivePath(rootFolder);
            const auto child = CItem::Create(isDrive ? IT_DRIVE :
                FinderWsl::IsPath(rootFolder) ? IT_DIRECTORY | ITF_WSL : IT_DIRECTORY, rootFolder);
            m_rootItem->AddChild(child);

            // Folder roots are never visited by the drive metadata pass, so read their stats here
            if (!isDrive) child->UpdateStatsFromDisk();
        }
    }
    else
    {
        // Create a storage-specific root for a single selection
        const ITEMTYPE type = isDrivePath(selections.front()) ? IT_DRIVE :
            FinderWsl::IsPath(selections.front()) ? IT_DIRECTORY | ITF_WSL : IT_DIRECTORY;
        m_rootItem = StorageSource::IsPath(selections.front()) ?
            CItem::Create(IT_DIRECTORY | ITF_REMOTE | ITF_ROOTITEM, selections.front()) :
            FinderMtp::IsPath(selections.front()) ? createMtpItem(selections.front(), ITF_ROOTITEM) :
            CItem::Create(type | ITF_ROOTITEM, selections.front());
        m_rootItem->UpdateStatsFromDisk();
    }

    // Restore zoom scope to be the root
    m_zoomItem = m_rootItem;

    // Update new root for display
    NotifyPanes(MODEL_CHANGE_NEW_ROOT);
    StartScanningEngine(std::vector({ Get()->GetRootItem() }));
    return true;
}

bool CWinDirStatModel::OpenLoadedScan(CItem* loadedRoot)
{
    CMainFrame::Get()->ExpandFileTabbedView();

    ClearScanState();

    // Determine root spec string using GetNameView to avoid temporary allocations
    std::wstring spec(loadedRoot->GetNameView());
    // Preserve registered MTP paths when rebuilding single- or multi-root scan specs
    if (loadedRoot->IsTypeOrFlag(IT_MYCOMPUTER))
    {
        std::vector<std::wstring> folders;
        std::ranges::transform(loadedRoot->GetChildren(), std::back_inserter(folders),
            [](const CItem* obj) -> std::wstring
            {
                // GetPath() already yields the registered MTP path or the stored folder path
                return obj->IsTypeOrFlag(IT_DRIVE) ? GetDrive(obj->GetNameView()) : obj->GetPath();
            });
        spec = JoinString(folders);
    }
    else if (loadedRoot->IsTypeOrFlag(ITF_MTP))
    {
        spec = loadedRoot->GetPath();
    }
    else if (loadedRoot->IsTypeOrFlag(IT_DRIVE))
    {
        spec = GetDrive(loadedRoot->GetNameView());
    }

    Get()->SetScanPathSpec(spec);

    m_rootItem = loadedRoot;
    m_zoomItem = m_rootItem;

    NotifyPanes(MODEL_CHANGE_NEW_ROOT);
    StartScanningEngine({});
    return true;
}

// The scan spec can be a pipe-separated list of folders, not a filesystem path.
//
void CWinDirStatModel::SetScanPathSpec(const std::wstring& pathSpec)
{
    // MRU would be fine but is not implemented yet.
    m_scanPathSpec = pathSpec;
    SetScanTitle(m_scanPathSpec);
}

// Prefix the window title (with percentage or "Scanning")
//
void CWinDirStatModel::SetScanTitlePrefix(const std::wstring& prefix) const
{
    std::wstring scanName = std::format(L"{} {}", prefix, GetScanTitle());
    scanName = TrimString(scanName);
    CMainFrame::Get()->UpdateFrameTitleForScan(scanName);
}

COLORREF CWinDirStatModel::GetCushionColor(const std::wstring & ext)
{
    const auto& record = GetExtensionData()->find(ext);
    assert(record != GetExtensionData()->end());
    return record->second.color;
}

SExtensionRecord* CWinDirStatModel::GetExtensionDataRecord(const std::wstring& ext)
{
    std::scoped_lock guard(m_extensionMutex);
    return &m_extensionData[ext];
}

// Snapshots every ".ext" key directly under HKEY_CLASSES_ROOT. Rebuilt with the extension
// data so registration tests are lock-free set lookups
void CWinDirStatModel::RebuildRegisteredExtensions()
{
    if (!m_registeredExtensions.empty()) return;

    CRegKey classes;
    if (classes.Open(HKEY_CLASSES_ROOT, nullptr, KEY_READ) != ERROR_SUCCESS) return;

    wchar_t name[UCHAR_MAX + 1];
    for (DWORD i = 0, length = std::size(name); classes.EnumKey(i, name, &length) == ERROR_SUCCESS; ++i, length = std::size(name))
    {
        if (name[0] != L'.') continue;
        _wcslwr_s(name, std::size(name));
        m_registeredExtensions.emplace(name);
    }
}

// True if the extension was present in the HKEY_CLASSES_ROOT snapshot (registered on this PC)
ULONGLONG CWinDirStatModel::GetRootSize() const
{
    assert(m_rootItem != nullptr);
    assert(IsRootDone());
    return m_rootItem->GetSizeLogical();
}

// Starts a refresh of all mount points in our tree.
// Called when the user changes the follow mount points option.
//
void CWinDirStatModel::RefreshReparsePointItems() const
{
    CWaitCursor wc;

    if (CItem* root = GetRootItem(); nullptr != root)
    {
        RecurseRefreshReparsePoints(root);
    }
}

bool CWinDirStatModel::IsRootDone() const
{
    return HasRootItem() && m_rootItem->IsDone();
}

bool CWinDirStatModel::IsScanRunning() const
{
    if (!m_thread.joinable()) return false;

    DWORD exitCode = 0;
    return GetExitCodeThread(const_cast<std::jthread&>(m_thread).native_handle(), &exitCode) &&
        exitCode == STILL_ACTIVE;
}

bool CWinDirStatModel::IsScanSettled() const
{
    return IsRootDone() && !IsScanRunning();
}

void CWinDirStatModel::RunPendingHeapCleanup()
{
    if (!m_heapMinPending.load(std::memory_order_relaxed) || IsScanRunning()) return;

    if (m_heapMinTask.valid() &&
        m_heapMinTask.wait_for(std::chrono::seconds::zero()) != std::future_status::ready) return;

    m_heapMinTask = std::async(std::launch::async, []
    {
        (void) _heapmin();
        ::SetProcessWorkingSetSize(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    });
    m_heapMinPending.store(false, std::memory_order_relaxed);
}

void CWinDirStatModel::SetHighlightExtension(const std::wstring & ext, const bool unregistered)
{
    m_highlightExtension = ext;
    m_highlightUnregistered = unregistered;

    // Precompute the unregistered extensions once so the treemap highlight can test each
    // leaf with a single lock-free lookup instead of a per-leaf registry query
    m_highlightExtensions.clear();
    if (unregistered)
    {
        for (const auto& key : m_extensionData | std::views::keys)
        {
            if (!key.empty() && !IsExtensionRegistered(key)) m_highlightExtensions.insert(key);
        }
    }

    CMainFrame::Get()->UpdatePaneText();
}

// The root item has been deleted.
//
void CWinDirStatModel::UnlinkRoot()
{
    CMainFrame::Get()->InvokeInMessageThread([this]
    {
        CMainFrame::Get()->ExpandFileTabbedView();
        ClearScanState();
        NotifyPanes(MODEL_CHANGE_NEW_ROOT);
        CMainFrame::Get()->SetProgressComplete();
    });
}

// Determines whether a UDC works for a given item.
//
bool CWinDirStatModel::UserDefinedCleanupWorksForItem(USERDEFINEDCLEANUP* udc, const CItem* item) const
{
    // Restrict command-based cleanups to items addressable by filesystem APIs
    return item != nullptr && item->SupportsFilesystemApis() && (
        (item->IsTypeOrFlag(IT_DRIVE) && udc->WorksForDrives) ||
        (item->IsTypeOrFlag(IT_DIRECTORY) && udc->WorksForDirectories) ||
        (item->IsTypeOrFlag(IT_FILE) && udc->WorksForFiles) ||
        (item->HasUncPath() && udc->WorksForUncPaths));
}

bool CWinDirStatModel::TryOpenFileInExplorer(const CItem* item, const std::wstring& verb)
{
    if (!verb.empty() && _wcsicmp(verb.c_str(), L"open") != 0) return false;
    if (!IsElevationActive() || !item->IsTypeOrFlag(IT_FILE) ||
        item->IsTypeOrFlag(ITF_RESERVED) || !item->SupportsFilesystemApis()) return false;

    // Find the desktop Explorer that would launch the file.
    const std::wstring path = item->GetPath();
    CComPtr<IShellWindows> windows;
    CComPtr<IDispatch> desktop, document;
    CComPtr<IWebBrowser2> browser;
    CComPtr<IShellFolderViewDual> view;
    CComPtr<Folder> folder;
    CComPtr<FolderItem> file;
    CComVariant empty;
    long hwnd = 0;
    if (FAILED(windows.CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER)) ||
        windows->FindWindowSW(&empty, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &desktop) != S_OK) return false;

    // Test the existing file with Explorer's token before handing it to an application that may edit it.
    {
        DWORD processId = 0;
        GetWindowThreadProcessId(static_cast<HWND>(LongToHandle(hwnd)), &processId);
        const SmartPointer process(CloseHandle, OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId));
        SmartPointer token(CloseHandle, HANDLE{});
        const auto longPath = FinderBasic::MakeLongPathCompatible(path);
        if (!process || !OpenProcessToken(process, TOKEN_QUERY | TOKEN_DUPLICATE, &token) ||
            !ImpersonateLoggedOnUser(token)) return false;

        const SmartPointer probe(CloseHandle, CreateFile(longPath.c_str(), GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_NO_RECALL, nullptr));
        if (!RevertToSelf()) std::terminate();
        if (!probe.IsValid()) return false;
    }

    // Resolve the selected item in the desktop user's shell namespace.
    if (FAILED(desktop.QueryInterface(&browser)) || FAILED(browser->get_Document(&document)) || !document ||
        FAILED(document.QueryInterface(&view)) || FAILED(view->get_Folder(&folder)) || !folder ||
        FAILED(folder->ParseName(CComBSTR(path.c_str()), &file)) || !file) return false;

    // Let Explorer present the application and report any launch failure once.
    CoAllowSetForegroundWindow(file, nullptr);
    if (const HRESULT hr = file->InvokeVerb(verb.empty() ? empty : CComVariant(verb.c_str()));
        FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED)) DisplayError(TranslateError(hr));
    return true;
}

void CWinDirStatModel::OpenItem(const CItem* item, const std::wstring & verb)
{
    assert(item != nullptr);

    // Delegate file opens to the desktop when scanning as administrator.
    if (item->IsTypeOrFlag(ITF_RESERVED) || TryOpenFileInExplorer(item, verb)) return;

    // Resolve This PC, filesystem paths, and registered MTP PIDLs to shell identities
    CComHeapPtr<ITEMIDLIST_ABSOLUTE __unaligned> pidl;
    pidl.Attach(CreateShellPidl(item));

    // Ignore unresolvable (e.g., deleted) files
    if (pidl == nullptr)
    {
        assert(false);
        return;
    }

    // Invoke the requested verb on the shell item.
    SHELLEXECUTEINFO sei{};
    sei.cbSize = sizeof(sei);
    sei.hwnd = GetMainWindowHandle();
    sei.lpVerb = verb.empty() ? nullptr : verb.c_str();
    sei.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_IDLIST | SEE_MASK_NOZONECHECKS;
    sei.lpIDList = pidl;
    sei.nShow = SW_SHOWNORMAL;
    ShellExecuteEx(&sei);
}

void CWinDirStatModel::RecurseRefreshReparsePoints(CItem* items) const
{
    std::vector<CItem*> toRefresh;

    if (items == nullptr) return;
    std::vector reparseStack({items});
    while (!reparseStack.empty())
    {
        const auto qitem = reparseStack.back();
        reparseStack.pop_back();

        if (!qitem->IsTypeOrFlag(IT_DIRECTORY, IT_DRIVE)) continue;
        for (const auto& child : qitem->GetChildren())
        {
            if (!(child->IsTypeOrFlag(IT_DIRECTORY, IT_DRIVE) || child->IsTypeOrFlag(ITF_ROOTITEM)))
            {
                continue;
            }

            if (CDirStatApp::Get()->IsFollowingAllowed(child->GetReparseTag()))
            {
                toRefresh.push_back(child);
            }
            else
            {
                reparseStack.push_back(child);
            }
        }
    }

    if (!toRefresh.empty())
    {
        RefreshItem(toRefresh);
    }
}

void CWinDirStatModel::RebuildExtensionData()
{
    // Snapshot the registered extensions up front so all registration tests below (and on
    // the UI thread afterwards) are lock-free lookups against an immutable set
    RebuildRegisteredExtensions();

    // Do initial extension information population if necessary
    if (m_extensionData.empty())
    {
        GetRootItem()->ExtensionDataProcessChildren();
    }

    // Each registered extension is colored on its own; when grouping is enabled the
    // unregistered extensions are gathered so the whole group can share one color
    const bool group = COptions::GroupUnregisteredTypes;
    std::vector<CExtensionData::iterator> individual;
    std::vector<CExtensionData::iterator> unregistered;
    individual.reserve(m_extensionData.size());
    for (auto it = m_extensionData.begin(); it != m_extensionData.end(); ++it)
    {
        const bool grouped = group && !it->first.empty() && !IsExtensionRegistered(it->first);
        (grouped ? unregistered : individual).emplace_back(it);
    }

    // Rank color units by descending bytes; the unregistered group is a single unit
    // (marked with index 'groupUnit') sized by the sum of its members
    constexpr size_t groupUnit = SIZE_MAX;
    const ULONGLONG unregisteredBytes = std::ranges::fold_left(unregistered, ULONGLONG{ 0 },
        [](const ULONGLONG total, const auto& it) { return total + it->second.GetBytes(); });

    std::vector<std::pair<ULONGLONG, size_t>> units;
    units.reserve(individual.size() + 1);
    for (const auto [i, it] : std::views::enumerate(individual))
    {
        units.emplace_back(it->second.GetBytes(), static_cast<size_t>(i));
    }
    if (!unregistered.empty()) units.emplace_back(unregisteredBytes, groupUnit);

    // Sort the color units based on total bytes in descending order
    std::ranges::sort(units, [](const auto& a, const auto& b) { return a.first > b.first; });

    // Initialize colors if not already done
    static std::vector<COLORREF> colors;
    if (colors.empty())
    {
        CTreeMap::GetDefaultPalette(colors);
    }

    // Assign palette colors by rank: distinct primary colors first, then the shared fallback
    for (const auto [rank, unit] : std::views::enumerate(units))
    {
        const COLORREF color = colors[std::min(static_cast<size_t>(rank), colors.size() - 1)];
        if (unit.second == groupUnit)
        {
            for (const auto& it : unregistered) it->second.color = color;
        }
        else
        {
            individual[unit.second]->second.color = color;
        }
    }
}

static HRESULT DeleteScannedItems(const std::vector<CItem*>& items, const bool shell, const bool toTrashBin,
    const bool emptyOnly, CProgressDlg& progress, std::vector<CItem*>& refresh)
{
    ScannedDirectoryPins ancestors;
    std::vector<CItem*> roots, queue;
    ScannedShellFiles queuedPaths;
    std::mutex mutex;

    // Keep directly selected paths anchored at their scanned parents throughout the operation.
    for (auto* item : items)
    {
        if (progress.IsCancelled()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        if (item->IsTypeOrFlag(ITF_MTP) || PinScannedDirectory(item->GetParent(), ancestors, refresh))
            roots.push_back(item);
    }

    // The shell may recurse into a folder, so it gets one whole only when every entry left on disk is covered.
    const auto whole = [](const CItem* item, const std::unordered_set<std::wstring_view>& covered)
    {
        const std::unique_ptr<Finder> finder = item->IsTypeOrFlag(ITF_MTP) ?
            std::unique_ptr<Finder>(std::make_unique<FinderMtp>()) : std::make_unique<FinderBasic>();
        for (bool found = finder->FindFile(item); found; found = finder->FindNext())
            if (!covered.contains(finder->GetFileName())) return false;
        return finder->GetResult().outcome == ScanOutcome::Complete;
    };

    // Walk model children only. Permanent deletion removes entries by handle, as the kernel removes a directory only
    // after its last entry. The shell takes files, links and whole folders instead, and also takes what this process
    // was denied, which it can elevate. The walk reports whether the shell covers an entry left on disk.
    const bool elevate = !shell && !IsElevationActive();
    const auto visit = [&](this const auto& self, CItem* item, const std::wstring& path, const bool keep,
        const bool selected) -> bool
    {
        if (progress.IsCancelled()) return false;
        const bool directory = item->IsTypeOrFlag(IT_DIRECTORY);
        const bool mtp = item->IsTypeOrFlag(ITF_MTP);
        const bool descend = directory && !item->IsTypeOrFlag(ITRP_SYMLINK, ITRP_MOUNT, ITRP_JUNCTION);
        if (item->IsTypeOrFlag(ITF_WSL) && directory && (item->GetIndex() == FinderWsl::MountIndex ||
            selected && !FinderWsl::CanEmptyFolder(path))) return false;
        const auto cover = [&]
        {
            const std::scoped_lock lock(mutex);
            queue.push_back(item);
            if (!mtp) queuedPaths.emplace(MakeLower(path), item);
            return true;
        };

        // A denied entry goes to the shell, which can elevate, unless that would reach beyond a link or the scan
        const auto retry = [&](const std::unordered_set<std::wstring_view>& covered)
        {
            return elevate && (!directory || descend && whole(item, covered)) && cover();
        };

        // The shell might follow a link it deletes permanently, so such links leave by handle
        bool remove = !keep && !mtp && (!shell || directory && !descend && !toTrashBin);
        DWORD denial = ERROR_SUCCESS;
        DeletionHandle handle(CloseHandle);
        if (!mtp)
        {
            const DWORD share = descend ? FILE_SHARE_READ : FILE_SHARE_READ | FILE_SHARE_WRITE;
            handle = OpenScannedEntry(item, path, remove, share);
            if (!handle.IsValid() && remove)
            {
                // A folder can grant access to its children while denying deletion of the folder itself.
                denial = GetLastError();
                if (descend && item->HasChildren())
                {
                    remove = false;
                    handle = OpenScannedEntry(item, path, false, FILE_SHARE_READ);
                }
            }
            if (!handle.IsValid())
            {
                if (selected && item->GetParent())
                {
                    const std::scoped_lock lock(mutex);
                    refresh.push_back(item->GetParent());
                }
                return denial == ERROR_ACCESS_DENIED && retry({});
            }
        }

        std::unordered_set<std::wstring_view> covered;
        if (descend)
        {
            const auto child = [&](CItem* entry)
            {
                if (!entry->IsTypeOrFlag(IT_FILE, IT_DIRECTORY) || entry->IsWslRoot()) return;
                std::wstring childPath;
                if (!mtp)
                {
                    childPath.reserve(path.size() + 1 + entry->GetNameView().size());
                    childPath.append(path).append(1, L'\\').append(entry->GetNameView());
                }
                if (!self(entry, childPath, false, false)) return;
                const std::scoped_lock lock(mutex);
                covered.insert(entry->GetNameView());
            };
            const auto& children = item->GetChildren();
            if (shell) std::ranges::for_each(children, child);
            else std::for_each(std::execution::par, children.begin(), children.end(), child);
        }
        if (progress.IsCancelled()) return false;

        // The shell takes files and recycled links as they are, and a folder only when whole
        if (shell)
        {
            if (remove) DeleteEntry(handle);
            return !keep && !remove && (!descend || whole(item, covered)) && cover();
        }

        // Retry eligible deletion failures through the shell.
        const bool removed = remove && DeleteEntry(handle);
        if (remove && !removed) denial = GetLastError();
        if (!keep) progress.Increment();
        return !removed && !keep && (denial == ERROR_ACCESS_DENIED ||
            denial == ERROR_DIR_NOT_EMPTY && !covered.empty()) && retry(covered);
    };

    // Limit parallelism for consecutive file selections to avoid contention on a single directory index.
    const auto parallel = [&](const CItem* item) { return !shell && !emptyOnly && item->IsTypeOrFlag(IT_FILE); };
    const auto together = [&](const CItem* a, const CItem* b) { return parallel(a) && parallel(b); };
    for (const auto run : roots | std::views::chunk_by(together))
    {
        if (progress.IsCancelled()) break;
        if (!parallel(run.front()))
        {
            CItem* item = run.front();
            visit(item, item->IsTypeOrFlag(ITF_MTP) ? std::wstring{} : item->GetPathLong(), emptyOnly, true);
            continue;
        }
        constexpr size_t maxWorkers = 4;
        const auto chunks = run | std::views::chunk((run.size() + maxWorkers - 1) / maxWorkers);
        std::for_each(std::execution::par, chunks.begin(), chunks.end(), [&](const auto chunk)
        {
            for (auto* file : chunk) visit(file, file->GetPathLong(), false, true);
        });
    }

    if (progress.IsCancelled()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);

    // The shell needs only the outermost covered entries, once each, and reaches the rest inside them
    CItem::PruneNested(queue);
    if (queue.empty()) return S_OK;

    // Entries the shell can no longer resolve stay behind for the refresh to show
    DWORD flags = FOFX_SHOWELEVATIONPROMPT | FOF_NOCONFIRMATION | FOF_NO_CONNECTED_ELEMENTS;
    if (toTrashBin) flags |= IsWindows8OrGreater() ? (FOFX_ADDUNDORECORD | FOFX_RECYCLEONDELETE) : FOF_ALLOWUNDO;
    if (!shell || !COptions::ShowMicrosoftProgress) flags |= FOF_NO_UI;
    const auto operation = CreateFileOperation(GetMainWindowHandle(), flags);
    if (!operation) return E_FAIL;
    const auto selection = CreateShellItemArray(queue, &progress, true);
    if (progress.IsCancelled()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (!selection) return S_OK;
    if (const HRESULT result = operation->DeleteItems(selection); FAILED(result)) return result;
    return PerformFileOperation(operation, flags, progress, &queuedPaths);
}

void CWinDirStatModel::OnCleanupDelete(const UINT id)
{
    // Recycling, permanent deletion, and emptying folders share one flow over the outermost selected items
    auto items = GetAllSelected();
    CItem::PruneNested(items);
    const bool toTrashBin = id == ID_CLEANUP_DELETE_BIN;
    const bool emptyOnly = id == ID_CLEANUP_EMPTY_FOLDER;
    const bool hasRemoteItems = std::ranges::any_of(items,
        [](const CItem* item) { return item->IsTypeOrFlag(ITF_REMOTE); });
    if (toTrashBin && hasRemoteItems) return;
    auto& showDeleteWarning = toTrashBin ?
        COptions::ShowDeleteToRecycleBinWarning : COptions::ShowDeletePermanentlyWarning;
    if (showDeleteWarning)
    {
        // Build list of file paths for the message box
        std::vector<std::wstring> filePaths;
        filePaths.reserve(items.size());
        for (const auto& item : items) filePaths.emplace_back(item->GetPath());

        // Display the file deletion warning dialog with custom width and height. A deletion ending meanwhile holds
        // its refresh, which would free the items listed here.
        const std::wstring warning = emptyOnly ? Localization::Lookup(IDS_EMPTY_FOLDER_WARNING) : hasRemoteItems ?
            Localization::Format(IDS_OPERATION_CONFIRMATIONs, GetLocalizedMenuText(IDS_MENU_DELETE)) :
            Localization::Lookup(IDS_DELETE_WARNING);
        m_deletionConfirming = true;
        const auto result = CMessageBoxDlg::Show(warning, filePaths, Localization::Lookup(IDS_DONT_SHOW_AGAIN), false,
            MB_YESNO | MB_ICONWARNING, GetMainWindow(), { 600, 400 }, Localization::Lookup(IDS_DELETE_TITLE));
        m_deletionConfirming = false;
        if (result.nID != IDYES)
        {
            if (!m_deleting) FinishDeletions();
            return;
        }

        // Save off the deletion warning preference
        showDeleteWarning = !result.isChecked;
    }

    // Clear active selections
    if (!emptyOnly)
    {
        GetFocusControl()->DeselectAll();
        Get()->InvalidateSelectionCache();
    }

    // Queue what is not queued yet, by kind: remote storage, the shell, or the scanned filesystem. Recycling goes
    // through the shell, as does every local deletion while Microsoft's dialogs show progress.
    const bool microsoft = COptions::ShowMicrosoftProgress;
    const auto queued = [this](const CItem* item)
    {
        for (; item != nullptr; item = item->GetParent()) if (m_deletionItems.contains(item)) return true;
        return false;
    };
    std::array<DeletionBatch, 3> batches{};
    for (CItem* item : items)
    {
        if (queued(item)) continue;
        const auto kind = item->IsTypeOrFlag(ITF_REMOTE) ? DeletionKind::Remote :
            item->IsTypeOrFlag(ITF_MTP) || toTrashBin || microsoft ? DeletionKind::Shell : DeletionKind::Native;
        auto& batch = batches[std::to_underlying(kind)];
        batch.kind = kind;
        batch.toTrashBin = toTrashBin;
        batch.emptyOnly = emptyOnly;
        batch.items.push_back(item);

        // Remote prefixes contribute only their scanned files. The shell reports its own progress.
        if (kind == DeletionKind::Remote) batch.estimate += item->IsTypeOrFlag(IT_FILE) ? 1 : item->GetFilesCount();
        if (kind == DeletionKind::Native) batch.estimate += (emptyOnly ? 0 : 1) + item->GetItemsCount();

        // Emptying a folder leaves it for a later deletion to take
        if (!emptyOnly) m_deletionItems.insert(item);
    }
    {
        const std::scoped_lock lock(m_deletionMutex);
        for (auto& batch : batches)
        {
            if (batch.items.empty()) continue;
            if (m_deleting) m_deletionProgress->Queue(batch.estimate);
            m_deletions.push_back(std::move(batch));
        }
    }
    if (m_deleting) return;
    if (m_deletions.empty()) return FinishDeletions();

    // Start the worker, which shows our dialog for each batch that Microsoft's dialogs do not show
    m_deleting = true;
    m_deletionProgress = std::make_unique<CProgressDlg>(0, CProgressDlg::Flags::None, GetMainWindow(),
        [this](CProgressDlg* progress) { RunDeletions(*progress); });
    for (const auto& batch : m_deletions) m_deletionProgress->Queue(batch.estimate);
    if (!m_deletionProgress->ShowModeless([this]
    {
        // Run batches queued after the worker found its queue empty
        const std::scoped_lock lock(m_deletionMutex);
        return !m_deletions.empty() && !m_deletionAborted;
    }, [this] { FinishDeletions(); })) FinishDeletions();
}

void CWinDirStatModel::RunDeletions(CProgressDlg& progress)
{
    const ComApartmentScope com;
    const bool microsoft = COptions::ShowMicrosoftProgress;
    for (;;)
    {
        DeletionBatch batch;
        {
            const std::scoped_lock lock(m_deletionMutex);
            if (m_deletions.empty() || m_deletionAborted || progress.IsCancelled()) return;
            batch = std::move(m_deletions.front());
            m_deletions.pop_front();
            progress.NextBatch(batch.estimate);
        }

        // Our dialog shows remote and silent work; Microsoft's dialogs show the shell's own
        ShowWindowAsync(progress.Handle(), !microsoft || batch.kind == DeletionKind::Remote ? SW_SHOWNA : SW_HIDE);
        std::vector<CItem*> refresh;
        std::wstring error;
        bool aborted = false;
        if (batch.kind == DeletionKind::Remote)
        {
            // Only the selections remote storage reconciled need a refresh
            auto result = FinderRemote::Delete(batch.items, &progress, batch.emptyOnly);
            batch.items = std::move(result.refresh);
            error = std::move(result.error);
        }
        else
        {
            // Cancelling Microsoft's dialog ends the deletions still queued; a failed shell operation is reported
            const HRESULT result = DeleteScannedItems(batch.items, batch.kind == DeletionKind::Shell, batch.toTrashBin,
                batch.emptyOnly, progress, refresh);
            aborted = result == HRESULT_FROM_WIN32(ERROR_CANCELLED);
            if (FAILED(result) && !aborted) error = TranslateError(result);
        }

        // Refresh attempted selections and any parents whose scanned entries could no longer be verified.
        for (CItem* item : batch.items)
        {
            const bool parent = batch.kind == DeletionKind::Remote ? !batch.emptyOnly :
                item->IsTypeOrFlag(ITF_MTP) && item->IsTypeOrFlag(IT_FILE);
            if (CItem* target = parent ? item->GetParent() : item) refresh.push_back(target);
            if (CItem* recycler = batch.toTrashBin ? item->FindRecyclerItem() : nullptr) refresh.push_back(recycler);
        }
        const std::scoped_lock lock(m_deletionMutex);
        m_deletionRefresh.append_range(refresh);
        if (aborted) m_deletionAborted = true;
        if (!error.empty()) m_deletionErrors += (m_deletionErrors.empty() ? L"" : L"\n") + error;
    }
}

void CWinDirStatModel::FinishDeletions()
{
    // Drop what a cancellation left queued, then refresh what the deletions changed now that none read the tree.
    // While a deletion prompt is open, the results wait for the deletion it may start.
    std::vector<CItem*> refresh;
    std::wstring errors;
    {
        const std::scoped_lock lock(m_deletionMutex);
        m_deletions.clear();
        if (!m_deletionConfirming)
        {
            refresh = std::exchange(m_deletionRefresh, {});
            errors = std::exchange(m_deletionErrors, {});
        }
        m_deletionAborted = false;
    }
    m_deletionItems.clear();
    m_deleting = false;
    if (std::exchange(m_deletionAbandoned, false) || m_deletionConfirming) return;
    if (!errors.empty()) ShowMessageBox(GetMainWindowHandle(), errors, wds::strWinDirStat, MB_OK | MB_ICONERROR);
    if (!refresh.empty()) RefreshItem(refresh);
}

void CWinDirStatModel::CancelDeletions(const bool abandon)
{
    // Stop the worker, including a shell operation it waits on. Abandoning skips the refresh, as when the tree the
    // worker reads goes away.
    if (!m_deleting) return;
    m_deletionAbandoned = abandon;
    m_deletionProgress->SendMessage(WM_COMMAND, IDCANCEL);
}

void CWinDirStatModel::SetZoomItem(CItem* item)
{
    if (item == nullptr) return;

    CItem* const previousZoom = std::exchange(m_zoomItem, item);
    CTreeListControl* pControl = GetFocusControl();
    pControl->Invalidate();
    pControl->UpdateWindow();
    NotifyPanes(MODEL_CHANGE_ZOOM, previousZoom);
}

// Starts a refresh of an item.
// If the physical item has been deleted,
// updates selection, zoom and working item accordingly.
//
void CWinDirStatModel::RefreshItem(const std::vector<CItem*>& item) const
{
    Get()->StartScanningEngine(item);
}

bool CWinDirStatModel::ConfirmOperation(const std::wstring_view operationId, Setting<bool>& prompt,
    const std::wstring_view detail)
{
    return ConfirmOperation(operationId, prompt, std::span<CItem* const>{}, detail);
}

bool CWinDirStatModel::ConfirmOperation(const std::wstring_view operationId, Setting<bool>& prompt,
    const std::span<CItem* const> affectedItems, const std::wstring_view detail)
{
    if (!prompt) return true;

    const std::wstring operation = GetLocalizedMenuText(operationId, detail);
    assert(!operation.empty());
    if (operation.empty()) return false;

    std::vector<std::wstring> affectedPaths;
    affectedPaths.reserve(affectedItems.size());
    for (const CItem* item : affectedItems) affectedPaths.emplace_back(item->GetPath());

    const auto [nID, isChecked] = CMessageBoxDlg::Show(
        Localization::Format(IDS_OPERATION_CONFIRMATIONs, operation), affectedPaths,
        Localization::Lookup(IDS_DONT_SHOW_AGAIN), false, MB_YESNO | MB_ICONWARNING, GetMainWindow(),
        affectedPaths.empty() ? CSize{} : CSize{ 600, 400 }, Localization::Lookup(IDS_DELETE_TITLE));
    if (nID != IDYES) return false;

    prompt = !isChecked;
    return true;
}

void CWinDirStatModel::PerformUserDefinedCleanup(USERDEFINEDCLEANUP* udc, const CItem* item)
{
    CWaitCursor wc;

    const std::wstring path = item->GetPath();

    // Verify that path still exists
    if (item->IsTypeOrFlag(IT_DIRECTORY, IT_DRIVE))
    {
        if (!FolderExists(path) && !DriveExists(path))
        {
            DisplayError(Localization::Format(IDS_PATHs_NOT_EXIST, path));
            throw std::exception{};
        }
    }
    else
    {
        assert(item->IsTypeOrFlag(IT_FILE));

        if (!::PathFileExists(path.c_str()))
        {
            DisplayError(Localization::Format(IDS_PATHs_NOT_EXIST, path));
            throw std::exception{};
        }
    }

    if (udc->RecurseIntoSubdirectories)
    {
        assert(item->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY));

        RecursiveUserDefinedCleanup(udc, path, path);
    }
    else
    {
        CallUserDefinedCleanup(item->IsTypeOrFlag(IT_DIRECTORY, IT_DRIVE), udc->CommandLine.Obj(), path, path, udc->ShowConsoleWindow, udc->WaitForCompletion);
    }
}

void CWinDirStatModel::RefreshAfterUserDefinedCleanup(const USERDEFINEDCLEANUP* udc, CItem* item, std::vector<CItem*> & refreshQueue) const
{
    // Do not refresh if we are not set to wait
    if (!udc->WaitForCompletion.Obj())
    {
        return;
    }

    switch (static_cast<REFRESHPOLICY>(udc->RefreshPolicy.Obj()))
    {
    case RP_NO_REFRESH:
        break;

    case RP_REFRESH_THIS_ENTRY:
        {
            refreshQueue.push_back(item);
        }
        break;

    case RP_REFRESH_THIS_ENTRYS_PARENT:
        {
            refreshQueue.push_back(nullptr == item->GetParent() ? item : item->GetParent());
        }
        break;
    }
}

void CWinDirStatModel::RecursiveUserDefinedCleanup(USERDEFINEDCLEANUP* udc, const std::wstring& rootPath, const std::wstring& currentPath)
{
    // (Depth first.)

    std::vector<std::wstring> directories;
    FinderBasic finder;
    for (bool b = finder.FindFile(currentPath); b; b = finder.FindNext())
    {
        if (finder.IsDirectory() && CDirStatApp::Get()->IsFollowingAllowed(finder.GetReparseTag()))
            directories.push_back(finder.GetFilePath());
    }
    for (const auto& directory : directories) RecursiveUserDefinedCleanup(udc, rootPath, directory);

    CallUserDefinedCleanup(true, udc->CommandLine.Obj(), rootPath, currentPath, udc->ShowConsoleWindow, true);
}

void CWinDirStatModel::CallUserDefinedCleanup(const bool isDirectory, const std::wstring& format, const std::wstring& rootPath, const std::wstring& currentPath, const bool showConsoleWindow, const bool wait)
{
    const std::wstring userCommandLine = BuildUserDefinedCleanupCommandLine(format, rootPath, currentPath);

    const std::wstring app = GetCOMSPEC();
    std::wstring cmdline = GetBaseNameFromPath(app) + L" /C " + userCommandLine;
    const std::wstring directory = isDirectory ? currentPath : GetFolderNameFromPath(currentPath);

    STARTUPINFO si { sizeof(si) };
    si.dwFlags     = STARTF_USESHOWWINDOW;
    si.wShowWindow = showConsoleWindow ? SW_SHOWNORMAL : SW_HIDE;

    PROCESS_INFORMATION pi{};
    if (CreateProcess(app.c_str(), cmdline.data(), nullptr, nullptr, false,
        0, nullptr, directory.c_str(), &si, &pi) == 0)
    {
        DisplayError(Localization::Format(IDS_PROCESS_FAILEDss, app, TranslateError()));
        throw std::exception{};
    }

    CloseHandle(pi.hThread);

    if (wait)
    {
        CWinApp::WaitForHandleWithUiUpdates(pi.hProcess);
    }

    CloseHandle(pi.hProcess);
}

std::wstring CWinDirStatModel::BuildUserDefinedCleanupCommandLine(const std::wstring & format, const std::wstring & rootPath, const std::wstring & currentPath)
{
    const std::wstring rootName    = GetBaseNameFromPath(rootPath);
    const std::wstring currentName = GetBaseNameFromPath(currentPath);

    std::wstring s = format;

    // Because file names can contain "%", we first replace our placeholders with
    // strings which contain a forbidden character.
    ReplaceString(s, L"%p", L">p");
    ReplaceString(s, L"%n", L">n");
    ReplaceString(s, L"%sp", L">sp");
    ReplaceString(s, L"%sn", L">sn");

    // Now substitute
    ReplaceString(s, L">p", rootPath);
    ReplaceString(s, L">n", rootName);
    ReplaceString(s, L">sp", currentPath);
    ReplaceString(s,L">sn", currentName);

    return s;
}

void CWinDirStatModel::PushReselectChild(CItem* item)
{
    if (item != nullptr) m_reselectChildStack.push_back(item);
}

CItem* CWinDirStatModel::PopReselectChild()
{
    if (m_reselectChildStack.empty()) return nullptr;
    CItem* item = m_reselectChildStack.back();
    m_reselectChildStack.pop_back();
    return item;
}

bool CWinDirStatModel::FileTreeHasFocus()
{
    return LF_FILETREE == CMainFrame::Get()->GetLogicalFocus();
}

bool CWinDirStatModel::DupeListHasFocus()
{
    return LF_DUPELIST == CMainFrame::Get()->GetLogicalFocus();
}

bool CWinDirStatModel::TopListHasFocus()
{
    return LF_TOPLIST == CMainFrame::Get()->GetLogicalFocus();
}

bool CWinDirStatModel::SearchListHasFocus()
{
    return LF_SEARCHLIST == CMainFrame::Get()->GetLogicalFocus();
}

bool CWinDirStatModel::WatcherListHasFocus()
{
    return LF_WATCHERLIST == CMainFrame::Get()->GetLogicalFocus();
}

bool CWinDirStatModel::PermsListHasFocus()
{
    return LF_PERMSLIST == CMainFrame::Get()->GetLogicalFocus();
}

CTreeListControl* CWinDirStatModel::GetFocusControl()
{
    if (DupeListHasFocus()) return CFileDupeControl::Get();
    if (TopListHasFocus()) return CFileTopControl::Get();
    if (SearchListHasFocus()) return CFileSearchControl::Get();
    if (WatcherListHasFocus()) return CFileWatcherControl::Get();
    if (PermsListHasFocus()) return CFilePermsControl::Get();
    return CFileTreeControl::Get();
}

void CWinDirStatModel::NotifyPanes(const MODEL_CHANGE change, CItem* item)
{
    NotifyPanesExcept(nullptr, change, item);
}

void CWinDirStatModel::NotifyPanesExcept(CWnd* sender, const MODEL_CHANGE change, CItem* item)
{
    InvalidateSelectionCache();

    if (CMainFrame::Get() != nullptr)
    {
        CMainFrame::Get()->UpdateAllPanes(sender, change, item);
    }
}

std::span<CItem* const> CWinDirStatModel::GetSelectedItemsView()
{
    // Check if we can use cached results
    const auto currentFocus = CMainFrame::Get()->GetLogicalFocus();
    if (m_selectionCacheValid && m_cachedFocus == currentFocus)
    {
        return m_cachedSelection;
    }

    // Query fresh selection data
    auto selection = GetFocusControl()->GetAllSelected<CItem>();

    // Expand any visual items if the direct item fetch did not work, and file tree <Files> nodes in any selection
    const bool expandVisual = selection.empty() || GetFocusControl() == CFileTreeControl::Get();
    if (expandVisual) for (const auto item : GetFocusControl()->GetAllSelected<CTreeListItem>(true))
    {
        // If item has no direct link but has children, expand to children
        // Skip root container nodes (no parent) - they should not proxy as a full selection
        if (item->GetLinkedItem()) continue;
        if (item->GetParent() == nullptr) continue;

        for (const auto i : std::views::iota(0, item->GetTreeListChildCount()))
        {
            if (const auto linkedItem = item->GetTreeListChild(i)->GetLinkedItem())
            {
                selection.push_back(linkedItem);
            }
        }
    }

    // Update cache
    m_cachedFocus = currentFocus;
    m_cachedSelection = std::move(selection);
    m_selectionCacheValid = true;

    return m_cachedSelection;
}

std::vector<CItem*> CWinDirStatModel::GetAllSelected()
{
    const auto selection = GetSelectedItemsView();
    return { selection.begin(), selection.end() };
}
