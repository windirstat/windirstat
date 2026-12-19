// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "ItemDupe.h"
#include "FileTreeView.h"

CFileDupeControl::CFileDupeControl() : CTreeListControl(COptions::DupeViewColumnOrder.Ptr(), COptions::DupeViewColumnWidths.Ptr(), COptions::DupeViewColumnVisibility.Ptr(), LF_DUPELIST, false)
{
    m_singleton = this;
}

bool CFileDupeControl::GetAscendingDefault(const int column)
{
    return column == COL_ITEMDUP_NAME || column == COL_ITEMDUP_LAST_CHANGE;
}

void CFileDupeControl::ProcessDuplicate(CItem* item, BlockingQueue<CItem*>* queue)
{
    if (!COptions::ScanForDuplicates || item->IsTypeOrFlag(ITF_REMOTE)) return;
    if (item->IsTypeOrFlag(ITRP_CLOUD) && COptions::SkipDupeDetectionCloudLinks)
    {
        // Only the first worker to encounter a skipped cloud link may show the warning.
        if (m_showCloudWarningOnThisScan.exchange(false))
        {
            if (const auto [nID, isChecked] = CMessageBoxDlg::Show(Localization::Lookup(IDS_DUPLICATES_WARNING),
                Localization::Lookup(IDS_DONT_SHOW_AGAIN), false, MB_OK | MB_ICONINFORMATION, this);
                nID == IDOK && isChecked)
            {
                COptions::ShowDupeDetectionCloudLinksWarning = false;
            }
        }

        return;
    }

    // Queue the original file when its first size match arrives. Later matches queue only themselves.
    {
        std::scoped_lock lock(m_trackerMutex);
        auto& sameSize = m_sizeTracker[item->GetSizeLogical()];
        sameSize.emplace_back(item);
        if (sameSize.size() >= 2) m_pendingHashes.emplace_back(item, 0);
        if (sameSize.size() == 2) m_pendingHashes.emplace_back(sameSize.front(), 0);
    }

    // Each worker drains the shared stack, including hashes deferred by other workers.
    static constexpr std::array hashLevels{ ITHASH_SMALL, ITHASH_MEDIUM, ITHASH_LARGE };
    while (true)
    {
        queue->WaitIfSuspended();
        std::unique_lock lock(m_trackerMutex);
        if (m_pendingHashes.empty()) return;
        const auto [itemToHash, level] = m_pendingHashes.back();
        m_pendingHashes.pop_back();
        const ITEMTYPE hashLevel = hashLevels[level];

        // Claim this hash level before unlocking so another worker cannot repeat the read.
        if (itemToHash->IsTypeOrFlag(ITHASH_SKIP, hashLevel)) continue;
        itemToHash->SetFlag(hashLevel);

        const auto size = itemToHash->GetSizeLogical();
        const bool sampled = m_sampleLargeFiles && hashLevel == ITHASH_LARGE && size > 64ull * wds::Mi;
        const size_t maxHashLevel = size <= HashThreshold(ITHASH_SMALL) ? 0 :
            size <= HashThreshold(ITHASH_MEDIUM) ? 1 : 2;

        // Hash without the tracker lock and requeue the claimed level if the read is interrupted.
        lock.unlock();
        std::vector<BYTE> hash;
        try { hash = itemToHash->GetFileHash(HashThreshold(hashLevel), queue, sampled); }
        catch (...)
        {
            lock.lock();
            itemToHash->SetFlag(hashLevel, true);
            m_pendingHashes.emplace_back(itemToHash, level);
            throw;
        }
        lock.lock();

        // An unreadable file cannot participate at any subsequent hash level.
        if (hash.empty())
        {
            itemToHash->SetFlag(ITHASH_SKIP);
            continue;
        }

        // Only a new group takes the digest, so a matching key stays available for publishing duplicates.
        HashKey key{ size, std::move(hash) };
        auto& tracker = m_hashTrackers[level];
        const auto match = tracker.lower_bound(key);
        if (match == tracker.end() || match->first != key)
        {
            tracker.emplace_hint(match, std::move(key), std::vector{ itemToHash });
            continue;
        }

        auto& entry = match->second;
        entry.emplace_back(itemToHash);

        // Promote the first matching pair once, then only each new arrival.
        if (level != maxHashLevel)
        {
            m_pendingHashes.emplace_back(itemToHash, level + 1);
            if (entry.size() == 2) m_pendingHashes.emplace_back(entry.front(), level + 1);
            continue;
        }

        // Publish completed matches before another hash can be cancelled.
        CItem* firstMatch = entry.size() == 2 ? entry.front() : nullptr;
        lock.unlock();
        std::scoped_lock nodeLock(m_nodeTrackerMutex);
        auto& [groupKey, dupeParent] = *m_nodeTracker.try_emplace(std::move(key), nullptr).first;
        if (dupeParent == nullptr)
        {
            // Build the group caption from the stored digest.
            dupeParent = new CItemDupe(groupKey.second, sampled);
            m_pendingListAdds.push(std::make_pair(nullptr, dupeParent));
        }

        // Publish the first pair together and only the new file on later matches.
        auto& hashParentNode = m_childTracker[dupeParent];
        for (auto* itemToAdd : { firstMatch, itemToHash })
        {
            if (itemToAdd == nullptr || !hashParentNode.emplace(itemToAdd).second) continue;
            m_pendingListAdds.push(std::make_pair(dupeParent, new CItemDupe(itemToAdd)));
        }
    }
}

void CFileDupeControl::SortItems()
{

    // Add items to the list
    if (!m_pendingListAdds.empty())
    {
        const ScopedRedrawPause lock(this);
        std::vector<CItemDupe*> groups;
        std::unordered_map<CItemDupe*, std::vector<CItemDupe*>> additions;
        std::pair<CItemDupe*, CItemDupe*> pair;
        while (m_pendingListAdds.pop(pair))
        {
            const auto& [parent, child] = pair;
            (parent == nullptr ? groups : additions[parent]).push_back(child);
        }

        // Publish new groups before their children so visible parents exist for each batch.
        m_rootItem->AddDupeItemChildren(groups);
        for (const auto& [parent, children] : additions) parent->AddDupeItemChildren(children);

    }

    CTreeListControl::SortItems();
}

void CFileDupeControl::RemoveItems(std::span<CItem* const> items)
{
    // Exit immediately if duplicate detection is disabled
    if (!COptions::ScanForDuplicates || items.empty()) return;

    // Publish queued nodes before pruning references to items that will be refreshed.
    SortItems();

    // Clear hash state throughout the refreshed branches.
    std::unordered_set<CItem*> removedItems;
    std::unordered_set<ULONGLONG> sizes;
    std::vector stack(std::from_range, items);
    while (!stack.empty())
    {
        auto* item = stack.back();
        stack.pop_back();
        if (item->IsTypeOrFlag(IT_FILE))
        {
            item->SetHashType(ITHASH_NONE, false);
            removedItems.insert(item);
            sizes.insert(item->GetSizeLogical());
        }
        else if (!item->IsLeaf()) stack.append_range(item->GetChildren());
    }
    if (removedItems.empty()) return;

    // All digest maps are ordered by size first. Visit only buckets that can contain a removed file.
    const auto removedFile = [&](CItem* file) { return removedItems.contains(file); };
    std::erase_if(m_pendingHashes, [&](const auto& pending) { return removedFile(pending.first); });
    for (const auto size : sizes)
    {
        if (auto it = m_sizeTracker.find(size); it != m_sizeTracker.end())
        {
            std::erase_if(it->second, removedFile);
            if (it->second.empty()) m_sizeTracker.erase(it);
        }
        for (auto& tracker : m_hashTrackers)
        {
            auto it = tracker.lower_bound({ size, {} });
            while (it != tracker.end() && it->first.first == size)
            {
                std::erase_if(it->second, removedFile);
                if (it->second.empty()) it = tracker.erase(it);
                else ++it;
            }
        }
    }

    // Remove groups with fewer than two remaining files and prune stale children from larger groups.
    const ScopedRedrawPause lock(this);
    std::unordered_set<const CTreeListItem*> removed;
    std::vector<CItemDupe*> changed;
    for (const auto size : sizes)
    for (auto nodeIter = m_nodeTracker.lower_bound({ size, {} });
        nodeIter != m_nodeTracker.end() && nodeIter->first.first == size; )
    {
        auto* dupeParent = nodeIter->second;

        // Remove from child tracker
        auto& childItems = m_childTracker[dupeParent];
        std::erase_if(childItems, removedFile);
        if (childItems.size() <= 1)
        {
            removed.insert(dupeParent);
            m_childTracker.erase(dupeParent);
            nodeIter = m_nodeTracker.erase(nodeIter);
        }
        else
        {
            changed.push_back(dupeParent);
            for (auto* child : dupeParent->GetChildren())
                if (!childItems.contains(child->GetLinkedItem())) removed.insert(child);
            ++nodeIter;
        }
    }

    // Detach visible rows once, then compact each surviving group's children and the root.
    if (removed.empty()) return;
    OnItemsRemoved(removed);
    for (auto* parent : changed) parent->RemoveDupeItemChildren(removed);
    m_rootItem->RemoveDupeItemChildren(removed);
}

void CFileDupeControl::AfterDeleteAllItems()
{
    // Snapshot hashing and warning options before new scan workers start.
    m_sampleLargeFiles = COptions::SampleLargeFiles;
    m_showCloudWarningOnThisScan = !CDirStatApp::Get()->GetReportCommand().IsExport() &&
        COptions::ShowDupeDetectionCloudLinksWarning;

    // Clean up support lists
    m_pendingListAdds.clear();
    m_nodeTracker.clear();
    for (auto& tracker : m_hashTrackers) tracker.clear();
    m_pendingHashes.clear();
    m_sizeTracker.clear();
    m_childTracker.clear();

    // Delete and recreate root item
    delete m_rootItem;
    m_rootItem = new CItemDupe();
    InsertItem(0, m_rootItem);
    m_rootItem->SetExpanded(true);
}
