// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"

CMessageBoxDlg::CMessageBoxDlg(const std::wstring& message, const std::wstring& title, const UINT type, WindowRef pParent,
    std::vector<std::wstring> listViewItems, const std::wstring& checkBoxText, const bool checkBoxValue)
    : MessageTarget(IDD_MESSAGEBOX, &m_windowRect, pParent)
    , m_message(message)
    , m_title(title)
    , m_checkboxText(checkBoxText)
    , m_listViewItems(std::move(listViewItems))
    , m_checkboxChecked(checkBoxValue)
{
    static constexpr auto buttonTypes = []
    {
        std::array<ButtonContext, MB_RETRYCANCEL + 1> buttons{};
        buttons[MB_OK] = { { 0, 0, IDOK }, { IDS_GENERIC_BLANK, IDS_GENERIC_BLANK, IDS_GENERIC_OK }, 2 };
        buttons[MB_OKCANCEL] = { { 0, IDOK, IDCANCEL },
            { IDS_GENERIC_BLANK, IDS_GENERIC_OK, IDS_GENERIC_CANCEL }, 1 };
        buttons[MB_YESNO] = { { 0, IDYES, IDNO },
            { IDS_GENERIC_BLANK, IDS_GENERIC_YES, IDS_GENERIC_NO }, 1 };
        buttons[MB_YESNOCANCEL] = { { IDYES, IDNO, IDCANCEL },
            { IDS_GENERIC_YES, IDS_GENERIC_NO, IDS_GENERIC_CANCEL }, 0 };

        // Unused retry and abort actions have placeholder labels.
        buttons[MB_RETRYCANCEL] = { { 0, IDRETRY, IDCANCEL },
            { IDS_GENERIC_BLANK, IDS_GENERIC_BLANK, IDS_GENERIC_CANCEL }, 1 };
        buttons[MB_ABORTRETRYIGNORE] = { { IDABORT, IDRETRY, IDIGNORE },
            { IDS_GENERIC_BLANK, IDS_GENERIC_BLANK, IDS_GENERIC_BLANK }, 0 };
        return buttons;
    }();
    const auto buttonType = type & MB_TYPEMASK;
    assert(buttonType < buttonTypes.size());
    m_buttonContext = buttonTypes.at(buttonType);

    // Set icon based on message box type
    switch (type & MB_ICONMASK)
    {
        case MB_ICONERROR:    m_iconName = IDI_ERROR; break;
        case MB_ICONQUESTION: m_iconName = IDI_QUESTION; break;
        case MB_ICONWARNING:  m_iconName = IDI_WARNING; break;
        default:              m_iconName = IDI_INFORMATION; break;
    }
}

WdsMessageBoxResult CMessageBoxDlg::Show(const std::wstring& message, std::vector<std::wstring> listViewItems,
    const std::wstring& checkboxText, const bool checkboxValue, const UINT type, WindowRef pParent,
    const CSize& initialSize, const std::wstring& title)
{
    const WindowRef parent = pParent != nullptr ? pParent : WindowRef(GetMainWindow());
    CMessageBoxDlg dlg(message, title, type, parent, std::move(listViewItems), checkboxText, checkboxValue);

    if (initialSize.cx > 0 || initialSize.cy > 0) dlg.m_initialSize = initialSize;
    return { static_cast<int>(dlg.ShowModal()), dlg.m_checkboxChecked };
}

void CMessageBoxDlg::ShiftControls(const std::initializer_list<CWnd*> controls, const int shiftAmount)
{
    for (auto* pCtrl : controls)
    {
        CRect rect = GetChildWindowRect(*pCtrl);
        rect.Offset(0, shiftAmount);
        pCtrl->MoveWindow(rect);
    }

    // Resize dialog
    CRect dialogRect(Handle());
    dialogRect.bottom += shiftAmount;
    MoveWindow(dialogRect);
}

void CMessageBoxDlg::LayoutFooter(const std::initializer_list<CWnd*> controlsToShift)
{
    // Expand checkbox width to the leftmost visible button
    if (m_checkbox.GetStyle() & WS_VISIBLE)
    {
        for (const auto& button : m_buttons)
        {
            if (!button.Handle() || !(button.GetStyle() & WS_VISIBLE)) continue;

            CRect checkBox = GetChildWindowRect(m_checkbox.Handle());
            checkBox.right = GetChildWindowRect(button.Handle()).left;
            if (checkBox.Width() > 0) m_checkbox.MoveWindow(checkBox);
            break;
        }
    }

    if (m_listView.GetStyle() & WS_VISIBLE) return;

    const CRect targetRect = GetChildWindowRect(m_listView.Handle());

    // Find the first footer control below the hidden list.
    int minYBelow = INT_MAX;
    for (const auto* control : controlsToShift)
    {
        const int top = GetChildWindowRect(control->Handle()).top;
        if (top > targetRect.top) minYBelow = std::min(minYBelow, top);
    }

    // Leave 16 logical pixels between the message area and the footer.
    const int space = minYBelow == INT_MAX ? targetRect.Height() : minYBelow - targetRect.top;
    ShiftControls(controlsToShift, -std::max(0, space - ScaleForDpi(16)));
}

bool CMessageBoxDlg::OnInitDialog()
{
    CLayoutDialog::OnInitDialog();
    Localization::UpdateDialogs(*this);

    m_iconCtrl.SubclassDlgItem(IDC_MESSAGE_ICON, this);
    m_messageCtrl.SubclassDlgItem(IDC_MESSAGE_TEXT, this);
    m_checkbox.SubclassDlgItem(IDC_MESSAGE_CHECKBOX, this);
    m_listView.SubclassDlgItem(IDC_MESSAGE_LISTVIEW, this);

    // Set window title and message
    SetText(m_title);
    m_messageCtrl.SetText(m_message);

    // Control IDs follow the left-to-right order used by the layout and command handler.
    static_assert(IDC_MESSAGE_BUTTONLEFT + 1 == IDC_MESSAGE_BUTTONMIDDLE &&
        IDC_MESSAGE_BUTTONLEFT + 2 == IDC_MESSAGE_BUTTONRIGHT);
    for (auto [i, button] : std::views::enumerate(m_buttons))
    {
        button.SubclassDlgItem(IDC_MESSAGE_BUTTONLEFT + static_cast<UINT>(i), this);
        button.ShowWindow(m_buttonContext.ids[i] != 0 ? SW_SHOW : SW_HIDE);
        button.SetText(Localization::Lookup(m_buttonContext.labels[i]));
    }

    // Set display icon
    const CSize iconSize = m_iconCtrl.GetClientRect().Size();
    m_icon.Release();
    LoadIconWithScaleDown(nullptr, m_iconName, iconSize.cx, iconSize.cy, &m_icon);
    m_iconCtrl.ModifyStyle(0, SS_REALSIZECONTROL);
    m_iconCtrl.SetIcon(m_icon.IsValid() ? m_icon.Get() : LoadIconW(nullptr, m_iconName));

    // Configure optional owner-data list view
    m_listView.ShowWindow(m_listViewItems.empty() ? SW_HIDE : SW_SHOW);
    if (!m_listViewItems.empty())
    {
        std::ranges::sort(m_listViewItems);
        m_listView.SetExtendedStyle(m_listView.GetExtendedStyle() | LVS_EX_DOUBLEBUFFER | LVS_EX_FULLROWSELECT);
        m_listView.InsertColumn(0, L"");
        m_listView.SetItemCountEx(static_cast<int>(m_listViewItems.size()), LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    }

    // Hide checkbox if no text set
    m_checkbox.SetText(m_checkboxText);
    SetChecked(IDC_MESSAGE_CHECKBOX, m_checkboxChecked);
    m_checkbox.ShowWindow(m_checkboxText.empty() ? SW_HIDE : SW_SHOW);

    // Apply dark mode
    DarkMode::AdjustControls(*this);
    if (DarkMode::IsDarkModeActive())
    {
        const COLORREF listBackColor = DarkMode::SystemColor(COLOR_WINDOW);
        m_listView.SetBkColor(listBackColor);
        m_listView.SetTextBkColor(listBackColor);
        m_listView.SetTextColor(DarkMode::SystemColor(COLOR_WINDOWTEXT));
    }

    // Move the footer below the message when the list has no rows.
    LayoutFooter({ &m_checkbox, &m_buttons[0], &m_buttons[1], &m_buttons[2] });

    // Measure message text
    const CRect rectMessage = GetChildWindowRect(m_messageCtrl.Handle());

    // Account for control borders/margins
    const int messageBorders = rectMessage.Width() - m_messageCtrl.GetClientRect().Width();

    // Calculate scaling for initial size requirements
    CRect rectWindow(Handle());
    const int initialWidthExpansion = std::max(0, ScaleForDpi(m_initialSize.cx) - rectWindow.Width());

    CClientDC dc(&m_messageCtrl);
    GdiObjectSelection selectFont(&dc, m_messageCtrl.GetFont());

    CRect rectTextCalc = rectMessage;

    // Auto width measures the full text. Otherwise wrap within the expanded client area.
    rectTextCalc.right = m_autoWidth ? LONG_MAX : rectTextCalc.right + initialWidthExpansion - messageBorders;
    constexpr UINT baseFlags = DT_CALCRECT | DT_NOPREFIX | DT_EXPANDTABS;
    dc.DrawText(m_message, &rectTextCalc, m_autoWidth ? baseFlags : baseFlags | DT_WORDBREAK);

    // Restore border width to the calculated rect for layout consistency
    rectTextCalc.right += messageBorders;

    // The requested expansion already has a lower bound of zero.
    const int deltaWidth = m_autoWidth ?
        std::max(initialWidthExpansion, rectTextCalc.Width() - rectMessage.Width()) : initialWidthExpansion;

    // Expand the message control and shift the footer by the same amount.
    if (const int extra = rectTextCalc.Height() - rectMessage.Height(); extra > 0)
    {
        const int shift = extra + ScaleForDpi(16);
        m_messageCtrl.SetWindowPos(nullptr, 0, 0, rectMessage.Width(), rectMessage.Height() + shift,
            SWP_NOMOVE | SWP_NOZORDER);
        ShiftControls({ &m_listView, &m_checkbox, &m_buttons[0], &m_buttons[1], &m_buttons[2] }, shift);
    }

    // Activate automatic layout management (snapshots current positions)
    m_layout.AddControl(IDC_MESSAGE_ICON, 0, 0, 0, 0);
    m_layout.AddControl(IDC_MESSAGE_TEXT, 0, 0, 1, 0);
    m_layout.AddControl(IDC_MESSAGE_LISTVIEW, 0, 0, 1, 1);
    m_layout.AddControl(IDC_MESSAGE_CHECKBOX, 0, 1, 0, 0);
    for (const auto id : { IDC_MESSAGE_BUTTONLEFT, IDC_MESSAGE_BUTTONMIDDLE, IDC_MESSAGE_BUTTONRIGHT })
        m_layout.AddControl(id, 1, 1, 0, 0);
    m_layout.OnInitDialog(true);

    // Apply width and final height expansion
    rectWindow = GetWindowRect();
    const int newWidth = rectWindow.Width() + deltaWidth;
    const int newHeight = std::max(ScaleForDpi(m_initialSize.cy), rectWindow.Height());
    if (deltaWidth != 0 || newHeight != rectWindow.Height())
    {
        SetWindowPos(nullptr, 0, 0, newWidth, newHeight, SWP_NOMOVE | SWP_NOZORDER);
    }
    UpdateListViewColumnWidth();

    // Remove resizable border
    if (m_autoWidth) ModifyStyle(WS_THICKFRAME, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);

    // Center dialog
    CenterWindow();

    // Set focus to default button
    auto& focus = m_buttons[m_buttonContext.focus];
    SendMessage(DM_SETDEFID, focus.GetDlgCtrlID());
    focus.SetFocus();
    return false;
}

void CMessageBoxDlg::UpdateListViewColumnWidth()
{
    if (m_listViewItems.empty() || !m_listView.Handle()) return;
    LVCOLUMN column{ .mask = LVCF_WIDTH };
    if (!m_listView.GetColumn(0, &column)) return;

    const int width = m_listView.GetClientRect().Width();
    if (column.cx != width) m_listView.SetColumnWidth(0, width);
}

void CMessageBoxDlg::OnSize(const UINT nType, const int cx, const int cy)
{
    CLayoutDialog::OnSize(nType, cx, cy);
    UpdateListViewColumnWidth();
}

void CMessageBoxDlg::OnListViewCustomDraw(NMHDR* pNMHDR, LRESULT* pResult)
{
    *pResult = CDRF_DODEFAULT;

    // Let the native list draw light-theme rows.
    if (!DarkMode::IsDarkModeActive()) return;

    if (auto* customDraw = reinterpret_cast<NMLVCUSTOMDRAW*>(pNMHDR);
        customDraw->nmcd.dwDrawStage == CDDS_PREPAINT)
    {
        *pResult = CDRF_NOTIFYITEMDRAW;
    }
    else if (customDraw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT)
    {
        customDraw->clrText = DarkMode::SystemColor(COLOR_WINDOWTEXT);
        customDraw->clrTextBk = DarkMode::SystemColor(COLOR_WINDOW);
    }
}

void CMessageBoxDlg::OnListViewGetDispInfo(NMHDR* pNMHDR, LRESULT* pResult) const
{
    *pResult = false;

    const auto& item = reinterpret_cast<const NMLVDISPINFO*>(pNMHDR)->item;
    if (!(item.mask & LVIF_TEXT) || item.iSubItem != 0 || item.iItem < 0 ||
        static_cast<size_t>(item.iItem) >= m_listViewItems.size() || !item.pszText || item.cchTextMax <= 0)
    {
        return;
    }

    wcsncpy_s(item.pszText, item.cchTextMax, m_listViewItems[item.iItem].c_str(), _TRUNCATE);
}

void CMessageBoxDlg::OnListViewItemChanging(NMHDR* pNMHDR, LRESULT* pResult)
{
    const auto* listView = reinterpret_cast<NMLISTVIEW*>(pNMHDR);
    *pResult = (listView->uChanged & LVIF_STATE) != 0 &&
        ((listView->uNewState ^ listView->uOldState) & LVIS_SELECTED) != 0;
}

void CMessageBoxDlg::OnButton(const UINT controlId)
{
    m_checkboxChecked = IsChecked(IDC_MESSAGE_CHECKBOX);
    CloseModal(m_buttonContext.ids[controlId - IDC_MESSAGE_BUTTONLEFT]);
}

HBRUSH CMessageBoxDlg::OnCtlColor(CDC* pDC, WindowRef pWnd, const UINT nCtlColor)
{
    // Let DarkMode handle setting the colors first
    const HBRUSH brush = CLayoutDialog::OnCtlColor(pDC, pWnd, nCtlColor);

    // Match the checkbox background to the dialog face in either theme.
    if (const int nID = pWnd.GetDlgCtrlID(); nID == IDC_MESSAGE_CHECKBOX)
    {
        pDC->SetBkColor(DarkMode::SystemColor(COLOR_BTNFACE));
        pDC->SetDCBrushColor(pDC->GetBkColor());
        return static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    }

    // Match icon and message text backgrounds to the light-mode top area
    else if (!DarkMode::IsDarkModeActive() && (nID == IDC_MESSAGE_ICON || nID == IDC_MESSAGE_TEXT))
    {
        pDC->SetBkColor(GetSysColor(COLOR_WINDOW));
        return static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    }

    return brush;
}

bool CMessageBoxDlg::OnEraseBkgnd(CDC* pDC) const
{
    const CRect rect = GetClientRect();

    const COLORREF topColor = DarkMode::SystemColor(COLOR_WINDOW);
    const COLORREF footerColor = DarkMode::SystemColor(COLOR_BTNFACE);
    const COLORREF lineColor = DarkMode::IsDarkModeActive()
        ? DarkMode::SystemColor(COLOR_BTNHIGHLIGHT) : GetSysColor(COLOR_3DSHADOW);

    const int lineY = m_buttons.back().Handle() ?
        GetChildWindowRect(m_buttons.back().Handle()).top - ScaleForDpi(12) : rect.bottom - ScaleForDpi(46);

    // Paint the top area
    pDC->FillSolidRect(CRect(rect.left, rect.top, rect.right, lineY), topColor);

    // Paint the footer area
    pDC->FillSolidRect(CRect(rect.left, lineY, rect.right, rect.bottom), footerColor);

    // Draw the 1px separator
    const CPen pen(PS_SOLID, 1, lineColor);
    const GdiObjectSelection soPen(pDC, &pen);
    pDC->MoveTo(0, lineY);
    pDC->LineTo(rect.right, lineY);

    return true;
}

// Global wrapper functions
int ShowMessageBox(const std::wstring& message, const UINT type)
{
    if (!DarkMode::IsDarkModeActive())
        return MessageBoxW(GetDialogOwner(), message.c_str(), wds::strWinDirStat, type);

    return ShowMessageBox(nullptr, message, wds::strWinDirStat, type);
}

int ShowMessageBox(const HWND wnd, const std::wstring& message, const std::wstring& title, const UINT type)
{
    if (!DarkMode::IsDarkModeActive())
    {
        return MessageBox(wnd, message.c_str(), title.c_str(), type);
    }

    CMessageBoxDlg dlg(message, title, type, WindowRef(wnd));
    return static_cast<int>(dlg.ShowModal());
}
