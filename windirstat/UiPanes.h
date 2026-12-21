// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "UiApplication.h"
#include "SmartPointer.h"

inline constexpr UINT WDS_PANE_ID_BASE = 0xE900;
inline constexpr UINT WDS_TOOLBAR_ID = 0xE81B;
inline constexpr UINT WDS_STATUS_BAR_ID = 0xE801;
inline constexpr UINT ID_APPLY_NOW = 0x3021;

// -----------------------------------------------------------------------------
//  CSplitterWnd (two-pane splitter)
// -----------------------------------------------------------------------------

class CSplitterWnd final : public MessageTarget<CSplitterWnd, CWnd>
{
public:
    enum class Orientation : char { Horizontal, Vertical };

    static constexpr int PaneBorderSize = 2;
    static constexpr int SplitterSize = 7;

    explicit CSplitterWnd(double& savedRatio) : m_savedRatio(savedRatio) {}
    ~CSplitterWnd() override { DestroyWindow(); }
    bool IsSplitterWindow() const noexcept override { return true; }

    bool Create(CWnd* parent)
    {
        return CreateEx(0, nullptr, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
            CRect(), parent, WDS_PANE_ID_BASE);
    }
    void SetOrientation(const Orientation orientation)
    {
        m_orientation = orientation;
        m_paneSizes = { -1, -1 };
    }
    void SetSplitterPos(double ratio);
    void RestoreSplitterPos(double defaultRatio);
    static constexpr int PaneId(const int pane) noexcept { return WDS_PANE_ID_BASE + pane; }
    void UpdateLayout();

    static std::span<const RouteEntry> Routes()
    {
        static constexpr std::array entries
        {
            Route::Window<&OnSize>(WM_SIZE),
            Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
            Route::Window<&OnPaint>(WM_PAINT),
            Route::Window<&OnLButtonDown>(WM_LBUTTONDOWN),
            Route::Window<&OnLButtonUp>(WM_LBUTTONUP),
            Route::Window<&OnMouseMove>(WM_MOUSEMOVE),
            Route::Window<&OnCaptureChanged>(WM_CAPTURECHANGED),
            Route::Window<&OnCancelMode>(WM_CANCELMODE),
            Route::Window<&OnNcHitTest>(WM_NCHITTEST),
            Route::Window<&OnSetCursor>(WM_SETCURSOR),
        };
        return entries;
    }

private:
    CWnd* GetPane(const int pane) const { return FindAttached(::GetDlgItem(m_hWnd, PaneId(pane))); }
    bool IsVertical() const noexcept { return m_orientation == Orientation::Vertical; }
    void OnTrackingChanged(bool tracking);
    void CommitPosition();

    void OnSize(UINT, const int width, const int height)
    {
        m_paneSizes[0] = static_cast<int>((IsVertical() ? width : height) * m_ratio);
        UpdateLayout();
    }
    bool OnEraseBkgnd(CDC*) { return true; }
    void OnPaint();
    void OnLButtonDown(UINT nFlags, CPoint pt);
    void OnLButtonUp(UINT nFlags, CPoint pt);
    void OnMouseMove(UINT nFlags, CPoint pt);
    void OnCaptureChanged(WindowRef pWnd);
    void OnCancelMode();
    LRESULT OnNcHitTest(CPoint point);
    bool OnSetCursor(WindowRef pWnd, UINT nHitTest, UINT message);

    CRect WorkRect() const;
    CRect SplitterRect() const;
    void DrawBackground(CDC& dc, const CRect& rect) const;
    void FinishTracking(bool accept);

    double& m_savedRatio;
    double m_ratio = 0.5;

    Orientation m_orientation = Orientation::Horizontal;
    std::array<int, 2> m_paneSizes{ -1, -1 };
    bool m_bTracking = false;
    bool m_bTrackMoved = false;
    int m_nTrackStart = 0;
    int m_nTrackOffset = 0;
};

inline void CSplitterWnd::UpdateLayout()
{
    if (!IsWindow(m_hWnd)) return;

    // Divide the client area around the splitter bar.
    const CRect rcWork = WorkRect();
    const int total = IsVertical() ? rcWork.Width() : rcWork.Height();
    const int first = m_paneSizes[0] < 0 ? (total - SplitterSize) / 2 : m_paneSizes[0];
    m_paneSizes[0] = std::clamp(first, 0, std::max(0, total - SplitterSize));
    m_paneSizes[1] = std::max(0, total - SplitterSize - m_paneSizes[0]);
    std::array<CRect, 2> rects{ rcWork, rcWork };
    if (IsVertical())
    {
        rects[0].right = rcWork.left + m_paneSizes[0];
        rects[1].left = rcWork.right - m_paneSizes[1];
    }
    else
    {
        rects[0].bottom = rcWork.top + m_paneSizes[0];
        rects[1].top = rcWork.bottom - m_paneSizes[1];
    }

    // Nested splitters share the surrounding pane border.
    for (const int index : { 0, 1 })
    {
        CWnd* pane = GetPane(index);
        if (pane == nullptr || !IsWindow(pane->m_hWnd)) continue;
        CRect rect = rects[index];
        if (pane->IsSplitterWindow()) rect.Inflate(PaneBorderSize, PaneBorderSize);
        pane->MoveWindow(rect);
    }
    Invalidate(false);
}
inline CRect CSplitterWnd::WorkRect() const
{
    CRect rc = GetClientRect();
    rc.Deflate(PaneBorderSize, PaneBorderSize);
    rc.right = std::max(rc.left, rc.right);
    rc.bottom = std::max(rc.top, rc.bottom);
    return rc;
}

inline CRect CSplitterWnd::SplitterRect() const
{
    const CRect rcWork = WorkRect();
    if (IsVertical())
    {
        const int left = rcWork.left + std::clamp(m_paneSizes[0], 0, std::max(0, rcWork.Width() - SplitterSize));
        return CRect(left, rcWork.top, left + SplitterSize, rcWork.bottom);
    }
    const int top = rcWork.top + std::clamp(m_paneSizes[0], 0, std::max(0, rcWork.Height() - SplitterSize));
    return CRect(rcWork.left, top, rcWork.right, top + SplitterSize);
}

inline void CSplitterWnd::FinishTracking(const bool accept)
{
    if (!std::exchange(m_bTracking, false)) return;
    if (HasCapture()) ReleaseCapture();
    if (!std::exchange(m_bTrackMoved, false)) return;

    // Keep the saved ratio and pane visibility unchanged on cancellation.
    if (!accept)
    {
        m_paneSizes[0] = m_nTrackStart;
        UpdateLayout();
    }
    OnTrackingChanged(false);
    if (accept) CommitPosition();
}

inline void CSplitterWnd::OnLButtonDown(UINT, const CPoint pt)
{
    FinishTracking(false);
    const CRect rect = SplitterRect();
    if (!rect.Contains(pt)) return;

    m_nTrackStart = m_paneSizes[0];
    m_nTrackOffset = IsVertical() ? pt.x - rect.left : pt.y - rect.top;
    SetCapture();
    m_bTracking = HasCapture();
}
inline void CSplitterWnd::OnMouseMove(UINT, const CPoint pt)
{
    if (!m_bTracking) return;

    const CRect rcWork = WorkRect();
    const int trackPos = IsVertical() ?
        std::clamp(static_cast<int>(pt.x - rcWork.left - m_nTrackOffset), 0, std::max(0, rcWork.Width() - SplitterSize)) :
        std::clamp(static_cast<int>(pt.y - rcWork.top - m_nTrackOffset), 0, std::max(0, rcWork.Height() - SplitterSize));
    if (trackPos == m_paneSizes[0])
        return;

    // Report tracking only once the drag moves, so plain clicks leave the panes untouched.
    if (!std::exchange(m_bTrackMoved, true)) OnTrackingChanged(true);
    m_paneSizes[0] = trackPos;
    UpdateLayout();
}
inline void CSplitterWnd::OnLButtonUp(const UINT flags, const CPoint pt)
{
    // Windows can coalesce the final move before delivering the button release.
    OnMouseMove(flags, pt);
    FinishTracking(true);
}
inline void CSplitterWnd::OnCaptureChanged(WindowRef) { FinishTracking(false); }
inline void CSplitterWnd::OnCancelMode() { FinishTracking(false); }
inline LRESULT CSplitterWnd::OnNcHitTest(const CPoint point)
{
    const CWnd* parent = FindAttached(::GetParent(m_hWnd));
    if (parent != nullptr && parent->IsSplitterWindow())
    {
        const auto* splitter = static_cast<const CSplitterWnd*>(parent);
        const CRect rect = splitter->SplitterRect();
        if (::PtInRect(&rect, splitter->ToClient(point)))
            return HTTRANSPARENT;
    }
    return CallDefaultHandler();
}
inline bool CSplitterWnd::OnSetCursor(const WindowRef pWnd, const UINT nHitTest, UINT)
{
    if (nHitTest == HTCLIENT && pWnd.Handle() == m_hWnd)
    {
        const auto pt = GetClientCursorPos();
        const CRect rect = SplitterRect();
        if (pt && (m_bTracking || ::PtInRect(&rect, *pt)))
        {
            SetCursor(LoadCursorW(nullptr, IsVertical() ? IDC_SIZEWE : IDC_SIZENS));
            return true;
        }
    }
    return static_cast<bool>(CallDefaultHandler());
}

// -----------------------------------------------------------------------------
//  Theme helpers
// -----------------------------------------------------------------------------
inline constexpr UINT WM_WDS_TAB_CHANGED = WM_APP + 0x101;

inline COLORREF BlendColor(const COLORREF from, const COLORREF to, double amount)
{
    const auto ch = [amount](const BYTE a, const BYTE b) -> BYTE
        {
            return static_cast<BYTE>(std::clamp<int>(static_cast<int>(a + (b - a) * amount), 0, 255));
        };
    return RGB(ch(GetRValue(from), GetRValue(to)), ch(GetGValue(from), GetGValue(to)), ch(GetBValue(from), GetBValue(to)));
}

// -----------------------------------------------------------------------------
//  CToolBar
// -----------------------------------------------------------------------------
class CToolBar final : public MessageTarget<CToolBar, CWnd>
{
public:
    void ResetButtons(const SIZE& buttonSize, const int imageSize)
    {
        for (int i = GetButtonCount(); i-- > 0;) SendNativeMessage(TB_DELETEBUTTON, static_cast<WPARAM>(i));
        m_buttonSize = buttonSize;
        m_imageSize = imageSize;

        // Detach both lists before resizing or replacing the images.
        SendNativeMessage(TB_SETIMAGELIST);
        SendNativeMessage(TB_SETDISABLEDIMAGELIST);
        for (auto* images : { std::addressof(m_imageList), std::addressof(m_disabledImageList) })
        {
            if (*images && ImageList_SetIconSize(*images, imageSize, imageSize)) continue;
            *images = ImageList_Create(imageSize, imageSize, ILC_COLOR32, 0, 16);
            if (*images) ImageList_SetBkColor(*images, CLR_NONE);
        }
    }
    int AddImage(const CBitmap& bmp);

    bool Create(CWnd* parent)
    {
        constexpr DWORD style = WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | TBSTYLE_FLAT | TBSTYLE_TOOLTIPS |
            TBSTYLE_LIST | CCS_NORESIZE | CCS_NOPARENTALIGN | CCS_NODIVIDER | TBSTYLE_TRANSPARENT;
        const CRect rect(0, 0, 0, 0);
        if (!CreateEx(0, TOOLBARCLASSNAMEW, nullptr, style, rect, parent, WDS_TOOLBAR_ID)) return false;
        SendNativeMessage(TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON));
        SendNativeMessage(TB_SETEXTENDEDSTYLE, 0, TBSTYLE_EX_MIXEDBUTTONS | TBSTYLE_EX_HIDECLIPPEDBUTTONS);
        return true;
    }

    int GetButtonCount() const { return static_cast<int>(SendNativeMessage(TB_BUTTONCOUNT)); }
    void AddSeparator()
    {
        TBBUTTON b{};
        b.fsStyle = BTNS_SEP;
        b.iBitmap = MulDiv(m_imageSize, 8, 20);
        SendNativeMessage(TB_INSERTBUTTONW, GetButtonCount(), &b);
    }
    void AddButton(const UINT id, const int image, const std::wstring& text)
    {
        // Associate the text with the button so deleting it also releases the label.
        TBBUTTON button{};
        button.iBitmap = image;
        button.idCommand = static_cast<int>(id);
        button.fsStyle = BTNS_BUTTON | BTNS_AUTOSIZE;
        if (image == I_IMAGENONE) button.fsStyle |= BTNS_SHOWTEXT;
        button.iString = text.empty() ? -1 : reinterpret_cast<INT_PTR>(text.c_str());
        SendNativeMessage(TB_INSERTBUTTONW, GetButtonCount(), &button);
    }
    void SetButtonSize(const SIZE& buttonSize) noexcept { m_buttonSize = buttonSize; }
    void UpdateLayout()
    {
        SendNativeMessage(TB_SETIMAGELIST, 0, m_imageList.Get());
        SendNativeMessage(TB_SETDISABLEDIMAGELIST, 0, m_disabledImageList.Get());
        SendNativeMessage(TB_SETBITMAPSIZE, 0, MAKELPARAM(m_imageSize, m_imageSize));
        SendNativeMessage(TB_SETBUTTONSIZE, 0, MAKELPARAM(m_buttonSize.cx, m_buttonSize.cy));
        SendNativeMessage(TB_AUTOSIZE);
    }
    int GetButtonIndex(const UINT id) const { return static_cast<int>(SendNativeMessage(TB_COMMANDTOINDEX, id)); }
    bool GetButtonRect(const int index, RECT& rect) const
    {
        return static_cast<bool>(SendNativeMessage(TB_GETITEMRECT, static_cast<WPARAM>(index),
            &rect));
    }
    bool SetButtonVisible(const int index, const bool visible)
    {
        TBBUTTON button{};
        if (index < 0 || index >= GetButtonCount() ||
            !SendNativeMessage(TB_GETBUTTON, static_cast<WPARAM>(index), &button))
            return false;

        const bool hidden = (button.fsState & TBSTATE_HIDDEN) != 0;
        if (hidden == !visible) return false;
        TBBUTTONINFOW info{ .cbSize = sizeof(info), .dwMask = TBIF_BYINDEX | TBIF_STATE,
            .fsState = static_cast<BYTE>((button.fsState & ~TBSTATE_HIDDEN) | (visible ? 0 : TBSTATE_HIDDEN)) };
        return SendNativeMessage(TB_SETBUTTONINFOW, index, &info) != FALSE;
    }
    CSize GetButtonSize() const
    {
        if (GetButtonCount() == 0) return m_buttonSize;
        const DWORD r = static_cast<DWORD>(SendNativeMessage(TB_GETBUTTONSIZE));
        const CSize sz(LOWORD(r), HIWORD(r));
        return sz.cx > 0 && sz.cy > 0 ? sz : m_buttonSize;
    }
    int PreferredHeight() const { return GetButtonSize().cy + ScaleForScreenDpi(2, m_hWnd); }

    void UpdateCommands(CCmdTarget& target)
    {
        if (!m_hWnd) return;
        const int count = GetButtonCount();
        for (int i = 0; i < count; ++i)
        {
            TBBUTTON button{};
            if (!SendNativeMessage(TB_GETBUTTON, i, &button) || button.idCommand == 0 ||
                (button.fsStyle & BTNS_SEP)) continue;

            // Native toolbar updates can invalidate the button even when its state is unchanged.
            const auto state = target.GetCommandState(static_cast<UINT>(button.idCommand));
            if (state.enabled != ((button.fsState & TBSTATE_ENABLED) != 0))
                SendNativeMessage(TB_ENABLEBUTTON, state.m_nID, state.enabled);
            if (state.checked && *state.checked != ((button.fsState & TBSTATE_CHECKED) != 0))
                SendNativeMessage(TB_CHECKBUTTON, state.m_nID, *state.checked);
        }
    }

    static std::span<const RouteEntry> Routes()
    {
        static constexpr std::array entries
        {
            Route::ReflectNotify<&OnCustomDraw>(NM_CUSTOMDRAW),
            Route::ReflectNotify<&OnGetInfoTip>(TBN_GETINFOTIPW),
            Route::Window<&OnCtlColor>(WM_CTLCOLOR),
        };
        return entries;
    }

private:
    HBRUSH OnCtlColor(CDC* dc, WindowRef control, UINT type);
    void OnCustomDraw(NMHDR* pNMHDR, LRESULT* pResult) const;
    void OnGetInfoTip(NMHDR* pNMHDR, LRESULT* pResult) const
    {
        const auto* tip = reinterpret_cast<LPNMTBGETINFOTIPW>(pNMHDR);
        *pResult = 0;
        if (!tip->pszText || tip->cchTextMax <= 0) return;
        tip->pszText[0] = L'\0';
        TBBUTTONINFOW info{ .cbSize = sizeof(info), .dwMask = TBIF_TEXT,
            .pszText = tip->pszText, .cchText = tip->cchTextMax };
        SendNativeMessage(TB_GETBUTTONINFOW, tip->iItem, &info);
    }

    using ImageList = SmartPointer<HIMAGELIST, decltype(&ImageList_Destroy)>;
    ImageList m_imageList{ ImageList_Destroy };
    ImageList m_disabledImageList{ ImageList_Destroy };
    int m_imageSize = 16;
    CSize m_buttonSize{ 23, 22 };
};

// -----------------------------------------------------------------------------
//  CStatusBar (custom drawn)
// -----------------------------------------------------------------------------
class CStatusBar final : public MessageTarget<CStatusBar, CWnd>
{
public:
    enum class PaneId : char { Idle, Size, Ram };

    bool Create(CWnd* pParentWnd)
    {
        static constexpr wchar_t kCls[] = L"WdsStatusBar32";
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = FrameworkWindowProc;
        wc.hInstance = GetAppInstance();
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kCls;
        RegisterClassExW(&wc);
        return CreateEx(0, kCls, nullptr, WS_CHILD | WS_VISIBLE, CRect(), pParentWnd, WDS_STATUS_BAR_ID);
    }
    void SetPaneText(const PaneId pane, const std::wstring_view text, const int width)
    {
        auto& target = m_panes[std::to_underlying(pane)];
        if (target.text == text && target.width == width) return;
        target.text.assign(text);
        target.width = width;
        Invalidate();
    }
    void OnAppearanceChanged() override { if (IsWindow(m_hWnd)) Invalidate(); }
    CRect GetPaneRect(const PaneId pane) const
    {
        return LayoutPanes()[std::to_underlying(pane)];
    }

    int PreferredHeight() const { return ScaleForDpi(22); }

    static void DrawPaneBorder(CDC& dc, const CRect& rect);

    static std::span<const RouteEntry> Routes()
    {
        static constexpr std::array entries
        {
            Route::Window<&OnPaint>(WM_PAINT),
            Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
            Route::Window<&OnSize>(WM_SIZE),
        };
        return entries;
    }

private:
    struct Pane { int width = 100; std::wstring text; };

    bool OnEraseBkgnd(CDC*) { return true; }
    void OnSize(UINT, int, int) { Invalidate(); }
    void OnPaint();

    std::array<CRect, 3> LayoutPanes() const
    {
        std::array<CRect, 3> rects{};
        if (!IsWindow(m_hWnd)) return rects;
        const CRect rc = GetClientRect();
        const int fixedTotal = m_panes[1].width + m_panes[2].width;
        const int stretchWidth = std::max(0, rc.Width() - fixedTotal);
        int x = rc.left;
        for (const auto [i, pane] : std::views::enumerate(m_panes))
        {
            const int w = i == 0 ? stretchWidth : pane.width;
            rects[i] = CRect(x, rc.top, x + w, rc.bottom);
            x += w;
        }
        rects.back().right = rc.right;   // last pane snaps to edge
        return rects;
    }
    std::array<Pane, 3> m_panes;
};

// -----------------------------------------------------------------------------
//  CTabControl
// -----------------------------------------------------------------------------
class CTabControl : public MessageTarget<CTabControl, CWnd>
{
public:
    enum class Style : char { Bottom, Top, Strip };

    bool Create(const RECT& rect, CWnd* parent, UINT id, Style style = Style::Bottom);
    int AddTab(CWnd* window, std::wstring_view label, bool visible = true);
    void SelectTab(int index, bool notify = true);
    void SetTabVisible(int index, bool show);

    void OnAppearanceChanged() override { if (IsWindow(m_hWnd)) Invalidate(false); }
    int GetTabCount() const { return static_cast<int>(m_tabs.size()); }
    int GetActiveTab() const { return m_activeTab; }
    CWnd* GetTabWindow(const int index) const
    {
        return index >= 0 && index < GetTabCount() ? m_tabs[index].window : nullptr;
    }
    bool IsTabVisible(const int index) const { return std::ranges::contains(m_visibleToLogical, index); }

    bool PreprocessMessage(MSG* pMsg) override;
    static std::span<const RouteEntry> Routes();

protected:
    LRESULT OnNcHitTest(CPoint point);
    void OnFontSizeChanged(int oldPercent, int newPercent) override;
    void OnSize(UINT, int, int);
    bool OnEraseBkgnd(CDC*) { return true; }
    void OnLButtonDown(UINT, CPoint point);
    void OnLButtonUp(UINT, CPoint);
    void OnSetFocus(WindowRef);
    void OnKillFocus(WindowRef);
    void OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags);
    void OnTabSelectionChanged(NMHDR*, LRESULT* pResult);
    void OnPaint();

private:
    struct TabInfo { CWnd* window; std::wstring label; CRect paintedRect; };

    static bool IsPlainTabTraversal(const MSG& msg);
    static bool IsDarkColor(COLORREF color);
    void InsertNativeTab(int native, int logical);
    void UpdateNativePadding();
    void SyncNativeSelection();
    void ActivateTab(int index, bool notify);
    bool ForwardKeyboardMessageToActiveTab(const MSG& msg);
    bool FocusActiveTabWindow();
    void RedirectFocusAwayFromTabControl();
    CRect TabStripRect(CRect client) const;
    void UpdatePaintedTabRects(const CRect& strip);
    void LayoutActivePane();

    std::vector<TabInfo> m_tabs;
    std::vector<int> m_visibleToLogical;
    int m_activeTab = -1;
    Style m_style = Style::Bottom;
    bool m_handledPaintedTabMouseDown = false;
};

// -----------------------------------------------------------------------------
//  CPropertyPage / CPropertySheet
// -----------------------------------------------------------------------------
class CPropertySheet;

class CPropertyPage : public CDialog
{
public:
    // The title is a localization key shown on the sheet's tab.
    explicit CPropertyPage(const UINT templateId, const std::wstring_view title = {}) :
        CDialog(templateId), m_title(title) {}

    bool Create(WindowRef parent);
    void InitializeLayout() override;

    struct ValidationError { HWND control; std::wstring message; };
    virtual std::optional<ValidationError> PrepareApply() { return {}; }
    virtual void BeforeApply() {}
    virtual void CommitApply() { OnOK(); }
    virtual void AfterApply() {}
    void SetModified(bool bChanged = true);
    void OnOK() override {}        // a page does not end its own dialog
    void OnCancel() override {}

private:
    friend class CPropertySheet;
    std::wstring_view m_title;
    bool m_bModified = false;
};

class CPropertySheet : public MessageTarget<CPropertySheet, CDialog>
{
public:
    explicit CPropertySheet(std::wstring caption) noexcept : MessageTarget(0), m_caption(std::move(caption)) {}

    template<typename Page, typename... Args>
        requires std::derived_from<Page, CPropertyPage>
    void AddPage(Args&&... args)
    {
        m_pages.push_back(std::make_unique<Page>(std::forward<Args>(args)...));
    }
    int GetPageCount() const { return static_cast<int>(m_pages.size()); }
    int GetActivePageIndex() const { return m_currentPage >= 0 ? m_currentPage : m_tab.GetActiveTab(); }
    bool SelectPage(int i);
    CTabControl& GetTabControl() { return m_tab; }

    void UpdateApplyButton();

    virtual INT_PTR ShowModal();

    static std::span<const RouteEntry> Routes();

protected:
    virtual bool OnInitDialog();
    virtual bool ConfirmApply(UINT) { return true; }
    virtual void OnApplied(UINT) {}
    bool PreprocessMessage(MSG* pMsg) override;
    bool OnEraseBkgnd(CDC* pDC) const;
    LRESULT OnRequestedPageChanged(WPARAM wParam, LPARAM lParam);
    void OnClose() { if (!m_applying) RequestModalExit(IDCANCEL); }
    void RequestModalExit(const int result) { CloseModal(result); }
    bool OnCommand(WPARAM wParam, LPARAM lParam) override;

private:
    bool EnsurePageCreated(int i);
    bool ActivatePage(int active);
    bool ApplyPages(UINT command);

    std::vector<std::unique_ptr<CPropertyPage>> m_pages;
    CTabControl m_tab;
    HWND m_applyButton = nullptr;
    CRect m_pageRect;
    std::wstring m_caption;
    int m_currentPage = -1;
    bool m_applying = false;
};
