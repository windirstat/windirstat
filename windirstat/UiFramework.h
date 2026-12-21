// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "UiPanes.h"
#include "resource.h"

void RunTaskWithUiUpdates(const std::function<void()>& task);
bool WaitForHandleWithUiUpdates(HANDLE handle) noexcept;
bool PreTranslateWindowTree(HWND stop, MSG* message);
HWND GetDialogOwner(WindowRef parent = {}) noexcept;

class CDialog : public MessageTarget<CDialog, CWnd>
{
public:
    explicit CDialog(const UINT templateId, WindowRef parent = {}) : m_parent(parent), m_templateId(templateId) {}

    static std::optional<std::wstring> PickFolder(WindowRef parent = nullptr);
    static std::vector<std::wstring> PickFolders(WindowRef parent = nullptr, bool multiSelect = true);
    static std::optional<COLORREF> PickColor(COLORREF initial, WindowRef parent = nullptr);

    virtual INT_PTR ShowModal() { return ShowModalTemplate(); }

    bool CreateModeless(HWND parent);
    bool PreprocessMessage(MSG* pMsg) override;

    virtual void InitializeLayout() { InitializeDialogFontAndSize(m_hWnd); }
    virtual bool OnInitDialog() { return true; }
    virtual void OnOK() { CloseModal(IDOK); }
    virtual void OnCancel() { CloseModal(IDCANCEL); }
    void CloseModal(const int result) { EndDialog(m_hWnd, result); }
    HBRUSH OnCtlColor(CDC* pDC, WindowRef pWnd, UINT nCtlColor);

    static std::span<const RouteEntry> Routes()
    {
        static constexpr std::array entries
        {
            Route::Command<&OnOK>(IDOK),
            Route::Command<&OnCancel>(IDCANCEL),
            Route::Window<&OnCtlColor>(WM_CTLCOLOR),
        };
        return entries;
    }

protected:
    INT_PTR ShowModalTemplate(const DLGTEMPLATE* layout = nullptr);
    WindowRef m_parent;

private:
    UINT m_templateId;
};
