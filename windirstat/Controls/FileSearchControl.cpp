// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "ItemSearch.h"
#include "FileTreeView.h"
#include "FinderBasic.h"

CFileSearchControl::CFileSearchControl() : CTreeListControl(COptions::SearchViewColumnOrder.Ptr(), COptions::SearchViewColumnWidths.Ptr(), COptions::SearchViewColumnVisibility.Ptr(), LF_SEARCHLIST, false)
{
    m_singleton = this;
}

bool CFileSearchControl::GetAscendingDefault(const int column)
{
    return column == COL_ITEMSEARCH_NAME || column == COL_ITEMSEARCH_LAST_CHANGE;
}

bool SearchCriteria::CompilePattern()
{
    // Only regex and glob syntax, including bracket escapes, need a compiled pattern.
    termRegex.reset();
    regexInitial = 0;
    if (term.empty() || (!regex && term.find_first_of(L"*?[") == term.npos)) return true;

    // A leading letter or digit is required unless a quantifier or another branch can bypass it.
    const auto pattern = std::wstring_view(term).substr(term.starts_with(L'^'));
    if (regex && !pattern.empty() && pattern.front() < 128 && std::iswalnum(pattern.front()) &&
        !pattern.contains(L'|') && (pattern.size() == 1 || !std::wstring_view(L"*?{").contains(pattern[1])))
        regexInitial = AsciiLower(pattern.front());

    auto flags = std::regex_constants::optimize;
    if (!caseSensitive) flags |= std::regex_constants::icase;

    try
    {
        if (regex) termRegex.emplace(term, flags);
        else termRegex.emplace(GlobToRegex(term), flags);
        return true;
    }
    catch (const std::regex_error&) { return false; }
}

bool SearchCriteria::MatchesSize(const CItem* item) const
{
    if (sizeMinimum || sizeMaximum)
    {
        const auto logical = item->GetSizeLogical();
        if ((sizeMinimum && logical < *sizeMinimum) || (sizeMaximum && logical > *sizeMaximum)) return false;
    }

    // Remote items can match a logical size range even when their physical size is unknown.
    if (!physicalMinimum && !physicalMaximum) return true;
    if (!item->HasSizePhysical()) return false;
    const auto physical = item->GetSizePhysical();
    return (!physicalMinimum || physical >= *physicalMinimum) && (!physicalMaximum || physical <= *physicalMaximum);
}

bool SearchCriteria::Matches(const CItem* item) const
{
    // Recheck empty-folder results on disk
    if (emptyFoldersOnly)
    {
        std::unordered_map<std::wstring, bool> checkedFolders;
        return FinderBasic::IsEmptyFolderOnDisk(item, checkedFolders);
    }

    // Apply type and size filters before decoding remote names or matching a pattern.
    const bool typeWanted = (includeFiles && item->IsTypeOrFlag(IT_FILE)) ||
        (includeFolders && item->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY));
    if (!typeWanted || !MatchesSize(item)) return false;

    if (!term.empty())
    {
        const auto matchesName = [this](const std::wstring_view name)
        {
            // Reject impossible starts before invoking the regex engine. Let it handle non-ASCII case folding.
            if (regexInitial)
            {
                const auto starts = wholePhrase || term.front() == L'^' ? name.substr(0, 1) : name;
                const auto possible = [this](wchar_t c) { return c >= 128 || AsciiLower(c) == regexInitial; };
                if (std::ranges::none_of(starts, possible)) return false;
            }

            if (termRegex) return wholePhrase ? std::regex_match(name.begin(), name.end(), *termRegex) :
                std::regex_search(name.begin(), name.end(), *termRegex);

            // Keep the common ASCII comparisons inline while preserving wide-character case mapping.
            if (wholePhrase && name.size() != term.size()) return false;
            if (caseSensitive) return name.contains(term);
            const auto lower = [](wchar_t c) { return c < 128 ? AsciiLower(c) : std::towlower(c); };
            return std::ranges::contains_subrange(name, term, {}, lower, lower);
        };
        if (item->IsTypeOrFlag(ITF_REMOTE) ? !matchesName(item->GetName()) : !matchesName(item->GetNameView()))
            return false;
    }

    // Query the security descriptor only after the cheaper filters have passed.
    return owner.empty() || FindStringOrdinal(FIND_FROMSTART,
        item->GetOwner(true).c_str(), -1, owner.c_str(), -1, TRUE) >= 0;
}

void CFileSearchControl::ProcessSearch(CItem* item, SearchCriteria criteria)
{
    if (!CWinDirStatModel::Get()->IsScanSettled()) return;

    // Show the search tab before matching, including searches that return no rows.
    CMainFrame::Get()->GetFileTabbedView()->SetTabVisible(FileTab::Search, true);

    // Start each search with an empty result tree.
    SetRootItem();

    // Process search request using progress dialog
    std::vector<CItem*> matchedItems;
    bool limitExceeded = false;
    std::optional<CItemSearch::SizeTotals> totals;
    const auto result = CProgressDlg(item->GetItemsCount(),
        CProgressDlg::Flags::None, GetMainWindow(),
        [&](CProgressDlg* pdlg)
    {
        // Retain the largest matches once the result limit is reached.
        const size_t maxResults = COptions::SearchMaxResults;
        const auto bySize = [](const CItem* lhs, const CItem* rhs)
        {
            return lhs->GetSizeLogical() > rhs->GetSizeLogical();
        };
        std::vector stack{ item };
        while (!stack.empty() && !pdlg->IsCancelled())
        {
            pdlg->Increment();
            CItem* current = stack.back();
            stack.pop_back();

            if (criteria.Matches(current))
            {
                if (matchedItems.size() < maxResults) matchedItems.push_back(current);
                else
                {
                    if (!std::exchange(limitExceeded, true)) std::ranges::make_heap(matchedItems, bySize);
                    if (bySize(current, matchedItems.front()))
                    {
                        std::ranges::pop_heap(matchedItems, bySize);
                        matchedItems.back() = current;
                        std::ranges::push_heap(matchedItems, bySize);
                    }
                }
            }

            // Skip hardlink summaries so files are matched only under their own folders.
            if (!current->IsLeaf() && !current->IsTypeOrFlag(IT_HLINKS)) stack.append_range(current->GetChildren());
        }
        totals = CItemSearch::CalculateTotals(matchedItems, [pdlg] { return pdlg->IsCancelled(); });

    }).ShowModal();
    m_criteria = std::move(criteria);
    m_rootItem->SetLimitExceeded(limitExceeded || result == IDCANCEL);

    // Add found items to the interface
    PopulateSearchResults(matchedItems, totals);
}

void CFileSearchControl::PopulateSearchResults(const std::vector<CItem*>& matchedItems, const std::optional<CItemSearch::SizeTotals>& totals)
{
    // Populate the collapsed tree before sorting and expanding the results.
    CWaitCursor wait;
    CollapseItem(0);
    const ScopedRedrawPause lock(this);
    m_itemTracker.reserve(matchedItems.size());
    for (CItem* matchedItem : matchedItems)
    {
        auto searchItem = new CItemSearch(matchedItem);
        m_itemTracker.emplace(matchedItem, searchItem);
        m_rootItem->AddSearchItemChild(searchItem);
    }

    if (totals) m_rootItem->SetTotals(*totals);
    SortItems();
    ExpandItem(0);
}

void CFileSearchControl::SearchEmptyFolders(const std::vector<CItem*>& items)
{
    // Skip while a scan is running
    if (!CWinDirStatModel::Get()->IsScanSettled()) return;

    // Show the search tab
    CMainFrame::Get()->GetFileTabbedView()->SetTabVisible(FileTab::Search, true);

    // Remove previous results
    SetRootItem();
    m_criteria = { .emptyFoldersOnly = true };
    m_rootItem->SetLimitExceeded(false);

    // Check the empty folders of the scan on disk
    const auto candidates = CWinDirStatModel::CollectEmptyFolders(items);
    std::vector<CItem*> results;
    bool limitExceeded = false;
    std::optional<CItemSearch::SizeTotals> totals;
    const auto result = CProgressDlg(candidates.size(), CProgressDlg::Flags::None, GetMainWindow(),
        [&](CProgressDlg* pdlg)
    {
        std::unordered_map<std::wstring, bool> checkedFolders;
        for (CItem* item : candidates)
        {
            if (pdlg->IsCancelled()) break;
            pdlg->Increment();
            if (!FinderBasic::IsEmptyFolderOnDisk(item, checkedFolders)) continue;

            // Stop at the search result limit
            if (results.size() >= COptions::SearchMaxResults)
            {
                limitExceeded = true;
                break;
            }
            results.push_back(item);
        }
        totals = CItemSearch::CalculateTotals(results, [pdlg] { return pdlg->IsCancelled(); });
    }).ShowModal();
    m_rootItem->SetLimitExceeded(limitExceeded || result == IDCANCEL);

    // Add found items to the interface
    PopulateSearchResults(results, totals);
}

void CFileSearchControl::SelectAllResults()
{
    // Expand the results header
    if (!m_rootItem->IsExpanded()) ExpandItem(0, false);

    // Select all rows except the header
    SetItemState(-1, LVIS_SELECTED, LVIS_SELECTED);
    SetItemState(0, 0, LVIS_SELECTED);
}

void CFileSearchControl::RemoveItems(std::span<CItem* const> items)
{
    if (items.empty() || m_itemTracker.empty()) return;

    const ScopedRedrawPause lock(this);

    // A refreshed descendant can move an ancestor across a size boundary.
    const bool sizeFilterActive = m_criteria.sizeMinimum || m_criteria.sizeMaximum ||
        m_criteria.physicalMinimum || m_criteria.physicalMaximum;
    const std::unordered_set<CItem*> refreshed(std::from_range, items);
    std::unordered_set<CItem*> ancestors;
    // Recheck ancestors of refreshed items
    if (sizeFilterActive || m_criteria.emptyFoldersOnly) for (auto* item : items)
        for (auto* parent = item->GetParent(); parent != nullptr; parent = parent->GetParent())
            if (!ancestors.insert(parent).second) break;

    // Check each result against the entire refresh selection before detaching any rows.
    std::unordered_set<const CTreeListItem*> removed;
    std::erase_if(m_itemTracker, [&](const auto& pair)
    {
        const auto& [item, row] = pair;
        if (item == nullptr) return false;

        auto* root = item;
        while (root != nullptr && !refreshed.contains(root)) root = root->GetParent();
        const bool insideRefresh = root != nullptr;
        if (!insideRefresh && (!sizeFilterActive || !ancestors.contains(item))) return false;

        // Preserve untouched ancestors and distinguish directories from marker objects at the same URI.
        m_removedItems.push_back({ insideRefresh ? item->GetPath() : std::wstring{},
            item->GetRawType() & IT_MASK, IsItemSelected(row), insideRefresh ? nullptr : item });
        removed.insert(row);
        return true;
    });
    m_rootItem->RemoveSearchItemChildren(removed);
}

void CFileSearchControl::RestoreItems()
{
    if (m_removedItems.empty()) return;

    // Rebind surviving results to the refreshed tree and reapply the original criteria.
    const ScopedRedrawPause lock(this);
    auto selected = GetAllSelected<CItemSearch>(true);
    const bool expanded = m_rootItem->IsExpanded();
    CollapseItem(0);
    CItem* root = CWinDirStatModel::Get()->GetRootItem();
    CItem::ChildNameIndex childNames;
    for (const auto& removed : m_removedItems)
    {
        CItem* item = removed.item ? removed.item :
            root->FindItemByPath(removed.path, false, removed.type, &childNames);
        if (item == nullptr || !m_criteria.Matches(item)) continue;
        const auto [iter, inserted] = m_itemTracker.try_emplace(item, nullptr);
        if (inserted)
        {
            iter->second = new CItemSearch(item);
            m_rootItem->AddSearchItemChild(iter->second);
        }
        if (removed.selected) selected.push_back(iter->second);
    }
    m_removedItems.clear();
    if (expanded) ExpandItem(0, false);
    for (const auto* item : selected) SelectItem(item, false, true);
}

void CFileSearchControl::AfterDeleteAllItems()
{
    // Delete previous search results
    m_itemTracker.clear();
    m_removedItems.clear();
    m_criteria = {};

    // Delete and recreate root item
    delete m_rootItem;
    m_rootItem = new CItemSearch();
    InsertItem(0, m_rootItem);
    m_rootItem->SetExpanded(true);
}
