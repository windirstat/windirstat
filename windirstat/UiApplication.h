// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "UiControls.h"

inline HWND GetDialogOwner(WindowRef parent = {}) noexcept
{
    HWND hOwner = parent != nullptr ? parent.Handle() : GetActiveWindow();
    if (hOwner == nullptr)
    {
        if (const CWnd* pMainWnd = GetMainWindow()) hOwner = pMainWnd->Handle();
    }
    if (hOwner == nullptr) return nullptr;

    if (const HWND hRoot = GetAncestor(hOwner, GA_ROOT); hRoot != nullptr) hOwner = hRoot;
    if (const HWND hPopup = GetLastActivePopup(hOwner);
        hPopup != nullptr && IsWindowVisible(hPopup) && IsWindowEnabled(hPopup))
    {
        hOwner = hPopup;
    }
    return hOwner;
}

// -----------------------------------------------------------------------------
//  CDialog / CDialog + DDX
// -----------------------------------------------------------------------------
INT_PTR CALLBACK FrameworkDialogProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
bool PreTranslateWindowTree(HWND stop, MSG* message);

inline thread_local std::vector<CWnd*> g_modalPreTranslateStack;
inline thread_local HHOOK g_modalPreTranslateHook = nullptr;

inline LRESULT CALLBACK ModalMessageHookProc(const int code, const WPARAM wParam, const LPARAM lParam)
{
    if (code >= 0 && lParam != 0 && !g_modalPreTranslateStack.empty())
    {
        const auto pMsg = reinterpret_cast<MSG*>(lParam);
        if (const CWnd* pDlg = g_modalPreTranslateStack.back();
            pDlg != nullptr && pDlg->Handle() != nullptr &&
            pMsg->hwnd != nullptr &&
            (pMsg->hwnd == pDlg->m_hWnd || pDlg->IsChild(pMsg->hwnd)) &&
            PreTranslateWindowTree(pDlg->m_hWnd, pMsg))
        {
            return true;
        }
    }

    return CallNextHookEx(g_modalPreTranslateHook, code, wParam, lParam);
}

class CDialog : public MessageTarget<CDialog, CWnd>
{
public:
    enum class FilePickerMode : char { Open, Save };

    explicit CDialog(const UINT nIDTemplate, WindowRef parent = {}) : m_nIDTemplate(nIDTemplate), m_parent(parent) {}

    static std::optional<std::wstring> PickFile(FilePickerMode mode, std::wstring filter, WindowRef parent = nullptr);
    static std::optional<std::wstring> PickFolder(WindowRef parent = nullptr);
    static std::vector<std::wstring> PickFolders(WindowRef parent = nullptr, bool multiSelect = true);
    static std::optional<COLORREF> PickColor(COLORREF initial, WindowRef parent = nullptr);

    virtual INT_PTR ShowModal() { return ShowModalTemplate(); }

    INT_PTR ShowModalTemplate(const DLGTEMPLATE* layout = nullptr)
    {
        if (m_hWnd != nullptr) return -1;
        struct ModalPreTranslateScope final
        {
            explicit ModalPreTranslateScope(CWnd* dialog)
            {
                if (g_modalPreTranslateHook == nullptr)
                    g_modalPreTranslateHook = SetWindowsHookExW(WH_MSGFILTER,
                        ModalMessageHookProc, nullptr, GetCurrentThreadId());
                g_modalPreTranslateStack.push_back(dialog);
            }
            ~ModalPreTranslateScope()
            {
                if (!g_modalPreTranslateStack.empty()) g_modalPreTranslateStack.pop_back();
                if (!g_modalPreTranslateStack.empty() || g_modalPreTranslateHook == nullptr) return;
                UnhookWindowsHookEx(g_modalPreTranslateHook);
                g_modalPreTranslateHook = nullptr;
            }
            ModalPreTranslateScope(const ModalPreTranslateScope&) = delete;
            ModalPreTranslateScope& operator=(const ModalPreTranslateScope&) = delete;
        };

        const HWND hParent = GetDialogOwner(m_parent);
        struct OwnerEnableScope final
        {
            HWND window; bool enabled;
            ~OwnerEnableScope() { if (IsWindow(window)) ::EnableWindow(window, enabled); }
        } ownerEnable{ hParent, hParent != nullptr && ::IsWindowEnabled(hParent) };
        const ModalPreTranslateScope modalPreTranslate(this);
        const LPARAM dialog = reinterpret_cast<LPARAM>(static_cast<CWnd*>(this));
        return layout != nullptr ? DialogBoxIndirectParamW(GetAppInstance(), layout, hParent,
            FrameworkDialogProc, dialog) : DialogBoxParamW(GetAppInstance(), MAKEINTRESOURCEW(m_nIDTemplate),
            hParent, FrameworkDialogProc, dialog);
    }

    bool PreprocessMessage(MSG* pMsg) override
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

    UINT  m_nIDTemplate = 0;
    WindowRef m_parent;
};

inline INT_PTR CALLBACK FrameworkDialogProc(HWND hWnd, const UINT msg, const WPARAM wParam, const LPARAM lParam)
{
    // Make CurrentMessage()/the WM_CTLCOLOR thunk see the real message (needed for
    // dark-mode OnCtlColor, which derives the control type from the current message).
    const ScopedValue currentMessage(g_currentMsg, MakeMessageSnapshot(hWnd, msg, wParam, lParam));

    if (msg == WM_INITDIALOG)
    {
        const auto pDlg = static_cast<CDialog*>(reinterpret_cast<CWnd*>(lParam));
        if (pDlg == nullptr) return false;

        const bool destroyOnFailure = (GetWindowLongPtrW(hWnd, GWL_STYLE) & WS_CHILD) != 0;

        const auto abortDialog = [destroyOnFailure, hWnd]
            {
                if (destroyOnFailure) DestroyWindow(hWnd);
                else EndDialog(hWnd, -1);
            };
        if (!pDlg->Attach(hWnd))
        {
            abortDialog();
            return false;
        }

        try
        {
            pDlg->InitializeLayout();
            const bool result = pDlg->OnInitDialog();
            RemovePropW(hWnd, DialogSizeDeficitProperty);
            return result;
        }
        catch (...)
        {
            abortDialog();
            return false;
        }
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
