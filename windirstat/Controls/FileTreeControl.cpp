// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "FileTreeControl.h"

CFileTreeControl::CFileTreeControl() :
    MessageTarget(COptions::FileTreeColumnOrder.Ptr(), COptions::FileTreeColumnWidths.Ptr(),
        COptions::FileTreeColumnVisibility.Ptr(), LF_FILETREE, true)
{
    m_singleton = this;
    s_regroupedRows = COptions::GroupFiles;
}

bool CFileTreeControl::CreateExtended(const DWORD dwExStyle, const DWORD dwStyle, const RECT& rect,
    CWnd* pParentWnd, const UINT nID)
{
    const bool created = CTreeListControl::CreateExtended(dwExStyle, dwStyle, rect, pParentWnd, nID);
    if (created && m_toolTip.Create(this))
    {
        m_toolTip.AddTool(this, PortionToolTipId, CRect(), LPSTR_TEXTCALLBACKW);
        m_toolTip.SetMaxTipWidth(ScaleForDpi(PortionToolTipWidth));
        m_toolTip.Activate();
    }
    return created;
}

bool CFileTreeControl::GetAscendingDefault(const int column)
{
    return column == COL_NAME || column == COL_LAST_CHANGE;
}

void CFileTreeControl::SortItems()
{
    RefreshFilesNodes();
    CTreeListControl::SortItems();
}

CItem* CFileTreeControl::GetFilesNode(const CItem* folder) const
{
    if (!s_regroupedRows) return nullptr;
    if (m_lastFilesNode.first == folder) return m_lastFilesNode.second;
    const auto node = m_filesNodes.find(folder);
    if (node == m_filesNodes.end()) return nullptr;
    m_lastFilesNode = { folder, node->second.get() };
    return m_lastFilesNode.second;
}

void CFileTreeControl::SetGroupFiles(const bool group)
{
    if (group == s_regroupedRows) return;

    // Rebuild the rows, keeping the expanded folders and the selected items
    std::vector<CTreeListItem*> expanded;
    for (auto* row : m_items)
    {
        if (auto* item = static_cast<CItem*>(row); item->IsExpanded() && !item->IsTypeOrFlag(IT_FILES_NODE))
            expanded.push_back(item);
    }
    auto selected = GetAllSelected<CItem>(true);
    std::erase_if(selected, [](const CItem* item) { return item->IsTypeOrFlag(IT_FILES_NODE); });

    s_regroupedRows = group;
    CWinDirStatModel::Get()->ClearReselectChildStack(); // The rebuild destroys any <Files> node held there
    SetRootItem(GetItem(0));
    for (const auto* item : expanded) ExpandItem(FindTreeItem(item), false);
    for (const auto* item : selected) SelectItem(item);
    if (!selected.empty()) EnsureItemVisible(selected.front());
}

std::vector<CWdsListItem*> CFileTreeControl::GetTreeChildren(CTreeListItem* item)
{
    auto* folder = static_cast<CItem*>(item);
    if (!s_regroupedRows || folder->IsLeaf() || folder->IsTypeOrFlag(IT_FILES_NODE))
        return CTreeListControl::GetTreeChildren(item);

    // Display the file group after the folder's other children.
    std::vector<CWdsListItem*> children;
    if (auto* node = GatherFiles(folder, &children)) children.push_back(node);
    return children;
}

// Collect files for the synthetic node and optionally return the remaining rows to the caller.
CItem* CFileTreeControl::GatherFiles(CItem* folder, std::vector<CWdsListItem*>* others)
{
    std::vector<CItem*> files;
    for (auto* child : folder->GetChildren())
    {
        if (child->IsTypeOrFlag(IT_FILE)) files.push_back(child);
        else if (others) others->push_back(child);
    }
    if (files.empty()) return nullptr;

    auto& node = m_filesNodes[folder];
    if (node == nullptr) node.reset(CItem::Create(IT_FILES_NODE | ITF_DONE, Localization::Lookup(IDS_FILES_ITEM)));
    node->SetParent(folder);
    node->SetFlag(ITF_REMOTE, !folder->IsTypeOrFlag(ITF_REMOTE)); // Remote files report no physical size
    node->GetNodeFiles() = std::move(files);
    node->UpdateNodeTotals();
    return node.get();
}

// Recompute visible totals and release the backing storage of hidden groups.
void CFileTreeControl::RefreshFilesNodes()
{
    for (const auto& node : m_filesNodes | std::views::values)
    {
        if (node->IsVisible()) node->UpdateNodeTotals();
        else node->GetNodeFiles() = std::vector<CItem*>();
    }
}

void CFileTreeControl::OnChildrenAdded(const CTreeListItem* parent, const std::span<CTreeListItem* const> children)
{
    if (!s_regroupedRows) return CTreeListControl::OnChildrenAdded(parent, children);

    // New files join the folder's <Files> node, which is shown with the first of them
    std::vector<CTreeListItem*> files, others;
    for (CTreeListItem* child : children)
    {
        (static_cast<CItem*>(child)->IsTypeOrFlag(IT_FILE) ? files : others).push_back(child);
    }
    CTreeListControl::OnChildrenAdded(parent, others);
    if (files.empty() || !parent->IsExpanded()) return;

    auto* folder = static_cast<CItem*>(const_cast<CTreeListItem*>(parent));
    if (CItem* node = GetFilesNode(folder); node != nullptr && node->IsVisible())
    {
        auto& members = node->GetNodeFiles();
        const size_t counted = members.size();
        members.append_range(files | std::views::transform([](CTreeListItem* file) {
            return static_cast<CItem*>(file);
        }));
        node->UpdateNodeTotals(counted);
        CTreeListControl::OnChildrenAdded(node, files);
    }
    else if (CItem* added = GatherFiles(folder); added != nullptr) OnChildAdded(parent, added);
}

void CFileTreeControl::OnItemsRemoved(const std::unordered_set<const CTreeListItem*>& items)
{
    if (items.empty()) return DiscardHiddenFilesNodes();

    // Unlist removed files from the shown <Files> nodes and remove the nodes left empty
    std::vector<const CTreeListItem*> emptied;
    for (const auto& node : m_filesNodes | std::views::values)
    {
        if (!node->IsVisible()) continue;
        auto& files = node->GetNodeFiles();
        if (std::erase_if(files, [&](const CItem* file) { return items.contains(file); }) == 0) continue;
        if (files.empty()) emptied.push_back(node.get());
        else node->UpdateNodeTotals();
    }
    if (emptied.empty()) CTreeListControl::OnItemsRemoved(items);
    else
    {
        auto rows = items;
        rows.insert_range(emptied);
        CTreeListControl::OnItemsRemoved(rows);
    }
    DiscardHiddenFilesNodes();
}

void CFileTreeControl::OnRemovingAllChildren(const CTreeListItem* parent)
{
    CTreeListControl::OnRemovingAllChildren(parent);
    DiscardHiddenFilesNodes();
}

void CFileTreeControl::DiscardHiddenFilesNodes()
{
    // Detach rows first so focus can still follow their parents. Collapsed groups can also refer to deleted items.
    m_lastFilesNode = {};
    std::erase_if(m_filesNodes, [](const auto& entry) { return !entry.second->IsVisible(); });
}

bool CFileTreeControl::GetPortionToolTip(const CPoint point, CRect& rect, std::wstring& text) const
{
    const int index = HitTest(point);
    const auto* item = static_cast<const CItem*>(GetItem(index));
    if (item == nullptr) return false;

    const CItem* parent = item->GetParent();
    if (parent == nullptr || !parent->IsDone()) return false;

    const int column = SubItemToColumn(COL_SIZE_PROPORTION);
    if (column < 0) return false;

    CRect bar = GetWholeSubitemRect(index, column);
    bar.Deflate(2, 4);
    bar.left += item->GetIndent() * ScaleForDpi(COptions::SizeProportionIndent);

    CRect visibleBar;
    const CRect client = GetClientRect();
    if (!visibleBar.Intersect(bar, client) || !visibleBar.Contains(point)) return false;

    rect = visibleBar;
    text = Localization::Format(IDS_SIZE_PROPORTION_TOOLTIPss, FormatDouble(item->GetAbsoluteFraction() * 100),
        FormatDouble(item->GetFraction() * 100));
    return true;
}

void CFileTreeControl::ClearPortionToolTip()
{
    m_toolTip.Pop();
    m_portionToolTipRect.Clear();
    m_portionToolTipText.clear();
    m_toolTip.SetToolRect(this, PortionToolTipId, m_portionToolTipRect);
}

// Ctrl+Left and Ctrl+Right choose the first matching row under the selected row's parent.
void CFileTreeControl::SelectFirstItemByType(const ITEMTYPE itemType)
{
    const auto* selected = GetFirstSelectedItem<CItem>();
    if (!selected) return;

    const auto* parent = selected->GetParent();
    const auto it = std::ranges::find_if(m_items, [parent, itemType](const CWdsListItem* row)
    {
        const auto* item = static_cast<const CItem*>(row);
        return item->GetParent() == parent && item->IsTypeOrFlag(itemType);
    });

    if (it == m_items.end()) return;

    const ScopedRedrawPause lock(this);
    const int index = static_cast<int>(it - m_items.begin());
    DeselectAll();
    SetItemState(index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    EnsureVisible(index, false);
}

void CFileTreeControl::OnFontSizeChanged(const int oldPercent, const int newPercent)
{
    CTreeListControl::OnFontSizeChanged(oldPercent, newPercent);
    if (!IsWindow(m_toolTip.Handle())) return;

    ClearPortionToolTip();
    m_toolTip.SetMaxTipWidth(ScaleForDpi(PortionToolTipWidth));
}

void CFileTreeControl::OnScroll(UINT /*nSBCode*/, UINT /*nPos*/, WindowRef /*pScrollBar*/)
{
    ClearPortionToolTip();
    CallDefaultHandler();
}

void CFileTreeControl::OnKeyDown(const UINT nChar, const UINT nRepCnt, const UINT nFlags)
{
    ClearPortionToolTip();
    if (IsKeyDown(VK_CONTROL))
    {
        if (nChar == VK_LEFT) return SelectFirstItemByType(IT_DIRECTORY);
        if (nChar == VK_RIGHT) return SelectFirstItemByType(IT_FILE | IT_FILES_NODE);
    }
    CTreeListControl::OnKeyDown(nChar, nRepCnt, nFlags);
}

CItem* CFileTreeControl::HitTestHardlink(const CPoint point) const
{
    const int row = HitTest(point);
    if (row < 0) return nullptr;
    auto* item = static_cast<CItem*>(GetItem(row));
    if (!item || !item->IsTypeOrFlag(ITF_HARDLINK, IT_HLINKS_FILE)) return nullptr;
    const int column = SubItemToColumn(COL_SIZE_PHYSICAL);
    return column >= 0 && GetWholeSubitemRect(row, column).Contains(point) ? item : nullptr;
}

void CFileTreeControl::OnLButtonDown(const UINT nFlags, const CPoint point)
{
    ClearPortionToolTip();
    CTreeListControl::OnLButtonDown(nFlags, point);

    if (!CWinDirStatModel::Get()->IsScanSettled()) return;
    CItem* item = HitTestHardlink(point);
    if (!item) return;

    // A file leads to its expanded hardlink index. An index entry leads back to the file.
    const bool toIndex = item->IsTypeOrFlag(ITF_HARDLINK);
    auto* target = toIndex ? item->FindHardlinksIndexItem() : item->GetLinkedItem();
    if (!target || (!toIndex && target == item)) return;

    CWinDirStatModel::Get()->NotifyPanes(MODEL_CHANGE_SELECTION_ACTION, target);
    if (toIndex) ExpandItem(target);
}

void CFileTreeControl::OnMouseMove(const UINT nFlags, const CPoint point)
{
    CListCtrl::OnMouseMove(nFlags, point);
    if (IsDragSelecting()) return;

    CRect rect;
    std::wstring text;
    if (!GetPortionToolTip(point, rect, text))
    {
        if (!m_portionToolTipText.empty()) ClearPortionToolTip();
        return;
    }
    if (rect == m_portionToolTipRect && text == m_portionToolTipText) return;

    ClearPortionToolTip();
    m_portionToolTipRect = rect;
    m_portionToolTipText = std::move(text);
    m_toolTip.SetToolRect(this, PortionToolTipId, m_portionToolTipRect);
    MSG message = CurrentMessage();
    m_toolTip.RelayEvent(&message);
}

bool CFileTreeControl::OnMouseWheel(UINT /*nFlags*/, short /*zDelta*/, CPoint /*point*/)
{
    ClearPortionToolTip();
    return CallDefaultHandler() != 0;
}

void CFileTreeControl::OnTtnGetDispInfo(NMHDR* pNMHDR, LRESULT* pResult)
{
    auto* info = reinterpret_cast<NMTTDISPINFOW*>(pNMHDR);
    info->lpszText = m_portionToolTipText.empty() ? nullptr : m_portionToolTipText.data();
    *pResult = 0;
}

bool CFileTreeControl::OnSetCursor(WindowRef /*pWnd*/, const UINT nHitTest, UINT /*message*/)
{
    if (nHitTest == HTCLIENT)
    {
        if (const auto point = GetClientCursorPos(); point && HitTestHardlink(*point))
        {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return true;
        }
    }
    return CallDefaultHandler() != 0;
}
