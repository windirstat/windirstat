// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "ItemPerm.h"

std::atomic<int> CItemPerm::m_ruleVersion = 0;

// Check standard permission levels in display order. Unmatched masks are special.
static constexpr std::array<ACCESS_MASK, PERMSLEVEL_SPECIAL> levelMasks =
{
    FILE_ALL_ACCESS,
    FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE,
    FILE_GENERIC_READ | FILE_GENERIC_EXECUTE,
    FILE_GENERIC_READ,
    FILE_GENERIC_WRITE
};

CItemPerm::CItemPerm(std::shared_ptr<const Snapshot> snapshot, std::wstring account,
    const ACCESS_MASK mask, const bool deny, const BYTE aceFlags, const bool inheritanceDisabled) :
    m_snapshot(std::move(snapshot)), m_account(std::move(account)), m_mask(mask),
    m_isContainer((m_snapshot->attributes & FILE_ATTRIBUTE_DIRECTORY) != 0),
    m_level(ComputeRightsLevel(mask)), m_applies(ComputeApplies(aceFlags, m_isContainer)), m_deny(deny),
    m_inheritanceDisabled(inheritanceDisabled)
{
}

std::wstring CItemPerm::GetText(const int subitem) const
{
    if (subitem == COL_ITEMPERM_NAME) return m_snapshot->path;
    if (subitem == COL_ITEMPERM_ACCOUNT) return m_account;
    if (subitem == COL_ITEMPERM_TYPE) return GetAccessTypeName(m_deny);
    if (subitem == COL_ITEMPERM_RIGHTS)
    {
        const auto& label = GetRightsLevelName(m_level);
        return m_level == PERMSLEVEL_SPECIAL ? std::format(L"{} (0x{:08X})", label, m_mask) : label;
    }
    if (subitem == COL_ITEMPERM_APPLIESTO) return GetAppliesText();
    if (subitem == COL_ITEMPERM_INHERITANCE) return GetInheritedName(m_inheritanceDisabled);
    return {};
}

int CItemPerm::CompareSibling(const CTreeListItem* other, const int subitem) const
{
    const auto* otherItem = static_cast<const CItemPerm*>(other);
    switch (subitem)
    {
    case COL_ITEMPERM_NAME:    return signum(_wcsicmp(m_snapshot->path.c_str(), otherItem->m_snapshot->path.c_str()));
    case COL_ITEMPERM_ACCOUNT: return signum(_wcsicmp(m_account.c_str(), otherItem->m_account.c_str()));
    case COL_ITEMPERM_TYPE:    return usignum(m_deny, otherItem->m_deny);
    case COL_ITEMPERM_RIGHTS:  return m_level != otherItem->m_level ?
        usignum(m_level, otherItem->m_level) : usignum(m_mask, otherItem->m_mask);
    case COL_ITEMPERM_APPLIESTO: return signum(_wcsicmp(GetAppliesText().c_str(), otherItem->GetAppliesText().c_str()));
    case COL_ITEMPERM_INHERITANCE: return usignum(m_inheritanceDisabled, otherItem->m_inheritanceDisabled);
    default:                   return 0;
    }
}

CItem* CItemPerm::GetLinkedItem() noexcept
{
    const auto* model = CWinDirStatModel::Get();
    if (model == nullptr || !model->IsScanSettled()) return nullptr;

    // Keep permission rows as snapshots, but resolve actions to the current scan tree.
    return model->GetRootItem()->FindItemByPath(m_snapshot->path);
}

HICON CItemPerm::GetIcon()
{
    auto* viewState = GetViewState();

    // No icon to return if not visible yet
    if (viewState == nullptr) return nullptr;

    if (viewState->icon != nullptr) return viewState->icon;

    // Request the Shell icon for this row's saved path and attributes.
    GetIconHandler()->DoAsyncShellInfoLookup(std::make_tuple(this,
        viewState->control, m_snapshot->path, m_snapshot->attributes, &viewState->icon, nullptr));
    return nullptr;
}

COLORREF CItemPerm::GetItemTextColor() const
{
    // Recompute the rule color only when the configured rules have changed
    if (const int version = m_ruleVersion.load(); m_colorVersion != version)
    {
        m_color = GetRuleColor(version);
        m_colorVersion = version;
    }
    return m_color != CLR_NONE ? m_color : CTreeListItem::GetItemTextColor();
}

PERMSLEVEL CItemPerm::ComputeRightsLevel(const ACCESS_MASK mask)
{
    for (const auto [level, levelMask] : std::views::enumerate(levelMasks))
    {
        if ((mask & levelMask) == levelMask) return static_cast<PERMSLEVEL>(level);
    }
    return PERMSLEVEL_SPECIAL;
}

bool CItemPerm::LevelSatisfied(const PERMSLEVEL level) const
{
    // A standard level requires all its bits. Special matches only unclassified masks.
    if (level == PERMSLEVEL_SPECIAL) return m_level == PERMSLEVEL_SPECIAL;
    return (m_mask & levelMasks[level]) == levelMasks[level];
}

static const std::wstring& PermissionLabel(const std::vector<std::wstring>& names, const size_t index)
{
    static const std::wstring empty;
    return index < names.size() ? names[index] : empty;
}

const std::wstring& CItemPerm::GetRightsLevelName(const PERMSLEVEL level)
{
    static const auto names = SplitString(Localization::Lookup(IDS_PERMS_LEVELS), L',');
    return PermissionLabel(names, std::to_underlying(level));
}

const std::wstring& CItemPerm::GetAccessTypeName(const bool deny)
{
    static const auto names = SplitString(Localization::Lookup(IDS_PERMS_TYPES), L',');
    return PermissionLabel(names, deny);
}

PERMSAPPLIES CItemPerm::ComputeApplies(const BYTE aceFlags, const bool isContainer)
{
    // Only a container can pass an entry to its children.
    if (!isContainer) return PERMSAPPLIES_THIS;
    const bool files = (aceFlags & OBJECT_INHERIT_ACE) != 0;
    const bool folders = (aceFlags & CONTAINER_INHERIT_ACE) != 0;
    const bool childrenOnly = (aceFlags & INHERIT_ONLY_ACE) != 0;

    if (files && folders) return childrenOnly ? PERMSAPPLIES_SUB_FILES : PERMSAPPLIES_THIS_SUB_FILES;
    if (folders) return childrenOnly ? PERMSAPPLIES_SUB : PERMSAPPLIES_THIS_SUB;
    if (files) return childrenOnly ? PERMSAPPLIES_FILES : PERMSAPPLIES_THIS_FILES;
    return PERMSAPPLIES_THIS;
}

const std::wstring& CItemPerm::GetAppliesText() const
{
    // Files have a dedicated label because only folders have child scopes.
    if (!m_isContainer) return Localization::Lookup(IDS_PERMS_APPLIES_FILE);
    static const auto names = SplitString(Localization::Lookup(IDS_PERMS_APPLIES), L'|');
    return PermissionLabel(names, std::to_underlying(m_applies));
}

const std::wstring& CItemPerm::GetInheritedName(const bool disabled)
{
    // Reuse the shared yes/no strings, but strip button mnemonics before showing them in the grid/export.
    static const std::wstring yes = GetLocalizedMenuText(IDS_GENERIC_YES);
    static const std::wstring no  = GetLocalizedMenuText(IDS_GENERIC_NO);
    return disabled ? no : yes;
}

COLORREF CItemPerm::GetRuleColor(const int version) const
{
    // Account patterns are case-insensitive regular expressions; compile them once per change
    struct Rule { std::wregex account; int level; COLORREF color; };
    static std::vector<Rule> rules;
    static int cachedVersion = -1;
    if (cachedVersion != version)
    {
        cachedVersion = version;
        rules.clear();
        for (const auto [accountOpt, levelOpt, colorOpt] :
            std::views::zip(COptions::PermsColorAccount, COptions::PermsColorLevel, COptions::PermsColor))
        {
            const std::wstring& pattern = accountOpt.Obj();
            if (pattern.empty()) continue;
            try { rules.emplace_back(std::wregex(pattern, std::regex::icase | std::regex::optimize),
                levelOpt, colorOpt); }
            catch (const std::regex_error&) {}
        }
    }

    // The first matching rule wins. Zero accepts all rights and positive choices are one-based.
    for (const auto& [accountPattern, level, color] : rules)
    {
        if (level != 0 && !LevelSatisfied(static_cast<PERMSLEVEL>(level - 1))) continue;
        if (std::regex_search(m_account, accountPattern)) return color;
    }
    return CLR_NONE;
}
