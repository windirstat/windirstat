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
}

void CPageCategories::OnTimer(const UINT_PTR id)
{
    if (id != ScanTimer || CWinDirStatModel::Get()->IsScanRunning()) return;
    ::KillTimer(Handle(), ScanTimer);
    RefreshControls();
}

void CPageCategories::FillList(const int selection)
{
    UpdateListLabels();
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
    RefreshControls();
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

void CPageCategories::UpdateListLabels()
{
    const ScopedValue updating(m_updating, true);
    m_list.ResetContent();
    for (const auto& label : FileCategories::Labels(m_categories)) m_list.AddString(label);
    if (HasCurrent()) m_list.SetCurSel(m_current);
}

void CPageCategories::RefreshControls()
{
    const bool editable = !CWinDirStatModel::Get()->IsScanRunning();
    if (!editable) SetTimer(ScanTimer, 100);

    // An empty list would be saved like the defaults, so the last category cannot be removed
    const std::pair<UINT, bool> states[] = {
        { IDC_CATEGORY_GROUP, true },
        { IDC_CATEGORY_LIST, true },
        { IDC_CATEGORY_ADD, true },
        { IDC_CATEGORY_REMOVE, HasCurrent() && m_categories.size() > 1 },
        { IDC_CATEGORY_NAME, HasCurrent() },
        { IDC_CATEGORY_EXTENSIONS, HasCurrent() },
        { IDC_CATEGORY_RESET, m_categories != FileCategories::Defaults() } };
    for (const auto& [id, enabled] : states)
    {
        // Disabling the focused button would leave the keyboard without a focus target
        if (editable && !enabled && ::GetFocus() == GetDlgItem(id).Handle()) m_list.SetFocus();
        GetDlgItem(id).EnableWindow(editable && enabled);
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
    UpdateListLabels();
    RefreshControls();
    SetModified();
}

void CPageCategories::OnExtensionsChange()
{
    if (m_updating || !HasCurrent()) return;

    DialogToCurrent();
    RefreshControls();
    SetModified();
}

std::wstring CPageCategories::UniqueNewName() const
{
    const std::wstring base = Localization::Lookup(IDS_PAGE_CATEGORIES_NEW);
    const auto taken = [this](const std::wstring& name)
    {
        return std::ranges::any_of(m_categories, [&](const auto& category)
        {
            return InvariantLower(FileCategories::DisplayName(category.name)) == InvariantLower(name);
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
    DialogToCurrent();
    const auto checkboxes = ReadBinds(CheckboxBindings).value();
    auto entries = FileCategories::Save(m_categories);
    if (entries == COptions::FileTypeCategories.Obj() && !checkboxes[0].Changed()) return {};
    if (CWinDirStatModel::Get()->IsScanRunning())
        return ValidationError{ m_list.Handle(), Localization::Lookup(IDS_SCANNING) };

    // Keep custom names that became ambiguous after a language change, but reject new collisions.
    const auto saved = FileCategories::Load(COptions::FileTypeCategories);
    const auto labels = FileCategories::Labels(m_categories);
    std::unordered_map<std::wstring, int> names, owners;
    for (int index = 0; std::cmp_less(index, m_categories.size()); ++index)
    {
        const auto& category = m_categories[index];
        const auto [name, unique] = names.try_emplace(InvariantLower(category.name), index);
        const auto display = FileCategories::DisplayName(category.name);
        const bool collision = labels[index] != display &&
            !std::ranges::contains(saved, category.name, &FileCategories::Category::name);
        if (!unique || collision || !FileCategories::IsValidName(category.name) || !FileCategories::IsValidName(display))
        {
            // A rename can precede the original category in the list. Leave the edit selected.
            SelectCategory(!unique && std::ranges::contains(saved, category) ? name->second : index);
            return ValidationError{ m_name.Handle(), Localization::Lookup(IDS_PAGE_CATEGORIES_INVALID_NAME) };
        }

        for (const auto& extension : category.extensions)
        {
            // Files are classified by the suffix after the last dot.
            if (extension.find(L'.', 1) != extension.npos)
            {
                SelectCategory(index);
                return ValidationError{ m_extensions.Handle(), Localization::Format(
                    IDS_PAGE_CATEGORIES_INVALID_EXTENSIONs, extension) };
            }

            const auto [owner, inserted] = owners.try_emplace(extension, index);
            if (inserted) continue;

            // Report the saved owner even when the new assignment is higher in the list.
            const auto original = std::ranges::find(saved, category.name, &FileCategories::Category::name);
            const bool retained = original != saved.end() && std::ranges::contains(original->extensions, extension);
            SelectCategory(retained ? owner->second : index);
            return ValidationError{ m_extensions.Handle(), Localization::Format(
                IDS_PAGE_CATEGORIES_DUPLICATE_EXTENSIONss, extension, labels[retained ? index : owner->second]) };
        }
    }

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
