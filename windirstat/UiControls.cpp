// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"

// -----------------------------------------------------------------------------
//  Class-owned theme drawing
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
        if (toolbarTheme.IsValid())
            GetThemeColor(toolbarTheme, TP_BUTTON, 0, TMT_EDGESHADOWCOLOR, &paneEdge);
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
    for (const auto& [pane, rectLayout] : std::views::zip(m_panes, rects))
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

void CTabControl::SetLocation(const Location loc)
{
    m_location = loc;
    if (!IsWindow(m_hWnd)) return;

    ModifyStyle(m_location == Location::Bottom ? 0 : TCS_BOTTOM,
        m_location == Location::Bottom ? TCS_BOTTOM : 0, SWP_FRAMECHANGED);
    LayoutPanes();
    Invalidate(false);
}

std::wstring_view CTabControl::GetTabLabel(const int index) const
{
    return index >= 0 && index < GetTabCount() ? m_tabs[index].label : std::wstring_view();
}

void CTabControl::SetTabLabel(const int i, const std::wstring_view label)
{
    if (i < 0 || i >= GetTabCount()) return;

    m_tabs[i].label = label;
    if (const int native = NativeIndexFromLogical(i); native >= 0)
    {
        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = const_cast<LPWSTR>(m_tabs[i].label.c_str());
        SendNativeMessage(TCM_SETITEMW, static_cast<WPARAM>(native), &item);
    }
    if (IsWindow(m_hWnd)) Invalidate(false);
}

bool CTabControl::Create(const RECT& rect, CWnd* pParentWnd, const UINT nID, const bool focusTabStrip)
{
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_TAB_CLASSES };
    ::InitCommonControlsEx(&icc);
    m_focusTabStrip = focusTabStrip;
    DWORD tabStyle = WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS |
        TCS_TABS | TCS_SINGLELINE | TCS_RAGGEDRIGHT;
    if (m_focusTabStrip)
        tabStyle |= WS_TABSTOP;
    if (m_location == Location::Bottom)
        tabStyle |= TCS_BOTTOM;
    if (!CreateEx(0, WC_TABCONTROLW, nullptr, tabStyle, rect, pParentWnd, nID)) return false;
    SendNativeMessage(TCM_SETUNICODEFORMAT, true, 0);
    return true;
}

int CTabControl::AddTab(CWnd* window, const std::wstring_view label)
{
    m_tabs.push_back({ window, std::wstring(label) });
    if (m_activeTab < 0) m_activeTab = static_cast<int>(m_tabs.size()) - 1;
    RebuildNativeTabs();
    LayoutPanes();
    Invalidate(false);
    return static_cast<int>(m_tabs.size()) - 1;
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

void CTabControl::SetTabVisible(const int i, const bool show)
{
    if (i < 0 || i >= GetTabCount()) return;
    if (m_tabs[i].visible == show) return;

    const int previousActiveTab = m_activeTab;
    const bool moveFocusToActiveTab = previousActiveTab == i &&
        ShouldMoveFocusOnTabActivation(previousActiveTab);
    int activeTab = previousActiveTab;
    if (!show && previousActiveTab == i)
    {
        activeTab = -1;
        for (const auto [k, tab] : std::views::enumerate(m_tabs))
        {
            if (static_cast<int>(k) != i && tab.visible) { activeTab = static_cast<int>(k); break; }
        }
    }
    else if (show && previousActiveTab < 0) activeTab = i;

    if (activeTab != previousActiveTab)
    {
        if (const auto p = GetParent())
            ::SendMessageW(p.Handle(), WM_WDS_TAB_CHANGING, static_cast<WPARAM>(activeTab), 0);
    }

    m_tabs[i].visible = show;
    m_activeTab = activeTab;
    RebuildNativeTabs();
    LayoutPanes();
    if (moveFocusToActiveTab) FocusActiveTabWindow();
    if (m_activeTab != previousActiveTab) NotifyParentOfTabChange(m_activeTab);
    Invalidate(false);
}

LRESULT CTabControl::OnNcHitTest(const CPoint point)
{
    const CPoint clientPt = ToClient(point);
    if (TabStripRect().Contains(clientPt))
        return HTCLIENT;
    return CallDefaultHandler();
}

void CTabControl::OnSize(UINT, int, int)
{
    CallDefaultHandler(); LayoutPanes(); Invalidate(false);
}

void CTabControl::OnFontSizeChanged(int, int)
{
    RebuildNativeTabs();
    LayoutPanes();
    Invalidate(false);
}

void CTabControl::OnLButtonDown(UINT, const CPoint point)
{
    const CRect rcStrip = TabStripRect();
    UpdatePaintedTabRects(rcStrip, m_location == Location::Bottom, UsesLabelOnlyTabs());

    int logical = -1;
    if (m_activeTab >= 0 && m_activeTab < GetTabCount() && m_tabs[m_activeTab].paintedRect.Contains(point))
    {
        logical = m_activeTab;
    }
    else
    {
        for (int native = static_cast<int>(m_visibleToLogical.size()) - 1; native >= 0; --native)
        {
            const int candidate = m_visibleToLogical[static_cast<size_t>(native)];
            if (candidate < 0 || candidate >= GetTabCount() || candidate == m_activeTab) continue;
            if (m_tabs[candidate].paintedRect.Contains(point)) { logical = candidate; break; }
        }
    }

    m_handledPaintedTabMouseDown = logical >= 0;
    if (logical >= 0 && logical != m_activeTab) ActivateTab(logical, true);
    if (!m_handledPaintedTabMouseDown)
        CallDefaultHandler();
    if (m_focusTabStrip) SetFocus();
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
    if (m_focusTabStrip) CallDefaultHandler();
    else RedirectFocusAwayFromTabControl();
    Invalidate(false);
}

void CTabControl::OnKillFocus(WindowRef)
{
    if (m_focusTabStrip) CallDefaultHandler();
    Invalidate(false);
}

void CTabControl::OnKeyDown(const UINT nChar, const UINT nRepCnt, const UINT nFlags)
{
    MSG msg{};
    msg.hwnd = m_hWnd;
    msg.message = WM_KEYDOWN;
    msg.wParam = nChar;
    msg.lParam = MAKELPARAM(nRepCnt, nFlags);
    if (!IsPlainTabTraversal(msg) && ForwardKeyboardMessageToActiveTab(msg)) return;
    CallDefaultHandler();
}

void CTabControl::OnTabSelectionChanged(NMHDR*, LRESULT* pResult)
{
    const int native = static_cast<int>(SendNativeMessage(TCM_GETCURSEL));
    if (native >= 0 && std::cmp_less(native, m_visibleToLogical.size()))
    {
        ActivateTab(m_visibleToLogical[static_cast<size_t>(native)], false);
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

    const int tabH = TabStripHeight();
    const bool bottomTabs = m_location == Location::Bottom;
    const bool labelOnlyTabs = UsesLabelOnlyTabs();
    const bool dark = IsDarkColor(tabStrip) || IsDarkColor(tabPane);
    const COLORREF controlBackground = labelOnlyTabs ? buttonFace : tabPane;
    dc.FillSolidRect(rcClient, controlBackground);

    CRect rcStrip = bottomTabs ?
        CRect(rcClient.left, std::max(rcClient.top, rcClient.bottom - tabH), rcClient.right, rcClient.bottom) :
        CRect(rcClient.left, rcClient.top, rcClient.right, std::min(rcClient.bottom, rcClient.top + tabH));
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

    struct TabPaintInfo
    {
        int logical = -1;
        CRect rect;
    };

    TabPaintInfo activeTab;
    bool hasActiveTab = false;

    UpdatePaintedTabRects(rcStrip, bottomTabs, labelOnlyTabs);

    const int dpi = GetWindowDpi(m_hWnd);
    const auto scale = [dpi](const int value) { return MulDiv(value, dpi, 96); };
    const int textInsetX = scale(5);
    const int textInsetY = scale(1);
    const int minSlant = scale(4);
    const int maxSlant = scale(8);
    const bool drawFocus = m_focusTabStrip && HasFocus() &&
        (SendMessage(WM_QUERYUISTATE) & UISF_HIDEFOCUS) == 0;
    CBrush activeBrush(activeTabBg);
    CBrush inactiveBrush(inactiveTabBg);
    CPen borderPen(PS_SOLID, 1, stripBorder);
    CPen focusPen(PS_DOT, 1, activeText);

    auto drawTab = [&](const TabPaintInfo& tab, const bool active)
        {
            if (tab.logical < 0 || tab.logical >= GetTabCount()) return;
            const CRect rcTab = tab.rect;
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
            const std::wstring& text = m_tabs[tab.logical].label;
            const int oldBk = dc.SetBkMode(TRANSPARENT);
            const CSize textExtent = dc.GetTextExtent(text);
            const auto textMetrics = dc.GetTextMetrics();

            const int x = static_cast<int>(rcText.left) +
                std::max<int>(0, (static_cast<int>(rcText.Width()) - textExtent.cx) / 2);
            const int y = static_cast<int>(rcText.top) +
                std::max<int>(0, (static_cast<int>(rcText.Height()) -
                    (textMetrics ? textMetrics->tmHeight : 0)) / 2);
            ExtTextOutW(dc, x, y, ETO_CLIPPED, &rcText, text.c_str(),
                static_cast<UINT>(text.size()), nullptr);
            dc.SetBkMode(oldBk);
        };

    for (const int logical : m_visibleToLogical)
    {
        if (logical < 0 || logical >= GetTabCount()) continue;

        const CRect rcTab = m_tabs[logical].paintedRect;
        if (rcTab.IsEmpty()) continue;

        if (logical == m_activeTab)
        {
            activeTab.logical = logical;
            activeTab.rect = rcTab;
            hasActiveTab = true;
            continue;
        }

        drawTab({ logical, rcTab }, false);
    }

    if (hasActiveTab)
    {
        drawTab(activeTab, true);
    }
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

int CTabControl::NativeIndexFromLogical(const int logical) const
{
    const auto it = std::ranges::find(m_visibleToLogical, logical);
    return it != m_visibleToLogical.end() ?
        static_cast<int>(std::ranges::distance(m_visibleToLogical.begin(), it)) : -1;
}

void CTabControl::RebuildNativeTabs()
{
    if (!IsWindow(m_hWnd)) return;

    UpdateNativePadding();
    SendNativeMessage(TCM_DELETEALLITEMS);
    m_visibleToLogical.clear();
    m_visibleToLogical.reserve(m_tabs.size());

    int native = 0;
    for (const auto [logical, tab] : std::views::enumerate(m_tabs))
    {
        if (!tab.visible)
        {
            tab.paintedRect.Clear();
            continue;
        }

        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = const_cast<LPWSTR>(tab.label.c_str());
        SendNativeMessage(TCM_INSERTITEMW, static_cast<WPARAM>(native), &item);
        m_visibleToLogical.push_back(static_cast<int>(logical));
        ++native;
    }

    SyncNativeSelection();
}

void CTabControl::UpdateNativePadding()
{
    if (!IsWindow(m_hWnd)) return;

    const bool labelOnlyTabs = UsesLabelOnlyTabs();
    SendNativeMessage(TCM_SETPADDING, 0, MAKELPARAM(
        ::ScaleForDpi(labelOnlyTabs ? 8 : 12, m_hWnd),
        ::ScaleForDpi(labelOnlyTabs ? 2 : 3, m_hWnd)));
}

void CTabControl::SyncNativeSelection()
{
    if (!IsWindow(m_hWnd)) return;
    if (const int native = NativeIndexFromLogical(m_activeTab); native >= 0)
        SendNativeMessage(TCM_SETCURSEL, static_cast<WPARAM>(native));
}

bool CTabControl::ActivateTab(const int i, const bool syncNative)
{
    if (i < 0 || i >= GetTabCount() || !m_tabs[i].visible) return false;
    if (i == m_activeTab) return true;

    const int previousActiveTab = m_activeTab;
    const bool moveFocusToActiveTab = ShouldMoveFocusOnTabActivation(previousActiveTab);

    if (const auto p = GetParent())
        ::SendMessageW(p.Handle(), WM_WDS_TAB_CHANGING, static_cast<WPARAM>(i), 0);

    m_activeTab = i;
    if (syncNative) SyncNativeSelection();
    LayoutPanes();
    if (moveFocusToActiveTab) FocusActiveTabWindow();

    NotifyParentOfTabChange(i);
    Invalidate(false);
    return true;
}

void CTabControl::NotifyParentOfTabChange(const int activeTab) const
{
    if (const auto p = GetParent())
        ::SendMessageW(p.Handle(), WM_WDS_TAB_CHANGED, static_cast<WPARAM>(activeTab), 0);
}

bool CTabControl::ShouldMoveFocusOnTabActivation(const int previousActiveTab) const
{
    const HWND focus = ::GetFocus();
    if (focus == nullptr) return false;
    if (focus == m_hWnd || IsChild(focus)) return true;

    const CWnd* previous = GetTabWindow(previousActiveTab);
    return previous != nullptr && IsWindow(previous->m_hWnd) &&
        (focus == previous->m_hWnd || previous->IsChild(focus));
}

bool CTabControl::ForwardKeyboardMessageToActiveTab(const MSG& msg)
{
    CWnd* p = GetTabWindow(m_activeTab);
    if (p == nullptr || !IsWindow(p->m_hWnd) || !::IsWindowVisible(p->m_hWnd) || !::IsWindowEnabled(p->m_hWnd)) return false;

    p->SetFocus();
    HWND target = ::GetFocus();
    if (target == nullptr || (target != p->m_hWnd && !p->IsChild(target))) target = p->m_hWnd;
    ::SendMessageW(target, msg.message, msg.wParam, msg.lParam);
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

bool CTabControl::RedirectFocusAwayFromTabControl()
{
    if (m_focusTabStrip) return false;
    if (FocusActiveTabWindow()) return true;

    if (const HWND parent = ::GetParent(m_hWnd);
        parent != nullptr && IsWindow(parent) && ::IsWindowVisible(parent) && ::IsWindowEnabled(parent))
    {
        ::SetFocus(parent);
        return ::GetFocus() != m_hWnd;
    }
    return false;
}

bool CTabControl::GetNativeItemRect(const int native, CRect& rc) const
{
    RECT r{};
    if (SendNativeMessage(TCM_GETITEMRECT, static_cast<WPARAM>(native), &r) == 0) return false;
    rc = r;
    return true;
}

CRect CTabControl::TabStripRect() const
{
    const CRect rcClient = GetClientRect();
    const int tabH = TabStripHeight();
    return (m_location == Location::Bottom) ?
        CRect(rcClient.left, std::max(rcClient.top, rcClient.bottom - tabH), rcClient.right, rcClient.bottom) :
        CRect(rcClient.left, rcClient.top, rcClient.right, std::min(rcClient.bottom, rcClient.top + tabH));
}

void CTabControl::UpdatePaintedTabRects(const CRect& rcStrip, const bool bottomTabs, const bool labelOnlyTabs)
{
    for (TabInfo& tab : m_tabs)
        tab.paintedRect.Clear();

    const int dpi = GetWindowDpi(m_hWnd);
    const auto scale = [dpi](const int value) { return MulDiv(value, dpi, 96); };
    const int tabVisualHeight = std::clamp(rcStrip.Height() - scale(4), 0, ::ScaleForDpi(18, m_hWnd));
    const int leftInset = scale(labelOnlyTabs ? 2 : 3);
    const int overlap = scale(labelOnlyTabs ? 1 : 2);
    const int rightExpansion = scale(labelOnlyTabs ? 2 : 4);

    for (const auto [native, logical] : std::views::enumerate(m_visibleToLogical))
    {
        if (logical < 0 || logical >= GetTabCount()) continue;

        CRect rcTab;
        if (!GetNativeItemRect(static_cast<int>(native), rcTab)) continue;

        if (bottomTabs)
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
        m_tabs[logical].paintedRect = rcTab;
    }
}

bool CTabControl::UsesLabelOnlyTabs() const
{
    return !std::ranges::any_of(m_tabs, [](const TabInfo& tab)
        {
            return tab.visible && tab.window != nullptr;
        });
}

void CTabControl::LayoutPanes()
{
    if (!IsWindow(m_hWnd)) return;
    const CRect rc = GetClientRect();
    const int tabH = TabStripHeight();
    CRect rcPane = (m_location == Location::Bottom) ?
        CRect(rc.left, rc.top, rc.right, std::max(rc.top, rc.bottom - tabH)) :
        CRect(rc.left, rc.top + tabH, rc.right, rc.bottom);
    for (const auto [i, tab] : std::views::enumerate(m_tabs))
    {
        CWnd* p = tab.window;
        if (p == nullptr || !IsWindow(p->m_hWnd)) continue;
        if (static_cast<int>(i) == m_activeTab) { p->MoveWindow(rcPane); p->ShowWindow(SW_SHOW); }
        else p->ShowWindow(SW_HIDE);
    }
}

// -----------------------------------------------------------------------------
//  Cold CWnd and native-dialog helpers
// -----------------------------------------------------------------------------
int CToolBar::AddImage(const CBitmap& bmp)
{
    if (m_imageList == nullptr || m_disabledImageList == nullptr) RecreateImageLists();
    if (m_imageList == nullptr || m_disabledImageList == nullptr || bmp.Handle() == nullptr) return -1;
    if (ImageList_GetImageCount(m_imageList) != ImageList_GetImageCount(m_disabledImageList)) return -1;

    // Images are rendered at the toolbar's current size before insertion.
    const auto hbmToAdd = static_cast<HBITMAP>(bmp.m_hObject);
    BITMAP bitmap{};
    if (GetObjectW(hbmToAdd, sizeof(bitmap), &bitmap) == 0 || m_imageSize <= 0) return -1;
    const int64_t heightValue = bitmap.bmHeight < 0 ? -static_cast<int64_t>(bitmap.bmHeight) : bitmap.bmHeight;
    if (bitmap.bmWidth != m_imageSize || heightValue != m_imageSize) return -1;
    const int width = bitmap.bmWidth;
    const int height = static_cast<int>(heightValue);
    const uint64_t pixelCount = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    if (pixelCount > SIZE_MAX / 4) return -1;

    const int index = ImageList_Add(m_imageList, hbmToAdd, nullptr);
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
                GetDIBits(dc, hbmToAdd, 0, static_cast<UINT>(height), newBits,
                    &bitmapInfo, DIB_RGB_COLORS) != height)
                return nullptr;

            const COLORREF disabledText = GetSysColor(COLOR_GRAYTEXT);
            const BYTE disabledR = GetRValue(disabledText);
            const BYTE disabledG = GetGValue(disabledText);
            const BYTE disabledB = GetBValue(disabledText);
            auto* pixels = static_cast<RGBQUAD*>(newBits);
            const std::span pixelSpan(pixels, static_cast<size_t>(pixelCount));
            const bool sourceHasAlpha = bitmap.bmPlanes == 1 && bitmap.bmBitsPixel == 32 &&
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
    const HBITMAP hbmDisabled = disabled.Handle() != nullptr ?
        static_cast<HBITMAP>(disabled.m_hObject) : hbmToAdd;
    const int disabledIndex = ImageList_Add(m_disabledImageList, hbmDisabled, nullptr);
    if (disabledIndex != index)
    {
        ImageList_Remove(m_imageList, index);
        if (disabledIndex >= 0) ImageList_Remove(m_disabledImageList, disabledIndex);
        return -1;
    }
    return index;
}

static constexpr float EaseOut(const float t) noexcept
{
    const float inv = 1.0f - std::clamp(t, 0.0f, 1.0f);
    return 1.0f - inv * inv * inv;
}

static constexpr float EaseInOut(const float t) noexcept
{
    const float u = std::clamp(t, 0.0f, 1.0f);
    return u < 0.5f ? 2.0f * u * u : 1.0f - 2.0f * (1.0f - u) * (1.0f - u);
}

static constexpr BYTE ToAlpha(const float t) noexcept
{
    return static_cast<BYTE>(std::clamp(RoundToInt(t * 255.0f), 0, 255));
}

static void BlendBitmap(CDC& targetDc, CDC& scratchDc, const HBITMAP bitmap,
    const CRect dst, const CRect src, const BYTE alpha) noexcept
{
    if (bitmap == nullptr || alpha == 0 || dst.IsEmpty() || src.IsEmpty()) return;
    const GdiObjectSelection select(&scratchDc, bitmap);
    targetDc.Blend(dst, &scratchDc, src, alpha);
}

static constexpr float TransitionMotionSplit = 0.7f;
static constexpr float TransitionWakeFadeRatio = 0.5f;
static constexpr UINT TransitionFrameMs = 15;

static constexpr DWORD WakeFadeDurationMs(const DWORD durationMs) noexcept
{
    return static_cast<DWORD>(RoundToInt(static_cast<float>(durationMs) * TransitionWakeFadeRatio));
}

static int FrameScale(const CDC& targetDc) noexcept
{
    return std::max(1, MulDiv(targetDc.GetDeviceCaps(LOGPIXELSX), 1, USER_DEFAULT_SCREEN_DPI));
}

template <typename DrawRect>
static void DrawBorderedFrame(CRect rect, const int scale, const bool hasContrast, DrawRect&& draw) noexcept
{
    if (rect.IsEmpty()) return;
    const int core = 2 * scale;
    const auto ring = [&](const CRect r, const int t, const bool isContrast) noexcept
    {
        if (t <= 0 || r.IsEmpty()) return;
        if (r.Width() <= 2 * t || r.Height() <= 2 * t) { draw(r, isContrast); return; }
        draw({ r.left, r.top, r.right, r.top + t }, isContrast);
        draw({ r.left, r.bottom - t, r.right, r.bottom }, isContrast);
        draw({ r.left, r.top + t, r.left + t, r.bottom - t }, isContrast);
        draw({ r.right - t, r.top + t, r.right, r.bottom - t }, isContrast);
    };
    if (std::min(rect.Width(), rect.Height()) <= core)
    {
        if (hasContrast) { CRect outer = rect; outer.Inflate(scale, scale); ring(outer, scale, true); }
        draw(rect, false);
        return;
    }
    if (!hasContrast) { ring(rect, core, false); return; }
    ring(rect, scale, true);
    rect.Deflate(scale, scale);
    if (rect.IsEmpty()) return;
    ring(rect, core, false);
    rect.Deflate(core, core);
    if (rect.Width() > 2 * scale && rect.Height() > 2 * scale)
        ring(rect, scale, true);
}

static void DrawFocusFrame(CDC& targetDc, const CRect rect, const CViewTransition::Options& options) noexcept
{
    if (options.highlightColor == CLR_NONE || rect.IsEmpty()) return;
    DrawBorderedFrame(rect, FrameScale(targetDc), options.contrastColor != CLR_NONE,
        [&](const CRect strip, const bool isContrast) noexcept
        {
            targetDc.FillSolidRect(strip, isContrast ? options.contrastColor : options.highlightColor);
        });
}

static void DrawWakeFrame(CDC& targetDc, CDC& scratchDc, CBitmap& wakePixel,
    const CViewTransition::Options& options, const CRect leadRect,
    const CRect wakeBounds, const bool fillInside,
    const float wakeOpacity, const float frameOpacity) noexcept
{
    if (options.highlightColor == CLR_NONE || leadRect.IsEmpty()) return;
    const bool hasContrast = options.contrastColor != CLR_NONE;
    const BYTE wakeAlpha = hasContrast ? ToAlpha((80.0f / 255.0f) * wakeOpacity) : 0;
    const BYTE frameAlpha = ToAlpha(frameOpacity);
    if (wakeAlpha == 0 && frameAlpha == 0) return;

    const bool needBitmap = wakeAlpha > 0 || frameAlpha < 255;
    const bool needFill = needBitmap && !wakePixel && wakePixel.CreateCompatible(&targetDc, 2, 1);
    if (needBitmap && wakePixel)
    {
        constexpr CRect highlightPixel(0, 0, 1, 1);
        constexpr CRect contrastPixel(1, 0, 2, 1);
        const GdiObjectSelection selectPixel(&scratchDc, &wakePixel);
        if (needFill)
        {
            scratchDc.FillSolidRect(highlightPixel, options.highlightColor);
            if (hasContrast) scratchDc.FillSolidRect(contrastPixel, options.contrastColor);
        }
        if (wakeAlpha > 0)
        {
            if (fillInside)
            {
                targetDc.Blend(leadRect, &scratchDc, contrastPixel, wakeAlpha);
            }
            else if (!wakeBounds.IsEmpty())
            {
                CRect outerBand;
                outerBand.Union(wakeBounds, leadRect);
                targetDc.Blend({ outerBand.left, outerBand.top, outerBand.right, leadRect.top }, &scratchDc, contrastPixel, wakeAlpha);
                targetDc.Blend({ outerBand.left, leadRect.bottom, outerBand.right, outerBand.bottom }, &scratchDc, contrastPixel, wakeAlpha);
                targetDc.Blend({ outerBand.left, leadRect.top, leadRect.left, leadRect.bottom }, &scratchDc, contrastPixel, wakeAlpha);
                targetDc.Blend({ leadRect.right, leadRect.top, outerBand.right, leadRect.bottom }, &scratchDc, contrastPixel, wakeAlpha);
            }
        }
        if (frameAlpha < 255)
        {
            if (frameAlpha > 0)
            {
                DrawBorderedFrame(leadRect, FrameScale(targetDc), hasContrast,
                    [&](const CRect strip, const bool isContrast) noexcept
                    {
                        targetDc.Blend(strip, &scratchDc, isContrast ? contrastPixel : highlightPixel, frameAlpha);
                    });
            }
            return;
        }
    }
    if (frameAlpha > 0) DrawFocusFrame(targetDc, leadRect, options);
}

bool CViewTransition::Start(const WindowRef window, const UINT_PTR timerId, CBitmap& previous,
    const Options& options) noexcept
{
    Cancel(window);
    const bool needsPrevious = !(options.wireframe && options.style == Style::ZoomOut);
    CRect clippedFocus;
    if (window) clippedFocus.Intersect(options.focusRect, window.GetClientRect());
    const bool missingFocus = options.wireframe && options.style != Style::ZoomOut && clippedFocus.IsEmpty();
    if (!window || timerId == 0 || (needsPrevious && !previous) || missingFocus || options.durationMs == 0)
        return false;
    if (window.SetTimer(timerId, TransitionFrameMs, TIMERV_NO_COALESCING) == 0)
        return false;

    if (needsPrevious) m_previous = std::move(previous);
    else previous.Reset();
    m_options = options;
    m_effectiveDurationMs = options.durationMs +
        (options.wireframe && options.style != Style::CrossFade ? WakeFadeDurationMs(options.durationMs) : 0);
    m_timerId = timerId;
    m_linear = 0.0f;
    return true;
}

void CViewTransition::SetSettleRect(const CRect settleRect) noexcept
{
    m_options.settleRect = settleRect;
    const CRect& refRect = m_options.style == Style::ZoomIn ? m_options.outerRect : m_options.focusRect;
    const bool hasSettle = m_options.style != Style::CrossFade && !settleRect.IsEmpty() && !refRect.IsEmpty() && settleRect != refRect;
    const bool hasWakeFade = m_options.style != Style::CrossFade && (m_options.wireframe || hasSettle);
    m_effectiveDurationMs = m_options.durationMs * (hasSettle ? 2u : 1u) +
        (hasWakeFade ? WakeFadeDurationMs(m_options.durationMs) : 0);
}

void CViewTransition::Cancel(const WindowRef window) noexcept
{
    if (m_timerId != 0 && window) window.KillTimer(m_timerId);
    m_previous.Reset();
    m_target.Reset();
    m_wakePixel.Reset();
    m_options = {};
    m_startTick = {};
    m_effectiveDurationMs = 0;
    m_timerId = 0;
    m_linear = 1.0f;
}

bool CViewTransition::Advance(const WindowRef window, const UINT_PTR timerId) noexcept
{
    if (!IsActive() || timerId != m_timerId) return false;
    if (!window || !window.IsWindowVisible())
    {
        Cancel(window);
        return true;
    }
    if (m_startTick != std::chrono::steady_clock::time_point{})
    {
        const float elapsedMs = std::chrono::duration<float, std::milli>(
            std::chrono::steady_clock::now() - m_startTick).count();
        const float durationMs = static_cast<float>(
            m_effectiveDurationMs > 0 ? m_effectiveDurationMs : m_options.durationMs);
        if (elapsedMs >= durationMs) Cancel(window);
        else m_linear = elapsedMs / durationMs;
    }

    if (window) window.RedrawWindow(RDW_INVALIDATE | RDW_UPDATENOW);
    return true;
}

bool CViewTransition::PaintCrossFade(CDC& targetDc, CDC& scratchDc, const CRect viewport,
    const CRect bounds, const HBITMAP currentBitmap) const noexcept
{
    if (m_options.wireframe) return false;
    BlendBitmap(targetDc, scratchDc, m_previous, viewport, bounds, 255);
    BlendBitmap(targetDc, scratchDc, currentBitmap, viewport, bounds, ToAlpha(EaseOut(m_linear)));
    return true;
}

bool CViewTransition::PaintWireframe(CDC& targetDc, CDC& scratchDc, const CRect viewport,
    const HBITMAP currentBitmap, const FrameState& frame) noexcept
{
    const bool zoomInExpand = frame.zoomIn && m_linear <= frame.split;
    const HBITMAP base = zoomInExpand ? static_cast<HBITMAP>(m_previous) : currentBitmap;
    if (base == nullptr) return false;
    BlendBitmap(targetDc, scratchDc, base, viewport, frame.bounds, 255);
    DrawWakeFrame(targetDc, scratchDc, m_wakePixel, m_options, frame.leadRect,
        frame.outer + viewport.TopLeft(), frame.zoomIn && (!frame.hasSettle || zoomInExpand),
        frame.wakeOpacity, frame.frameOpacity);
    return true;
}

void CViewTransition::PaintMorph(CDC& targetDc, CDC& scratchDc, const CRect viewport,
    const HBITMAP currentBitmap, const FrameState& frame) noexcept
{
    const HBITMAP targetBitmap = m_target ? static_cast<HBITMAP>(m_target) : currentBitmap;
    if (frame.zoomIn)
    {
        if (frame.fadeAlpha > 0 && frame.dst == viewport) m_previous.Reset();
        if (frame.fadeAlpha < 255)
        {
            if (frame.dst != viewport) BlendBitmap(targetDc, scratchDc, m_previous, viewport, frame.bounds, 255);
            BlendBitmap(targetDc, scratchDc, targetBitmap, frame.dst, frame.outer, 255);
        }
        BlendBitmap(targetDc, scratchDc, currentBitmap, viewport, frame.bounds, frame.fadeAlpha);
    }
    else
    {
        BlendBitmap(targetDc, scratchDc, currentBitmap, viewport, frame.bounds, 255);
        BlendBitmap(targetDc, scratchDc, targetBitmap, frame.dst, frame.focus, static_cast<BYTE>(255 - frame.fadeAlpha));
    }

    if (frame.hasSettle && m_linear > frame.split)
        DrawWakeFrame(targetDc, scratchDc, m_wakePixel, m_options, frame.leadRect,
            frame.endRect + viewport.TopLeft(), false, frame.wakeOpacity, frame.frameOpacity);
    else if (!frame.zoomIn || frame.fadeAlpha == 0)
        DrawFocusFrame(targetDc, frame.dst, m_options);
}

bool CViewTransition::Paint(CDC& targetDc, CDC& scratchDc, const CRect viewport, const HBITMAP currentBitmap) noexcept
{
    if (!IsActive() || !scratchDc || viewport.IsEmpty() || currentBitmap == nullptr)
        return false;
    if (m_startTick == std::chrono::steady_clock::time_point{}) m_startTick = std::chrono::steady_clock::now();

    const CRect bounds(0, 0, viewport.Width(), viewport.Height());
    const auto clip = [&](const CRect& rc) noexcept { CRect r; r.Intersect(rc - viewport.TopLeft(), bounds); return r; };
    CRect outer = clip(m_options.outerRect);
    if (outer.IsEmpty()) outer = bounds;
    const CRect focus = clip(m_options.focusRect);
    if (focus.IsEmpty() || m_options.style == Style::CrossFade)
        return PaintCrossFade(targetDc, scratchDc, viewport, bounds, currentBitmap);

    const CRect settle = clip(m_options.settleRect);
    const bool zoomIn = m_options.style == Style::ZoomIn;
    const CRect& startRect = zoomIn ? focus : outer;
    const CRect& endRect = zoomIn ? outer : focus;
    const bool hasSettle = !settle.IsEmpty() && settle != endRect;
    const float fadeStart = 1.0f - ScaledPhase(TransitionWakeFadeRatio);
    const float split = hasSettle ? ScaledPhase(1.0f) : (m_options.wireframe ? fadeStart : TransitionMotionSplit);
    const CRect dst = CRect::Lerp(startRect, endRect, EaseOut(m_linear / std::max(split, 0.001f))) + viewport.TopLeft();
    const CRect leadRect = (hasSettle && m_linear > split)
        ? CRect::Lerp(endRect, settle, EaseInOut((m_linear - split) / std::max(fadeStart - split, 0.001f))) + viewport.TopLeft()
        : dst;
    const float wakeOpacity = m_linear <= fadeStart ? 1.0f : (1.0f - m_linear) / std::max(1.0f - fadeStart, 0.001f);
    const float fadeSpan = hasSettle ? ScaledPhase(0.25f) : (1.0f - split);
    const FrameState frame{
        .bounds = bounds,
        .outer = outer,
        .focus = focus,
        .dst = dst,
        .leadRect = leadRect,
        .endRect = endRect,
        .split = split,
        .wakeOpacity = wakeOpacity,
        .frameOpacity = settle.IsEmpty() ? wakeOpacity : 1.0f,
        .fadeAlpha = m_linear <= split ? static_cast<BYTE>(0) : ToAlpha((m_linear - split) / std::max(fadeSpan, 0.001f)),
        .zoomIn = zoomIn,
        .hasSettle = hasSettle,
    };

    if (m_options.wireframe) return PaintWireframe(targetDc, scratchDc, viewport, currentBitmap, frame);
    PaintMorph(targetDc, scratchDc, viewport, currentBitmap, frame);
    return true;
}
