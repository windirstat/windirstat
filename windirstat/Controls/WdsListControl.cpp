// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "TreeMap.h"
#include "WdsListControl.h"
#include "DrawTextCache.h"

namespace
{
    constexpr UINT TEXT_X_MARGIN = 6u; // Horizontal distance of the text from the edge of the item rectangle
    constexpr UINT LABEL_INFLATE_CX = 3u; // How much the label is enlarged, to get the selection and focus rectangle
    constexpr UINT LABEL_Y_MARGIN = 2u;
    constexpr UINT GENERAL_INDENT = 5u;
    constexpr DWORD ITEM_COUNT_FLAGS = LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL;

    class SelectionPreserver
    {
    public:
        explicit SelectionPreserver(CWdsListControl* list)
            : m_list(list)
        {
            assert(m_list != nullptr);

            // Only item identities survive a reorder. End the index-based drag before
            // saving the selection for an insert, removal, or sort.
            m_list->EndDragSelect();
            if (!m_list->Handle() || m_list->GetItemCount() == 0) return;

            m_active = true;
            if (const int i = m_list->GetNextItem(-1, LVNI_FOCUSED); i != -1)
            {
                m_focusedItem = m_list->GetItem(i);
                m_list->SetItemState(i, 0, LVIS_FOCUSED);
            }

            m_selectionMarkItem = m_list->GetItem(m_list->GetSelectionMark());

            for (int i = m_list->GetNextItem(-1, LVNI_SELECTED); i != -1; i = m_list->GetNextItem(i, LVNI_SELECTED))
            {
                if (auto* item = m_list->GetItem(i)) m_selectedItems.push_back(item);
            }

            m_list->DeselectAll();
        }

        ~SelectionPreserver()
        {
            if (!m_active || !m_list->Handle()) return;

            int firstSelected = -1;
            for (const auto* item : m_selectedItems)
            {
                if (const int i = m_list->FindListItem(item); i != -1)
                {
                    m_list->SetItemState(i, LVIS_SELECTED, LVIS_SELECTED);
                    if (firstSelected == -1) firstSelected = i;
                }
            }

            RestoreSelectionMark(firstSelected);

            if (const int focused = m_list->FindListItem(m_focusedItem); focused != -1 && IsVisible(focused))
            {
                m_list->SetItemState(focused, LVIS_FOCUSED, LVIS_FOCUSED);
            }
        }

    private:
        void RestoreSelectionMark(const int firstSelected) const
        {
            // An absent mark stays unset. A removed mark falls back to the first surviving selection.
            int selectionMark = -1;
            if (m_selectionMarkItem != nullptr)
            {
                selectionMark = m_list->FindListItem(m_selectionMarkItem);
                if (selectionMark == -1) selectionMark = firstSelected;
            }

            m_list->SetSelectionMark(selectionMark);
        }

        bool IsVisible(const int i) const
        {
            const int top = m_list->GetTopIndex();
            return i >= top && i < top + m_list->GetCountPerPage();
        }

        CWdsListControl* m_list;
        std::vector<CWdsListItem*> m_selectedItems;
        CWdsListItem* m_focusedItem = nullptr;
        CWdsListItem* m_selectionMarkItem = nullptr;
        bool m_active = false;
    };
}

/////////////////////////////////////////////////////////////////////////////
// SSorting

bool SSorting::operator()(const CWdsListItem* left, const CWdsListItem* right) const
{
    int result = left->Compare(right, subitem1);
    bool ascending = ascending1;
    if (result == 0 && subitem1 != subitem2)
    {
        result = left->Compare(right, subitem2);
        ascending = ascending2;
    }

    // Larger magnitudes fix the order of tree rows regardless of sort direction.
    if (!ascending && (result == -1 || result == 1)) result = -result;
    return result < 0;
}

// Draws an item label (icon, text) in all parts of the WinDirStat view;
// the rest is drawn by DrawItem()
void CWdsListItem::DrawLabel(const CWdsListControl* list, CDC* pdc, CRect& rc, const UINT state, int* width, int* focusLeft, const bool indent)
{
    CRect rcRest = rc;

    if (indent) rcRest.left += GENERAL_INDENT;
    const int iconSize = list->GetIconSize();
    const CSize sizeImage(iconSize, iconSize);

    // Reserve the icon space when measuring without starting a shell lookup.
    if (width == nullptr)
    {
        if (const auto icon = GetIcon(); icon != nullptr)
        {
            const CPoint pt(rcRest.left, rcRest.top + rcRest.Height() / 2 - sizeImage.cy / 2);
            GetIconHandler()->DrawIcon(pdc, icon, pt, sizeImage);
        }
    }

    // Decrease size of the remainder rectangle from left
    rcRest.left += sizeImage.cx;

    GdiObjectSelection sofont(pdc, list->GetFont());

    rcRest.Deflate(TEXT_X_MARGIN, 0);

    const auto text = GetText(0);
    CRect rcLabel = rcRest;
    DrawTextCache::Get().DrawTextCached(pdc, text, rcLabel, true, true);

    rcLabel.Inflate(LABEL_INFLATE_CX, 0);
    rcLabel.top = rcRest.top + LABEL_Y_MARGIN;
    rcLabel.bottom = rcRest.bottom - LABEL_Y_MARGIN;

    const bool selected = width == nullptr && (state & ODS_SELECTED) != 0;
    const COLORREF textColor = selected ? list->GetHighlightTextColor() : GetItemTextColor();
    if (selected)
    {
        CRect selection = rcLabel;
        if (list->IsFullRowSelection())
        {
            selection.right = rc.right;
        }
        // Fill the selection rectangle background (usually dark blue)
        pdc->FillSolidRect(selection, list->GetHighlightColor());
    }

    // Set text color for device context
    ScopedTextColor stc(pdc, textColor);

    if (width == nullptr)
    {
        // Draw the actual text
        DrawTextCache::Get().DrawTextCached(pdc, text, rcRest, true, false, (state & ODS_SELECTED) == 0);
    }

    rcLabel.Inflate(1, 1);

    *focusLeft = rcLabel.left;

    if (width == nullptr && (state & ODS_FOCUS) && !list->IsFullRowSelection() && list->HasFocus())
        DarkMode::DrawFocusRect(pdc, rcLabel);

    if (width == nullptr)
    {
        DrawAdditionalState(pdc, rcLabel);
    }

    rcLabel.left = rc.left;
    rc = rcLabel;

    if (width != nullptr)
    {
        constexpr int trailingPadding = 5;
        *width = rcLabel.Width() + trailingPadding;
    }
}

void CWdsListItem::DrawSelection(const CWdsListControl* list, CDC* pdc, CRect rc, const UINT state) const
{
    if (!(state & ODS_SELECTED) || !list->IsFullRowSelection()) return;

    rc.Deflate(0, LABEL_Y_MARGIN);
    pdc->FillSolidRect(rc, list->GetHighlightColor());
}

void CWdsListItem::DrawPercentage(CDC* pdc, const CRect rc, const double fraction, const COLORREF color) const
{
    const bool darkMode = DarkMode::IsDarkModeActive();
    const COLORREF dark = darkMode ? RGB(60, 60, 60) : RGB(118, 118, 118);
    const COLORREF light = darkMode ? RGB(50, 50, 50) : RGB(198, 198, 198);
    const COLORREF bg = darkMode ? RGB(40, 40, 40) : RGB(225, 225, 225);

    const auto drawSegment = [&](CRect segment, const COLORREF edge, const COLORREF fill)
    {
        if (segment.left >= segment.right) return;
        pdc->Draw3dRect(segment, light, edge);
        segment.Deflate(1, 1);
        if (segment.left < segment.right) pdc->FillSolidRect(segment, fill);
    };

    const int split = static_cast<int>(rc.left + rc.Width() * fraction);
    drawSegment(CRect(rc.left, rc.top, split, rc.bottom), dark, color);
    drawSegment(CRect(split, rc.top, rc.right, rc.bottom), light, bg);
}

/////////////////////////////////////////////////////////////////////////////
// CWdsListControl

CWdsListControl::CWdsListControl(std::vector<int>* columnOrder, std::vector<int>* columnWidths, std::vector<int>* columnVisibility)
    : m_columnOrder(columnOrder)
    , m_columnWidths(columnWidths)
    , m_columnVisibility(columnVisibility)
{
    assert(m_columnOrder != nullptr);
    assert(m_columnWidths != nullptr);
    assert(m_columnVisibility != nullptr);
    InitializeColors();
}

// This method MUST be called before the Control is shown.
void CWdsListControl::OnColumnsInserted(
    const std::initializer_list<int> requiredColumns,
    const std::initializer_list<int> defaultHiddenColumns)
{
    // Cache the column count
    m_columnCount = GetHeader().GetItemCount();
    m_defaultColumnWidths.assign_range(std::views::iota(0, m_columnCount)
        | std::views::transform([this](const int column) { return GetColumnWidth(column); }));

    m_requiredColumns.assign(requiredColumns);
    if (m_columnCount > 0)
    {
        const int first = ColumnToSubItem(0);
        if (!std::ranges::contains(m_requiredColumns, first))
        {
            m_requiredColumns.push_back(first);
        }
    }

    auto& visibility = *m_columnVisibility;
    const size_t previousSize = visibility.size();
    for (const int column : std::views::iota(0, m_columnCount))
    {
        const int subitem = ColumnToSubItem(column);
        if (subitem >= static_cast<int>(visibility.size()))
        {
            visibility.resize(subitem + 1, 1);
        }
        if (IsColumnRequired(subitem)) visibility[subitem] = 1;
        else if (subitem >= static_cast<int>(previousSize))
            visibility[subitem] = !std::ranges::contains(defaultHiddenColumns, subitem);
    }

    // The pacman shall not draw over our header control.
    ModifyStyle(0, WS_CLIPCHILDREN);
    ModifyStyle(0, LVS_OWNERDATA);
    LoadPersistentAttributes();
    for (const int column : std::views::iota(0, m_columnCount))
    {
        ApplyColumnVisibility(column);
    }

    if (!IsColumnVisible(m_sorting.subitem1))
    {
        const bool ascending = GetAscendingDefault(ColumnToSubItem(0));
        SetSorting(0, ascending, 0, ascending);
    }

    // Calculate row height now that window is created
    CalculateRowHeight();

    // Force the list control to register a new row height
    // This is necessary for controls embedded in a dialog resource.
    SetRowHeight(m_rowHeight);
}

void CWdsListControl::OnFontSizeChanged(const int oldPercent, const int newPercent)
{
    if (oldPercent == newPercent) return;

    for (int& width : m_defaultColumnWidths) width = MulDiv(width, newPercent, oldPercent);
    for (const int column : std::views::iota(0, m_columnCount))
    {
        const int width = GetColumnWidth(column);
        if (width <= 0) continue;

        const int scaledWidth = MulDiv(width, newPercent, oldPercent);
        SetColumnWidth(column, scaledWidth);
        if (std::cmp_less(column, m_columnWidths->size())) (*m_columnWidths)[column] = scaledWidth;
    }
}

void CWdsListControl::SysColorChanged()
{
    InitializeColors();
    CalculateRowHeight();
}

void CWdsListControl::CalculateRowHeight()
{
    // Create a device context to get font metrics
    if (!IsWindow(m_hWnd)) return;
    m_iconSize = ScaleForDpi(16);
    CClientDC dc(this);
    GdiObjectSelection sofont(&dc, GetFont());

    if (const auto metrics = dc.GetTextMetrics())
    {
        // Row height accommodates both the text and icon, plus padding.
        m_rowHeight = (std::max<int>(metrics->tmHeight, m_iconSize) + (LABEL_Y_MARGIN * 2) + 1) | 1;
    }
}

void CWdsListControl::ApplyListOptions()
{
    m_showGrid = COptions::ListGrid;
    m_showStripes = COptions::ListStripes;
    m_showFullRowSelect = COptions::ListFullRowSelection;
    if (IsWindow(m_hWnd)) Invalidate();
}

COLORREF CWdsListControl::GetHighlightColor() const
{
    if (HasFocus() || DarkMode::IsHighContrastActive())
    {
        return DarkMode::SystemColor(COLOR_HIGHLIGHT);
    }

    return DarkMode::IsDarkModeActive() ? RGB(90, 90, 90) : RGB(190, 190, 190);
}

COLORREF CWdsListControl::GetHighlightTextColor() const
{
    if (HasFocus() || DarkMode::IsHighContrastActive())
    {
        return DarkMode::SystemColor(COLOR_HIGHLIGHTTEXT);
    }

    return DarkMode::IsDarkModeActive() ? RGB(255, 255, 255) : RGB(0, 0, 0);
}

int CWdsListControl::GetGeneralLeftIndent() const
{
    return GENERAL_INDENT;
}

CWdsListItem* CWdsListControl::GetItem(const int i) const
{
    return i >= 0 && i < GetItemCount() ? m_items[i] : nullptr;
}

int CWdsListControl::FindListItem(const CWdsListItem* item) const
{
    const auto it = m_itemMap.find(item);
    return it == m_itemMap.end() ? -1 : it->second;
}

void CWdsListControl::InitializeColors()
{
    // Lighten alternating rows unless the background is already near white.
    constexpr double step = 0.07;
    constexpr double threshold = 1.04;
    m_windowColor = DarkMode::SystemColor(COLOR_WINDOW);
    const double brightness = CColorSpace::GetColorBrightness(m_windowColor);
    const double stripe = brightness + step > threshold ? brightness - step : std::min(brightness + step, 1.0);

    m_stripeColor = DarkMode::IsHighContrastActive() ? m_windowColor :
        DarkMode::IsDarkModeActive() ? DarkMode::SystemColor(COLOR_WINDOWFRAME) :
        CColorSpace::MakeBrightColor(m_windowColor, stripe);
}

LRESULT CWdsListControl::OnPaint(WPARAM, LPARAM)
{
    // Share column geometry and a row buffer across the native control's draw callbacks.
    PaintContext context;
    const ScopedValue painting(m_paintContext, &context);
    return CallDefaultHandler();
}

void CWdsListControl::DrawItem(const LPDRAWITEMSTRUCT pdis)
{
    auto* item = GetItem(static_cast<int>(pdis->itemID));
    if (item == nullptr) return;

    auto dc = CDC::Borrow(pdis->hDC);
    auto* pdc = &dc;
    const CRect rcItem(pdis->rcItem);
    if (rcItem.IsEmpty()) return;

    // Direct draw requests have their own context; nested painting cannot reuse an active row buffer.
    PaintContext direct;
    auto& paint = m_paintContext != nullptr ? *m_paintContext : direct;
    const ScopedValue drawing(m_paintContext, static_cast<PaintContext*>(nullptr));
    if (paint.columns.empty())
    {
        const auto header = GetHeader();
        paint.columns.reserve(m_columnCount);
        for (const int column : std::views::iota(0, m_columnCount))
        {
            LVCOLUMN info{ .mask = LVCF_SUBITEM | LVCF_FMT };
            CRect rect;
            if (GetColumn(column, &info) && IsColumnVisible(info.iSubItem) &&
                header.SendMessage(HDM_GETITEMRECT, column, &rect) != 0)
                paint.columns.push_back({ info.iSubItem, (info.fmt & LVCFMT_RIGHT) == 0, rect });
        }
    }
    if (!paint.dc) paint.dc.Attach(CreateCompatibleDC(pdis->hDC));
    if (paint.size != rcItem.Size())
    {
        if (!paint.bitmap.CreateCompatible(pdc, rcItem.Width(), rcItem.Height())) return;
        paint.size = rcItem.Size();
    }
    if (!paint.dc || !paint.bitmap) return;
    auto& dcMem = paint.dc;
    const ScopedDcState restore(&dcMem);
    GdiObjectSelection sobm(&dcMem, &paint.bitmap);

    const COLORREF backColor = GetItemBackgroundColor(static_cast<int>(pdis->itemID));
    dcMem.FillSolidRect(rcItem - rcItem.TopLeft(), backColor);

    // Set defaults for all text drawing
    ScopedBkColor bkColor(&dcMem, backColor);
    GdiObjectSelection sofont(&dcMem, GetFont());

    int focusLeft = 0;
    CPen pen;
    for (const auto& [subitem, leftAlign, rect] : paint.columns)
    {
        const CRect rcDraw(rect.left, 0, rect.right, rcItem.Height());

        if (!item->DrawSubItem(subitem, &dcMem, rcDraw, pdis->itemState, nullptr, &focusLeft))
        {
            item->DrawSelection(this, &dcMem, rcDraw, pdis->itemState);

            CRect rcText = rcDraw;
            rcText.Deflate(TEXT_X_MARGIN, 0);
            const std::wstring s = item->GetText(subitem);

            // Selection colors take precedence over file and permission colors.
            const bool highlight = (pdis->itemState & ODS_SELECTED) && IsFullRowSelection();
            COLORREF backColorSub = backColor;
            COLORREF textColor;
            if (highlight)
            {
                const bool selected = (GetItemState(pdis->itemID, LVIS_SELECTED) & LVIS_SELECTED) != 0;
                if (selected) backColorSub = GetHighlightColor();
                textColor = selected ? GetHighlightTextColor() : DarkMode::SystemColor(COLOR_WINDOWTEXT);
            }
            else textColor = item->GetItemTextColor();

            // Set the text color
            ScopedTextColor tc(&dcMem, textColor);
            ScopedBkColor backColorObj(&dcMem, backColorSub);

            // Draw the (sub)item text
            DrawTextCache::Get().DrawTextCached(&dcMem, s, rcText, leftAlign, false, !highlight);
        }

        if (m_showGrid)
        {
            constexpr COLORREF gridColor = RGB(212, 208, 200);
            constexpr COLORREF gridColorDark = RGB(99, 99, 99);
            if (!pen) pen = CPen(PS_SOLID, 1, DarkMode::IsDarkModeActive() ? gridColorDark : gridColor);
            GdiObjectSelection sopen(&dcMem, &pen);

            // Draw top line for first item
            if (pdis->itemID == 0)
            {
                dcMem.MoveTo(rcDraw.left, rcDraw.top);
                dcMem.LineTo(rcDraw.right, rcDraw.top);
            }

            dcMem.MoveTo(rcDraw.right - 1, rcDraw.top);
            dcMem.LineTo(rcDraw.right - 1, rcDraw.bottom);
            dcMem.MoveTo(rcDraw.left, rcDraw.bottom - 1);
            dcMem.LineTo(rcDraw.right, rcDraw.bottom - 1);
        }
    }

    if ((pdis->itemState & ODS_FOCUS) != 0 && HasFocus() && IsFullRowSelection())
    {
        CRect focusRect = rcItem - rcItem.TopLeft();
        focusRect.left = focusLeft - 1;
        DarkMode::DrawFocusRect(&dcMem, focusRect);
    }

    pdc->BitBlt(rcItem.left, rcItem.top,
        rcItem.Width(), rcItem.Height(), &dcMem, 0, 0, SRCCOPY);
}

CRect CWdsListControl::GetWholeSubitemRect(const int item, const int subitem) const
{
    CRect rc;
    if (subitem == 0)
    {
        // The label bounds omit the icon. Recover the whole first column from its header width.
        HDITEM hditem = { .mask = HDI_WIDTH };
        GetHeader().GetItem(0, &hditem);

        [[maybe_unused]] const bool gotItemRect = GetItemRect(item, rc, LVIR_LABEL);
        assert(gotItemRect);
        rc.left = rc.right - hditem.cxy;
    }
    else
    {
        [[maybe_unused]] const bool gotSubItemRect = GetSubItemRect(item, subitem, rc);
        assert(gotSubItemRect);
    }

    return rc;
}

HFONT CWdsListControl::GetFont() const
{
    if (m_cachedFont == nullptr) m_cachedFont = CWnd::GetFont();
    return m_cachedFont;
}

LRESULT CWdsListControl::OnSetFont(WPARAM /*wParam*/, LPARAM /*lParam*/)
{
    m_cachedFont = nullptr;
    const LRESULT result = CallDefaultHandler();
    m_cachedFont = nullptr;
    DrawTextCache::Get().ClearCache();
    CalculateRowHeight();
    SetRowHeight(m_rowHeight);
    Invalidate(false);
    return result;
}

void CWdsListControl::OnSettingChange(UINT /*uFlags*/, LPCTSTR /*lpszSection*/)
{
    m_cachedFont = nullptr;
    CallDefaultHandler();
    m_cachedFont = nullptr;
    DrawTextCache::Get().ClearCache();
    CalculateRowHeight();
    Invalidate(false);
}

int CWdsListControl::GetSubItemWidth(CWdsListItem* item, const int subitem, CDC* pDC)
{
    if (pDC == nullptr)
    {
        CClientDC dc(this);
        GdiObjectSelection sofont(&dc, GetFont());
        return GetSubItemWidth(item, subitem, &dc);
    }

    const CRect rc(0, 0, 3500, 20);

    int width;
    int dummy = rc.left;
    if (item->DrawSubItem(subitem, pDC, rc, 0, &width, &dummy)) return width;

    const auto text = item->GetText(subitem);
    return text.empty() ? 0 : TEXT_X_MARGIN + pDC->GetTextExtent(text).cx;
}

void CWdsListControl::LoadPersistentAttributes()
{
    // Fall back to the current control layout when the saved lists have a different column count.
    const auto columnCount = static_cast<size_t>(m_columnCount);
    if (m_columnOrder->size() != columnCount)
    {
        m_columnOrder->resize(columnCount);
        GetColumnOrder(*m_columnOrder);
    }

    if (m_columnWidths->size() != columnCount)
    {
        m_columnWidths->resize(columnCount, 0);
        for (const auto [i, width] : std::views::enumerate(*m_columnWidths))
        {
            width = GetColumnWidth(static_cast<int>(i));
        }
    }

    // Apply the resolved column order and widths.
    SetColumnOrder(*m_columnOrder);
    for (const auto [i, width] : std::views::enumerate(*m_columnWidths))
    {
        SetColumnWidth(static_cast<int>(i), std::min(width, width * 2));
    }
}

void CWdsListControl::SavePersistentAttributes() const
{
    if (!IsWindow(m_hWnd) || m_columnCount == 0) return;

    GetColumnOrder(*m_columnOrder);
    for (const auto [i, width] : std::views::enumerate(*m_columnWidths))
    {
        const int col = static_cast<int>(i);
        if (IsColumnVisible(ColumnToSubItem(col)))
        {
            width = GetColumnWidth(col);
        }
    }
}

int CWdsListControl::ColumnToSubItem(const int col) const
{
    LVCOLUMN column_info{ .mask = LVCF_SUBITEM };
    GetColumn(col, &column_info);
    return column_info.iSubItem;
}

int CWdsListControl::SubItemToColumn(const int subitem) const
{
    for (const int column : std::views::iota(0, m_columnCount))
    {
        if (ColumnToSubItem(column) == subitem) return column;
    }
    return -1;
}

bool CWdsListControl::IsColumnVisible(const int subitem) const
{
    return COptions::IsColumnVisible(*m_columnVisibility, subitem);
}

bool CWdsListControl::IsColumnRequired(const int subitem) const
{
    return std::ranges::contains(m_requiredColumns, subitem);
}

void CWdsListControl::ApplyColumnVisibility(const int column)
{
    const int subitem = ColumnToSubItem(column);
    const bool visible = IsColumnRequired(subitem) || IsColumnVisible(subitem);
    LVCOLUMN columnInfo{ .mask = LVCF_FMT };
    const bool hasColumnInfo = GetColumn(column, &columnInfo);
    if (hasColumnInfo)
    {
        columnInfo.fmt &= ~LVCFMT_FIXED_WIDTH;
        SetColumn(column, &columnInfo);
    }

    const int persistedWidth = column < static_cast<int>(m_columnWidths->size()) ? (*m_columnWidths)[column] : 0;
    const int width = visible ? (persistedWidth > 0 ? persistedWidth : m_defaultColumnWidths[column]) : 0;
    SetColumnWidth(column, width);

    if (!visible && hasColumnInfo)
    {
        columnInfo.fmt |= LVCFMT_FIXED_WIDTH;
        SetColumn(column, &columnInfo);
    }
}

void CWdsListControl::SetColumnVisible(const int subitem, const bool visible, const bool force)
{
    const int column = SubItemToColumn(subitem);
    if (column < 0 || (!visible && IsColumnRequired(subitem)) || (!force && visible == IsColumnVisible(subitem))) return;

    if (!visible && column < static_cast<int>(m_columnWidths->size()))
    {
        (*m_columnWidths)[column] = GetColumnWidth(column);
    }

    COptions::SetColumnVisible(*m_columnVisibility, subitem, visible);
    ApplyColumnVisibility(column);

    bool sortingChanged = false;
    if (!visible && m_sorting.column1 == column)
    {
        const bool ascending = GetAscendingDefault(ColumnToSubItem(0));
        SetSorting(0, ascending, 0, ascending);
        sortingChanged = true;
    }
    else if (!visible && m_sorting.column2 == column)
    {
        SetSorting(m_sorting.column1, m_sorting.ascending1);
        sortingChanged = true;
    }

    if (sortingChanged) SortItems();
    else Invalidate();
}

void CWdsListControl::SetSorting(const int sortColumn1, const bool ascending1, const int sortColumn2, const bool ascending2)
{
    m_sorting = {
        .column1 = sortColumn1,
        .column2 = sortColumn2,
        .subitem1 = ColumnToSubItem(sortColumn1),
        .subitem2 = ColumnToSubItem(sortColumn2),
        .ascending1 = ascending1,
        .ascending2 = ascending2
    };
}

void CWdsListControl::SetSorting(const int sortColumn, const bool ascending)
{
    m_sorting.column2 = m_sorting.column1;
    m_sorting.subitem2 = m_sorting.subitem1;
    m_sorting.ascending2 = m_sorting.ascending1;
    m_sorting.column1 = sortColumn;
    m_sorting.ascending1 = ascending;
    m_sorting.subitem1 = ColumnToSubItem(sortColumn);
}

void CWdsListControl::ReindexItems(const int first)
{
    const int count = GetItemCount();
    for (int i = first; i < count; ++i) m_itemMap[m_items[i]] = i;
}

void CWdsListControl::InsertListItem(const int i, std::span<CWdsListItem* const> items)
{
    if (items.empty()) return;

    assert(i >= 0 && i <= GetItemCount());

    SelectionPreserver preserve(this);

    m_items.insert_range(m_items.begin() + i, items);
    const int itemCount = GetItemCount();

    ReindexItems(i);

    SetItemCountEx(itemCount, ITEM_COUNT_FLAGS);
    RedrawItems(i, itemCount - 1);
}

void CWdsListControl::InsertSortedListItems(std::span<CWdsListItem* const> items)
{
    if (items.empty()) return;

    // Sort only the new rows and retain the original event order for autoscroll.
    SelectionPreserver preserve(this);
    const auto oldSize = m_items.size();
    m_items.append_range(items);
    std::ranges::stable_sort(std::span(m_items).subspan(oldSize), std::cref(m_sorting));
    // Ordered batches leave all existing row indices intact.
    if (oldSize && m_sorting(m_items[oldSize], m_items[oldSize - 1]))
    {
        std::inplace_merge(m_items.begin(), m_items.begin() + oldSize, m_items.end(), std::cref(m_sorting));
        ReindexItems();
    }
    else ReindexItems(static_cast<int>(oldSize));
    SetItemCountEx(GetItemCount(), ITEM_COUNT_FLAGS);
    Invalidate();
    UpdateSortIndicator();
}

// Restore selection by item identity after the sorted rows have their new indices.
void CWdsListControl::SortItems()
{
    SelectionPreserver preserve(this);

    std::ranges::stable_sort(m_items, std::cref(m_sorting));

    ReindexItems();

    Invalidate();
    UpdateSortIndicator();
}

void CWdsListControl::UpdateSortIndicator()
{
    auto header = GetHeader();
    constexpr int sortMask = HDF_SORTUP | HDF_SORTDOWN;
    const int direction = m_sorting.ascending1 ? HDF_SORTUP : HDF_SORTDOWN;
    HDITEM hditem{ .mask = HDI_FORMAT };
    if (m_indicatedColumn == m_sorting.column1 && header.GetItem(m_indicatedColumn, &hditem) &&
        (hditem.fmt & sortMask) == direction) return;

    // Remove the sort indicator from the previously sorted column if one exists.
    if (m_indicatedColumn != -1)
    {
        header.GetItem(m_indicatedColumn, &hditem);
        hditem.fmt &= ~sortMask;
        header.SetItem(m_indicatedColumn, &hditem);
    }

    // Preserve unrelated header formatting when setting the new arrow.
    header.GetItem(m_sorting.column1, &hditem);
    hditem.fmt = (hditem.fmt & ~sortMask) | direction;
    header.SetItem(m_sorting.column1, &hditem);
    m_indicatedColumn = m_sorting.column1;
}

void CWdsListControl::PostSelectionChanged()
{
    // Coalesce selection notifications until the UI handles the pending message.
    if (m_selectionChangePending) return;
    m_selectionChangePending = true;
    PostMessage(WM_SELECTION_CHANGED);
}

void CWdsListControl::DeselectAll()
{
    SetItemState(-1, 0, LVIS_SELECTED);
}

/////////////////////////////////////////////////////////////////////////////
// Message Map

void CWdsListControl::OnContextMenu(WindowRef /*pWnd*/, const CPoint point)
{
    if (point != CPoint(-1, -1))
    {
        const CRect headerRect = GetHeader().GetWindowRect();
        if (headerRect.Contains(point))
        {
            ShowColumnContextMenu(point);
            return;
        }
    }

    OnItemContextMenu(point);
}

void CWdsListControl::ShowColumnContextMenu(const CPoint point)
{
    CMenu menu = CMenu::CreatePopup();
    if (!menu) return;

    for (const int column : std::views::iota(0, m_columnCount))
    {
        std::array<wchar_t, 256> text{};
        LVCOLUMN item{
            .mask = LVCF_TEXT,
            .pszText = text.data(),
            .cchTextMax = static_cast<int>(text.size())
        };
        if (!GetColumn(column, &item)) continue;

        const int subitem = ColumnToSubItem(column);
        const bool required = IsColumnRequired(subitem);
        const UINT flags = MF_STRING |
            (required ? MF_GRAYED : MF_ENABLED) |
            (IsColumnVisible(subitem) ? MF_CHECKED : MF_UNCHECKED);
        menu.Append(flags, static_cast<UINT>(column + 1), text.data());
    }

    const UINT command = menu.ShowPopup(
        TPM_LEFTALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD,
        point, this);
    if (command > 0 && command <= static_cast<UINT>(m_columnCount))
    {
        const int subitem = ColumnToSubItem(command - 1);
        SetColumnVisible(subitem, !IsColumnVisible(subitem));
    }
}

void CWdsListControl::OnCustomDraw(NMHDR* pNMHDR, LRESULT* pResult) const
{
    // Check if this is a notification from the header control
    *pResult = CDRF_DODEFAULT;
    if (!DarkMode::IsDarkModeActive())
    {
        return;
    }

    // Handle custom text color for headers in dark mode
    const NMCUSTOMDRAW* pCustomDraw = reinterpret_cast<NMCUSTOMDRAW*>(pNMHDR);
    if (pCustomDraw->dwDrawStage == CDDS_PREPAINT)
    {
        *pResult = CDRF_NOTIFYITEMDRAW;
    }
    else if (pCustomDraw->dwDrawStage == CDDS_ITEMPREPAINT && pNMHDR->hwndFrom == GetHeader().Handle())
    {
        ::SetTextColor(pCustomDraw->hdc, DarkMode::SystemColor(COLOR_BTNTEXT));
    }
}

bool CWdsListControl::OnEraseBkgnd(CDC* pDC) const
{
    // Fetch coordinate of the last item
    CRect lastRect;
    if (const int itemCount = GetItemCount(); itemCount > 0)
    {
        GetItemRect(itemCount - 1, lastRect, LVIR_BOUNDS);
    }

    // Erase unused area to the right of all items
    const CRect rectClient = GetClientRect();
    if (lastRect.right < rectClient.right)
    {
        pDC->FillSolidRect(lastRect.right, 0, rectClient.right - lastRect.right,
            lastRect.bottom, DarkMode::SystemColor(COLOR_WINDOW));
    }

    // Erase unused area at the bottom of the last item
    if (lastRect.bottom < rectClient.bottom)
    {
        pDC->FillSolidRect(0, lastRect.bottom, rectClient.right,
            rectClient.bottom - lastRect.bottom, DarkMode::SystemColor(COLOR_WINDOW));
    }

    return true;
}

void CWdsListControl::OnHdnBeginTrack(NMHDR* pNMHDR, LRESULT* pResult)
{
    const int column = reinterpret_cast<LPNMHEADER>(pNMHDR)->iItem;
    *pResult = column >= 0 && column < m_columnCount && !IsColumnVisible(ColumnToSubItem(column));
}

void CWdsListControl::OnHdnDividerdblclick(NMHDR* pNMHDR, LRESULT* pResult)
{
    OnHdnBeginTrack(pNMHDR, pResult);
    if (*pResult) return;

    const int column = reinterpret_cast<LPNMHEADER>(pNMHDR)->iItem;
    const int subitem = ColumnToSubItem(column);

    // Give the final column a neighbor so header autosizing measures text instead of filling the viewport.
    const ScopedRedrawPause lock(this);
    const int temporaryColumn = InsertColumn(m_columnCount + 1, L"");
    SetColumnWidth(column, LVSCW_AUTOSIZE_USEHEADER);
    int width = GetColumnWidth(column);
    DeleteColumn(temporaryColumn);

    CClientDC dc(this);
    GdiObjectSelection sofont(&dc, GetFont());

    // Keep the header width as the minimum when measuring owner-drawn rows.
    for (const auto item : m_items) width = std::max(width, GetSubItemWidth(item, subitem, &dc));

    constexpr int padding = 3;
    SetColumnWidth(column, width + padding);
    *pResult = false;
}

void CWdsListControl::OnHdnItemchanging(NMHDR* pNMHDR, LRESULT* pResult)
{
    const auto* header = reinterpret_cast<LPNMHEADER>(pNMHDR);
    if (header->pitem != nullptr && (header->pitem->mask & HDI_WIDTH) != 0 && header->pitem->cxy != 0)
    {
        OnHdnBeginTrack(pNMHDR, pResult);
        if (*pResult) return;
    }

    CallDefaultHandler();
    Invalidate();

    *pResult = false;
}

void CWdsListControl::OnLvnGetDispInfo(NMHDR* pNMHDR, LRESULT* pResult) const
{
    auto& request = reinterpret_cast<NMLVDISPINFO*>(pNMHDR)->item;
    *pResult = false;

    auto* item = GetItem(request.iItem);
    if (item == nullptr) return;

    if (request.mask & LVIF_PARAM) request.lParam = reinterpret_cast<LPARAM>(item);
    if ((request.mask & LVIF_TEXT) != 0 && request.cchTextMax > 0)
    {
        // The list supplies a column index. Rows format text by subitem ID.
        const int subitem = ColumnToSubItem(request.iSubItem);
        wcsncpy_s(request.pszText, request.cchTextMax, item->GetText(subitem).c_str(), _TRUNCATE);
    }
}

bool CWdsListControl::PreprocessMessage(MSG* message)
{
    // Translate text before tree expansion or zoom shortcuts consume the key.
    if (message->message != WM_KEYDOWN || message->hwnd != Handle() || m_typeAheadQuery.empty() ||
        GetTickCount64() >= m_typeAheadUntil || IsKeyDown(VK_CONTROL) || IsKeyDown(VK_MENU)) return false;

    const auto key = message->wParam;
    return (key == VK_SPACE || key == VK_OEM_MINUS || key == VK_OEM_PLUS ||
        key == VK_SUBTRACT || key == VK_ADD || key == VK_DECIMAL) && TranslateMessage(message);
}

void CWdsListControl::OnChar(const UINT nChar, UINT /*nRepCnt*/, UINT /*nFlags*/)
{
    const int count = GetItemCount();
    if (!count || IsKeyDown(VK_CONTROL) || IsKeyDown(VK_MENU)) return;

    // Edit the prefix one Unicode character at a time.
    auto& query = m_typeAheadQuery;
    const auto now = GetTickCount64();
    if (now >= m_typeAheadUntil) query.clear();
    if (nChar == VK_BACK)
    {
        if (query.empty()) return;
        const bool pair = query.size() >= 2 && IS_SURROGATE_PAIR(query[query.size() - 2], query.back());
        query.resize(query.size() - (pair ? 2 : 1));
    }
    else
    {
        if (nChar < L' ' || (nChar == VK_SPACE && query.empty())) return;
        query.push_back(static_cast<wchar_t>(nChar));
    }
    m_typeAheadUntil = now + 1000;
    if (query.empty() || IS_HIGH_SURROGATE(nChar)) return;

    // A repeated prefix equals itself shifted by one character.
    const int length = static_cast<int>(query.size());
    const int first = IS_HIGH_SURROGATE(query.front()) ? 2 : 1;
    const int rest = length - first;
    const bool repeated = rest > 0 &&
        CompareStringOrdinal(query.data(), rest, query.data() + first, rest, TRUE) == CSTR_EQUAL;

    // Prefer a full match, remembering the next cycling candidate in the same pass.
    const int focused = GetNextItem(-1, LVNI_FOCUSED);
    int match = -1, fallback = -1;
    for (int row = std::max(focused, 0), left = count; left > 0; --left, ++row)
    {
        if (row == count) row = 0;
        const auto text = m_items[row]->GetText(0);
        const auto matches = [&](const int size)
        {
            return std::ssize(text) >= size &&
                CompareStringOrdinal(text.data(), size, query.data(), size, TRUE) == CSTR_EQUAL;
        };
        if (repeated && (fallback < 0 || fallback == focused))
        {
            if (!matches(first)) continue;
            fallback = row;
        }
        if (matches(length))
        {
            match = row;
            break;
        }
    }
    if (match < 0)
    {
        if (fallback < 0) return;
        match = fallback;
        query.resize(first);
    }

    // Focus can remain on a deselected row after a Ctrl-click.
    constexpr UINT selection = LVIS_SELECTED | LVIS_FOCUSED;
    if (GetSelectedCount() != 1 || GetItemState(match, selection) != selection)
    {
        DeselectAll();
        SetItemState(match, selection, selection);
    }
    SetSelectionMark(match);
    EnsureVisible(match, false);
}

void CWdsListControl::OnHdnItemClick(NMHDR* pNMHDR, LRESULT* pResult)
{
    const auto* phdr = reinterpret_cast<LPNMHEADER>(pNMHDR);
    *pResult = false;

    if (const int col = phdr->iItem; col == m_sorting.column1)
    {
        m_sorting.ascending1 = !m_sorting.ascending1;
    }
    else
    {
        SetSorting(col, GetAscendingDefault(ColumnToSubItem(col)));
    }

    SortItems();
}

void CWdsListControl::OnDestroy()
{
    for (const auto* item : m_items) GetIconHandler()->ForgetAsyncShellInfoLookup(item);
    SavePersistentAttributes();
    CListCtrl::OnDestroy();
}

LRESULT CWdsListControl::OnSelectionChanged(WPARAM, LPARAM)
{
    m_selectionChangePending = false;
    CWinDirStatModel::Get()->NotifyPanes(MODEL_CHANGE_SELECTION_REFRESH);

    return 0;
}

void CWdsListControl::RemoveListItem(const int i, const int c)
{
    if (c <= 0) return;

    assert(i >= 0 && i < GetItemCount());
    assert(i + c <= GetItemCount());

    // Keep owned rows alive until the selection guard finishes remapping the remaining rows.
    std::vector<std::unique_ptr<CWdsListItem>> removedItems;
    if (m_ownsItems) removedItems.reserve(c);

    SelectionPreserver preserve(this);

    for (CWdsListItem* item : std::span(m_items).subspan(i, c))
    {
        GetIconHandler()->ForgetAsyncShellInfoLookup(item);
        m_itemMap.erase(item);
        if (m_ownsItems) removedItems.emplace_back(item);
    }

    m_items.erase(m_items.begin() + i, m_items.begin() + i + c);

    const int itemCount = GetItemCount();
    ReindexItems(i);

    SetItemCountEx(itemCount, ITEM_COUNT_FLAGS);
    if (i < itemCount) RedrawItems(i, itemCount - 1);
    else Invalidate();
}

void CWdsListControl::RemoveListItems(const std::function<bool(CWdsListItem*)>& shouldRemove)
{
    std::vector<std::unique_ptr<CWdsListItem>> removedItems;
    SelectionPreserver preserve(this);

    // Compact rows once, keeping removed objects alive until selection has been restored.
    const auto removed = std::erase_if(m_items, [&](CWdsListItem* item)
    {
        if (!shouldRemove(item)) return false;
        GetIconHandler()->ForgetAsyncShellInfoLookup(item);
        m_itemMap.erase(item);
        if (m_ownsItems) removedItems.emplace_back(item);
        return true;
    });
    if (removed) ReindexItems();
    SetItemCountEx(GetItemCount(), ITEM_COUNT_FLAGS);
    Invalidate();
}

bool CWdsListControl::DeleteItem(const int i)
{
    RemoveListItem(i);
    return true;
}

bool CWdsListControl::DeleteAllItems()
{
    for (const auto* item : m_items) GetIconHandler()->ForgetAsyncShellInfoLookup(item);
    if (m_ownsItems) for (const auto* item : m_items) delete item;
    m_items.clear();
    m_itemMap.clear();
    SetItemCountEx(0, ITEM_COUNT_FLAGS);
    return true;
}
