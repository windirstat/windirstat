// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "PageCategories.h"

CPageCategories::CPageCategories() : MessageTarget(IDD, L"IDS_PAGE_CATEGORIES_TITLE") {}

void CPageCategories::InitializePage()
{
    m_list.SubclassDlgItem(IDC_CATEGORY_LIST, this);
    m_list.FitItemHeight();
    m_name.SubclassDlgItem(IDC_CATEGORY_NAME, this);
    m_extensions.SubclassDlgItem(IDC_CATEGORY_EXTENSIONS, this);

    LoadBinds(CheckboxBindings);
    m_categories = FileCategories::Load(COptions::FileTypeCategories);
    FillList(0);

    // A running scan reads the categories while it totals extensions, so they are not edited during one
    if (CWinDirStatModel::Get()->IsScanRunning())
    {
        for (const UINT id : { IDC_CATEGORY_GROUP, IDC_CATEGORY_LIST, IDC_CATEGORY_ADD, IDC_CATEGORY_REMOVE,
            IDC_CATEGORY_RESET, IDC_CATEGORY_NAME, IDC_CATEGORY_EXTENSIONS }) GetDlgItem(id).EnableWindow(FALSE);
        m_locked = true;
    }
}

void CPageCategories::FillList(const int selection)
{
    m_list.ResetContent();
    for (const auto& category : m_categories) m_list.AddString(FileCategories::DisplayName(category.name));
    SelectCategory(m_categories.empty() ? -1 : std::clamp(selection, 0, static_cast<int>(m_categories.size()) - 1));
}

void CPageCategories::SelectCategory(const int index)
{
    m_list.SetCurSel(index);
    m_current = index;
    if (!HasCurrent()) m_current = -1;
    CurrentToDialog();
}

void CPageCategories::CurrentToDialog()
{
    const ScopedValue updating(m_updating, true);
    SetText(IDC_CATEGORY_NAME, HasCurrent() ? FileCategories::DisplayName(m_categories[m_current].name) : L"");
    SetText(IDC_CATEGORY_EXTENSIONS, HasCurrent() ?
        FileCategories::FormatExtensions(m_categories[m_current].extensions) : L"");
    UpdateControlStatus();
}

// Edits notify on each change, but a multiline edit does not notify for programmatic text, so the
// dialog is also read back before switching categories and before applying, as the Cleanups page does
void CPageCategories::DialogToCurrent()
{
    if (!HasCurrent()) return;

    auto& category = m_categories[m_current];
    std::wstring name = GetText(IDC_CATEGORY_NAME);
    TrimString(name);

    // A built-in category keeps its translatable key while it shows the built-in name, also when
    // that name is typed back after an edit; anything else is stored as typed
    if (name != FileCategories::DisplayName(category.name))
    {
        const auto& defaults = FileCategories::Defaults();
        const auto match = std::ranges::find_if(defaults,
            [&](const auto& builtIn) { return FileCategories::DisplayName(builtIn.name) == name; });
        category.name = match != defaults.end() ? match->name : std::move(name);
    }
    category.extensions = FileCategories::ParseExtensions(GetText(IDC_CATEGORY_EXTENSIONS));
}

void CPageCategories::UpdateListRow()
{
    if (!HasCurrent()) return;

    const ScopedValue updating(m_updating, true);
    m_list.DeleteString(m_current);
    m_list.InsertString(m_current, FileCategories::DisplayName(m_categories[m_current].name));
    m_list.SetCurSel(m_current);
}

void CPageCategories::UpdateControlStatus()
{
    if (m_locked) return;

    // An empty list would be saved like the defaults, so the last category cannot be removed
    const std::pair<UINT, bool> states[] = {
        { IDC_CATEGORY_REMOVE, HasCurrent() && m_categories.size() > 1 },
        { IDC_CATEGORY_NAME, HasCurrent() },
        { IDC_CATEGORY_EXTENSIONS, HasCurrent() },
        { IDC_CATEGORY_RESET, !FileCategories::IsDefault(m_categories) } };
    for (const auto& [id, enabled] : states)
    {
        // Disabling the focused button would leave the keyboard without a focus target
        if (!enabled && ::GetFocus() == GetDlgItem(id).Handle()) m_list.SetFocus();
        GetDlgItem(id).EnableWindow(enabled);
    }
}

void CPageCategories::OnListSelChange()
{
    if (m_updating) return;
    const int selection = m_list.GetCurSel();
    // The row text already follows each edit of the name, so only the edits need saving
    DialogToCurrent();
    SelectCategory(selection);
}

void CPageCategories::OnNameChange()
{
    if (m_updating || !HasCurrent()) return;

    DialogToCurrent();
    UpdateListRow();
    UpdateControlStatus();
    SetModified();
}

void CPageCategories::OnExtensionsChange()
{
    if (m_updating || !HasCurrent()) return;

    DialogToCurrent();
    UpdateControlStatus();
    SetModified();
}

std::wstring CPageCategories::UniqueNewName() const
{
    const std::wstring base = Localization::Lookup(IDS_PAGE_CATEGORIES_NEW);
    const auto taken = [this](const std::wstring& name)
    {
        return std::ranges::any_of(m_categories, [&](const auto& category)
        {
            return _wcsicmp(FileCategories::DisplayName(category.name).c_str(), name.c_str()) == 0;
        });
    };

    std::wstring name = base;
    for (int suffix = 2; taken(name); ++suffix) name = std::format(L"{} {}", base, suffix);
    return name;
}

void CPageCategories::OnAdd()
{
    DialogToCurrent();
    m_categories.push_back({ UniqueNewName(), {} });
    FillList(static_cast<int>(m_categories.size()) - 1);
    m_name.SetFocus();
    m_name.SetSel(0, -1);
    SetModified();
}

void CPageCategories::OnRemove()
{
    if (!HasCurrent() || m_categories.size() <= 1) return;

    m_categories.erase(m_categories.begin() + m_current);
    // Removing the last row selects the predecessor, or clears selection when the list is empty
    FillList(m_current);
    SetModified();
}

void CPageCategories::OnReset()
{
    m_categories = FileCategories::Defaults();
    FillList(0);
    SetModified();
}

std::optional<CPropertyPage::ValidationError> CPageCategories::PrepareSettings()
{
    if (m_locked) return {};
    DialogToCurrent();

    // Names must stay distinguishable from each other and from the implicit Other group, and each
    // extension can belong to one category so that every file has exactly one place in the list
    std::wstring other = FileCategories::DisplayName(std::wstring(FileCategories::OtherKey));
    _wcslwr_s(other.data(), other.size() + 1);
    std::unordered_set<std::wstring> names;
    std::unordered_map<std::wstring, size_t> owners;
    for (const auto [index, category] : std::views::enumerate(m_categories))
    {
        // The shown name is checked too, since a typed key such as IDS_CATEGORY_ shows as something else
        std::wstring display = FileCategories::DisplayName(category.name);
        const bool valid = FileCategories::IsValidName(category.name) && FileCategories::IsValidName(display);
        _wcslwr_s(display.data(), display.size() + 1);

        if (!valid || display == other || !names.insert(display).second)
        {
            SelectCategory(static_cast<int>(index));
            return ValidationError{ m_name.Handle(), Localization::Lookup(IDS_PAGE_CATEGORIES_INVALID_NAME) };
        }

        for (const auto& extension : category.extensions)
        {
            const auto [owner, inserted] = owners.try_emplace(extension, static_cast<size_t>(index));
            if (inserted) continue;

            SelectCategory(static_cast<int>(index));
            return ValidationError{ m_extensions.Handle(), Localization::Format(
                IDS_PAGE_CATEGORIES_DUPLICATE_EXTENSIONss, extension,
                FileCategories::DisplayName(m_categories[owner->second].name)) };
        }
    }

    auto checkboxes = ReadBinds(CheckboxBindings).value();
    auto entries = FileCategories::Save(m_categories);
    const bool categoriesChanged = entries != COptions::FileTypeCategories.Obj();
    if (!categoriesChanged && !checkboxes[0].Changed()) return {};

    StageBinds(checkboxes);
    Stage(COptions::FileTypeCategories, std::move(entries));
    const bool regroup = COptions::GroupByCategory || checkboxes[0].Changed();
    StageEffect([regroup]
    {
        // Regroup the loaded results in place when the change is visible in them
        if (regroup && CWinDirStatModel::Get()->IsScanSettled()) CMainFrame::Get()->RegroupExtensions();
    });
    return {};
}
