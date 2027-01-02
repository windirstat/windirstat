// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

class CExtensionView;

// -----------------------------------------------------------------------------
// CExtensionListControl - File extension list control
// -----------------------------------------------------------------------------
class CExtensionListControl final : public MessageTarget<CExtensionListControl, CWdsListControl>
{
protected:
    // Columns
    enum ListColumns : std::uint8_t
    {
        COL_EXT_EXTENSION,
        COL_EXT_COLOR,
        COL_EXT_DESCRIPTION,
        COL_EXT_BYTES,
        COL_EXT_BYTESPERCENT,
        COL_EXT_FILES
    };

    // CListItem. The items of the CExtensionListControl.
    class CListItem final : public CWdsListItem
    {
    public:
        CListItem(CExtensionListControl* list, std::wstring extension, const SExtensionRecord& r,
            std::wstring label = {}, std::wstring description = {});
        ~CListItem() override = default;

        bool DrawSubItem(int subitem, CDC* pdc, CRect rc, UINT state, int* width, int* focusLeft) override;
        std::wstring GetText(int subitem) const override;

        const std::wstring& GetExtension() const { return m_extension; }
        HICON GetIcon() override;
        int Compare(const CWdsListItem* baseOther, int subitem) const override;

        // True for a synthetic entry that aggregates several extensions (unregistered types or a category).
        bool IsAggregate() const { return !m_label.empty(); }
        const std::wstring& GetLabel() const { return IsAggregate() ? m_label : m_extension; }

        // True for catch-all groups (unregistered types, the "Other" category) whose members are too many to search.
        bool IsCatchAllGroup() const;

        // Category rows expand to list their member extensions as rows beneath them
        bool IsExpandable() const { return IsAggregate() && m_extension != CWinDirStatModel::UnregisteredGroupKey; }
        const CListItem* GetParentRow() const { return m_parent; }
        void SetParentRow(const CListItem* parent) { m_parent = parent; }
        CRect GetExpanderRect(const CRect& column) const
        {
            return { column.left, column.top, column.left + m_extensionList->GetRowHeight(), column.bottom };
        }

    private:
        void DrawColor(CDC* pdc, CRect rc, UINT state, int* width) const;

        int CompareRow(const CListItem* other, int subitem) const;
        const std::wstring& GetDescription() const;
        std::wstring GetBytesPercent() const;

        double GetBytesFraction() const;

        std::wstring m_extension;
        std::wstring m_description;
        CExtensionListControl* m_extensionList;
        HICON m_icon = nullptr;
        ULONGLONG m_bytes = 0;
        ULONGLONG m_files = 0;
        COLORREF m_color = 0;
        std::wstring m_label;
        const CListItem* m_parent = nullptr; // Category row of a member extension row
    };

public:
    CExtensionListControl(CExtensionView* extensionView);
    bool GetAscendingDefault(int subitem) override;
    void Initialize();
    void SetExtensionData(const CExtensionData* ed);
    void FitCategoryColumn();
    void OnDescriptionChanged() override;
    void SetRootSize(const ULONGLONG totalBytes) { m_rootSize = totalBytes; }
    ULONGLONG GetRootSize() const { return m_rootSize; }
    void SelectExtension(const std::wstring& ext);
    bool IsGroupExpanded(const std::wstring& key) const { return m_expandedGroups.contains(key); }

protected:
    const CListItem* GetSelectedRow() const;
    void SetGroupExpanded(const CListItem* row, bool expanded);
    void SelectRow(const std::wstring& key);
    void AppendMembers(std::vector<CWdsListItem*>& items, const CListItem* parent, const SExtensionGroup& group);
    void OnItemContextMenu(CPoint point) override;

    static constexpr UINT_PTR DescriptionTimer = 0x75;
    bool m_fitPending = false;
    CBitmap m_searchBitmap;
    CExtensionView* m_extensionView;
    ULONGLONG m_rootSize = 0;
    std::unordered_set<std::wstring> m_expandedGroups; // Category rows showing their member extensions

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnLvnDeleteItem(NMHDR* pNMHDR, LRESULT* pResult);
    void OnNMDblclk(NMHDR* pNMHDR, LRESULT* pResult);
    void OnSetFocus(WindowRef pOldWnd);
    void OnLvnItemChanged(NMHDR* pNMHDR, LRESULT* pResult) const;
    void OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags);
    void OnLButtonDown(UINT nFlags, CPoint point);
    void OnTimer(UINT_PTR id);
    const CListItem* GetCommandRow(UINT command) const;
    void OnUpdateExtensionCommand(CCmdUI* ui) const { ui->Enable(GetCommandRow(ui->m_nID) != nullptr); }
    void OnSearchExtension() const;
    void OnExcludeExtension() const;
};
inline std::span<const RouteEntry> CExtensionListControl::Routes()
{
    static constexpr std::array entries
    {
        Route::ReflectNotify<&OnLvnDeleteItem>(LVN_DELETEITEM),
        Route::ReflectNotify<&OnNMDblclk>(NM_DBLCLK),
        Route::Window<&OnSetFocus>(WM_SETFOCUS),
        Route::ReflectNotify<&OnLvnItemChanged>(LVN_ITEMCHANGED),
        Route::Command<&OnSearchExtension>(ID_EXTLIST_SEARCH_EXTENSION),
        Route::Command<&OnExcludeExtension>(ID_FILTER_EXCLUDE_ITEM),
        Route::Update<&OnUpdateExtensionCommand>(ID_FILTER_EXCLUDE_ITEM),
        Route::Update<&OnUpdateExtensionCommand>(ID_EXTLIST_SEARCH_EXTENSION),
        Route::Window<&OnTimer>(WM_TIMER),
        Route::Window<&OnKeyDown>(WM_KEYDOWN),
        Route::Window<&OnLButtonDown>(WM_LBUTTONDOWN),
        Route::Window<&OnLButtonDown>(WM_LBUTTONDBLCLK),
    };
    return entries;
}
