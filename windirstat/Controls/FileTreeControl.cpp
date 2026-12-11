// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "FileTreeControl.h"

CFileTreeControl::CFileTreeControl() : MessageTarget(COptions::FileTreeColumnOrder.Ptr(), COptions::FileTreeColumnWidths.Ptr(), COptions::FileTreeColumnVisibility.Ptr(), LF_FILETREE, true)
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
        m_toolTip.SetMaxTipWidth(ScaleForDpi(400));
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

    // List the files under the folder's <Files> node
    std::vector<CWdsListItem*> children;
    std::ranges::copy_if(folder->GetChildren(), std::back_inserter(children),
        [](const CItem* child) { return !child->IsTypeOrFlag(IT_FILE); });
    if (CItem* node = GatherFiles(folder); node != nullptr) children.push_back(node);
    return children;
}

// Lists the folder's files under its <Files> node, created when first needed
CItem* CFileTreeControl::GatherFiles(CItem* folder)
{
    std::vector<CItem*> files;
    std::ranges::copy_if(folder->GetChildren(), std::back_inserter(files),
        [](const CItem* child) { return child->IsTypeOrFlag(IT_FILE); });
    if (files.empty()) return nullptr;

    auto& node = m_filesNodes[folder];
    if (node == nullptr) node.reset(CItem::Create(IT_FILES_NODE | ITF_DONE, Localization::Lookup(IDS_FILES_ITEM)));
    node->SetParent(folder);
    node->SetFlag(ITF_REMOTE, !folder->IsTypeOrFlag(ITF_REMOTE)); // Remote files report no physical size
    node->GetNodeFiles() = std::move(files);
    node->UpdateNodeTotals();
    return node.get();
}

// Totals the shown <Files> nodes and releases the file lists of the others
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
        const size_t counted = node->GetNodeFiles().size();
        for (CTreeListItem* file : files) node->GetNodeFiles().push_back(static_cast<CItem*>(file));
        node->UpdateNodeTotals(counted);
        CTreeListControl::OnChildrenAdded(node, files);
    }
    else if (CItem* added = GatherFiles(folder); added != nullptr) OnChildAdded(parent, added);
}

void CFileTreeControl::OnItemsRemoved(const std::unordered_set<const CTreeListItem*>& items)
{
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
    if (emptied.empty()) return CTreeListControl::OnItemsRemoved(items);

    auto rows = items;
    rows.insert(emptied.begin(), emptied.end());
    CTreeListControl::OnItemsRemoved(rows);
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
    m_portionToolTipRect = CRect();
    m_portionToolTipText.clear();
    m_toolTip.SetToolRect(this, PortionToolTipId, CRect());
}

// Select the first item of the same parent as the first selected item that matches any of the specified ITEMTYPE
void CFileTreeControl::SelectFirstItemByType(const ITEMTYPE itemType)
{
    const CItem* const itemSelected = GetFirstSelectedItem<CItem>();
    if (!itemSelected) return;

    const ScopedRedrawPause lock(this); // Suppress redraw until the end of the function
    const CItem* const itemTarget = itemSelected->GetParent();

    const auto it = std::ranges::find_if(m_items, [&](const CWdsListItem* item) {
        auto* const itemCurrent = static_cast<const CItem*>(item);
        return itemCurrent->GetParent() == itemTarget && itemCurrent->IsTypeOrFlag(itemType);
    });

    if (it != m_items.end())
    {
        DeselectAll();
        const int i = static_cast<int>(std::ranges::distance(m_items.begin(), it));
        SetItemState(i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        EnsureVisible(i, false);
    }
}

void CFileTreeControl::OnFontSizeChanged(const int oldPercent, const int newPercent)
{
    CTreeListControl::OnFontSizeChanged(oldPercent, newPercent);
    if (!IsWindow(m_toolTip.Handle())) return;

    ClearPortionToolTip();
    m_toolTip.SetMaxTipWidth(ScaleForDpi(400));
}

void CFileTreeControl::OnHScroll(UINT /*nSBCode*/, UINT /*nPos*/, WindowRef /*pScrollBar*/)
{
    ClearPortionToolTip();
    CallDefaultHandler();
}

void CFileTreeControl::OnKeyDown(const UINT nChar, const UINT nRepCnt, const UINT nFlags)
{
    ClearPortionToolTip();
    if (IsKeyDown(VK_CONTROL))
    {
        if (nChar == VK_LEFT)
        {
            SelectFirstItemByType(IT_DIRECTORY);
            return;
        }

        if (nChar == VK_RIGHT)
        {
            SelectFirstItemByType(IT_FILE | IT_FILES_NODE);
            return;
        }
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

    if (item->IsTypeOrFlag(ITF_HARDLINK))
    {
        // Navigate to the hardlink index item
        CItem* indexItem = item->FindHardlinksIndexItem();
        if (indexItem == nullptr) return;

        CWinDirStatModel::Get()->NotifyPanes(MODEL_CHANGE_SELECTION_ACTION, indexItem);
        ExpandItem(indexItem);
    }
    else
    {
        // Navigate to the actual file in the tree
        CItem* linkedItem = item->GetLinkedItem();
        if (linkedItem == nullptr || linkedItem == item) return;

        CWinDirStatModel::Get()->NotifyPanes(MODEL_CHANGE_SELECTION_ACTION, linkedItem);
    }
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

void CFileTreeControl::OnVScroll(UINT /*nSBCode*/, UINT /*nPos*/, WindowRef /*pScrollBar*/)
{
    ClearPortionToolTip();
    CallDefaultHandler();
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
