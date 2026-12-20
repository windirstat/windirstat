// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include "PageShared.h"
#include "FileCategories.h"

//
// CPageCategories. "Settings" property page "Categories".
//
class CPageCategories final : public MessageTarget<CPageCategories, CSettingsPage>
{
public:
    enum : std::uint8_t { IDD = IDD_PAGE_CATEGORIES };

    CPageCategories();
    ~CPageCategories() override = default;

protected:
    void InitializePage() override;
    std::optional<ValidationError> PrepareSettings() override;

    bool HasCurrent() const noexcept { return m_current >= 0 && std::cmp_less(m_current, m_categories.size()); }
    void FillList(int selection);
    void SelectCategory(int index);
    void CurrentToDialog();
    void DialogToCurrent();
    void UpdateListLabels();
    void OnTimer(UINT_PTR id);
    void RefreshControls() override;
    std::wstring UniqueNewName() const;

    static constexpr std::array CheckboxBindings
    {
        &COptions::GroupByCategory,
    };

    std::vector<FileCategories::Category> m_categories;
    int m_current = -1;
    bool m_updating = false;
    static constexpr UINT_PTR ScanTimer = 1;

    CListBox m_list;
    CEdit m_name;
    CEdit m_extensions;

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnGroupChanged() { SetModified(); }
    void OnListSelChange();
    void OnNameChange();
    void OnExtensionsChange();
    void OnAdd();
    void OnRemove();
    void OnReset();
};

inline std::span<const RouteEntry> CPageCategories::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnTimer>(WM_TIMER),
        Route::Control<&OnGroupChanged>(BN_CLICKED, IDC_CATEGORY_GROUP),
        Route::Control<&OnListSelChange>(LBN_SELCHANGE, IDC_CATEGORY_LIST),
        Route::Control<&OnNameChange>(EN_CHANGE, IDC_CATEGORY_NAME),
        Route::Control<&OnExtensionsChange>(EN_CHANGE, IDC_CATEGORY_EXTENSIONS),
        Route::Control<&OnAdd>(BN_CLICKED, IDC_CATEGORY_ADD),
        Route::Control<&OnRemove>(BN_CLICKED, IDC_CATEGORY_REMOVE),
        Route::Control<&OnReset>(BN_CLICKED, IDC_CATEGORY_RESET),
    };
    return entries;
}
