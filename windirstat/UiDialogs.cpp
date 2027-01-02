// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"

HWND GetDialogOwner(WindowRef parent) noexcept
{
    HWND hOwner = parent != nullptr ? parent.Handle() : GetActiveWindow();
    if (hOwner == nullptr) hOwner = GetMainWindowHandle();
    if (hOwner == nullptr) return nullptr;

    if (const HWND hRoot = GetAncestor(hOwner, GA_ROOT); hRoot != nullptr) hOwner = hRoot;
    if (const HWND hPopup = GetLastActivePopup(hOwner);
        hPopup != nullptr && IsWindowVisible(hPopup) && IsWindowEnabled(hPopup))
    {
        hOwner = hPopup;
    }
    return hOwner;
}

static thread_local CDialog* s_modalDialog = nullptr;

static LRESULT CALLBACK ModalMessageHookProc(const int code, const WPARAM wParam, const LPARAM lParam)
{
    if (code >= 0 && s_modalDialog && s_modalDialog->Handle() && lParam)
    {
        auto* message = reinterpret_cast<MSG*>(lParam);
        const HWND dialog = s_modalDialog->Handle();
        if ((message->hwnd == dialog || IsChild(dialog, message->hwnd)) &&
            PreTranslateWindowTree(dialog, message)) return true;
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

static INT_PTR CALLBACK FrameworkDialogProc(HWND hWnd, const UINT msg, const WPARAM wParam, const LPARAM lParam)
{
    // Color handlers need the original control-specific message.
    const ScopedValue currentMessage(g_currentMsg, MakeMessageSnapshot(hWnd, msg, wParam, lParam));

    if (msg == WM_INITDIALOG)
    {
        auto* dialog = reinterpret_cast<CDialog*>(lParam);
        if (!dialog) return false;
        try
        {
            if (dialog->Attach(hWnd))
            {
                dialog->InitializeLayout();
                const bool result = dialog->OnInitDialog();
                RemovePropW(hWnd, DialogSizeDeficitProperty);
                return result;
            }
        }
        catch (...) {}

        // A modeless progress dialog is a top-level window, just like a modal dialog.
        if (dialog == s_modalDialog) EndDialog(hWnd, -1);
        else DestroyWindow(hWnd);
        return false;
    }

    CWnd* pDlg = CWnd::FindAttached(hWnd);
    if (pDlg == nullptr) return false;
    MessageResult result;
    try { result = pDlg->RouteWindowMessage(msg, wParam, lParam); }
    catch (...) {}
    if (msg == WM_NCDESTROY)
    {
        RemovePropW(hWnd, DialogFontPercentProperty);
        pDlg->Detach();
        try { pDlg->PostNcDestroy(); }
        catch (...) {}
        return false;
    }
    if (result)
    {
        if ((msg >= WM_CTLCOLORMSGBOX && msg <= WM_CTLCOLORSTATIC) ||
            msg == WM_COMPAREITEM || msg == WM_VKEYTOITEM || msg == WM_CHARTOITEM ||
            msg == WM_QUERYDRAGICON) return *result;
        SetWindowLongPtrW(hWnd, DWLP_MSGRESULT, *result);
        return true;
    }
    return false;
}

INT_PTR CDialog::ShowModalTemplate(const DLGTEMPLATE* layout)
{
    if (m_hWnd) return -1;

    // Preserve the owner's enabled state across nested dialogs.
    const HWND owner = GetDialogOwner(m_parent);
    const SmartPointer restoreOwner([enabled = owner && ::IsWindowEnabled(owner)](const HWND window)
    {
        if (IsWindow(window)) ::EnableWindow(window, enabled);
    }, owner);

    // Nested calls share one thread hook and restore the previous dialog on return.
    const SmartPointer hook(UnhookWindowsHookEx, s_modalDialog ? nullptr :
        SetWindowsHookExW(WH_MSGFILTER, ModalMessageHookProc, nullptr, GetCurrentThreadId()));
    const ScopedValue modal(s_modalDialog, this);
    const LPARAM dialog = reinterpret_cast<LPARAM>(this);
    if (layout) return DialogBoxIndirectParamW(GetAppInstance(), layout, owner, FrameworkDialogProc, dialog);
    return DialogBoxParamW(GetAppInstance(), MAKEINTRESOURCEW(m_templateId), owner, FrameworkDialogProc, dialog);
}

bool CDialog::CreateModeless(const HWND parent)
{
    if (m_hWnd) return false;
    return CreateDialogParamW(GetAppInstance(), MAKEINTRESOURCEW(m_templateId), parent,
        FrameworkDialogProc, reinterpret_cast<LPARAM>(this)) != nullptr;
}

bool CDialog::PreprocessMessage(MSG* pMsg)
{
    if (pMsg != nullptr && pMsg->message == WM_KEYDOWN && pMsg->wParam == 'C' && IsKeyDown(VK_CONTROL))
    {
        if (const auto point = GetClientCursorPos())
        {
            if (const auto control = ChildWindowFromPoint(*point, CWP_SKIPINVISIBLE);
                control != nullptr && control.Handle() != m_hWnd && IsWindowClass(control, WC_STATIC))
            {
                if (const std::wstring value = control.GetText();
                    !value.empty() && CopyTextToClipboard(value)) return true;
            }
        }
    }

    return CWnd::PreprocessMessage(pMsg);
}

HBRUSH CDialog::OnCtlColor(CDC* pDC, WindowRef, const UINT nCtlColor)
{
    const HBRUSH brush = DarkMode::OnCtlColor(pDC, nCtlColor);
    return brush ? brush : reinterpret_cast<HBRUSH>(CallDefaultHandler());
}

std::optional<std::wstring> CDialog::PickFolder(WindowRef parent)
{
    auto folders = PickFolders(parent, false);
    return folders.empty() ? std::nullopt : std::optional(std::move(folders.front()));
}

std::vector<std::wstring> CDialog::PickFolders(WindowRef parent, const bool multiSelect)
{
    CComPtr<IFileOpenDialog> dialog;
    DWORD options = 0;
    if (FAILED(dialog.CoCreateInstance(CLSID_FileOpenDialog)) || FAILED(dialog->GetOptions(&options)) ||
        FAILED(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_DONTADDTORECENT |
            (multiSelect ? FOS_ALLOWMULTISELECT : 0))) ||
        FAILED(dialog->SetTitle(L"WinDirStat")) || FAILED(dialog->Show(GetDialogOwner(parent)))) return {};

    CComPtr<IShellItemArray> results;
    DWORD count = 0;
    if (FAILED(dialog->GetResults(&results)) || FAILED(results->GetCount(&count))) return {};

    std::vector<std::wstring> folders;
    folders.reserve(count);
    for (DWORD i = 0; i < count; ++i)
    {
        CComPtr<IShellItem> result;
        CComHeapPtr<wchar_t> path;
        if (FAILED(results->GetItemAt(i, &result)) ||
            FAILED(result->GetDisplayName(SIGDN_FILESYSPATH, &path)) || path == nullptr) return {};
        folders.emplace_back(path);
    }
    return folders;
}

std::optional<COLORREF> CDialog::PickColor(const COLORREF initial, WindowRef parent)
{
    static COLORREF custom[16]{};
    CHOOSECOLORW dialog{ .lStructSize = sizeof(CHOOSECOLORW) };
    dialog.hwndOwner = GetDialogOwner(parent);
    dialog.rgbResult = initial;
    dialog.lpCustColors = custom;
    dialog.Flags = CC_FULLOPEN | CC_RGBINIT | CC_ANYCOLOR;
    if (!ChooseColorW(&dialog)) return std::nullopt;
    return dialog.rgbResult;
}
