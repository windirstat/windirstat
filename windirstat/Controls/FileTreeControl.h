// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "TreeListControl.h"
#include "Item.h"

class CFileTreeControl final : public MessageTarget<CFileTreeControl, CTreeListControl>
{
public:
    CFileTreeControl();
    ~CFileTreeControl() override { m_singleton = nullptr; s_regroupedRows = false; }
    bool CreateExtended(DWORD dwExStyle, DWORD dwStyle, const RECT& rect, CWnd* pParentWnd, UINT nID) override;
    bool GetAscendingDefault(int column) override;
    void SortItems() override;
    void OnChildrenAdded(const CTreeListItem* parent, std::span<CTreeListItem* const> children) override;
    void OnItemsRemoved(const std::unordered_set<const CTreeListItem*>& items) override;
    void OnRemovingAllChildren(const CTreeListItem* parent) override;
    CItem* GetFilesNode(const CItem* folder) const;
    void SetGroupFiles(bool group);
    static CFileTreeControl* Get() { return m_singleton; }

protected:
    std::vector<CWdsListItem*> GetTreeChildren(CTreeListItem* item) override;
    void AfterDeleteAllItems() override { m_filesNodes.clear(); m_lastFilesNode = {}; }
    CItem* GatherFiles(CItem* folder, std::vector<CWdsListItem*>* others = nullptr);
    void RefreshFilesNodes();
    void DiscardHiddenFilesNodes();
    CItem* HitTestHardlink(CPoint point) const;
    bool GetPortionToolTip(CPoint point, CRect& rect, std::wstring& text) const;
    void ClearPortionToolTip();
    void SelectFirstItemByType(ITEMTYPE itemType);
    inline static CFileTreeControl* m_singleton = nullptr;
    static constexpr UINT PortionToolTipId = 1;
    static constexpr int PortionToolTipWidth = 400;
    CToolTipCtrl m_toolTip;
    CRect m_portionToolTipRect;
    std::wstring m_portionToolTipText;

    // Keep collapsed groups available for child reselection until the tree changes.
    std::unordered_map<const CItem*, std::unique_ptr<CItem>> m_filesNodes;
    mutable std::pair<const CItem*, CItem*> m_lastFilesNode{}; // Sorting looks up the same folder repeatedly

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnFontSizeChanged(int oldPercent, int newPercent) override;
    void OnScroll(UINT nSBCode, UINT nPos, WindowRef pScrollBar);
    void OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags);
    void OnLButtonDown(UINT nFlags, CPoint point);
    void OnMouseMove(UINT nFlags, CPoint point);
    bool OnMouseWheel(UINT nFlags, short zDelta, CPoint point);
    bool OnSetCursor(WindowRef pWnd, UINT nHitTest, UINT message);
    void OnTtnGetDispInfo(NMHDR* pNMHDR, LRESULT* pResult);
};

inline std::span<const RouteEntry> CFileTreeControl::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnScroll>(WM_HSCROLL),
        Route::Window<&OnKeyDown>(WM_KEYDOWN),
        Route::Window<&OnLButtonDown>(WM_LBUTTONDOWN),
        Route::Window<&OnMouseMove>(WM_MOUSEMOVE),
        Route::Window<&OnMouseWheel>(WM_MOUSEWHEEL),
        Route::Window<&OnSetCursor>(WM_SETCURSOR),
        Route::Window<&OnScroll>(WM_VSCROLL),
        Route::Notify<&OnTtnGetDispInfo>(TTN_GETDISPINFOW, PortionToolTipId),
    };
    return entries;
}
