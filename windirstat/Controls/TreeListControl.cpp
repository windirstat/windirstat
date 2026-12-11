// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "TreeListControl.h"

HICON CTreeListItem::GetIcon()
{
    auto* viewState = GetViewState();
    return viewState ? viewState->icon : nullptr;
}

bool CTreeListItem::DrawSubItem(const int subitem, CDC* pdc, const CRect rc, const UINT state, int* width, int* focusLeft)
{
    if (subitem != 0)
    {
        return false;
    }

    auto* viewState = GetViewState();
    if (viewState == nullptr || viewState->control == nullptr) return false;

    CRect rcNode = rc;
    CRect rcPlusMinus;
    viewState->control->DrawNode(pdc, rcNode, rcPlusMinus, this, width);

    CRect rcLabel = rc;
    rcLabel.left = rcNode.right;
    DrawLabel(viewState->control, pdc, rcLabel, state, width, focusLeft, false);

    if (width)
    {
        *width = rcLabel.right - rc.left;
    }
    else
    {
        SetPlusMinusRect(rcPlusMinus - rc.TopLeft());
        SetTitleRect(rcLabel - rc.TopLeft());
    }

    return true;
}

std::wstring CTreeListItem::GetText(int /*subitem*/) const
{
    return {};
}

void CTreeListItem::DrawPacman(CDC* pdc, const CRect& rc) const
{
    std::unique_lock lock(CTreeListControl::s_viewStateMutex);
    const auto it = CTreeListControl::s_viewStates.find(this);
    assert(it != CTreeListControl::s_viewStates.end());
    if (it != CTreeListControl::s_viewStates.end()) it->second.pacman.Draw(pdc, rc);
}

void CTreeListItem::StopPacman() const
{
    std::unique_lock lock(CTreeListControl::s_viewStateMutex);
    const auto it = CTreeListControl::s_viewStates.find(this);
    if (it != CTreeListControl::s_viewStates.end()) it->second.pacman.Stop();
}

void CTreeListItem::DrivePacman() const
{
    std::unique_lock lock(CTreeListControl::s_viewStateMutex);
    const auto it = CTreeListControl::s_viewStates.find(this);
    if (it != CTreeListControl::s_viewStates.end()) it->second.pacman.UpdatePosition();
}

int CTreeListItem::Compare(const CWdsListItem* baseOther, const int subitem) const
{
    const auto other = reinterpret_cast<const CTreeListItem*>(baseOther);

    if (other == this)
    {
        return 0;
    }

    const CTreeListItem* parent = GetTreeListParent();
    const CTreeListItem* otherParent = other->GetTreeListParent();
    if (parent == otherParent)
    {
        return CompareSibling(other, subitem);
    }

    if (parent == nullptr)
    {
        return -2;
    }

    if (otherParent == nullptr)
    {
        return 2;
    }

    if (GetIndent() < other->GetIndent())
    {
        return Compare(otherParent, subitem);
    }

    if (GetIndent() > other->GetIndent())
    {
        return parent->Compare(other, subitem);
    }

    return parent->Compare(otherParent, subitem);
}

bool CTreeListItem::IsAncestorOf(const CTreeListItem* item) const
{
    for (auto parent = item; parent != nullptr; parent = parent->GetParent())
    {
        if (parent == this)
        {
            return true;
        }
    }
    return false;
}

VIEWSTATE* CTreeListItem::GetViewState() const
{
    std::shared_lock lock(CTreeListControl::s_viewStateMutex);
    const auto it = CTreeListControl::s_viewStates.find(this);
    return it != CTreeListControl::s_viewStates.end() ? &it->second : nullptr;
}

bool CTreeListItem::IsVisible() const
{
    std::shared_lock lock(CTreeListControl::s_viewStateMutex);
    return CTreeListControl::s_viewStates.contains(this);
}

bool CTreeListItem::IsExpanded() const
{
    std::shared_lock lock(CTreeListControl::s_viewStateMutex);
    const auto it = CTreeListControl::s_viewStates.find(this);
    return it != CTreeListControl::s_viewStates.end() && it->second.isExpanded;
}

void CTreeListItem::SetExpanded(const bool expanded) const
{
    std::unique_lock lock(CTreeListControl::s_viewStateMutex);
    const auto it = CTreeListControl::s_viewStates.find(this);
    if (it != CTreeListControl::s_viewStates.end()) it->second.isExpanded = expanded;
}

void CTreeListItem::SetVisible(CTreeListControl* control, const bool visible)
{
    if (visible)
    {
        assert(control != nullptr);
        const CTreeListItem* parent = GetTreeListParent();
        const int indent = parent == nullptr ? 0 : parent->GetIndent() + 1;
        std::unique_lock lock(CTreeListControl::s_viewStateMutex);
        assert(!CTreeListControl::s_viewStates.contains(this));
        CTreeListControl::s_viewStates.try_emplace(this, indent, control);
        return;
    }

    std::unique_lock lock(CTreeListControl::s_viewStateMutex);
    CTreeListControl::s_viewStates.erase(this);
    lock.unlock();
    GetIconHandler()->ForgetAsyncShellInfoLookup(this);
}

int CTreeListItem::GetIndent() const
{
    auto* viewState = GetViewState();
    assert(viewState != nullptr);
    return viewState ? viewState->indent : 0;
}

CRect CTreeListItem::GetPlusMinusRect() const
{
    auto* viewState = GetViewState();
    assert(viewState != nullptr);
    return viewState ? viewState->rcPlusMinus : CRect{};
}

void CTreeListItem::SetPlusMinusRect(const CRect& rc) const
{
    auto* viewState = GetViewState();
    assert(viewState != nullptr);
    if (viewState != nullptr) viewState->rcPlusMinus = rc;
}

CRect CTreeListItem::GetTitleRect() const
{
    auto* viewState = GetViewState();
    assert(viewState != nullptr);
    return viewState ? viewState->rcTitle : CRect{};
}

void CTreeListItem::SetTitleRect(const CRect& rc) const
{
    auto* viewState = GetViewState();
    assert(viewState != nullptr);
    if (viewState != nullptr) viewState->rcTitle = rc;
}

/////////////////////////////////////////////////////////////////////////////
// CTreeListControl

CTreeListControl::CTreeListControl(std::vector<int>* columnOrder, std::vector<int>* columnWidths, std::vector<int>* columnVisibility, const LOGICAL_FOCUS logicalFocus, const bool blockFirstColumnReorder)
    : MessageTarget(columnOrder, columnWidths, columnVisibility)
    , m_logicalFocus(logicalFocus)
    , m_blockFirstColumnReorder(blockFirstColumnReorder)
{
}

CTreeListControl::~CTreeListControl()
{
    ClearViewStates();
}

bool CTreeListControl::DeleteAllItems()
{
    ClearViewStates();
    return CWdsListControl::DeleteAllItems();
}

void CTreeListControl::ClearViewStates()
{
    std::unique_lock lock(s_viewStateMutex);
    std::erase_if(s_viewStates, [this](const auto& entry) { return entry.second.control == this; });
}

bool CTreeListControl::CreateExtended(const DWORD dwExStyle, DWORD dwStyle, const RECT& rect, CWnd* pParentWnd, const UINT nID)
{
    dwStyle |= LVS_OWNERDRAWFIXED;

    const bool bRet = Create(dwStyle, rect, pParentWnd, nID);
    if (bRet && dwExStyle)
    {
        SetExtendedStyle(GetExtendedStyle() | dwExStyle);
    }
    return bRet;
}

bool CTreeListControl::IsItemSelected(const CTreeListItem* item) const
{
    const int itempos = FindTreeItem(item);
    return itempos != -1 && (GetItemState(itempos, LVIS_SELECTED) & LVIS_SELECTED) != 0;
}

void CTreeListControl::SelectItem(const CTreeListItem* item, const bool deselect, const bool focus, const bool scroll)
{
    const int itempos = FindTreeItem(item);
    if (itempos == -1) return;

    if (deselect) DeselectAll();
    SetItemState(itempos, LVIS_SELECTED, LVIS_SELECTED);
    if (focus) SetItemState(itempos, LVIS_FOCUSED, LVIS_FOCUSED);
    if (focus) SetSelectionMark(itempos);
    if (scroll) EnsureItemVisible(GetItem(itempos));
}

void CTreeListControl::SetRootItem(CTreeListItem* root)
{
    DeleteAllItems();
    AfterDeleteAllItems();
    Invalidate();

    if (root != nullptr)
    {
        InsertItem(0, root);
        ExpandItem(0);
    }
}

void CTreeListControl::ExpandPathToItem(const CTreeListItem* item)
{
    if (item == nullptr)
    {
        return;
    }

    // Create vector containing all path components
    std::vector<const CTreeListItem*> paths;
    for (const CTreeListItem* p = item; p != nullptr; p = p->GetTreeListParent())
    {
        paths.push_back(p);
    }

    int parent = 0;
    for (const auto* path : paths | std::views::reverse)
    {
        int index = FindTreeItem(path);
        if (index == -1)
        {
            ExpandItem(parent, false);
            index = FindTreeItem(path);

            // The expansion can show a node that groups the item, such as a folder's <Files>
            if (const CTreeListItem* group = path->GetTreeListParent(); index == -1 && group != GetItem(parent))
            {
                ExpandItem(FindTreeItem(group), false);
                index = FindTreeItem(path);
            }
        }
        else
        {
            for (int k = parent + 1; k < index; k++)
            {
                // Do not collapse if in multiple selection mode (holding control)
                if (!IsKeyDown(VK_CONTROL)) CollapseItem(k);
                index = FindTreeItem(path);
            }
        }
        parent = index;
    }

    const int targetIndex = FindTreeItem(paths[0]);
    if (targetIndex == -1 || !COptions::AutomaticallyResizeColumns) return;

    if (const int w = GetSubItemWidth(GetItem(targetIndex), 0) + 5; GetColumnWidth(0) < w)
    {
        SetColumnWidth(0, w);
    }
}

void CTreeListControl::OnItemDoubleClick(const int i)
{
    auto* treeItem = GetItem(i);
    if (treeItem == nullptr) return;

    // Get the linked item (for most controls this is the same as the tree item)
    const auto* item = treeItem->GetLinkedItem();

    // If it's a file, open it unless deletions still run
    if (item != nullptr && item->IsTypeOrFlag(IT_FILE))
    {
        if (!CWinDirStatModel::Get()->IsDeleting()) CWinDirStatModel::OpenItem(item);
    }
    else
    {
        // Otherwise, toggle expansion
        ToggleExpansion(i);
    }
}

void CTreeListControl::InsertItem(const int i, CTreeListItem* item)
{
    item->SetVisible(this, true);
    InsertListItem(i, { item });
}

bool CTreeListControl::DeleteItem(const int i)
{
    auto* item = GetItem(i);
    if (item == nullptr) return false;

    const CTreeListItem* focusAfterDelete = nullptr;
    if ((GetItemState(i, LVIS_SELECTED | LVIS_FOCUSED) & (LVIS_SELECTED | LVIS_FOCUSED)) != 0)
    {
        const int itemIndent = item->GetIndent();
        for (int j = i + 1; j < GetItemCount(); ++j)
        {
            const auto* candidate = GetItem(j);
            if (candidate == nullptr || candidate->GetIndent() < itemIndent) break;
            if (candidate->GetIndent() == itemIndent && candidate->GetTreeListParent() == item->GetTreeListParent())
            {
                focusAfterDelete = candidate;
                break;
            }
        }

        if (focusAfterDelete == nullptr)
        {
            focusAfterDelete = item->GetTreeListParent();
        }
    }

    item->SetExpanded(false);
    item->SetVisible(this, false);
    const bool deleted = CWdsListControl::DeleteItem(i);

    if (const int target = FindTreeItem(focusAfterDelete); target != -1)
    {
        SetItemState(target, LVIS_FOCUSED, LVIS_FOCUSED);
        SetSelectionMark(target);
    }
    return deleted;
}

void CTreeListControl::DrawNode(CDC* pDC, CRect& rcRest, CRect& rcPlusMinus, const CTreeListItem* item, int* width) const
{
    if (item == nullptr) return;

    const int rowHeight = GetRowHeight();
    const int indentStep = rowHeight * 7 / 8;
    const int indentationLevel = item->GetIndent();
    CRect remainingRect = rcRest;
    remainingRect.left += GetGeneralLeftIndent() + 3; // 3 magic number from original code

    // Handle root item (depth 0) - no connectors
    if (indentationLevel == 0)
    {
        rcRest.right = remainingRect.left;
        if (width != nullptr) *width = rcRest.Width();
        return;
    }

    remainingRect.left += (indentationLevel - 1) * indentStep;

    // Width-only calculation (early exit)
    if (width != nullptr)
    {
        rcRest.right = remainingRect.left + rowHeight;
        *width = rcRest.Width();
        return;
    }

    if (item->HasChildren())
    {
        const CRect nodeRect(remainingRect.left, remainingRect.top,
            remainingRect.left + rowHeight, remainingRect.bottom);
        pDC->DrawTreeExpander(nodeRect, item->IsExpanded());
    }

    // Set up plus/minus hit rect for click detection
    const int boxHalf = ((rowHeight / 2) | 1) / 2;
    const int lineCenterX = remainingRect.left + rowHeight / 2;
    const int centerY = remainingRect.top + rowHeight / 2;
    rcPlusMinus = CRect(lineCenterX - boxHalf, centerY - boxHalf,
        lineCenterX + boxHalf + 1, centerY + boxHalf + 1);

    // Update final position
    rcRest.right = remainingRect.left + rowHeight;
}

void CTreeListControl::OnLButtonDown(UINT /*nFlags*/, const CPoint point)
{
    m_lButtonDownItem = -1;

    const int i = HitTest(point);
    if (i == -1)
    {
        return;
    }

    const CRect rc = GetWholeSubitemRect(i, 0);
    const CPoint pt = point - rc.TopLeft();

    const CTreeListItem* item = GetItem(i);
    if (item == nullptr) return;

    m_lButtonDownItem = i;

    if (item->GetPlusMinusRect().Contains(pt))
    {
        m_lButtonDownOnPlusMinusRect = true;
        ToggleExpansion(i);
    }
    else
    {
        m_lButtonDownOnPlusMinusRect = false;
        CallDefaultHandler();
    }
}

void CTreeListControl::OnLButtonDblClk(UINT /*nFlags*/, CPoint /*point*/)
{
    CallDefaultHandler();

    if (m_lButtonDownItem == -1)
    {
        return;
    }

    if (m_lButtonDownOnPlusMinusRect) return;

    OnItemDoubleClick(m_lButtonDownItem);
}

void CTreeListControl::EmulateInteractiveSelection(const CTreeListItem* item)
{
    // see if any special keys are set so we can emulate them
    const auto vkFlag =
        (IsKeyDown(VK_SHIFT) ? MK_SHIFT : 0) |
        (IsKeyDown(VK_CONTROL) ? MK_CONTROL : 0);

    // make sure the item is selectable
    ExpandPathToItem(item);
    EnsureItemVisible(item);

    // get the item's relative offset
    const int itemIndex = FindTreeItem(item);
    if (itemIndex == -1) return;

    // The native list only deselects on a drag-free release, which emulated clicks never produce
    if (vkFlag == MK_CONTROL && (GetItemState(itemIndex, LVIS_SELECTED) & LVIS_SELECTED) != 0)
    {
        SetItemState(itemIndex, LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        SetSelectionMark(itemIndex);
        return;
    }

    RECT rect = {};
    GetItemRect(itemIndex, rect, LVIR_BOUNDS);
    const CRect clientRect = GetClientRect();
    IntersectRect(&rect, &rect, &clientRect);
    const LPARAM lparam = MAKELPARAM(rect.left, rect.top);

    // send the selection message
    if (vkFlag == 0) DeselectAll();
    (void)SendMessage(WM_LBUTTONDOWN, MK_LBUTTON | vkFlag, lparam);
    (void)SendMessage(WM_LBUTTONUP, MK_LBUTTON | vkFlag, lparam);
}

void CTreeListControl::ToggleExpansion(const int i)
{
    const auto* item = GetItem(i);
    if (item == nullptr) return;

    if (item->IsExpanded())
    {
        CollapseItem(i);
    }
    else
    {
        ExpandItem(i);
    }
}

void CTreeListControl::CollapseItem(const int i)
{
    const CTreeListItem* item = GetItem(i);
    if (item == nullptr) return;

    if (!item->IsExpanded())
    {
        return;
    }

    CWaitCursor wc;
    int todelete = 0;
    for (const auto totalCount = GetItemCount();
        const int k : std::views::iota(i + 1, totalCount))
    {
        CTreeListItem* child = GetItem(k);
        if (child->GetIndent() <= item->GetIndent()) break;
        child->SetVisible(this, false);
        todelete++;
    }

    // Correct focus to point to parent if it was in the tree
    if (const int hasFocus = GetNextItem(-1, LVNI_FOCUSED);
        hasFocus > -1 && todelete > 0 && std::clamp(hasFocus, i + 1, i + todelete) == hasFocus)
    {
        SetItemState(i, LVIS_FOCUSED, LVIS_FOCUSED);
    }

    if (todelete > 0) RemoveListItem(i + 1, todelete);
    item->SetExpanded(false);
    RedrawItems(i, i);
}

bool CTreeListControl::SelectedItemCanToggle()
{
    const auto& items = GetAllSelected(true);
    return !items.empty() && std::ranges::all_of(items, [](const auto& item) {
        return item->HasChildren();
    });
}

void CTreeListControl::ToggleSelectedItem()
{
    for (const auto& item : GetAllSelected(true))
    {
        ToggleExpansion(FindTreeItem(item));
    }
}

void CTreeListControl::ExpandItem(const int i, const bool scroll)
{
    CTreeListItem* item = GetItem(i);
    if (item == nullptr) return;

    if (item->IsExpanded())
    {
        return;
    }

    CWaitCursor wc;

    CClientDC dc(this);
    GdiObjectSelection sofont(&dc, GetFont());

    int maxwidth = GetSubItemWidth(item, 0, &dc);
    std::vector<CWdsListItem*> children = GetTreeChildren(item);
    for (const auto [c, child] : std::views::enumerate(children))
    {
        static_cast<CTreeListItem*>(child)->SetVisible(this, true);

        // The calculation of item width is very expensive for
        // very large lists so limit calculation based on the
        // first few visible items
        if (COptions::AutomaticallyResizeColumns && scroll && c < 50)
        {
            maxwidth = std::max(maxwidth, GetSubItemWidth(child, 0, &dc));
        }
    }

    if (COptions::AutomaticallyResizeColumns && scroll && GetColumnWidth(0) < maxwidth)
    {
        constexpr int padding = 3;
        SetColumnWidth(0, maxwidth + padding);
    }

    const bool sortChildrenOnly = m_logicalFocus == LF_FILETREE && CWinDirStatModel::Get()->IsScanSettled();
    if (sortChildrenOnly) std::ranges::stable_sort(children, [this](const CWdsListItem* first, const CWdsListItem* second)
    {
        return first->CompareSort(second, m_sorting) < 0;
    });
    InsertListItem(i + 1, children);
    item->SetExpanded(true);

    // Sort at end so we do not invalidate position data
    if (!children.empty() && !sortChildrenOnly) SortItems();

}

std::vector<CWdsListItem*> CTreeListControl::GetTreeChildren(CTreeListItem* item)
{
    std::vector<CWdsListItem*> children;
    for (const int c : std::views::iota(0, item->GetTreeListChildCount()))
    {
        children.push_back(item->GetTreeListChild(c));
    }
    return children;
}

void CTreeListControl::OnKeyDown(const UINT nChar, UINT /*nRepCnt*/, UINT /*nFlags*/)
{
    // Handle common key navigation if logical focus is set
    if (m_logicalFocus != static_cast<LOGICAL_FOCUS>(0))
    {
        if (nChar == VK_TAB)
        {
            CMainFrame::Get()->MoveFocus(LF_EXTLIST);
            return;
        }
        if (nChar == VK_ESCAPE)
        {
            CMainFrame::Get()->MoveFocus(LF_NONE);
            return;
        }
    }

    if (const auto& items = GetAllSelected(true); items.size() == 1)
    {
        if (nChar == VK_RIGHT)
        {
            const int selectedIndex = FindTreeItem(items[0]);
            if (selectedIndex == -1) return;

            if (items[0]->IsExpanded() && items[0]->HasChildren())
            {
                const CTreeListItem* child = GetItem(selectedIndex + 1);
                SelectItem(child, true, true);
                EnsureItemVisible(child);
            }
            else if (items[0]->HasChildren())
            {
                ExpandItem(selectedIndex);
                if (const int expandedIndex = FindTreeItem(items[0]); expandedIndex != -1)
                {
                    EnsureItemVisible(GetItem(expandedIndex + 1));
                }
            }
            return;
        }
        if (nChar == VK_LEFT)
        {
            if (items[0]->IsExpanded())
            {
                CollapseItem(FindTreeItem(items[0]));
                EnsureItemVisible(items[0]);
            }
            else if (const CTreeListItem* parent = items[0]->GetTreeListParent(); parent != nullptr)
            {
                SelectItem(parent, true, true);
                EnsureItemVisible(parent);
            }
            return;
        }
        if (nChar == VK_SPACE)
        {
            if (items[0]->HasChildren())
            {
                ToggleExpansion(FindTreeItem(items[0]));
                return;
            }
        }
    }

    CallDefaultHandler();
}

LRESULT CTreeListControl::OnSelectionChanged(const WPARAM wParam, const LPARAM lParam)
{
    const auto selectedItems = GetAllSelected(true);
    if (selectedItems.size() >= 2)
    {
        const ScopedRedrawPause lock(this);
        std::unordered_set<CTreeListItem*> selectedSet;
        for (auto* item : selectedItems)
        {
            if (auto* checkItem = item->GetAncestorCheckItem())
                selectedSet.insert(checkItem);
        }

        for (auto* item : selectedItems)
        {
            auto* checkItem = item->GetAncestorCheckItem();
            if (checkItem == nullptr || !selectedSet.contains(checkItem)) continue;

            for (auto* parent = checkItem->GetTreeListParent(); parent != nullptr; parent = parent->GetTreeListParent())
            {
                if (!selectedSet.contains(parent)) continue;
                const int idx = FindTreeItem(item);
                if (idx != -1) SetItemState(idx, 0, LVIS_SELECTED);
                selectedSet.erase(checkItem);
                break;
            }
        }
    }

    return CWdsListControl::OnSelectionChanged(wParam, lParam);
}

void CTreeListControl::OnChildAdded(const CTreeListItem* parent, CTreeListItem* child)
{
    OnChildrenAdded(parent, std::span<CTreeListItem* const>(&child, 1));
}

void CTreeListControl::OnChildrenAdded(const CTreeListItem* parent, std::span<CTreeListItem* const> children)
{
    if (children.empty() || !parent->IsVisible() || !parent->IsExpanded())
    {
        return;
    }

    const int parentPos = FindTreeItem(parent);
    if (parentPos == -1) return;

    int insertPos = parentPos + 1;
    const int parentIndent = parent->GetIndent();
    const int itemCount = GetItemCount();
    while (insertPos < itemCount)
    {
        const auto* item = GetItem(insertPos);
        if (item == nullptr || item->GetIndent() <= parentIndent) break;

        ++insertPos;
    }

    std::vector<CWdsListItem*> items;
    items.reserve(children.size());
    for (CTreeListItem* child : children)
    {
        child->SetVisible(this, true);
        items.push_back(child);
    }
    InsertListItem(insertPos, items);
    RedrawItems(parentPos, parentPos);
}

void CTreeListControl::OnChildRemoved(const CTreeListItem* parent, const CTreeListItem* child)
{
    if (!parent->IsVisible())
    {
        return;
    }

    if (parent->IsExpanded())
    {
        for (const int i : std::views::iota(0, child->GetTreeListChildCount()))
        {
            OnChildRemoved(child, child->GetTreeListChild(i));
        }

        const int c = FindTreeItem(child);
        assert(c != -1);
        DeleteItem(c);
    }

    const int p = FindTreeItem(parent);
    assert(p != -1);
    RedrawItems(p, p);
}

void CTreeListControl::OnItemsRemoved(const std::unordered_set<const CTreeListItem*>& items)
{
    if (items.empty()) return;

    const auto* focused = GetItem(GetNextItem(-1, LVNI_FOCUSED));
    const CTreeListItem* focusParent = nullptr;
    const CTreeListItem* focusAfterDelete = nullptr;
    int removedIndent = -1;

    // Visible descendants follow their parent, so whole branches can be detached in one pass.
    RemoveListItems([&](CWdsListItem* row)
    {
        auto* item = static_cast<CTreeListItem*>(row);
        const int indent = item->GetIndent();
        if (removedIndent >= 0 && indent <= removedIndent) removedIndent = -1;
        if (removedIndent == -1 && items.contains(item)) removedIndent = indent;
        if (removedIndent == -1)
        {
            if (focusParent != nullptr && focusAfterDelete == nullptr && item->GetTreeListParent() == focusParent)
                focusAfterDelete = item;
            return false;
        }

        if (item == focused)
        {
            focusParent = item->GetTreeListParent();
            while (focusParent != nullptr && !focusParent->IsVisible()) focusParent = focusParent->GetTreeListParent();
        }
        item->SetVisible(this, false);
        return true;
    });

    // Keep keyboard navigation on the next surviving sibling or its parent.
    if (const int target = FindTreeItem(focusAfterDelete != nullptr ? focusAfterDelete : focusParent); target != -1)
    {
        SetItemState(target, LVIS_FOCUSED, LVIS_FOCUSED);
        SetSelectionMark(target);
    }
}

void CTreeListControl::OnRemovingAllChildren(const CTreeListItem* parent)
{
    if (!parent->IsVisible())
    {
        return;
    }

    const int p = FindTreeItem(parent);
    assert(p != -1);

    CollapseItem(p);
}

void CTreeListControl::EnsureItemVisible(const CTreeListItem* item)
{
    if (item == nullptr)
    {
        return;
    }
    const int i = FindTreeItem(item);
    if (i == -1)
    {
        return;
    }
    EnsureVisible(i, false);

    // Scroll to show the beginning of the Name column.
    if (const int nameLeft = GetWholeSubitemRect(i, 0).left; nameLeft != 0)
    {
        Scroll(CSize(nameLeft, 0));
    }
}

void CTreeListControl::OnItemContextMenu(const CPoint pt)
{
    CPoint point = pt;
    int i = point == CPoint(-1, -1) ? GetNextItem(-1, LVNI_FOCUSED) : GetSelectionMark();
    if (i == -1) i = GetSelectionMark();
    if (i == -1) return;

    const CTreeListItem* item = GetItem(i);
    if (item == nullptr) return;
    const CRect rc = GetWholeSubitemRect(i, 0);
    const CRect rcTitle = item->GetTitleRect() + rc.TopLeft();

    if (point == CPoint(-1, -1))
    {
        point = ToScreen(CPoint(rcTitle.left, rcTitle.bottom));
    }

    m_contextMenu = CMenu::LoadResource(IDR_POPUP_TREE);
    Localization::UpdateMenu(m_contextMenu);
    const auto sub = m_contextMenu.GetSubMenu(0);
    if (sub == nullptr) return;

    if (m_logicalFocus == LF_FILETREE)
    {
        sub.Remove(ID_TREELIST_SELECT, MF_BYCOMMAND);
    }

    // Populate default menu items
    if (item != nullptr && item->GetTreeListChildCount() == 0)
    {
        sub.Remove(0); // Remove "Expand/Collapse" item
        sub.Remove(0); // Remove separator
        sub.SetDefaultItem(ID_CLEANUP_OPEN_SELECTED);
    }
    else
    {
        const std::wstring command = item->IsExpanded() && item->HasChildren() ? Localization::Lookup(IDS_COLLAPSE) : Localization::Lookup(IDS_EXPAND);
        sub.Modify(ID_POPUP_TOGGLE, MF_BYCOMMAND | MF_STRING, ID_POPUP_TOGGLE, command);
        sub.SetDefaultItem(ID_POPUP_TOGGLE);
    }

    // Deduplicating with hardlinks is only valid in the duplicate list, where
    // entries are confirmed to share identical content; hide it elsewhere
    if (m_logicalFocus != LF_DUPELIST)
    {
        sub.Remove(ID_CLEANUP_CREATE_HARDLINK, MF_BYCOMMAND);
    }

    // Update dynamic menu items
    CMainFrame::Get()->UpdateDynamicMenuItems(sub, m_contextMenu);

    // Show popup menu and act accordingly.
    //
    // The menu shall not overlap the label but appear
    // horizontally at the cursor position,
    // vertically under (or above) the label.
    // ShowPopup() behaves in the desired way if
    // we exclude the label rectangle extended to full screen width.

    TPMPARAMS tp{ .cbSize = sizeof(tp) };
    tp.rcExclude = ToScreen(rcTitle);

    const CRect desktop(::GetDesktopWindow());

    tp.rcExclude.left = desktop.left;
    tp.rcExclude.right = desktop.right;

    constexpr int overlap = 2; // a little vertical overlapping
    tp.rcExclude.top += overlap;
    tp.rcExclude.bottom -= overlap;

    sub.ShowPopup(TPM_LEFTALIGN | TPM_LEFTBUTTON, point, GetMainWindow(), &tp);
}

void CTreeListControl::OnSetFocus(WindowRef /*pOldWnd*/)
{
    CallDefaultHandler();
    if (m_logicalFocus != static_cast<LOGICAL_FOCUS>(0) && CMainFrame::Get() != nullptr)
    {
        CMainFrame::Get()->SetLogicalFocus(m_logicalFocus);
    }
}

bool CTreeListControl::OnHeaderEndDrag(UINT, NMHDR* pNMHDR, LRESULT* pResult) const
{
    if (!m_blockFirstColumnReorder)
    {
        *pResult = false;
        return false;
    }

    // Do not allow first column to be re-ordered
    const LPNMHEADERW hdr = reinterpret_cast<LPNMHEADERW>(pNMHDR);
    const bool block = (hdr->iItem == 0 || hdr->pitem->iOrder == 0);
    *pResult = block;
    return block;
}
