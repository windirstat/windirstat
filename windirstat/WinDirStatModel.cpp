// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "FileTreeView.h"
#include "FileCategories.h"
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

    // Stop scan workers before releasing data they can access.
    StopScanningEngine(Abort);

    // Stop watchers
    if (auto* watcher = CFileWatcherControl::Get()) watcher->StopMonitoring();

    // Clean out icon queue
    GetIconHandler()->ClearAsyncShellInfoQueue();

    // Reset extension data
    m_extensionDataReady = false;
    m_highlightExtension.reset();
    m_highlightGroup = nullptr;
    m_grouping = {};
    m_extensionData.clear();
    m_registeredExtensions.clear();

    // Clear control-owned rows before releasing the scan root.
    if (auto* top = CFileTopControl::Get()) top->DeleteAllItems();
    if (auto* tree = CFileTreeControl::Get()) tree->DeleteAllItems();
    if (auto* duplicates = CFileDupeControl::Get()) duplicates->DeleteAllItems();
    if (auto* search = CFileSearchControl::Get()) search->DeleteAllItems();
    if (auto* watcher = CFileWatcherControl::Get()) watcher->ClearResults();
    if (auto* permissions = CFilePermsControl::Get()) permissions->DeleteAllItems();

    // Clean up structures
    delete m_rootItem;
    m_rootItem = nullptr;
    m_zoomItem = nullptr;
}

void CWinDirStatModel::ResetScan()
{
    ClearScanState();
    m_scanPathSpec.clear();
    NotifyPanes(MODEL_CHANGE_NEW_ROOT);
}

bool CWinDirStatModel::StartScan(const std::wstring& pathSpec)
{
    // Expand All Files view to full window during scan
    CMainFrame::Get()->ExpandFileTabbedView();

    // Decode list of folders to scan, discarding blanks and selections already covered by another root
    const auto selections = NormalizeScanPaths(pathSpec);
    if (selections.empty()) return false;

    // Prepare for new root and delete any existing data
    ClearScanState();

    // Persist the full scan spec, which may contain pipe-separated roots.
    m_scanPathSpec = JoinString(selections);

    // Each selection uses the same storage backend whether scanned alone or under This PC.
    const auto createRoot = [](const std::wstring& path, const ITEMTYPE flags)
    {
        if (StorageSource::IsPath(path)) return CItem::Create(IT_DIRECTORY | ITF_REMOTE | flags, path);
        if (FinderMtp::IsPath(path))
        {
            // Register the shell path and show the device name when available.
            const std::wstring name = FinderMtp::GetDisplayName(path);
            auto* item = CItem::Create(IT_DIRECTORY | ITF_MTP | flags, name.empty() ? path : name);
            item->SetIndex(FinderMtp::RegisterPath(path, path));
            return item;
        }

        const bool drive = path.size() == 3 && path.ends_with(L":\\") &&
            ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z'));
        const ITEMTYPE type = drive ? IT_DRIVE : FinderWsl::IsPath(path) ? IT_DIRECTORY | ITF_WSL : IT_DIRECTORY;
        return CItem::Create(type | flags, path);
    };

    // Multiple scan targets share a single This PC root.
    if (selections.size() > 1)
    {
        // Fetch the localized string for the root computer object
        CComHeapPtr<wchar_t> displayName;
        CComPtr<IShellItem> computer;
        if (FAILED(SHGetKnownFolderItem(FOLDERID_ComputerFolder, KF_FLAG_DEFAULT, nullptr,
            IID_PPV_ARGS(&computer))) || FAILED(computer->GetDisplayName(SIGDN_NORMALDISPLAY, &displayName)))
        {
            assert(false);
        }

        const std::wstring name = displayName != nullptr ?
            static_cast<wchar_t*>(displayName) : Localization::Lookup(IDS_THISPC);
        m_rootItem = CItem::Create(IT_MYCOMPUTER | ITF_ROOTITEM, name);

        // Add the selected filesystem, device, and remote roots under This PC.
        for (const auto& rootFolder : selections)
        {
            auto* child = createRoot(rootFolder, ITF_NONE);
            m_rootItem->AddChild(child);

            // Folder roots are never visited by the drive metadata pass, so read their stats here
            if (child->IsTypeOrFlag(IT_DIRECTORY)) child->UpdateStatsFromDisk();
        }
    }
    else
    {
        m_rootItem = createRoot(selections.front(), ITF_ROOTITEM);
        m_rootItem->UpdateStatsFromDisk();
    }

    // Restore zoom scope to be the root
    m_zoomItem = m_rootItem;

    // Update new root for display
    NotifyPanes(MODEL_CHANGE_NEW_ROOT);
    StartScanningEngine({ m_rootItem });
    return true;
}

bool CWinDirStatModel::OpenLoadedScan(CItem* loadedRoot)
{
    CMainFrame::Get()->ExpandFileTabbedView();

    ClearScanState();

    // Use drive letters and registered device paths when rebuilding the list of scan targets.
    if (loadedRoot->IsTypeOrFlag(IT_MYCOMPUTER))
    {
        m_scanPathSpec.clear();
        for (const auto [index, root] : std::views::enumerate(loadedRoot->GetChildren()))
        {
            if (index != 0) m_scanPathSpec += wds::chrPipe;
            m_scanPathSpec += root->IsTypeOrFlag(IT_DRIVE) ? GetDrive(root->GetNameView()) : root->GetPath();
        }
    }
    else if (loadedRoot->IsTypeOrFlag(ITF_MTP)) m_scanPathSpec = loadedRoot->GetPath();
    else if (loadedRoot->IsTypeOrFlag(IT_DRIVE)) m_scanPathSpec = GetDrive(loadedRoot->GetNameView());
    else m_scanPathSpec = loadedRoot->GetNameView();

    m_rootItem = loadedRoot;
    m_zoomItem = m_rootItem;

    NotifyPanes(MODEL_CHANGE_NEW_ROOT);
    StartScanningEngine({});
    return true;
}

// Prefix the scan targets with the current progress or scanning status.
void CWinDirStatModel::SetScanTitlePrefix(const std::wstring& prefix) const
{
    std::wstring scanName = std::format(L"{} {}", prefix, m_scanPathSpec);
    CMainFrame::Get()->UpdateFrameTitleForScan(TrimString(scanName));
}

COLORREF CWinDirStatModel::GetCushionColor(const std::wstring& ext) const
{
    const auto record = m_extensionData.find(ext);
    assert(record != m_extensionData.end());
    return record->second.color;
}

SExtensionRecord* CWinDirStatModel::GetExtensionDataRecord(const std::wstring& ext)
{
    std::scoped_lock guard(m_extensionMutex);
    return &m_extensionData[ext];
}

// Cache registered extensions for the scan so grouping and highlighting can query them without registry I/O.
void CWinDirStatModel::RebuildRegisteredExtensions()
{
    if (!m_registeredExtensions.empty()) return;

    CRegKey classes;
    if (classes.Open(HKEY_CLASSES_ROOT, nullptr, KEY_READ) != ERROR_SUCCESS) return;

    wchar_t name[UCHAR_MAX + 1];
    for (DWORD i = 0; ; ++i)
    {
        DWORD length = std::size(name);
        if (classes.EnumKey(i, name, &length) != ERROR_SUCCESS) break;
        if (name[0] != L'.') continue;
        m_registeredExtensions.insert(InvariantLower({ name, length }));
    }
}

// Extension percentages use logical bytes regardless of the treemap size setting.
ULONGLONG CWinDirStatModel::GetRootLogicalSize() const
{
    assert(IsRootDone());
    return m_rootItem->GetSizeLogical();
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

const std::wstring& CWinDirStatModel::GetGroupKey(const std::wstring& ext) const
{
    const auto& [groups, categories] = m_grouping;
    if (groups.empty()) return ext;
    if (const auto it = groups.find(UnregisteredGroupKey); it != groups.end())
        return it->second.members.contains(ext) ? UnregisteredGroupKey : ext;

    const auto it = categories.find(ext);
    return it == categories.end() ? FileCategories::OtherKey : it->second;
}

CWinDirStatModel::ExtensionGrouping CWinDirStatModel::PrepareExtensionGroups()
{
    ExtensionGrouping grouping;
    if (COptions::GroupByCategory)
    {
        const auto categories = FileCategories::Load(COptions::FileTypeCategories);
        const auto labels = FileCategories::Labels(categories);
        for (const auto [index, category] : std::views::enumerate(categories))
        {
            grouping.groups[category.name].label = labels[index];
            for (const auto& ext : category.extensions) grouping.categoryKeys.try_emplace(ext, category.name);
        }
        grouping.groups[FileCategories::OtherKey].label = FileCategories::DisplayName(FileCategories::OtherKey);
    }
    else if (COptions::GroupUnregisteredTypes)
    {
        grouping.groups[UnregisteredGroupKey].label = UnregisteredGroupKey;
    }
    return grouping;
}

void CWinDirStatModel::SetHighlightExtension(std::optional<std::wstring> key)
{
    m_highlightExtension = std::move(key);
    const auto group = m_highlightExtension ? m_grouping.groups.find(*m_highlightExtension) : m_grouping.groups.end();
    m_highlightGroup = group == m_grouping.groups.end() ? nullptr : &group->second;
    CMainFrame::Get()->UpdatePaneText();
}

// Clear the deleted scan root and reset progress on the UI thread.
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

bool CWinDirStatModel::CanRunUserDefinedCleanup(const size_t index)
{
    // Positional menu commands bypass the frame's accelerator and deletion checks.
    if (IsDeleting() || !IsScanSettled() || index >= COptions::UserDefinedCleanups.size() ||
        !(FileTreeHasFocus() || DupeListHasFocus() || TopListHasFocus())) return false;

    const auto& cleanup = COptions::UserDefinedCleanups[index];
    const auto items = GetSelectedItemsView();
    return cleanup.Enabled.Obj() && !items.empty() && std::ranges::all_of(items, [&](const CItem* item)
    {
        // Restrict command-based cleanups to items addressable by filesystem APIs.
        return item && item->SupportsFilesystemApis() && (
            (item->IsTypeOrFlag(IT_DRIVE) && cleanup.WorksForDrives.Obj()) ||
            (item->IsTypeOrFlag(IT_DIRECTORY) && cleanup.WorksForDirectories.Obj()) ||
            (item->IsTypeOrFlag(IT_FILE) && cleanup.WorksForFiles.Obj()) ||
            (item->HasUncPath() && cleanup.WorksForUncPaths.Obj()));
    });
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

void CWinDirStatModel::RebuildExtensionData()
{
    auto grouping = PrepareExtensionGroups();
    RebuildExtensionData(grouping);
    PublishExtensionGroups(std::move(grouping));
}

void CWinDirStatModel::PublishExtensionGroups(ExtensionGrouping&& grouping)
{
    m_highlightExtension.reset();
    m_highlightGroup = nullptr;
    m_grouping = std::move(grouping);
    m_extensionDataReady = true;
}

void CWinDirStatModel::RebuildExtensionData(ExtensionGrouping& grouping)
{
    // Imported scans do not accumulate extension statistics during enumeration.
    if (m_extensionData.empty()) GetRootItem()->ExtensionDataProcessChildren();

    auto& groups = grouping.groups;
    const auto other = groups.find(FileCategories::OtherKey);
    const auto unregistered = groups.find(UnregisteredGroupKey);
    if (unregistered != groups.end()) RebuildRegisteredExtensions();

    // Rank individual extensions directly unless they share a color and a row.
    std::vector<SExtensionRecord*> ranked;
    ranked.reserve(other == groups.end() ? m_extensionData.size() : groups.size());
    for (auto& [ext, record] : m_extensionData)
    {
        SExtensionGroup* group = nullptr;
        if (other != groups.end())
        {
            const auto it = grouping.categoryKeys.find(ext);
            group = it == grouping.categoryKeys.end() ? &other->second : &groups.at(it->second);
        }
        else if (unregistered != groups.end() && !ext.empty() && !m_registeredExtensions.contains(ext))
            group = &unregistered->second;

        if (group == nullptr)
        {
            ranked.push_back(&record);
            continue;
        }

        const auto files = record.GetFiles();
        if (files == 0) continue;
        group->members.insert(ext);
        group->totals.files.fetch_add(files, std::memory_order_relaxed);
        group->totals.bytes.fetch_add(record.GetBytes(), std::memory_order_relaxed);
    }
    for (auto& group : groups | std::views::values)
        if (!group.members.empty()) ranked.push_back(&group.totals);

    // Only rank entries with distinct palette colors. All smaller entries share the last color.
    const auto colors = CTreeMap::GetDefaultPalette();
    const auto end = ranked.begin() + std::min(ranked.size(), colors.size());
    std::ranges::partial_sort(ranked, end, std::greater{}, &SExtensionRecord::GetBytes);
    for (const auto [rank, record] : std::views::enumerate(ranked))
        record->color = colors[std::min(static_cast<size_t>(rank), colors.size() - 1)];
    for (const auto& group : groups | std::views::values)
        for (const auto& ext : group.members) m_extensionData.at(ext).color = group.totals.color;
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

    // Catch exceptions inside the parallel walk and report the first failure after all visits return.
    std::atomic<bool> failed = false;
    std::exception_ptr failure;
    const auto stopped = [&] { return progress.IsCancelled() || failed; };
    const auto visitParallel = [&](const auto& entries, const auto& action)
    {
        std::for_each(std::execution::par, entries.begin(), entries.end(), [&](const auto& entry)
        {
            if (stopped()) return;
            try { action(entry); }
            catch (...)
            {
                if (!failed.exchange(true)) failure = std::current_exception();
            }
        });
    };

    // Walk model children only. Permanent deletion removes entries by handle, as the kernel removes a directory only
    // after its last entry. The shell takes files, links and whole folders instead, and also takes what this process
    // was denied, which it can elevate. The walk reports whether the shell covers an entry left on disk.
    const bool elevate = !shell && !IsElevationActive();
    const auto visit = [&](this const auto& self, CItem* item, const std::wstring& path, const bool keep,
        const bool selected) -> bool
    {
        if (stopped()) return false;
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
            else visitParallel(children, child);
        }
        if (stopped()) return false;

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
        if (stopped()) break;
        if (!parallel(run.front()))
        {
            CItem* item = run.front();
            visit(item, item->IsTypeOrFlag(ITF_MTP) ? std::wstring{} : item->GetPathLong(), emptyOnly, true);
            continue;
        }
        constexpr size_t maxWorkers = 4;
        const auto chunks = run | std::views::chunk((run.size() + maxWorkers - 1) / maxWorkers);
        visitParallel(chunks, [&](const auto chunk)
        {
            for (auto* file : chunk) visit(file, file->GetPathLong(), false, true);
        });
    }

    if (failure) std::rethrow_exception(failure);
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
        const auto result = CMessageBoxDlg::Show(warning, std::move(filePaths),
            Localization::Lookup(IDS_DONT_SHOW_AGAIN), false, MB_YESNO | MB_ICONWARNING,
            GetMainWindow(), { 600, 400 }, Localization::Lookup(IDS_DELETE_TITLE));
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

    // Queue unqueued items by kind: remote storage, shell (recycling or Microsoft dialogs), or filesystem.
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
    }, [this](const DWORD error) { FinishDeletions(error); })) FinishDeletions(ERROR_GEN_FAILURE);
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
            if (!parent) refresh.push_back(item);
            else if (CItem* folder = item->GetParent()) refresh.push_back(folder);
            if (CItem* recycler = batch.toTrashBin ? item->FindRecyclerItem() : nullptr) refresh.push_back(recycler);
        }
        const std::scoped_lock lock(m_deletionMutex);
        m_deletionRefresh.append_range(refresh);
        if (aborted) m_deletionAborted = true;
        if (!error.empty())
        {
            if (!m_deletionErrors.empty()) m_deletionErrors += L'\n';
            m_deletionErrors += error;
        }
    }
}

void CWinDirStatModel::FinishDeletions(const DWORD workerError)
{
    // Drop what a cancellation left queued, then refresh what the deletions changed now that none read the tree.
    // While a deletion prompt is open, the results wait for the deletion it may start.
    std::vector<CItem*> refresh;
    std::wstring errors;
    {
        const std::scoped_lock lock(m_deletionMutex);
        m_deletions.clear();

        // A failed worker can leave a partially processed batch with no record of the affected branches.
        if (workerError && !m_deletionAbandoned)
        {
            if (HasRootItem()) m_deletionRefresh = { GetRootItem() };
            if (!m_deletionErrors.empty()) m_deletionErrors += L'\n';
            m_deletionErrors += TranslateError(workerError);
        }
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
    if (!refresh.empty()) RefreshItem(std::move(refresh));
}

void CWinDirStatModel::CancelDeletions(const bool abandon)
{
    // Stop the worker and any active shell wait; abandoning skips the refresh when the tree is closing.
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

// The scanner updates the selection and zoom if an item no longer exists.
void CWinDirStatModel::RefreshItem(std::vector<CItem*> items) const
{
    Get()->StartScanningEngine(std::move(items));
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

    // Verify that the selected filesystem path still exists.
    const bool directory = item->IsTypeOrFlag(IT_DIRECTORY, IT_DRIVE);
    assert(directory || item->IsTypeOrFlag(IT_FILE));
    if (directory ? !FolderExists(path) && !DriveExists(path) : !::PathFileExists(path.c_str()))
    {
        DisplayError(Localization::Format(IDS_PATHs_NOT_EXIST, path));
        throw std::exception{};
    }

    if (udc->RecurseIntoSubdirectories)
    {
        assert(directory);
        RecursiveUserDefinedCleanup(udc, path, path);
    }
    else
    {
        CallUserDefinedCleanup(directory, udc->CommandLine.Obj(), path, path,
            udc->ShowConsoleWindow, udc->WaitForCompletion);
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
            auto* parent = item->GetParent();
            refreshQueue.push_back(parent ? parent : item);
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
        WaitForHandleWithUiUpdates(pi.hProcess);
    }

    CloseHandle(pi.hProcess);
}

std::wstring CWinDirStatModel::BuildUserDefinedCleanupCommandLine(const std::wstring & format, const std::wstring & rootPath, const std::wstring & currentPath)
{
    const std::wstring rootName    = GetBaseNameFromPath(rootPath);
    const std::wstring currentName = GetBaseNameFromPath(currentPath);

    std::wstring s = format;

    // Replace placeholders with strings containing a forbidden filename character because names may contain "%".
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

CTreeListControl* CWinDirStatModel::GetFocusControl()
{
    switch (CMainFrame::Get()->GetLogicalFocus())
    {
        case LF_DUPELIST:    return CFileDupeControl::Get();
        case LF_TOPLIST:     return CFileTopControl::Get();
        case LF_SEARCHLIST:  return CFileSearchControl::Get();
        case LF_WATCHERLIST: return CFileWatcherControl::Get();
        case LF_PERMSLIST:   return CFilePermsControl::Get();
        default:             return CFileTreeControl::Get();
    }
}

void CWinDirStatModel::NotifyPanes(const MODEL_CHANGE change, CItem* item)
{
    NotifyPanesExcept(nullptr, change, item);
}

void CWinDirStatModel::NotifyPanesExcept(CWnd* sender, const MODEL_CHANGE change, CItem* item)
{
    InvalidateSelectionCache();

    if (auto* frame = CMainFrame::Get()) frame->UpdateAllPanes(sender, change, item);
}

std::span<CItem* const> CWinDirStatModel::GetSelectedItemsView()
{
    // A focus change invalidates the cached selection even without a model update.
    const auto currentFocus = CMainFrame::Get()->GetLogicalFocus();
    if (m_selectionCacheValid && m_cachedFocus == currentFocus) return m_cachedSelection;

    // Query both direct and visual selections from the same control.
    auto* control = GetFocusControl();
    auto selection = control->GetAllSelected<CItem>();

    // Expand file tree <Files> groups and visual-only selections.
    const bool expandVisual = selection.empty() || control == CFileTreeControl::Get();
    if (expandVisual) for (const auto item : control->GetAllSelected<CTreeListItem>(true))
    {
        // Direct matches are already present. Root containers must not select the entire tree.
        if (item->GetLinkedItem() || !item->GetParent()) continue;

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
