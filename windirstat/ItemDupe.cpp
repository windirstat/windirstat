// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "ItemDupe.h"
#include "FileDupeControl.h"

CItemDupe::CItemDupe(const std::vector<BYTE>& hash, const bool sampled) :
    m_hashString(FormatHex(hash, false)), m_sampled(sampled)
{
}

static constexpr std::array columns{ COL_NAME, COL_ITEMS, COL_SIZE_PHYSICAL, COL_SIZE_LOGICAL, COL_LAST_CHANGE };

std::wstring CItemDupe::GetText(const int subitem) const
{
    // Root node
    static std::wstring duplicates = Localization::Lookup(IDS_DUPLICATE_FILES);
    if (GetParent() == nullptr) return subitem == COL_ITEMDUP_NAME ? duplicates : std::wstring{};

    if (m_item != nullptr) return GetLinkedText(subitem, columns);

    // Hash groups display the combined sizes and file count.
    if (subitem == COL_ITEMDUP_NAME) return GetHashAndExtensions();
    if (subitem == COL_ITEMDUP_SIZE_PHYSICAL) return FormatBytes(m_sizePhysical);
    if (subitem == COL_ITEMDUP_SIZE_LOGICAL) return FormatBytes(m_sizeLogical);
    if (subitem == COL_ITEMDUP_ITEMS) return FormatCount(GetChildren().size());
    return {};
}

int CItemDupe::CompareSibling(const CTreeListItem* tlib, const int subitem) const
{
    // Root node
    if (GetParent() == nullptr) return 0;

    if (m_item != nullptr) return CompareLinked(tlib, subitem, columns);

    // Hash groups compare their aggregate values. The sort direction expects -1, 0, or 1.
    const auto* other = static_cast<const CItemDupe*>(tlib);
    if (subitem == COL_ITEMDUP_NAME) return signum(m_hashString.compare(other->m_hashString));
    if (subitem == COL_ITEMDUP_SIZE_PHYSICAL) return usignum(m_sizePhysical, other->m_sizePhysical);
    if (subitem == COL_ITEMDUP_SIZE_LOGICAL) return usignum(m_sizeLogical, other->m_sizeLogical);
    if (subitem == COL_ITEMDUP_ITEMS) return usignum(m_children.size(), other->m_children.size());
    return 0;
}

HICON CItemDupe::GetIcon()
{
    // Group rows use the duplicate icon even before they become visible.
    const auto icon = GetIconHandler()->GetDupesImage();
    return m_item == nullptr || GetViewState() == nullptr ? icon : GetWrapperIcon(icon);
}

std::wstring CItemDupe::GetHashAndExtensions() const
{
    if (!m_captionDirty) return m_caption;

    // Create set of unique extensions
    std::unordered_set<std::wstring> extensionsSet;
    for (const auto& child : m_children)
    {
        auto extension = child->m_item->GetExtension();
        if (extension.empty()) extension = L".???";
        extensionsSet.insert(std::move(extension));
    }

    // Limit only the comma-separated extension list, leaving the full hash visible.
    m_caption.clear();
    if (m_sampled) m_caption.append(Localization::Lookup(IDS_PROBABLE_DUPLICATES)).append(L": ");
    m_caption.append(m_hashString).append(L" (");
    constexpr std::wstring_view separator = L", ";
    const auto start = m_caption.size();
    for (const auto& extension : extensionsSet)
    {
        const size_t length = m_caption.size() - start;
        const size_t extra = length == 0 ? 0 : separator.size();
        if (length + extra + extension.size() > 128) break;
        if (length != 0) m_caption += separator;
        m_caption += extension;
    }
    m_caption += L')';
    m_captionDirty = false;
    return m_caption;
}

void CItemDupe::AddDupeItemChildren(std::span<CItemDupe* const> children)
{
    if (children.empty()) return;

    std::scoped_lock guard(m_protect);

    // Adjust parent item sizes
    for (CItemDupe* child : children)
    {
        if (const auto* childItem = child->GetLinkedItem())
        {
            m_sizeLogical += childItem->GetSizeLogical();
            m_sizePhysical += childItem->GetSizePhysicalRaw();
        }
        child->SetParent(this);
    }

    m_children.append_range(children);
    m_captionDirty = true;
    if (!IsVisible() || !IsExpanded()) return;

    // Publish visible rows with a single list insertion.
    const std::vector<CTreeListItem*> rows(children.begin(), children.end());
    CFileDupeControl::Get()->OnChildrenAdded(this, rows);
}

void CItemDupe::RecalculatePhysicalSize()
{
    m_sizePhysical = 0;
    for (auto* child : m_children) m_sizePhysical += child->GetLinkedItem()->GetSizePhysicalRaw();
}

void CItemDupe::RemoveDupeItemChildren(const std::unordered_set<const CTreeListItem*>& children)
{
    // The control detaches all affected rows before pruning groups and their children.
    std::scoped_lock guard(m_protect);
    std::erase_if(m_children, [&](CItemDupe* child)
    {
        if (!children.contains(child)) return false;
        if (const auto* childItem = child->GetLinkedItem())
        {
            m_sizeLogical -= childItem->GetSizeLogical();
            m_sizePhysical -= childItem->GetSizePhysicalRaw();
        }
        delete child;
        m_captionDirty = true;
        return true;
    });
}
