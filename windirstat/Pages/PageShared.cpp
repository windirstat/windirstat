// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "PageShared.h"
#include "PageAdvanced.h"
#include "PageCategories.h"
#include "PageFiltering.h"
#include "PageCleanups.h"
#include "PageFileTree.h"
#include "PageTreeMap.h"
#include "PagePermissions.h"
#include "PageGeneral.h"
#include "PagePrompts.h"

static constexpr UINT ID_APPLY_NOW = 0x3021;
static constexpr int sheetMargin = 10;
static constexpr int sheetTabHeight = 22;
static constexpr int sheetTabGap = 4;
static constexpr int sheetButtonHeight = 26;
static constexpr int sheetButtonGap = 8;

void CSettingsPage::InitializeLayout()
{
    // Size every page and the surrounding sheet at the same scale, including pages created on first use.
    const HWND sheet = ::GetParent(m_hWnd);
    const CRect page = GetWindowRect();
    constexpr int extraHeight = 2 * sheetMargin + sheetTabHeight + sheetTabGap + sheetButtonGap + sheetButtonHeight;
    FitDialogFont(sheet, page.Width() + ScaleForScreenDpi(2 * sheetMargin, sheet),
        page.Height() + ScaleForScreenDpi(extraHeight, sheet));
    CDialog::InitializeLayout();
}

bool CSettingsPage::OnInitDialog()
{
    Localization::UpdateDialogs(*this);

    InitializePage();
    AdjustControls();
    m_initialized = true;
    return true;
}

void CSettingsPage::AdjustControls()
{
    DarkMode::AdjustControls(Handle());
}

void CSettingsPage::SetModified()
{
    // Loading controls may emit change notifications before the page is ready.
    if (m_initialized) GetParent().GetDlgItem(ID_APPLY_NOW).EnableWindow(true);
}

bool CSettingsPage::OnEraseBkgnd(CDC* pDC)
{
    const int color = DarkMode::IsDarkModeActive() ? COLOR_WINDOW : COLOR_BTNFACE;
    pDC->FillSolidRect(GetClientRect(), DarkMode::SystemColor(color));
    return true;
}

std::optional<CSettingsPage::ValidationError> CSettingsPage::PrepareApply()
{
    // Drop drafts from any previous validation attempt before reading the controls again.
    m_pending.clear();
    m_effects.clear();
    return PrepareSettings();
}

void CSettingsPage::CommitApply()
{
    for (auto& commit : m_pending) commit();
    m_pending.clear();
}

void CSettingsPage::AfterApply()
{
    for (auto& effect : m_effects) effect();
    m_effects.clear();
}

std::optional<CSettingsPage::ValidationError> CSettingsPage::ReadInteger(
    const UINT control, int& value, const int minimum, const int maximum) const
{
    const std::wstring text = GetText(control);
    wchar_t* end = nullptr;
    const long long parsed = std::wcstoll(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != L'\0' || parsed < minimum || parsed > maximum)
        return ValidationError{ ::GetDlgItem(Handle(), control),
            std::format(L"{}\n[{}, {}]", TranslateError(ERROR_INVALID_DATA), minimum, maximum) };
    value = static_cast<int>(parsed);
    return {};
}

std::optional<CSettingsPage::ValidationError> CSettingsPage::ReadSelection(
    const UINT control, int& value, const int minimum, const int maximum) const
{
    value = GetComboSelection(control);
    if (value < minimum || value > maximum)
        return ValidationError{ GetDlgItem(control).Handle(), TranslateError(ERROR_INVALID_DATA) };
    return {};
}

std::optional<CSettingsPage::ValidationError> CSettingsPage::ValidateRegex(
    const UINT control, const std::wstring& pattern) const
{
    if (pattern.empty()) return {};
    try { const std::wregex expression(pattern, std::regex::icase | std::regex::optimize); }
    catch (const std::regex_error&)
    {
        return ValidationError{ ::GetDlgItem(Handle(), control),
            Localization::Lookup(IDS_PAGE_FILTERING_INVALID_FILTER) + L" " + pattern };
    }
    return {};
}

CSettingsSheet::CSettingsSheet(const int initialPage, const bool refreshOnFilteringChange)
    : MessageTarget(0)
    , m_pages{{
        { IDS_PAGE_GENERAL_TITLE, [] { return std::make_unique<CPageGeneral>(); } },
        { IDS_PAGE_FILTERING_TITLE, [refreshOnFilteringChange]
        {
            return std::make_unique<CPageFiltering>(refreshOnFilteringChange);
        } },
        { IDS_PAGE_TREELIST_TITLE, [] { return std::make_unique<CPageFileTree>(); } },
        { IDS_PAGE_GRAPHS_TITLE, [] { return std::make_unique<CPageTreeMap>(); } },
        { IDS_PAGE_CATEGORIES_TITLE, [] { return std::make_unique<CPageCategories>(); } },
        { IDS_PAGE_PERMS_TITLE, [] { return std::make_unique<CPagePermissions>(); } },
        { IDS_PAGE_CLEANUPS_TITLE, [] { return std::make_unique<CPageCleanups>(); } },
        { IDS_PAGE_PROMPTS_TITLE, [] { return std::make_unique<CPagePrompts>(); } },
        { IDS_PAGE_ADVANCED_TITLE, [] { return std::make_unique<CPageAdvanced>(); } }
    }}
    , m_initialPage(initialPage >= 0 ? initialPage : COptions::ConfigPage.Obj())
{
}

bool CSettingsSheet::ShowSettings(const int initialPage, const bool refreshOnFilteringChange)
{
    CSettingsSheet sheet(initialPage, refreshOnFilteringChange);
    alignas(DWORD) static constexpr struct
    {
        DLGTEMPLATE dialog;
        WORD menu, windowClass, title;
    } layout{{ WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN | DS_MODALFRAME | DS_CENTER,
        WS_EX_CONTROLPARENT, 0, 0, 0, 400, 300 }, 0, 0, 0};
    if (sheet.ShowModalTemplate(&layout.dialog) != -1 && sheet.m_currentPage >= 0)
        COptions::ConfigPage = sheet.m_currentPage;
    return sheet.m_restartApplication;
}

bool CSettingsSheet::PreprocessMessage(MSG* pMsg)
{
    if (!pMsg || pMsg->message != WM_KEYDOWN || m_currentPage < 0 || !IsKeyDown(VK_CONTROL) ||
        (pMsg->wParam != VK_TAB && pMsg->wParam != VK_PRIOR && pMsg->wParam != VK_NEXT))
        return CWnd::PreprocessMessage(pMsg);

    // Keep keyboard focus inside the page when switching from one of its controls.
    const auto& page = m_pages[m_currentPage].dialog;
    const bool moveFocus = page->HasFocus() || page->IsChild(::GetFocus());
    const bool previous = pMsg->wParam == VK_PRIOR || (pMsg->wParam == VK_TAB && IsKeyDown(VK_SHIFT));
    const int next = (m_currentPage + PageCount + (previous ? -1 : 1)) % PageCount;
    if (!SelectPage(next)) return CWnd::PreprocessMessage(pMsg);

    if (moveFocus)
    {
        const HWND nextPage = m_pages[next].dialog->Handle();
        if (const HWND firstTab = GetNextDlgTabItem(nextPage, nullptr, false))
            ::SendMessageW(nextPage, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(firstTab), true);
        else
            ::SetFocus(nextPage);
    }
    return true;
}

LRESULT CSettingsSheet::OnRequestedPageChanged(const WPARAM wParam, const LPARAM)
{
    const int requestedPage = static_cast<int>(wParam);
    if (const int previous = m_currentPage; !SelectPage(requestedPage) && previous >= 0)
        m_tab.SelectTab(previous, false);
    return 0;
}

std::span<const RouteEntry> CSettingsSheet::Routes()
{
    static constexpr std::array entries
    {
        Route::Command<&ApplyPages>(ID_APPLY_NOW),
        Route::Window<&OnRequestedPageChanged>(WM_WDS_TAB_CHANGED),
        Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
    };
    return entries;
}

bool CSettingsSheet::EnsurePageCreated(const int i)
{
    if (i < 0 || i >= PageCount) return false;

    auto& entry = m_pages[i];
    if (entry.dialog) return true;

    auto page = entry.create();
    if (!page->CreateModeless(m_hWnd)) return false;
    page->ModifyStyle(WS_POPUP | WS_CAPTION | WS_THICKFRAME | WS_DISABLED, WS_CHILD, SWP_FRAMECHANGED);
    page->ModifyStyleEx(0, WS_EX_CONTROLPARENT);

    entry.dialog = std::move(page);
    return true;
}

bool CSettingsSheet::SelectPage(const int active)
{
    if (!EnsurePageCreated(active)) return false;
    if (m_currentPage == active) return true;

    // Keep drafts on visited pages, changing visibility only for the two pages involved.
    if (m_currentPage >= 0)
    {
        auto& previous = m_pages[m_currentPage].dialog;
        previous->EnableWindow(false);
        previous->ShowWindow(SW_HIDE);
    }

    // Dialog traversal follows sibling Z-order, so the active page belongs immediately after the tab strip.
    auto& page = m_pages[active].dialog;
    page->EnableWindow(true);
    page->SetWindowPos(&m_tab, m_pageRect.left, m_pageRect.top,
        m_pageRect.Width(), m_pageRect.Height(), SWP_NOACTIVATE | SWP_SHOWWINDOW);
    m_currentPage = active;
    m_tab.SelectTab(active, false);
    return true;
}

void CSettingsSheet::ApplyPages(const UINT command)
{
    if (m_applying) return;
    const ScopedValue applying(m_applying, true);
    for (const auto [index, page] : std::views::enumerate(m_pages))
    {
        if (!page.dialog) continue;
        if (const auto error = page.dialog->PrepareApply())
        {
            SelectPage(static_cast<int>(index));
            ShowMessageBox(m_hWnd, error->message, Localization::Lookup(IDS_WINDIRSTAT_SETTINGS),
                MB_OK | MB_ICONWARNING);
            ::SetFocus(error->control);
            return;
        }
    }

    // Resolve a restart request before stopping the scan or committing any drafts.
    bool restart = false;
    if (m_restartRequest && (command == IDOK || !m_alreadyAsked))
    {
        const int result = ShowMessageBox(*this, Localization::Lookup(IDS_RESTART_REQUEST),
            wds::strWinDirStat, MB_YESNOCANCEL);
        if (result == IDCANCEL) return;
        m_alreadyAsked = result == IDNO;
        restart = result == IDYES;
    }

    // Commit all settings before running effects that depend on several pages.
    for (const auto& page : m_pages) if (page.dialog) page.dialog->BeforeApply();
    for (const auto& page : m_pages) if (page.dialog) page.dialog->CommitApply();
    GetDlgItem(ID_APPLY_NOW).EnableWindow(false);
    for (const auto& page : m_pages) if (page.dialog) page.dialog->AfterApply();

    // Apply all scan settings together, including freshly compiled filters.
    m_restartApplication = restart;
    auto* model = CWinDirStatModel::Get();
    if (std::exchange(m_rescan, false) && !restart && model->HasRootItem())
        model->StartScan(model->GetScanPathSpec());
    if (restart || command == IDOK) CloseModal(IDOK);
    else for (const auto& page : m_pages) if (page.dialog) page.dialog->RefreshControls();
}

bool CSettingsSheet::OnEraseBkgnd(CDC* pDC) const
{
    const int color = DarkMode::IsDarkModeActive() ? COLOR_WINDOW : COLOR_BTNFACE;
    pDC->FillSolidRect(GetClientRect(), DarkMode::SystemColor(color));
    return true;
}

bool CSettingsSheet::OnInitDialog()
{
    SetText(Localization::Lookup(IDS_WINDIRSTAT_SETTINGS));

    // All Settings templates have the same dimensions. Size the sheet from the requested page.
    const int initial = std::clamp(m_initialPage, 0, PageCount - 1);
    if (!EnsurePageCreated(initial))
    {
        CloseModal(-1);
        return false;
    }
    const CRect bounds = m_pages[initial].dialog->GetWindowRect();
    const int maxW = bounds.Width();
    const int maxH = bounds.Height();

    const int margin = ScaleForDpi(sheetMargin);
    const int tabH = ScaleForDpi(sheetTabHeight);
    const int tabGap = ScaleForDpi(sheetTabGap);
    const int btnW = ScaleForDpi(86);
    const int btnH = ScaleForDpi(sheetButtonHeight);
    const int btnGap = ScaleForDpi(sheetButtonGap);
    const int clientW = margin + maxW + margin;
    const int clientH = margin + tabH + tabGap + maxH + btnGap + btnH + margin;

    // Resize the sheet to fit
    RECT rcWin{ 0, 0, clientW, clientH };
    AdjustWindowRectEx(&rcWin, static_cast<DWORD>(GetStyle()), false,
        static_cast<DWORD>(GetWindowLongPtrW(m_hWnd, GWL_EXSTYLE)));
    SetWindowPos(nullptr, 0, 0, rcWin.right - rcWin.left, rcWin.bottom - rcWin.top,
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

    // Tab strip (label-only)
    const CRect tabRect(margin, margin, margin + maxW, margin + tabH);
    if (!m_tab.Create(tabRect, this, 0xCAFE, CTabControl::Style::Strip))
    {
        CloseModal(-1);
        return false;
    }
    for (const auto& page : m_pages) m_tab.AddTab(nullptr, page.title);

    // Position pages
    const int pageY = margin + tabH + tabGap;
    m_pageRect = CRect(margin, pageY, margin + maxW, pageY + maxH);

    // Buttons (bottom-right: OK, Cancel, Apply)
    const int btnY = pageY + maxH + btnGap;
    int bx = margin + maxW - 3 * btnW - 2 * btnGap;
    for (const auto& [id, text] : { std::pair{ IDOK, L"IDS_GENERIC_OK" },
        { IDCANCEL, L"IDS_GENERIC_CANCEL" }, { ID_APPLY_NOW, L"IDS_GENERIC_APPLY" } })
    {
        const DWORD style = id == IDOK ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON;
        const HWND button = CreateWindowExW(0, WC_BUTTONW, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style,
            bx, btnY, btnW, btnH, m_hWnd, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),
            GetAppInstance(), nullptr);
        ::SendMessageW(button, WM_SETFONT, reinterpret_cast<WPARAM>(GetAppFont(button)), true);
        if (id == ID_APPLY_NOW) ::EnableWindow(button, false);
        bx += btnW + btnGap;
    }

    SelectPage(initial);
    CenterWindow();
    Localization::UpdateDialogs(*this);
    DarkMode::AdjustControls(Handle());

    m_tab.SetFocus();
    return false;
}
