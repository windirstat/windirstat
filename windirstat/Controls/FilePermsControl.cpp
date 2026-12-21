// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "FilePermsControl.h"
#include "ProgressDlg.h"

CFilePermsControl::CFilePermsControl()
    : MessageTarget(COptions::PermsViewColumnOrder.Ptr(), COptions::PermsViewColumnWidths.Ptr(), COptions::PermsViewColumnVisibility.Ptr(), LF_PERMSLIST, false)
{
    SetOwnsItems(true);
    m_singleton = this;
}

CFilePermsControl::~CFilePermsControl()
{
    m_singleton = nullptr;
}

void CFilePermsControl::OnDestroy()
{
    DeleteAllItems();

    CWdsListControl::OnDestroy();
}

CFilePermsControl::Rows CFilePermsControl::ScanItem(const CItem* item, const std::optional<std::wregex>& excludeRegex)
{
    static GENERIC_MAPPING fileMapping =
        { FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };

    // Fetch the discretionary access control list for this item
    Rows rows;
    SmartPointer sd(LocalFree, static_cast<PSECURITY_DESCRIPTOR>(nullptr));
    PACL dacl = nullptr;
    if (GetNamedSecurityInfo(item->GetPathLong().c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
        nullptr, nullptr, &dacl, nullptr, &sd) != ERROR_SUCCESS || dacl == nullptr) return rows;

    // A protected DACL blocks inheritance from the parent.
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    GetSecurityDescriptorControl(sd, &control, &revision);
    const bool inheritanceDisabled = (control & SE_DACL_PROTECTED) != 0;

    // Build a row for each qualifying entry (root items also list inherited entries)
    const bool includeInherited = item->IsScanRoot();
    std::shared_ptr<const CItemPerm::Snapshot> snapshot;
    for (const auto a : std::views::iota(0u, static_cast<unsigned>(dacl->AceCount)))
    {
        ACE_HEADER* header = nullptr;
        if (GetAce(dacl, a, reinterpret_cast<LPVOID*>(&header)) == 0) continue;
        if (!includeInherited && (header->AceFlags & INHERITED_ACE) != 0) continue;
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE && header->AceType != ACCESS_DENIED_ACE_TYPE) continue;

        // Both supported ACE types place the mask and SID at the same offsets.
        const auto ace = reinterpret_cast<ACCESS_ALLOWED_ACE*>(header);
        std::wstring account = GetNameFromSid(&ace->SidStart);
        if (excludeRegex && std::regex_search(account, *excludeRegex)) continue;

        ACCESS_MASK mask = ace->Mask;
        MapGenericMask(&mask, &fileMapping);
        if (snapshot == nullptr)
        {
            // Share one display path across matching entries and omit the trailing slash on roots.
            std::wstring path = item->GetPath();
            if (const auto pos = path.find_last_not_of(L'\\'); pos != std::wstring::npos) path.erase(pos + 1);
            snapshot = std::make_shared<const CItemPerm::Snapshot>(std::move(path), item->GetAttributes());
        }
        rows.push_back(std::make_unique<CItemPerm>(snapshot, std::move(account), mask,
            header->AceType == ACCESS_DENIED_ACE_TYPE, header->AceFlags, inheritanceDisabled));
    }
    return rows;
}

std::vector<const CItem*> CFilePermsControl::BuildScanList(const CItem* docRoot)
{
    // Skip non-filesystem branches. Reserved nodes can have eligible descendants but do not get rows.
    std::vector<const CItem*> items;
    std::vector stack{ docRoot };
    while (!stack.empty())
    {
        const CItem* item = stack.back();
        stack.pop_back();
        if (!item->SupportsFilesystemApis()) continue;
        if (!item->IsLeaf()) stack.append_range(item->GetChildren());
        if (item->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY, IT_FILE) && !item->IsTypeOrFlag(ITF_RESERVED)) items.push_back(item);
    }
    return items;
}

CFilePermsControl::Rows CFilePermsControl::ScanItems(const std::vector<const CItem*>& items,
    const std::function<bool()>& cancelled, const std::function<void()>& onItemDone)
{
    if (items.empty()) return {};

    // An invalid expression leaves all account names eligible.
    std::optional<std::wregex> excludeRegex;
    if (const auto& pattern = COptions::PermsExcludeRegex.Obj(); !pattern.empty())
    {
        try { excludeRegex.emplace(pattern, std::regex::icase | std::regex::optimize); }
        catch (const std::regex_error&) {}
    }

    // Workers append batches under the results mutex and join before the result vector is returned.
    Rows results;
    std::exception_ptr failure;
    {
        std::atomic<size_t> cursor = 0;
        std::mutex resultsMutex;
        std::vector<std::jthread> workers;
        const size_t limit = std::clamp<int>(COptions::ScanningThreads, 1, MAX_SCANNING_THREADS);
        const size_t count = std::min(limit, items.size());
        workers.reserve(count);
        for (size_t t = 0; t < count; ++t)
        {
            workers.emplace_back([&]
            {
                try
                {
                    for (;;)
                    {
                        const size_t i = cursor.fetch_add(1);
                        if (i >= items.size() || cancelled()) break;
                        if (auto rows = ScanItem(items[i], excludeRegex); !rows.empty())
                        {
                            std::scoped_lock lock(resultsMutex);
                            results.append_range(std::views::as_rvalue(rows));
                        }
                        onItemDone();
                    }
                }
                catch (...)
                {
                    // Stop assigning work and propagate the failure once all permission readers have exited.
                    cursor = items.size();
                    std::scoped_lock lock(resultsMutex);
                    if (!failure) failure = std::current_exception();
                }
            });
        }
    }
    if (failure) std::rethrow_exception(failure);
    return results;
}

CFilePermsControl::Rows CFilePermsControl::ScanTree(const CItem* docRoot)
{
    return ScanItems(BuildScanList(docRoot), [] { return false; }, [] {});
}

bool CFilePermsControl::StartScan()
{
    DeleteAllItems();

    const auto* model = CWinDirStatModel::Get();
    if (!model->IsScanSettled()) return false;

    const auto items = BuildScanList(model->GetRootItem());

    // Scan in parallel under a modal progress dialog so large trees show progress
    Rows rows;
    CProgressDlg progress(items.size(), CProgressDlg::Flags::None, CMainFrame::Get(), [&](CProgressDlg* pdlg)
    {
        rows = ScanItems(items, [pdlg] { return pdlg->IsCancelled(); }, [pdlg] { pdlg->Increment(); });
    });

    // A cancelled or failed scan leaves the permissions tab hidden.
    if (progress.ShowModal() != IDOK) return false;

    // Transfer completed rows to the list only after a successful scan.
    if (rows.empty()) return true;
    std::vector<CWdsListItem*> listItems;
    listItems.reserve(rows.size());
    for (auto& row : rows)
    {
        row->SetVisible(this, true);
        listItems.push_back(row.get());
    }
    const ScopedRedrawPause lock(this);
    InsertListItem(GetItemCount(), listItems);
    for (auto& row : rows) (void)row.release();
    SortItems();
    return true;
}

std::vector<const CItemPerm*> CFilePermsControl::GetPermItems() const
{
    return m_items
        | std::views::transform([](const CWdsListItem* item) { return static_cast<const CItemPerm*>(item); })
        | std::ranges::to<std::vector>();
}
