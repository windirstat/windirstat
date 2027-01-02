// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"

// -----------------------------------------------------------------------------
// Owner-drawn list box
// -----------------------------------------------------------------------------
void CListBox::DrawItem(const LPDRAWITEMSTRUCT pdis)
{
    // The list box expects its device context back unchanged
    const ScopedDcState saved(pdis->hDC);
    auto dc = CDC::Borrow(pdis->hDC);
    const bool selected = (pdis->itemState & ODS_SELECTED) != 0;
    const bool disabled = (pdis->itemState & ODS_DISABLED) != 0;
    dc.FillSolidRect(pdis->rcItem, DarkMode::Color(selected && !disabled ?
        DarkMode::ColorRole::Selection : DarkMode::ColorRole::Window));

    if (pdis->itemID != static_cast<UINT>(-1))
    {
        const int length = static_cast<int>(SendNativeMessage(LB_GETTEXTLEN, pdis->itemID));
        if (length > 0)
        {
            std::wstring text(static_cast<size_t>(length) + 1, L'\0');
            const auto copied = SendNativeMessage(LB_GETTEXT, pdis->itemID, text.data());
            if (copied == LB_ERR) return;
            text.resize(static_cast<size_t>(copied));

            dc.SetBkMode(TRANSPARENT);
            dc.SetTextColor(DarkMode::Color(disabled ? DarkMode::ColorRole::DisabledText :
                selected ? DarkMode::ColorRole::SelectionText : DarkMode::ColorRole::WindowText));
            CRect rc(pdis->rcItem);
            rc.left += 2;
            rc.right -= 2;
            dc.DrawText(text, &rc, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        }
    }

    if ((pdis->itemState & ODS_FOCUS) != 0 && (pdis->itemState & ODS_NOFOCUSRECT) == 0)
    {
        dc.DrawFocusRect(pdis->rcItem);
    }
}

// -----------------------------------------------------------------------------
// List selection
// -----------------------------------------------------------------------------
std::span<const RouteEntry> CListCtrl::Routes()
{
    static constexpr RouteEntry routes[] =
    {
        Route::Window<&OnLButtonDown>(WM_LBUTTONDOWN),
        Route::Window<&OnMouseMove>(WM_MOUSEMOVE),
        Route::Window<&OnLButtonUp>(WM_LBUTTONUP),
        Route::Window<&OnRButtonDown>(WM_RBUTTONDOWN),
        Route::Window<&OnCaptureChanged>(WM_CAPTURECHANGED),
        Route::Window<&OnTimer>(WM_TIMER),
        Route::Window<&OnDestroy>(WM_DESTROY),
    };
    return routes;
}

CListCtrl::DragMetrics CListCtrl::GetDragMetrics() const
{
    int top = 0;
    if (const auto header = GetHeader(); header.Handle() != nullptr && header.IsWindowVisible())
    {
        if (const CRect hr = header.GetWindowRect(); hr.Height() > 0) top = hr.Height();
    }
    const int bottom = std::max<int>(top + 1, GetClientRect().bottom);
    RECT r{};
    const int rowHeight = GetItemRect(0, r, LVIR_BOUNDS) && r.bottom > r.top ? (r.bottom - r.top) : 20;
    return { top, bottom, rowHeight };
}

int CListCtrl::DragAutoScrollDelta(const int y, const int top, const int bottom, const int rowHeight)
{
    const int step = std::max(rowHeight, 1);
    if (y < top) return -std::clamp((top - y) / step + 1, 1, 5);
    if (y >= bottom) return std::clamp((y - bottom) / step + 1, 1, 5);
    return 0;
}

void CListCtrl::SyncDragScrollTimer(const int delta)
{
    if (Handle() == nullptr) return;
    if (delta != 0 && !m_dragScrollTimer)
    {
        ::SetTimer(Handle(), DragScrollTimerId, 50, nullptr);
        m_dragScrollTimer = true;
    }
    else if (delta == 0 && m_dragScrollTimer)
    {
        ::KillTimer(Handle(), DragScrollTimerId);
        m_dragScrollTimer = false;
    }
}

bool CListCtrl::BeginDragSelect(const int row, const UINT nFlags)
{
    if ((GetStyle() & LVS_SINGLESEL) != 0 || row < 0 || row >= GetItemCount()) return false;

    EndDragSelect();
    SetFocus();

    const int prevFocus = GetNextItem(-1, LVNI_FOCUSED);
    const bool ctrl = (nFlags & MK_CONTROL) != 0;
    const bool shift = (nFlags & MK_SHIFT) != 0;
    if (shift)
    {
        int anchor = GetSelectionMark();
        if (anchor < 0 || anchor >= GetItemCount()) anchor = row;
        if (!ctrl) SetItemState(-1, 0, LVIS_SELECTED);
        const auto [first, last] = std::minmax({ anchor, row });
        for (int r = first; r <= last; ++r)
        {
            if (ctrl) m_dragSavedState.try_emplace(r, (GetItemState(r, LVIS_SELECTED) & LVIS_SELECTED) != 0);
            SetItemState(r, LVIS_SELECTED, LVIS_SELECTED);
        }
        SetItemState(row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        m_dragAnchor = anchor;
        m_dragCurrent = row;
        m_dragAdditive = ctrl;
        m_dragInvert = false;
    }
    else if (ctrl)
    {
        const bool wasSelected = (GetItemState(row, LVIS_SELECTED) & LVIS_SELECTED) != 0;
        const bool target = !wasSelected;
        m_dragSavedState[row] = wasSelected;
        SetItemState(row, target ? (LVIS_SELECTED | LVIS_FOCUSED) : LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        SetSelectionMark(row);
        m_dragAnchor = row;
        m_dragCurrent = row;
        m_dragAdditive = true;
        m_dragInvert = true;
    }
    else
    {
        SetItemState(-1, 0, LVIS_SELECTED);
        SetItemState(row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        SetSelectionMark(row);
        m_dragAnchor = row;
        m_dragCurrent = row;
        m_dragAdditive = false;
        m_dragInvert = false;
    }

    // Owner-drawn ListView does not always repaint the previous focused row when LVIS_FOCUSED moves.
    if (prevFocus >= 0 && prevFocus != row) RedrawItems(prevFocus, prevFocus);

    // Synthetic clicks (e.g. EmulateInteractiveSelection) arrive without physical LMB down.
    if (::GetKeyState(VK_LBUTTON) < 0)
    {
        SetCapture();
    }
    else
    {
        m_dragAnchor = -1;
        m_dragCurrent = -1;
        m_dragSavedState.clear();
    }
    return true;
}

void CListCtrl::ExcludeFromSelection(const int row)
{
    if (IsDragSelecting()) m_dragExcludedRows.push_back(row);
    SetItemState(row, 0, LVIS_SELECTED);
}

void CListCtrl::UpdateDragSelect(const CPoint point)
{
    if (m_dragAnchor < 0) return;
    const int count = GetItemCount();
    if (count <= 0 || m_dragAnchor >= count)
    {
        EndDragSelect();
        return;
    }

    const CRect client = GetClientRect();
    const auto [top, bottom, rowHeight] = GetDragMetrics();
    const CPoint hitPt(client.left + 1, std::clamp<int>(point.y, top, bottom - 1));
    int row = HitTest(hitPt);
    if (row < 0) row = point.y < top ? std::clamp(GetTopIndex(), 0, count - 1) : count - 1;

    if (row >= 0 && row != m_dragCurrent)
    {
        const auto [oldFirst, oldLast] = std::minmax({ m_dragAnchor, m_dragCurrent });
        const auto [newFirst, newLast] = std::minmax({ m_dragAnchor, row });
        m_dragCurrent = row;

        // Restore hidden selected descendants before a span shrinks or Ctrl toggles a previously selected row.
        if (m_dragAdditive || newFirst > oldFirst || newLast < oldLast)
        {
            for (const int r : m_dragExcludedRows) SetItemState(r, LVIS_SELECTED, LVIS_SELECTED);
            m_dragExcludedRows.clear();
        }

        auto applySpan = [&](const int first, const int last, const bool entered)
        {
            const int clampedLast = std::min(last, count - 1);
            for (int r = first; r <= clampedLast; ++r)
            {
                if (entered)
                {
                    const bool saved = m_dragAdditive ?
                        m_dragSavedState.try_emplace(r, (GetItemState(r, LVIS_SELECTED) & LVIS_SELECTED) != 0).first->second :
                        false;
                    SetItemState(r, (!m_dragInvert || !saved) ? LVIS_SELECTED : 0, LVIS_SELECTED);
                }
                else
                {
                    const auto it = m_dragAdditive ? m_dragSavedState.find(r) : m_dragSavedState.end();
                    const bool restore = it != m_dragSavedState.end() && it->second;
                    SetItemState(r, restore ? LVIS_SELECTED : 0, LVIS_SELECTED);
                }
            }
        };

        if (oldFirst < newFirst) applySpan(oldFirst, std::min(oldLast, newFirst - 1), false);
        if (oldLast > newLast) applySpan(std::max(oldFirst, newLast + 1), oldLast, false);
        if (newFirst < oldFirst) applySpan(newFirst, std::min(newLast, oldFirst - 1), true);
        if (newLast > oldLast) applySpan(std::max(newFirst, oldLast + 1), newLast, true);
        const int prevFocus = GetNextItem(-1, LVNI_FOCUSED);
        SetItemState(row, LVIS_FOCUSED, LVIS_FOCUSED);
        if (prevFocus >= 0 && prevFocus != row) RedrawItems(prevFocus, prevFocus);
    }

    SyncDragScrollTimer(DragAutoScrollDelta(point.y, top, bottom, rowHeight));
}

void CListCtrl::EndDragSelect()
{
    if (!IsDragSelecting()) return;

    if (m_dragScrollTimer)
    {
        if (Handle() != nullptr) ::KillTimer(Handle(), DragScrollTimerId);
        m_dragScrollTimer = false;
    }
    m_dragAnchor = -1;
    m_dragCurrent = -1;
    m_dragSavedState.clear();
    m_dragExcludedRows.clear();
    if (Handle() != nullptr && ::GetCapture() == Handle()) ::ReleaseCapture();
}

void CListCtrl::OnLButtonDown(const UINT nFlags, const CPoint point)
{
    if (const int row = HitTest(point); row >= 0 && BeginDragSelect(row, nFlags)) return;
    CallDefaultHandler();
}

void CListCtrl::OnMouseMove(const UINT nFlags, const CPoint point)
{
    if (IsDragSelecting())
    {
        if ((nFlags & MK_LBUTTON) == 0) EndDragSelect();
        else UpdateDragSelect(point);
        return;
    }
    CallDefaultHandler();
}

void CListCtrl::OnLButtonUp(UINT, const CPoint point)
{
    if (IsDragSelecting())
    {
        // Mouse movement may be coalesced before the button release reaches the list.
        UpdateDragSelect(point);
        EndDragSelect();
        return;
    }
    CallDefaultHandler();
}

void CListCtrl::OnRButtonDown(UINT, CPoint)
{
    if (IsDragSelecting()) EndDragSelect();
    CallDefaultHandler();
}

void CListCtrl::OnCaptureChanged(WindowRef)
{
    if (IsDragSelecting()) EndDragSelect();
    CallDefaultHandler();
}

void CListCtrl::OnTimer(const UINT_PTR nIDEvent)
{
    if (nIDEvent == DragScrollTimerId)
    {
        if (!IsDragSelecting() || ::GetKeyState(VK_LBUTTON) >= 0)
        {
            EndDragSelect();
            return;
        }
        const auto pt = GetClientCursorPos();
        if (!pt)
        {
            EndDragSelect();
            return;
        }
        const auto [top, bottom, rowHeight] = GetDragMetrics();
        if (const int delta = DragAutoScrollDelta(pt->y, top, bottom, rowHeight); delta != 0)
        {
            Scroll(CSize(0, delta * rowHeight));
            UpdateDragSelect(*pt);
        }
        else
        {
            SyncDragScrollTimer(0);
        }
        return;
    }
    CallDefaultHandler();
}

void CListCtrl::OnDestroy()
{
    EndDragSelect();
    CallDefaultHandler();
}

// -----------------------------------------------------------------------------
// Class-owned theme drawing
// -----------------------------------------------------------------------------
MessageResult CDarkHeaderListCtrl::OnNotify(const WPARAM wParam, const LPARAM lParam)
{
    // Native headers need the dialog's text color in dark mode.
    const auto header = reinterpret_cast<NMHDR*>(lParam);
    if (!header || header->code != NM_CUSTOMDRAW || header->hwndFrom != GetHeader().Handle() ||
        !DarkMode::IsDarkModeActive()) return CListCtrl::OnNotify(wParam, lParam);
    const auto draw = reinterpret_cast<NMCUSTOMDRAW*>(header);
    if (draw->dwDrawStage == CDDS_ITEMPREPAINT) ::SetTextColor(draw->hdc, DarkMode::SystemColor(COLOR_BTNTEXT));
    return draw->dwDrawStage == CDDS_PREPAINT ? CDRF_NOTIFYITEMDRAW : CDRF_DODEFAULT;
}

void CSplitterWnd::DrawBackground(CDC& dc, const CRect& rect) const
{
    const COLORREF paneFace = DarkMode::SystemColor(DarkMode::IsDarkModeActive() ? COLOR_MENUBAR : COLOR_BTNFACE);
    COLORREF paneEdge = paneFace;
    if (!DarkMode::IsDarkModeActive())
    {
        paneEdge = GetSysColor(COLOR_3DSHADOW);
        const SmartPointer toolbarTheme(CloseThemeData, OpenThemeData(m_hWnd, VSCLASS_TOOLBAR));
        COLORREF themeEdge{};
        if (toolbarTheme.IsValid() &&
            SUCCEEDED(GetThemeColor(toolbarTheme, TP_BUTTON, 0, TMT_EDGESHADOWCOLOR, &themeEdge)))
            paneEdge = themeEdge;
    }

    dc.FillSolidRect(rect, DarkMode::SystemColor(DarkMode::IsDarkModeActive() ? COLOR_WINDOWFRAME : COLOR_BTNFACE));
    for (const int index : { 0, 1 })
    {
        const CWnd* pane = GetPane(index);
        if (pane == nullptr || !IsWindow(pane->m_hWnd) || pane->IsSplitterWindow())
            continue;

        CRect paneRect = GetChildWindowRect(pane->Handle());
        paneRect.Inflate(1, 1);
        dc.Draw3dRect(paneRect, paneEdge, paneEdge);
    }
}

void CSplitterWnd::OnPaint()
{
    CPaintDC dc(this);
    const CRect rect = GetClientRect();
    DrawBackground(dc, rect);
}

bool CToolTipCtrl::Create(CWnd* pParentWnd)
{
    if (!CreateEx(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CRect(), pParentWnd, 0)) return false;
    if (DarkMode::IsDarkModeActive()) DarkMode::AdjustControls(Handle());
    return true;
}

HBRUSH CToolBar::OnCtlColor(CDC* dc, WindowRef, const UINT type)
{
    const HBRUSH brush = DarkMode::OnCtlColor(dc, type);
    return brush != nullptr ? brush : reinterpret_cast<HBRUSH>(CallDefaultHandler());
}

void CToolBar::OnCustomDraw(NMHDR* pNMHDR, LRESULT* pResult) const
{
    switch (auto* customDraw = reinterpret_cast<LPNMTBCUSTOMDRAW>(pNMHDR); customDraw->nmcd.dwDrawStage)
    {
    case CDDS_PREPAINT:
    {
        const CRect rect = GetClientRect();
        auto dc = CDC::Borrow(customDraw->nmcd.hdc);
        const COLORREF background = DarkMode::IsDarkModeActive() ?
            DarkMode::SystemColor(COLOR_MENUBAR) : GetSysColor(COLOR_WINDOW);
        dc.FillSolidRect(rect, background);
        *pResult = CDRF_NOTIFYITEMDRAW;
        break;
    }
    case CDDS_ITEMPREPAINT:
        customDraw->clrText = DarkMode::SystemColor(COLOR_BTNTEXT);
        *pResult = TBCDRF_USECDCOLORS | CDRF_DODEFAULT;
        break;
    default:
        *pResult = CDRF_DODEFAULT;
        break;
    }
}

void CStatusBar::DrawPaneBorder(CDC& dc, const CRect& rect)
{
    const COLORREF border = DarkMode::IsDarkModeActive()
        ? DarkMode::SystemColor(COLOR_WINDOWFRAME) : GetSysColor(COLOR_3DSHADOW);
    if (DarkMode::IsDarkModeActive()) dc.FillSolidRect(rect.left, rect.top, rect.Width(), 1, border);
    dc.FillSolidRect(rect.right - 1, rect.top, 1, rect.Height(), border);
}

void CStatusBar::OnPaint()
{
    CPaintDC paintDC(this);
    CBufferedDC dc(paintDC, this);
    const CRect rcClient = GetClientRect();
    const COLORREF barFace = DarkMode::SystemColor(
        DarkMode::IsDarkModeActive() ? COLOR_MENUBAR : COLOR_BTNFACE);
    dc.FillSolidRect(rcClient, barFace);
    GdiObjectSelection selectFont(&dc, GetAppFont(m_hWnd));
    dc.SetBkMode(TRANSPARENT);

    const auto rects = LayoutPanes();
    for (const auto [pane, rectLayout] : std::views::zip(m_panes, rects))
    {
        CRect rect = rectLayout;
        const COLORREF background = DarkMode::IsDarkModeActive() ?
            DarkMode::Color(DarkMode::ColorRole::Window) : barFace;
        dc.FillSolidRect(rect, background);
        DrawPaneBorder(dc, rect);
        CRect textRect = rect;
        textRect.Deflate(4, 0, 4, 0);
        dc.SetTextColor(DarkMode::SystemColor(COLOR_BTNTEXT));
        dc.DrawText(pane.text.c_str(), static_cast<int>(pane.text.size()), &textRect,
            DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
}

bool CTabControl::Create(const RECT& rect, CWnd* parent, const UINT id, const Style style)
{
    m_style = style;
    DWORD flags = WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | TCS_SINGLELINE | TCS_RAGGEDRIGHT;
    if (style == Style::Strip) flags |= WS_TABSTOP;
    if (style == Style::Bottom) flags |= TCS_BOTTOM;
    if (!CreateEx(0, WC_TABCONTROLW, nullptr, flags, rect, parent, id)) return false;
    UpdateNativePadding();
    return true;
}

int CTabControl::AddTab(CWnd* window, const std::wstring_view label, const bool visible)
{
    const int index = GetTabCount();
    m_tabs.push_back({ window, Localization::TabLabel(label) });
    if (visible) SetTabVisible(index, true);
    return index;
}

bool CTabControl::PreprocessMessage(MSG* pMsg)
{
    if (pMsg != nullptr && pMsg->hwnd == m_hWnd &&
        (pMsg->message == WM_KEYDOWN || pMsg->message == WM_SYSKEYDOWN ||
            pMsg->message == WM_CHAR || pMsg->message == WM_SYSCHAR) &&
        !IsPlainTabTraversal(*pMsg))
    {
        if (ForwardKeyboardMessageToActiveTab(*pMsg)) return true;
    }

    return CWnd::PreprocessMessage(pMsg);
}

void CTabControl::SetTabVisible(const int index, const bool show)
{
    if (index < 0 || index >= GetTabCount()) return;

    // Keep native items in pane order as optional tabs appear and disappear.
    const auto pos = std::ranges::lower_bound(m_visibleToLogical, index);
    const bool visible = pos != m_visibleToLogical.end() && *pos == index;
    if (visible == show) return;
    const int native = static_cast<int>(pos - m_visibleToLogical.begin());
    if (show)
    {
        m_visibleToLogical.insert(pos, index);
        InsertNativeTab(native, index);
    }
    else
    {
        SendNativeMessage(TCM_DELETEITEM, static_cast<WPARAM>(native));
        m_visibleToLogical.erase(pos);
    }

    if (m_activeTab < 0) ActivateTab(index, false);
    else if (m_activeTab == index) ActivateTab(m_visibleToLogical.empty() ? -1 : m_visibleToLogical.front(), true);
    else
    {
        SyncNativeSelection();
        Invalidate(false);
    }
}

LRESULT CTabControl::OnNcHitTest(const CPoint point)
{
    const CPoint clientPt = ToClient(point);
    if (TabStripRect(GetClientRect()).Contains(clientPt))
        return HTCLIENT;
    return CallDefaultHandler();
}

void CTabControl::OnSize(UINT, int, int)
{
    CallDefaultHandler();
    LayoutActivePane();
    Invalidate(false);
}

void CTabControl::OnFontSizeChanged(int, int)
{
    // The native control uses the current padding when inserting items.
    UpdateNativePadding();
    SendNativeMessage(TCM_DELETEALLITEMS);
    for (const auto [native, logical] : std::views::enumerate(m_visibleToLogical))
        InsertNativeTab(static_cast<int>(native), logical);
    SyncNativeSelection();
    LayoutActivePane();
    Invalidate(false);
}

void CTabControl::OnLButtonDown(UINT, const CPoint point)
{
    UpdatePaintedTabRects(TabStripRect(GetClientRect()));

    // Hit test in reverse paint order, with the active tab on top.
    m_handledPaintedTabMouseDown = m_activeTab >= 0 && m_tabs[m_activeTab].paintedRect.Contains(point);
    if (!m_handledPaintedTabMouseDown)
    {
        for (const int index : std::views::reverse(m_visibleToLogical))
        {
            if (!m_tabs[index].paintedRect.Contains(point)) continue;
            m_handledPaintedTabMouseDown = true;
            ActivateTab(index, true);
            break;
        }
    }
    if (!m_handledPaintedTabMouseDown) CallDefaultHandler();
    if (m_style == Style::Strip) SetFocus();
    else RedirectFocusAwayFromTabControl();
}

void CTabControl::OnLButtonUp(UINT, CPoint)
{
    if (!m_handledPaintedTabMouseDown)
        CallDefaultHandler();
    m_handledPaintedTabMouseDown = false;
    RedirectFocusAwayFromTabControl();
}

void CTabControl::OnSetFocus(WindowRef)
{
    if (m_style == Style::Strip) CallDefaultHandler();
    else RedirectFocusAwayFromTabControl();
    Invalidate(false);
}

void CTabControl::OnKillFocus(WindowRef)
{
    if (m_style == Style::Strip) CallDefaultHandler();
    Invalidate(false);
}

void CTabControl::OnKeyDown(UINT, UINT, UINT)
{
    const MSG& msg = CurrentMessage();
    if (!IsPlainTabTraversal(msg) && ForwardKeyboardMessageToActiveTab(msg)) return;
    CallDefaultHandler();
}

void CTabControl::OnTabSelectionChanged(NMHDR*, LRESULT* pResult)
{
    const int native = static_cast<int>(SendNativeMessage(TCM_GETCURSEL));
    if (native >= 0 && std::cmp_less(native, m_visibleToLogical.size()))
    {
        ActivateTab(m_visibleToLogical[static_cast<size_t>(native)], true);
    }
    if (pResult) *pResult = 0;
}

void CTabControl::OnPaint()
{
    CPaintDC paintDC(this);
    CBufferedDC dc(paintDC, this);

    const CRect rcClient = GetClientRect();
    const COLORREF tabBorder = GetSysColor(COLOR_3DSHADOW);
    const COLORREF tabPane = DarkMode::IsDarkModeActive()
        ? DarkMode::SystemColor(COLOR_WINDOW) : GetSysColor(COLOR_3DHILIGHT);
    const COLORREF tabStrip = DarkMode::IsDarkModeActive()
        ? DarkMode::SystemColor(COLOR_WINDOW) : GetSysColor(COLOR_3DFACE);
    const COLORREF buttonFace = DarkMode::SystemColor(COLOR_BTNFACE);

    const bool bottomTabs = m_style == Style::Bottom;
    const bool labelOnlyTabs = m_style == Style::Strip;
    const bool dark = IsDarkColor(tabStrip) || IsDarkColor(tabPane);
    const COLORREF controlBackground = labelOnlyTabs ? buttonFace : tabPane;
    dc.FillSolidRect(rcClient, controlBackground);

    const CRect rcStrip = TabStripRect(rcClient);
    const COLORREF stripBg = dark ? tabStrip
                                  : (labelOnlyTabs ? buttonFace : tabStrip);
    const COLORREF stripBorder = dark ? RGB(95, 95, 95) : tabBorder;
    const COLORREF activeTabBg = dark ? RGB(190, 190, 190)
                                      : (labelOnlyTabs ? buttonFace : RGB(255, 255, 255));
    const COLORREF inactiveTabBg = dark ? RGB(31, 31, 31)
                                        : BlendColor(tabStrip, RGB(0, 0, 0), 0.05);
    const COLORREF activeText = dark ? RGB(0, 0, 0) : DarkMode::SystemColor(COLOR_WINDOWTEXT);
    const COLORREF inactiveText = dark ? RGB(235, 235, 235) : DarkMode::SystemColor(COLOR_WINDOWTEXT);
    dc.FillSolidRect(rcStrip, stripBg);
    const int paneEdge = bottomTabs ? rcStrip.top : rcStrip.bottom - 1;
    dc.FillSolidRect(rcStrip.left, paneEdge, rcStrip.Width(), 1, stripBorder);

    HFONT font = GetFont();
    if (font == nullptr) font = GetAppFont(m_hWnd);
    GdiObjectSelection selectFont(&dc, font);
    CFont boldFont(font, FW_BOLD);
    dc.SetBkMode(TRANSPARENT);

    UpdatePaintedTabRects(rcStrip);

    const int dpi = GetWindowDpi(m_hWnd);
    const auto scale = [dpi](const int value) { return MulDiv(value, dpi, 96); };
    const int textInsetX = scale(5);
    const int textInsetY = scale(1);
    const int minSlant = scale(4);
    const int maxSlant = scale(8);
    const bool drawFocus = labelOnlyTabs && HasFocus() &&
        (SendMessage(WM_QUERYUISTATE) & UISF_HIDEFOCUS) == 0;
    CBrush activeBrush(activeTabBg);
    CBrush inactiveBrush(inactiveTabBg);
    CPen borderPen(PS_SOLID, 1, stripBorder);
    CPen focusPen(PS_DOT, 1, activeText);

    const auto drawTab = [&](const TabInfo& tab, const bool active)
        {
            const CRect rcTab = tab.paintedRect;
            if (rcTab.IsEmpty()) return;
            const int slant = std::clamp(rcTab.Width() / 5, minSlant, maxSlant);
            POINT points[4] = {};
            if (bottomTabs)
            {
                points[0] = { rcTab.left, rcTab.top };
                points[1] = { rcTab.left + slant, rcTab.bottom - 1 };
                points[2] = { rcTab.right - slant, rcTab.bottom - 1 };
                points[3] = { rcTab.right, rcTab.top };
            }
            else
            {
                points[0] = { rcTab.left, rcTab.bottom - 1 };
                points[1] = { rcTab.left + slant, rcTab.top };
                points[2] = { rcTab.right - slant, rcTab.top };
                points[3] = { rcTab.right, rcTab.bottom - 1 };
            }

            const CBrush& fillBrush = active ? activeBrush : inactiveBrush;
            {
                GdiObjectSelection selectBrush(&dc, &fillBrush);
                StockObjectSelection selectFillPen(&dc, NULL_PEN);
                dc.Polygon(points, 4);
            }

            {
                GdiObjectSelection selectPen(&dc, active && drawFocus ? &focusPen : &borderPen);
                if (active)
                {
                    dc.MoveTo(points[0]);
                    dc.LineTo(points[1]);
                    dc.LineTo(points[2]);
                    dc.LineTo(points[3]);
                }
                else
                {
                    const POINT outline[5] = { points[0], points[1], points[2], points[3], points[0] };
                    dc.Polyline(outline, 5);
                }
            }

            dc.SetTextColor(active ? activeText : inactiveText);
            const HGDIOBJ textFont = active && boldFont ? boldFont.Handle() : font;
            GdiObjectSelection selectTextFont(&dc, textFont);
            CRect rcText = rcTab;
            rcText.Deflate(textInsetX, textInsetY, textInsetX, textInsetY);
            const CSize extent = dc.GetTextExtent(tab.label);
            const int x = rcText.left + std::max<int>(0, (rcText.Width() - extent.cx) / 2);
            const int y = rcText.top + std::max<int>(0, (rcText.Height() - extent.cy) / 2);
            ExtTextOutW(dc, x, y, ETO_CLIPPED, &rcText, tab.label.c_str(),
                static_cast<UINT>(tab.label.size()), nullptr);
        };

    for (const int logical : m_visibleToLogical)
        if (logical != m_activeTab) drawTab(m_tabs[logical], false);
    if (m_activeTab >= 0) drawTab(m_tabs[m_activeTab], true);
}

std::span<const RouteEntry> CTabControl::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnNcHitTest>(WM_NCHITTEST),
        Route::Window<&OnSize>(WM_SIZE),
        Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
        Route::Window<&OnLButtonDown>(WM_LBUTTONDOWN),
        Route::Window<&OnLButtonUp>(WM_LBUTTONUP),
        Route::Window<&OnKeyDown>(WM_KEYDOWN),
        Route::Window<&OnSetFocus>(WM_SETFOCUS),
        Route::Window<&OnKillFocus>(WM_KILLFOCUS),
        Route::Window<&OnPaint>(WM_PAINT),
        Route::ReflectNotify<&OnTabSelectionChanged>(TCN_SELCHANGE),
    };
    return entries;
}

bool CTabControl::IsPlainTabTraversal(const MSG& msg)
{
    if (msg.message != WM_KEYDOWN || msg.wParam != VK_TAB) return false;
    return !IsKeyDown(VK_CONTROL) && !IsKeyDown(VK_MENU);
}

bool CTabControl::IsDarkColor(const COLORREF color)
{
    const int luminance = GetRValue(color) * 299 + GetGValue(color) * 587 + GetBValue(color) * 114;
    return luminance < 128000;
}

void CTabControl::InsertNativeTab(const int native, const int logical)
{
    TCITEMW item{};
    item.mask = TCIF_TEXT;
    item.pszText = m_tabs[logical].label.data();
    SendNativeMessage(TCM_INSERTITEMW, static_cast<WPARAM>(native), &item);
}

void CTabControl::UpdateNativePadding()
{
    const bool strip = m_style == Style::Strip;
    SendNativeMessage(TCM_SETPADDING, 0, MAKELPARAM(ScaleForDpi(strip ? 8 : 12), ScaleForDpi(strip ? 2 : 3)));
}

void CTabControl::SyncNativeSelection()
{
    const auto pos = std::ranges::find(m_visibleToLogical, m_activeTab);
    if (pos == m_visibleToLogical.end()) return;
    const auto native = pos - m_visibleToLogical.begin();
    if (SendNativeMessage(TCM_GETCURSEL) != native)
        SendNativeMessage(TCM_SETCURSEL, static_cast<WPARAM>(native));
}

void CTabControl::SelectTab(const int index, const bool notify)
{
    if (IsTabVisible(index)) ActivateTab(index, notify);
}

void CTabControl::ActivateTab(const int index, const bool notify)
{
    if (index == m_activeTab) return;

    // Move focus with the pane only when it was inside this tab control.
    const bool moveFocus = HasFocus() || IsChild(::GetFocus());
    CWnd* previous = GetTabWindow(m_activeTab);
    m_activeTab = index;
    SyncNativeSelection();
    if (previous) previous->ShowWindow(SW_HIDE);
    LayoutActivePane();
    if (moveFocus) FocusActiveTabWindow();
    if (notify) GetParent().SendMessage(WM_WDS_TAB_CHANGED, static_cast<WPARAM>(index));
    Invalidate(false);
}

bool CTabControl::ForwardKeyboardMessageToActiveTab(const MSG& msg)
{
    if (!FocusActiveTabWindow()) return false;
    ::SendMessageW(::GetFocus(), msg.message, msg.wParam, msg.lParam);
    return true;
}

bool CTabControl::FocusActiveTabWindow()
{
    CWnd* p = GetTabWindow(m_activeTab);
    if (p == nullptr || !IsWindow(p->m_hWnd) || !::IsWindowVisible(p->m_hWnd) || !::IsWindowEnabled(p->m_hWnd)) return false;

    p->SetFocus();
    const HWND focus = ::GetFocus();
    return focus == p->m_hWnd || p->IsChild(focus);
}

void CTabControl::RedirectFocusAwayFromTabControl()
{
    if (m_style == Style::Strip || FocusActiveTabWindow()) return;
    const auto parent = GetParent();
    if (parent && parent.IsWindowVisible() && parent.IsWindowEnabled()) parent.SetFocus();
}

CRect CTabControl::TabStripRect(CRect client) const
{
    const int height = std::min(client.Height(), ScaleForDpi(22));
    if (m_style == Style::Bottom) client.top = client.bottom - height;
    else client.bottom = client.top + height;
    return client;
}

void CTabControl::UpdatePaintedTabRects(const CRect& rcStrip)
{
    const bool labelOnlyTabs = m_style == Style::Strip;
    const int dpi = GetWindowDpi(m_hWnd);
    const auto scale = [dpi](const int value) { return MulDiv(value, dpi, 96); };
    const int tabVisualHeight = std::clamp(rcStrip.Height() - scale(4), 0, ::ScaleForDpi(18, m_hWnd));
    const int leftInset = scale(labelOnlyTabs ? 2 : 3);
    const int overlap = scale(labelOnlyTabs ? 1 : 2);
    const int rightExpansion = scale(labelOnlyTabs ? 2 : 4);

    for (const auto [native, logical] : std::views::enumerate(m_visibleToLogical))
    {
        CRect& rcTab = m_tabs[logical].paintedRect;
        if (!SendNativeMessage(TCM_GETITEMRECT, static_cast<WPARAM>(native), &rcTab))
        {
            rcTab.Clear();
            continue;
        }
        if (m_style == Style::Bottom)
        {
            rcTab.top = rcStrip.top;
            rcTab.bottom = std::min(rcStrip.bottom, rcTab.top + tabVisualHeight);
        }
        else
        {
            rcTab.bottom = rcStrip.bottom;
            rcTab.top = std::max(rcStrip.top, rcTab.bottom - tabVisualHeight);
        }
        rcTab.left = std::max(rcStrip.left + leftInset, rcTab.left - (native == 0 ? 0 : overlap));
        rcTab.right += rightExpansion;
    }
}

void CTabControl::LayoutActivePane()
{
    CWnd* pane = GetTabWindow(m_activeTab);
    if (!pane) return;
    CRect bounds = GetClientRect();
    const CRect strip = TabStripRect(bounds);
    if (m_style == Style::Bottom) bounds.bottom = strip.top;
    else bounds.top = strip.bottom;
    pane->SetWindowPos(nullptr, bounds.left, bounds.top, bounds.Width(), bounds.Height(),
        SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// -----------------------------------------------------------------------------
// Toolbar images
// -----------------------------------------------------------------------------
int CToolBar::AddImage(const CBitmap& bmp)
{
    if (!m_imageList || !m_disabledImageList || m_imageSize <= 0) return -1;
    if (ImageList_GetImageCount(m_imageList) != ImageList_GetImageCount(m_disabledImageList)) return -1;

    // Images are rendered at the toolbar's current size before insertion.
    const auto bitmap = bmp.Info();
    if (!bitmap || bitmap->bmWidth != m_imageSize ||
        (bitmap->bmHeight != m_imageSize && bitmap->bmHeight != -m_imageSize)) return -1;
    const int width = m_imageSize;
    const int height = m_imageSize;
    const uint64_t pixelCount = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    if (pixelCount > SIZE_MAX / 4) return -1;

    const int index = ImageList_Add(m_imageList, bmp, nullptr);
    if (index < 0) return -1;

    const CBitmap disabled([&]() -> HBITMAP
        {
            BITMAPINFO bitmapInfo{};
            bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bitmapInfo.bmiHeader.biWidth = width;
            bitmapInfo.bmiHeader.biHeight = -height;
            bitmapInfo.bmiHeader.biPlanes = 1;
            bitmapInfo.bmiHeader.biBitCount = 32;
            bitmapInfo.bmiHeader.biCompression = BI_RGB;

            void* newBits = nullptr;
            CBitmap result(static_cast<HBITMAP>(
                CreateDIBSection(nullptr, &bitmapInfo, DIB_RGB_COLORS, &newBits, nullptr, 0)));
            if (!result || newBits == nullptr) return nullptr;

            const CClientDC dc(nullptr);
            if (dc.Handle() == nullptr ||
                GetDIBits(dc, bmp, 0, static_cast<UINT>(height), newBits,
                    &bitmapInfo, DIB_RGB_COLORS) != height)
                return nullptr;

            const COLORREF disabledText = GetSysColor(COLOR_GRAYTEXT);
            const BYTE disabledR = GetRValue(disabledText);
            const BYTE disabledG = GetGValue(disabledText);
            const BYTE disabledB = GetBValue(disabledText);
            auto* pixels = static_cast<RGBQUAD*>(newBits);
            const std::span pixelSpan(pixels, static_cast<size_t>(pixelCount));
            const bool sourceHasAlpha = bitmap->bmPlanes == 1 && bitmap->bmBitsPixel == 32 &&
                std::ranges::any_of(pixelSpan,
                    [](const RGBQUAD& pixel) { return pixel.rgbReserved != 0; });

            for (RGBQUAD& pixel : pixelSpan)
            {
                const BYTE alpha = sourceHasAlpha ? pixel.rgbReserved : 0xFF;

                // Grayscale using NTSC weights
                const BYTE gray = static_cast<BYTE>(
                    (pixel.rgbRed * 299 + pixel.rgbGreen * 587 + pixel.rgbBlue * 114) / 1000);
                pixel.rgbBlue = static_cast<BYTE>((disabledB * 3 + gray) / 4);
                pixel.rgbGreen = static_cast<BYTE>((disabledG * 3 + gray) / 4);
                pixel.rgbRed = static_cast<BYTE>((disabledR * 3 + gray) / 4);
                pixel.rgbReserved = static_cast<BYTE>((static_cast<int>(alpha) * 3) / 4);
            }

            return static_cast<HBITMAP>(result.Detach());
        }());
    const int disabledIndex = ImageList_Add(m_disabledImageList, disabled ? disabled : bmp, nullptr);
    if (disabledIndex != index)
    {
        ImageList_Remove(m_imageList, index);
        if (disabledIndex >= 0) ImageList_Remove(m_disabledImageList, disabledIndex);
        return -1;
    }
    return index;
}
