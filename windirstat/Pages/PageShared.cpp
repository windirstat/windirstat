// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "PageShared.h"
#include "MainFrame.h"

CSettingsPage::CSettingsPage(const UINT templateId, const std::wstring_view title) :
    MessageTarget(templateId, title) {}

bool CSettingsPage::OnInitDialog()
{
    if (!CPropertyPage::OnInitDialog()) return false;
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

void CSettingsPage::SetModified(const bool changed)
{
    // Loading controls may emit change notifications before the page is ready.
    if (m_initialized || !changed) CPropertyPage::SetModified(changed);
}

bool CSettingsPage::OnEraseBkgnd(CDC* pDC)
{
    const int color = DarkMode::IsDarkModeActive() ? COLOR_WINDOW : COLOR_BTNFACE;
    pDC->FillSolidRect(GetClientRect(), DarkMode::SystemColor(color));
    return true;
}

std::optional<CPropertyPage::ValidationError> CSettingsPage::PrepareApply()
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

std::optional<CPropertyPage::ValidationError> CSettingsPage::ReadInteger(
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

std::optional<CPropertyPage::ValidationError> CSettingsPage::ReadSelection(
    const UINT control, int& value, const int minimum, const int maximum) const
{
    value = GetComboSelection(control);
    if (value < minimum || value > maximum)
        return ValidationError{ GetDlgItem(control).Handle(), TranslateError(ERROR_INVALID_DATA) };
    return {};
}

std::optional<CPropertyPage::ValidationError> CSettingsPage::ValidateRegex(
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
