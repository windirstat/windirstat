// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "FileWatcherControl.h"
#include "FinderBasic.h"

CFileWatcherControl::CFileWatcherControl()
    : MessageTarget(COptions::WatcherColumnOrder.Ptr(), COptions::WatcherColumnWidths.Ptr(), COptions::WatcherColumnVisibility.Ptr(), LF_WATCHERLIST, false)
{
    m_singleton = this;
}

CFileWatcherControl::~CFileWatcherControl()
{
    StopMonitoring();
    ClearPendingItems();
    m_singleton = nullptr;
}

void CFileWatcherControl::OnDestroy()
{
    StopMonitoring();
    ClearResults();

    CWdsListControl::OnDestroy();
}

void CFileWatcherControl::StartMonitoring()
{
    StopMonitoring();

    CItem* root = CWinDirStatModel::Get()->GetRootItem();
    if (root == nullptr) return;

    // Monitor each filesystem root independently.
    const auto roots = root->IsTypeOrFlag(IT_MYCOMPUTER) ?
        std::span(root->GetChildren()) : std::span<CItem* const>(&root, 1);
    for (const auto* target : roots)
    {
        if (!target->SupportsFilesystemApis()) continue;
        m_watchThreads.emplace_back([this, path = target->GetPath()](const std::stop_token& stopToken) mutable
        {
            WatchDirectory(std::move(path), stopToken);
        });
    }
}

void CFileWatcherControl::StopMonitoring()
{
    // Wake every pending directory read before joining any of the watcher threads.
    for (auto& thread : m_watchThreads) thread.request_stop();
    m_watchThreads.clear();
}

void CFileWatcherControl::WatchDirectory(std::wstring path, const std::stop_token& stopToken)
{
    const SmartPointer hDir(CloseHandle, CreateFileW(FinderBasic::MakeLongPathCompatible(path).c_str(),
        FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr));
    if (hDir == INVALID_HANDLE_VALUE) return;

    if (!path.ends_with(L'\\')) path += L'\\';

    const SmartPointer hEvent(CloseHandle, CreateEvent(nullptr, true, false, nullptr));
    const SmartPointer hStopEvent(CloseHandle, CreateEvent(nullptr, true, false, nullptr));
    if (hEvent == nullptr || hStopEvent == nullptr) return;
    OVERLAPPED overlapped{ .hEvent = hEvent };
    std::vector<BYTE> buffer(64ul * 1024ul);

    std::stop_callback stopCallback(stopToken, [stop = hStopEvent.Get()]
    {
        SetEvent(stop);
    });

    const std::array<HANDLE, 2> waitHandles = { hEvent, hStopEvent };

    constexpr DWORD changes = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
        FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE;
    bool watching = false;
    for (; !stopToken.stop_requested(); ResetEvent(overlapped.hEvent))
    {
        if (!ReadDirectoryChangesW(hDir, buffer.data(), static_cast<DWORD>(buffer.size()), true,
            changes, nullptr, &overlapped, nullptr) && GetLastError() != ERROR_IO_PENDING) break;

        // Report monitoring only after the directory accepts its first notification request.
        if (!watching)
        {
            if (++m_activeWatches == 1) PostWatcherChange();
            watching = true;
        }

        const DWORD waitResult = WaitForMultipleObjects(
            static_cast<DWORD>(waitHandles.size()), waitHandles.data(), false, INFINITE);
        DWORD bytesReturned = 0;
        if (waitResult != WAIT_OBJECT_0 || stopToken.stop_requested())
        {
            // Complete cancellation before releasing the request storage.
            CancelIoEx(hDir, &overlapped);
            GetOverlappedResult(hDir, &overlapped, &bytesReturned, true);
            break;
        }

        if (GetOverlappedResult(hDir, &overlapped, &bytesReturned, false) == 0)
        {
            if (GetLastError() == ERROR_OPERATION_ABORTED) break;
            continue;
        }

        if (bytesReturned == 0) continue;

        for (auto pNotify = reinterpret_cast<FILE_NOTIFY_INFORMATION*>(buffer.data());
            pNotify; pNotify = pNotify->NextEntryOffset ?
            ByteOffset<FILE_NOTIFY_INFORMATION>(pNotify, pNotify->NextEntryOffset) : nullptr)
        {
            const std::wstring_view name(pNotify->FileName, pNotify->FileNameLength / sizeof(WCHAR));
            std::wstring changedPath;
            changedPath.reserve(path.size() + name.size());
            changedPath.append(path).append(name);
            AddChange(std::move(changedPath), pNotify->Action);
        }
    }

    if (watching && --m_activeWatches == 0) PostWatcherChange();
}

void CFileWatcherControl::AddChange(std::wstring path, const DWORD action)
{
    if (Handle() == nullptr) return;

    // Ignore modified events for directories as changes will be captured via their children
    WIN32_FILE_ATTRIBUTE_DATA fileAttr{};
    GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fileAttr);
    if (action == FILE_ACTION_MODIFIED &&
        (fileAttr.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) return;

    const FILETIME fileTime = CurrentSystemFileTime();

    static const auto verbs = SplitString(Localization::Lookup(IDS_WATCHER_VERBS), L',');
    if (action == 0 || action > verbs.size()) return;

    const auto item = new CWatcherItem(std::move(path), verbs[action - 1], fileTime,
        ULARGE_INTEGER{ .u = { fileAttr.nFileSizeLow, fileAttr.nFileSizeHigh } }.QuadPart, fileAttr.dwFileAttributes);
    m_pendingItems.push(item);
    PostWatcherChange();
}

void CFileWatcherControl::PostWatcherChange()
{
    if (!m_changePending.exchange(true) && !PostMessage(WM_WATCHER_CHANGE))
        m_changePending = false;
}

void CFileWatcherControl::ClearResults()
{
    ClearPendingItems();
    DeleteAllItems();
    m_history.clear();
    Invalidate();
}

bool CFileWatcherControl::SetQuickFilter(const std::wstring& pattern)
{
    // Prepare the matching rows before replacing the active expression or clearing the list.
    std::optional<std::wregex> filter;
    std::vector<CWdsListItem*> items;
    try
    {
        if (!pattern.empty()) filter.emplace(pattern, std::regex::icase | std::regex::optimize);
        items.reserve(m_history.size());
        for (const auto& item : m_history)
        {
            if (!filter || std::regex_search(item->GetPath(), *filter)) items.push_back(item.get());
        }
    }
    catch (const std::regex_error&)
    {
        return false;
    }

    const ScopedRedrawPause lock(this);
    const auto* selected = GetFirstSelectedItem();
    m_quickFilter = std::move(filter);
    DeleteAllItems();
    for (auto* item : items) static_cast<CWatcherItem*>(item)->SetVisible(this, true);
    InsertSortedListItems(items);

    if (selected != nullptr && FindTreeItem(selected) != -1)
    {
        SelectItem(selected, false, true, true);
    }
    else if (COptions::WatcherAutoScroll && !items.empty())
    {
        EnsureItemVisible(static_cast<CTreeListItem*>(items.back()));
    }
    PostSelectionChanged();
    Invalidate();
    return true;
}

void CFileWatcherControl::ClearPendingItems()
{
    CWatcherItem* item = nullptr;
    while (m_pendingItems.pop(item))
    {
        delete item;
    }
}

LRESULT CFileWatcherControl::OnWatcherChange(WPARAM, LPARAM)
{
    // Limit work per UI message even when the quick filter hides every notification.
    constexpr std::size_t maxBatchSize = 1024;
    std::vector<CWdsListItem*> items;
    items.reserve(maxBatchSize);
    CWatcherItem* item = nullptr;
    for (std::size_t count = 0; count < maxBatchSize && m_pendingItems.pop(item); ++count)
    {
        m_history.emplace_back(item);
        try
        {
            if (m_quickFilter && !std::regex_search(item->GetPath(), *m_quickFilter)) continue;
        }
        catch (const std::regex_error&)
        {
            continue;
        }
        item->SetVisible(this, true);
        items.push_back(item);
    }

    if (!items.empty())
    {
        const ScopedRedrawPause lock(this);
        InsertSortedListItems(items);

        // Keep the most recent change in view when autoscroll is enabled
        if (COptions::WatcherAutoScroll)
        {
            EnsureItemVisible(static_cast<CTreeListItem*>(items.back()));
        }
    }
    // A producer may have queued a change while the flag suppressed its notification.
    m_changePending = false;
    if (!m_pendingItems.empty()) PostWatcherChange();
    return 0;
}

CItem* CWatcherItem::GetLinkedItem()
{
    // Materialize an action target only for rows used by selection or shell commands.
    if (m_item == nullptr)
        m_item.reset(CItem::Create(IT_FILE, m_path, m_timestamp, m_fileSize, m_fileSize, 0, m_attributes, 0, 0));
    return m_item.get();
}

HICON CWatcherItem::GetIcon()
{
    auto* viewState = GetViewState();

    // Only visible rows have a slot for the asynchronous shell icon.
    if (!viewState) return nullptr;
    if (viewState->icon) return viewState->icon;

    GetIconHandler()->DoAsyncShellInfoLookup(std::make_tuple(this,
        viewState->control, m_path, m_attributes, &viewState->icon, nullptr));
    return nullptr;
}
