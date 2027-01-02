// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include "Layout.h"

struct WdsMessageBoxResult { int nID; bool isChecked; };

// -----------------------------------------------------------------------------
// CMessageBoxDlg - Themed message box with optional item list and checkbox
// -----------------------------------------------------------------------------
class CMessageBoxDlg final : public MessageTarget<CMessageBoxDlg, CLayoutDialog>
{
public:
    CMessageBoxDlg(const std::wstring& message, const std::wstring& title, UINT type,
        WindowRef pParent = nullptr, std::vector<std::wstring> listViewItems = {},
        const std::wstring& checkBoxText = {}, bool checkBoxValue = false);
    ~CMessageBoxDlg() override = default;

    static int Show(const std::wstring& message, UINT type = MB_OK, WindowRef pParent = nullptr,
        const CSize& initialSize = {}, const std::wstring& title = Localization::LookupNeutral(IDS_APP_TITLE))
    { return Show(message, {}, {}, false, type, pParent, initialSize, title).nID; }
    static WdsMessageBoxResult Show(const std::wstring& message, const std::wstring& checkboxText,
        bool checkboxValue = false, UINT type = MB_YESNO | MB_ICONQUESTION, WindowRef pParent = nullptr,
        const CSize& initialSize = {}, const std::wstring& title = Localization::LookupNeutral(IDS_APP_TITLE))
    { return Show(message, {}, checkboxText, checkboxValue, type, pParent, initialSize, title); }
    static WdsMessageBoxResult Show(const std::wstring& message, std::vector<std::wstring> listViewItems,
        const std::wstring& checkboxText, bool checkboxValue = false, UINT type = MB_YESNO | MB_ICONWARNING,
        WindowRef pParent = nullptr, const CSize& initialSize = {},
        const std::wstring& title = Localization::LookupNeutral(IDS_APP_TITLE));

    void SetWidthAuto() { m_autoWidth = true; }

protected:
    bool OnInitDialog() override;

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnButton(UINT controlId);
    HBRUSH OnCtlColor(CDC* pDC, WindowRef pWnd, UINT nCtlColor);
    bool OnEraseBkgnd(CDC* pDC) const;
    void OnSize(UINT nType, int cx, int cy);
    void OnListViewCustomDraw(NMHDR* pNMHDR, LRESULT* pResult);
    void OnListViewGetDispInfo(NMHDR* pNMHDR, LRESULT* pResult) const;
    void OnListViewItemChanging(NMHDR* pNMHDR, LRESULT* pResult);

    // Helper methods for control layout
    void ShiftControls(std::initializer_list<CWnd*> controls, int shiftAmount);
    void LayoutFooter(std::initializer_list<CWnd*> controlsToShift);
    void UpdateListViewColumnWidth();

private:

    struct ButtonContext
    {
        std::array<BYTE, 3> ids{};
        std::array<std::wstring_view, 3> labels;
        size_t focus = 0;
    };

    std::wstring m_message;
    std::wstring m_title;
    ButtonContext m_buttonContext;
    RECT m_windowRect {};

    LPCWSTR m_iconName;
    SmartPointer<HICON, decltype(&DestroyIcon)> m_icon{ &DestroyIcon };
    CStatic m_iconCtrl;
    CStatic m_messageCtrl;
    std::array<CButton, 3> m_buttons;
    CSize m_initialSize{};
    bool m_autoWidth = false;

    // Optional controls
    CButton m_checkbox;
    CListCtrl m_listView;
    std::wstring m_checkboxText;
    std::vector<std::wstring> m_listViewItems;
    bool m_checkboxChecked = false;
};

// Global message-box helpers
int ShowMessageBox(const std::wstring& message, UINT type = MB_OK);
int ShowMessageBox(HWND wnd, const std::wstring& message, const std::wstring& title, UINT type = MB_OK);

inline std::span<const RouteEntry> CMessageBoxDlg::Routes()
{
    static constexpr std::array entries
    {
        Route::Control<&OnButton>(BN_CLICKED, IDC_MESSAGE_BUTTONLEFT, IDC_MESSAGE_BUTTONRIGHT),
        Route::Window<&OnCtlColor>(WM_CTLCOLOR),
        Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
        Route::Window<&OnSize>(WM_SIZE),
        Route::Notify<&OnListViewCustomDraw>(NM_CUSTOMDRAW, IDC_MESSAGE_LISTVIEW),
        Route::Notify<&OnListViewGetDispInfo>(LVN_GETDISPINFO, IDC_MESSAGE_LISTVIEW),
        Route::Notify<&OnListViewItemChanging>(LVN_ITEMCHANGING, IDC_MESSAGE_LISTVIEW),
    };
    return entries;
}
