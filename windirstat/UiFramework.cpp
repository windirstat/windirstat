// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"

bool PreTranslateWindowTree(const HWND stop, MSG* message)
{
    for (HWND window = message->hwnd; window != nullptr; window = GetParent(window))
    {
        if (CWnd* target = CWnd::FindAttached(window); target && target->PreprocessMessage(message)) return true;
        if (window == stop) break;
    }
    return false;
}

void RunTaskWithUiUpdates(const std::function<void()>& task)
{
    CWnd* const mainWindow = GetMainWindow();
    if (mainWindow == nullptr || GetWindowThreadProcessId(mainWindow->m_hWnd, nullptr) != GetCurrentThreadId())
    {
        task();
        return;
    }

    std::exception_ptr error;
    std::jthread worker([&]
    {
        try { task(); }
        catch (...) { error = std::current_exception(); }
    });

    WaitForHandleWithUiUpdates(worker.native_handle());
    worker.join();
    if (error) std::rethrow_exception(error);
}

bool WaitForHandleWithUiUpdates(const HANDLE handle) noexcept
{
    // Service paints and synchronous worker callbacks while leaving scan and close commands in the message queue.
    std::optional<int> quitCode;
    DWORD result;
    while ((result = MsgWaitForMultipleObjectsEx(1, &handle, INFINITE,
        QS_PAINT | QS_SENDMESSAGE, MWMO_INPUTAVAILABLE)) == WAIT_OBJECT_0 + 1)
    {
        MSG message{};
        while (PeekMessageW(&message, nullptr, WM_PAINT, WM_PAINT, PM_REMOVE))
        {
            if (message.message == WM_QUIT) quitCode = static_cast<int>(message.wParam);
            else DispatchMessageW(&message);
        }
    }
    if (quitCode) PostQuitMessage(*quitCode);
    return result == WAIT_OBJECT_0;
}

// -----------------------------------------------------------------------------
//  Message dispatch
// -----------------------------------------------------------------------------
MessageResult CCmdTarget::RouteControl(const UINT message, const UINT code, const UINT id, const LPARAM data,
    const bool execute)
{
    for (auto table = GetRoutes(); table != nullptr; table = table->base)
    {
        for (const auto& entry : table->entries)
        {
            if (entry.message != message || entry.code != code || id < entry.firstId || id > entry.lastId) continue;
            if (!execute) return 0;
            if (const auto result = entry.invoke(*this, message, id, data)) return result;
        }
    }
    return {};
}

bool CCmdTarget::RouteCommand(const UINT id, const int code, CCmdUI* state, const bool execute)
{
    return RouteControl(WM_COMMAND, static_cast<UINT>(code), id, reinterpret_cast<LPARAM>(state), execute).has_value();
}

MessageResult CWnd::RouteWindowMessage(const UINT msg, const WPARAM wParam, const LPARAM lParam)
{
    switch (msg)
    {
    case WM_NULL:
    case WM_CTLCOLOR:
        return {};
    case WM_SETCURSOR:
        if (!g_waitCursorActive) break;
        SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        return TRUE;
    case WM_COMMAND:
        return OnCommand(wParam, lParam) ? MessageResult(0) : std::nullopt;
    case WM_NOTIFY:
        return OnNotify(wParam, lParam);
    case WM_DRAWITEM:
        if (auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(lParam); item && item->CtlType != ODT_MENU)
        {
            if (CWnd* child = FindAttached(item->hwndItem))
            {
                child->DrawItem(item);
                return TRUE;
            }
        }
        break;
    }

    // Match the control color family together, passing the original message to the handler.
    const UINT key = msg >= WM_CTLCOLORMSGBOX && msg <= WM_CTLCOLORSTATIC ? WM_CTLCOLOR : msg;
    for (auto table = GetRoutes(); table != nullptr; table = table->base)
    {
        for (const auto& entry : table->entries)
        {
            if (entry.message != key) continue;
            if (const auto result = entry.invoke(*this, msg, wParam, lParam)) return result;
        }
    }
    return {};
}

bool CWnd::OnCommand(const WPARAM wParam, const LPARAM lParam)
{
    const UINT id = LOWORD(wParam);
    const int code = lParam == 0 ? CommandCode : HIWORD(wParam);
    if (lParam != 0)
    {
        // Let controls handle their own notifications even if they have no command ID.
        CWnd* child = FindAttached(reinterpret_cast<HWND>(lParam));
        if (child && child != this && child->RouteControl(WM_COMMAND, code, ReflectedId, 0)) return true;
    }
    if (id == 0) return false;

    if (lParam == 0)
    {
        CCmdUI state{ id };
        if (RouteCommand(id, UpdateCode, &state) && !state.enabled) return true;
    }
    return RouteCommand(id, code, nullptr);
}

MessageResult CWnd::OnNotify(WPARAM, const LPARAM lParam)
{
    const auto* notification = reinterpret_cast<NMHDR*>(lParam);
    if (!notification) return {};

    // A reflected handler can decline a notification and let the parent handle it.
    if (CWnd* child = FindAttached(notification->hwndFrom); child && child != this)
        if (const auto result = child->RouteControl(WM_NOTIFY, notification->code, ReflectedId, lParam)) return result;

    const UINT id = static_cast<UINT>(notification->idFrom);
    if (id == ReflectedId) return {};
    return RouteControl(WM_NOTIFY, notification->code, id, lParam);
}

// -----------------------------------------------------------------------------
//  Command state
// -----------------------------------------------------------------------------
CCmdUI CCmdTarget::GetCommandState(const UINT id)
{
    CCmdUI state{ id };
    if (!RouteCommand(id, UpdateCode, &state))
        state.enabled = RouteCommand(id, CommandCode, nullptr, false);
    return state;
}

void CCmdTarget::UpdateMenuCommands(MenuRef menu)
{
    // Recompute availability even when an update handler only supplies a check mark.
    for (int i = 0; i < menu.GetItemCount(); ++i)
    {
        const UINT id = menu.GetItemId(i);
        if (id == 0 || id == static_cast<UINT>(-1)) continue;   // separator / popup
        const auto state = GetCommandState(id);
        menu.SetItemEnabled(i, state.enabled);
        if (state.checked)
            CheckMenuItem(menu.Handle(), i, MF_BYPOSITION | (*state.checked ? MF_CHECKED : MF_UNCHECKED));
        if (!state.radio) continue;

        MENUITEMINFOW info{ .cbSize = sizeof(info), .fMask = MIIM_FTYPE };
        if (!menu.GetItemInfo(i, &info) || (info.fType & MFT_RADIOCHECK) != 0) continue;
        info.fMask |= MIIM_CHECKMARKS;
        info.fType |= MFT_RADIOCHECK;
        menu.SetItemInfo(i, &info);
    }
}

LPCWSTR RegisterWindowClass(UINT classStyle, HCURSOR hCursor, HBRUSH hbrBackground, HICON hIcon)
{
    static std::set<std::wstring, std::less<>> registered;
    wchar_t name[160];
    swprintf_s(name, L"WdsWindow.%x.%p.%p.%p", classStyle, hCursor, hbrBackground, hIcon);
    if (const auto it = registered.find(name); it != registered.end()) return it->c_str();
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = classStyle;
    wc.lpfnWndProc = FrameworkWindowProc;
    wc.hInstance = GetAppInstance();
    wc.hCursor = hCursor ? hCursor : LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = hbrBackground;
    wc.hIcon = hIcon;
    wc.lpszClassName = name;
    ::RegisterClassExW(&wc);
    return registered.emplace(name).first->c_str();
}

bool WindowRef::CopyTextToClipboard(const std::wstring_view text) const
{
    if (!OpenClipboard(m_hWnd)) return false;
    struct ClipboardGuard final { ~ClipboardGuard() { CloseClipboard(); } } guard;
    if (!EmptyClipboard() || text.size() >= std::numeric_limits<size_t>::max() / sizeof(wchar_t)) return false;

    const SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);
    SmartPointer data(GlobalFree, GlobalAlloc(GMEM_MOVEABLE, bytes));
    if (!data.IsValid()) return false;

    auto* buffer = static_cast<wchar_t*>(GlobalLock(data));
    if (buffer == nullptr) return false;

    if (!text.empty()) std::memcpy(buffer, text.data(), text.size() * sizeof(wchar_t));
    buffer[text.size()] = L'\0';
    GlobalUnlock(data);
    if (!SetClipboardData(CF_UNICODETEXT, data)) return false;
    data.Detach(); // The clipboard owns the allocation after a successful transfer.
    return true;
}

void WindowRef::CenterWindow()
{
    HWND hParent = ::GetParent(m_hWnd);
    if (hParent != nullptr && ::IsIconic(hParent)) hParent = nullptr; // If the parent is minimized, center relative to the desktop instead

    const HWND hTargetWnd = hParent ? hParent : m_hWnd; // Use the parent window if available, otherwise use the dialog itself for centering
    if (hParent == nullptr) hParent = ::GetDesktopWindow(); // If no parent is available, use the desktop window as the parent for centering

    CRect rcParent{}, rcWnd{};
    // Get the dimensions of the parent window and the dialog window
    if (!::GetWindowRect(hParent, &rcParent) || !::GetWindowRect(m_hWnd, &rcWnd)) return;

    // Calculate the x and y coordinates for centering the dialog within the parent window
    LONG x = rcParent.left + (rcParent.Width() - rcWnd.Width()) / 2;
    LONG y = rcParent.top + (rcParent.Height() - rcWnd.Height()) / 2;

    // If the dialog is larger than the parent window, adjust the position to ensure it is fully visible
    if (const CRect viewport = GetWorkArea(hTargetWnd); !viewport.IsEmpty())
    {
        x = std::clamp<LONG>(x, viewport.left, std::max<LONG>(viewport.left, viewport.right - rcWnd.Width()));
        y = std::clamp<LONG>(y, viewport.top, std::max<LONG>(viewport.top, viewport.bottom - rcWnd.Height()));
    }

    ::SetWindowPos(m_hWnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}
