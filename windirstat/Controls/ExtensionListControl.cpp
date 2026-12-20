// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "ExtensionView.h"
#include "FileCategories.h"
#include "ExtensionListControl.h"
#include "FileSearchControl.h"
#include "Filtering.h"
#include "Options.h"

/////////////////////////////////////////////////////////////////////////////

CExtensionListControl::CListItem::CListItem(CExtensionListControl* list, std::wstring extension,
    const SExtensionRecord& r, std::wstring label, std::wstring description)
    : m_extension(std::move(extension))
    , m_description(std::move(description))
    , m_extensionList(list)
    , m_bytes(r.GetBytes())
    , m_files(r.GetFiles())
    , m_color(r.color)
    , m_label(std::move(label))
{
    // Aggregate rows have no shell type; unregistered groups get a fixed description, categories list their members
    if (IsAggregate() && m_description.empty()) m_description = Localization::Lookup(IDS_EXTENSION_GROUPED);
}

bool CExtensionListControl::CListItem::DrawSubItem(const int subitem, CDC* pdc, CRect rc, const UINT state, int* width, int* focusLeft)
{
    switch (subitem)
    {
    case COL_EXT_EXTENSION:
    {
        // With categories, the first column starts with an expander on category rows, and member rows
        // are indented by the same step so that their labels line up beneath the category's label
        const int step = COptions::GroupByCategory ? m_extensionList->GetRowHeight() : 0;
        if (step > 0 && width == nullptr && IsExpandable())
        {
            const CRect expander(rc.left, rc.top, rc.left + step, rc.bottom);
            pdc->DrawTreeExpander(expander, m_extensionList->IsGroupExpanded(m_extension));
            m_expanderRect = CRect(0, 0, step, rc.Height());
        }
        rc.left += step + (m_parent != nullptr ? step : 0);
        DrawLabel(m_extensionList, pdc, rc, state, width, focusLeft);
        if (width != nullptr) *width += step + (m_parent != nullptr ? step : 0);
        return true;
    }
    case COL_EXT_COLOR:
        DrawColor(pdc, rc, state, width);
        return true;
    default:
        return false;
    }
}

void CExtensionListControl::CListItem::DrawColor(CDC* pdc, CRect rc, const UINT state, int* width) const
{
    if (width != nullptr)
    {
        *width = 40;
        return;
    }

    DrawSelection(m_extensionList, pdc, rc, state);

    rc.Deflate(2, 3);

    if (rc.IsEmpty()) return;

    CTreeMap treemap;
    treemap.DrawColorPreview(pdc->Handle(), rc, m_color, &COptions::TreeMapOptions);
}

std::wstring CExtensionListControl::CListItem::GetText(const int subitem) const
{
    switch (subitem)
    {
        case COL_EXT_EXTENSION: return GetLabel();
        case COL_EXT_COLOR: return {};
        case COL_EXT_BYTES: return FormatBytes(m_bytes);
        case COL_EXT_FILES: return FormatCount(m_files);
        case COL_EXT_DESCRIPTION: return GetDescription();
        case COL_EXT_BYTESPERCENT: return GetBytesPercent();
        default: assert(false); return {};
    }
}

bool CExtensionListControl::CListItem::IsCatchAllGroup() const
{
    return m_extension == CWinDirStatModel::UnregisteredGroupKey || m_extension == FileCategories::OtherKey;
}

HICON CExtensionListControl::CListItem::GetIcon()
{
    if (m_icon != nullptr) return m_icon;

    // The aggregate row covers many extensions, so use a generic icon and skip the shell lookup
    if (IsAggregate())
    {
        m_icon = GetIconHandler()->GetUnknownImage();
        return m_icon;
    }

    GetIconHandler()->DoAsyncShellInfoLookup(std::make_tuple(this,
        m_extensionList, m_extension, FILE_ATTRIBUTE_NORMAL, &m_icon, &m_description));

    return m_icon;
}

const std::wstring& CExtensionListControl::CListItem::GetDescription() const
{
    static const std::wstring empty;
    return (IsAggregate() || m_icon != nullptr) ? m_description : empty;
}

std::wstring CExtensionListControl::CListItem::GetBytesPercent() const
{
    return FormatDouble(GetBytesFraction() * 100) + L"%";
}

double CExtensionListControl::CListItem::GetBytesFraction() const
{
    const auto total = m_extensionList->GetRootSize();
    return total == 0 ? 0.0 : static_cast<double>(m_bytes) / static_cast<double>(total);
}

int CExtensionListControl::CListItem::Compare(const CWdsListItem* baseOther, const int subitem) const
{
    const auto* other = static_cast<const CListItem*>(baseOther);
    if (other == this) return 0;

    // Member rows stay directly beneath their category whatever the sort column and direction;
    // magnitudes of 2 are not reversed by descending sorts
    const auto* top = m_parent != nullptr ? m_parent : this;
    const auto* otherTop = other->m_parent != nullptr ? other->m_parent : other;
    if (top == otherTop)
    {
        if (this == top) return -2;
        if (other == otherTop) return 2;
        return CompareRow(other, subitem);
    }

    const int result = top->CompareRow(otherTop, subitem);
    if (result != 0 || !top->IsExpandable() || subitem != m_extensionList->m_sorting.subitem2) return result;

    // Use the label only after both sort columns tie so that member rows cannot interleave.
    int order = _wcsicmp(top->GetLabel().c_str(), otherTop->GetLabel().c_str());
    if (order == 0) order = top->GetLabel().compare(otherTop->GetLabel());
    return order == 0 ? 0 : order < 0 ? -2 : 2;
}

int CExtensionListControl::CListItem::CompareRow(const CListItem* other, const int subitem) const
{
    switch (subitem)
    {
        case COL_EXT_COLOR:
        case COL_EXT_BYTES: return usignum(m_bytes, other->m_bytes);
        case COL_EXT_EXTENSION: return signum(_wcsicmp(GetLabel().c_str(), other->GetLabel().c_str()));
        case COL_EXT_FILES: return usignum(m_files, other->m_files);
        case COL_EXT_DESCRIPTION:
        {
            // Keep pending shell lookups below resolved descriptions in either direction.
            const auto& left = GetDescription();
            const auto& right = other->GetDescription();
            if (left.empty() != right.empty()) return left.empty() ? 2 : -2;
            return signum(_wcsicmp(left.c_str(), right.c_str()));
        }
        case COL_EXT_BYTESPERCENT: return signum(GetBytesFraction() - other->GetBytesFraction());
        default: assert(false); return 0;
    }
}

/////////////////////////////////////////////////////////////////////////////

CExtensionListControl::CExtensionListControl(CExtensionView* extensionView)
    : MessageTarget(COptions::ExtViewColumnOrder.Ptr(), COptions::ExtViewColumnWidths.Ptr(), COptions::ExtViewColumnVisibility.Ptr())
    , m_extensionView(extensionView)
{
    SetOwnsItems(true);
}

bool CExtensionListControl::GetAscendingDefault(const int subitem)
{
    switch (subitem)
    {
        case COL_EXT_EXTENSION:
        case COL_EXT_BYTESPERCENT:
        case COL_EXT_DESCRIPTION: return true;
        case COL_EXT_COLOR:
        case COL_EXT_BYTES:
        case COL_EXT_FILES: return false;
        default: assert(false); return true;
    }
}

// As we will not receive WM_CREATE, we must do initialization
// in this extra method. The counterpart is OnDestroy().
void CExtensionListControl::Initialize()
{
    // Columns should be in the order of definition in order for sort to work
    InsertColumn(CHAR_MAX, Localization::Lookup(IDS_COL_EXTENSION), LVCFMT_LEFT, ScaleForDpi(60), COL_EXT_EXTENSION);
    InsertColumn(CHAR_MAX, Localization::Lookup(IDS_COL_COLOR), LVCFMT_LEFT, ScaleForDpi(40), COL_EXT_COLOR);
    InsertColumn(CHAR_MAX, Localization::Lookup(IDS_COL_DESCRIPTION), LVCFMT_LEFT, ScaleForDpi(170), COL_EXT_DESCRIPTION);
    InsertColumn(CHAR_MAX, Localization::Lookup(IDS_COL_BYTES), LVCFMT_RIGHT, ScaleForDpi(65), COL_EXT_BYTES);
    InsertColumn(CHAR_MAX, (L"% " + Localization::Lookup(IDS_COL_BYTES)), LVCFMT_RIGHT, ScaleForDpi(50), COL_EXT_BYTESPERCENT);
    InsertColumn(CHAR_MAX, Localization::Lookup(IDS_COL_FILES), LVCFMT_RIGHT, ScaleForDpi(50), COL_EXT_FILES);

    SetSorting(COL_EXT_BYTES, GetAscendingDefault(COL_EXT_BYTES));

    OnColumnsInserted();
}

void CExtensionListControl::AppendMembers(std::vector<CWdsListItem*>& items, const CListItem* parent,
    const SExtensionGroup& group)
{
    const auto& data = *CWinDirStatModel::Get()->GetExtensionData();
    items.reserve(items.size() + group.members.size());
    for (const auto& ext : group.members)
    {
        auto* member = new CListItem(this, ext, data.at(ext));
        member->SetParentRow(parent);
        items.emplace_back(member);
    }
}

void CExtensionListControl::SetExtensionData(const CExtensionData* ed)
{
    const ScopedRedrawPause lock(this);
    DeleteAllItems();
    m_fitPending = false;
    if (ed == nullptr)
    {
        m_expandedGroups.clear();
        return;
    }

    const auto* model = CWinDirStatModel::Get();
    std::vector<CWdsListItem*> items;
    if (!COptions::GroupByCategory)
    {
        items.reserve(ed->size());
        for (const auto& [ext, record] : *ed)
            if (model->GetGroupKey(ext) == ext) items.emplace_back(new CListItem(this, ext, record));
    }

    // Show the largest six extensions without sorting every member of a catch-all group.
    for (const auto& [key, group] : model->GetExtensionGroups())
    {
        if (group.members.empty()) continue;
        std::wstring description;
        if (key != CWinDirStatModel::UnregisteredGroupKey)
        {
            const auto bySize = [ed](const std::wstring& ext)
            {
                return std::pair{ ed->at(ext).GetBytes(), std::wstring_view(ext) };
            };
            std::array<std::wstring, 6> largest;
            const auto result = std::ranges::partial_sort_copy(group.members, largest,
                std::greater{}, bySize, bySize);
            for (const auto& ext : std::ranges::subrange(largest.begin(), result.out))
            {
                if (!description.empty()) description += L", ";
                description += ext.empty() ? Localization::Lookup(IDS_EXTENSION_MISSING) : ext;
            }
            if (group.members.size() > largest.size()) description += L", …";
        }

        auto* row = new CListItem(this, key, group.totals, group.label, std::move(description));
        items.emplace_back(row);
        if (row->IsExpandable() && IsGroupExpanded(key)) AppendMembers(items, row, group);
    }

    InsertListItem(0, items);
    SortItems();

    m_fitPending = COptions::GroupByCategory && !m_items.empty();
    FitCategoryColumn();
}

void CExtensionListControl::FitCategoryColumn()
{
    // The initial scan can finish while the splitter still gives the list zero width.
    if (!m_fitPending) return;
    const int cap = GetClientRect().Width() / 2;
    if (cap == 0) return;
    m_fitPending = false;

    CClientDC dc(this);
    GdiObjectSelection font(&dc, GetFont());
    const int initial = GetColumnWidth(COL_EXT_EXTENSION);
    int width = initial;
    for (auto* item : m_items)
    {
        if (width >= cap) break;
        width = std::max(width, 3 + GetSubItemWidth(item, COL_EXT_EXTENSION, &dc));
    }
    if (width > initial) SetColumnWidth(COL_EXT_EXTENSION, std::min(width, cap));
}

void CExtensionListControl::OnDescriptionChanged()
{
    // Coalesce shell replies for the visible rows into one sort.
    if (m_sorting.subitem1 == COL_EXT_DESCRIPTION || m_sorting.subitem2 == COL_EXT_DESCRIPTION)
        SetTimer(DescriptionTimer, 75);
}

void CExtensionListControl::OnTimer(const UINT_PTR id)
{
    if (id != DescriptionTimer) return CListCtrl::OnTimer(id);
    ::KillTimer(Handle(), DescriptionTimer);
    if (m_sorting.subitem1 == COL_EXT_DESCRIPTION || m_sorting.subitem2 == COL_EXT_DESCRIPTION) SortItems();
}

void CExtensionListControl::SelectExtension(const std::wstring& ext)
{
    if (m_items.empty()) return;
    const auto& key = CWinDirStatModel::Get()->GetGroupKey(ext);
    SelectRow(IsGroupExpanded(key) ? ext : key);
}

void CExtensionListControl::SelectRow(const std::wstring& key)
{
    if (const auto* row = GetSelectedRow(); row && row->GetExtension() == key) return;
    const auto it = std::ranges::find_if(m_items, [&](const CWdsListItem* item)
    {
        return static_cast<const CListItem*>(item)->GetExtension() == key;
    });
    if (it == m_items.end()) return;

    const int index = static_cast<int>(it - m_items.begin());
    SetItemState(-1, 0, LVIS_SELECTED);
    SetItemState(index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    EnsureVisible(index, false);
}

const CExtensionListControl::CListItem* CExtensionListControl::GetSelectedRow() const
{
    return static_cast<const CListItem*>(GetItem(GetFirstSelectedIndex()));
}

void CExtensionListControl::OnLvnDeleteItem(NMHDR* pNMHDR, LRESULT* pResult)
{
    const auto lv = reinterpret_cast<LPNMLISTVIEW>(pNMHDR);
    delete std::bit_cast<CListItem*>(lv->lParam);
    *pResult = false;
}

void CExtensionListControl::SetGroupExpanded(const CListItem* row, const bool expanded)
{
    const auto& key = row->GetExtension();
    const auto* model = CWinDirStatModel::Get();
    if (expanded == IsGroupExpanded(key) || !model->IsScanSettled()) return;

    // Insert or remove just this category's members. The list preserves all surviving row identities.
    const ScopedRedrawPause lock(this);
    const auto& group = model->GetExtensionGroups().at(key);
    const int index = FindListItem(row);
    if (expanded)
    {
        m_expandedGroups.insert(key);
        std::vector<CWdsListItem*> members;
        AppendMembers(members, row, group);
        std::ranges::stable_sort(members, std::cref(m_sorting));
        InsertListItem(index + 1, members);
        m_fitPending = true;
        FitCategoryColumn();
    }
    else
    {
        m_expandedGroups.erase(key);
        if (const auto* selected = GetSelectedRow(); selected && selected->GetParentRow() == row) SelectRow(key);
        RemoveListItem(index + 1, static_cast<int>(group.members.size()));
    }
    RedrawItems(index, index);
}

void CExtensionListControl::OnLButtonDown(UINT /*nFlags*/, const CPoint point)
{
    // A press on a category's expander toggles it instead of selecting; so does each press of a
    // double-click there, which then does not reach the list as a double-click
    if (const int i = HitTest(point); i != -1)
    {
        const auto* item = static_cast<const CListItem*>(GetItem(i));
        const CRect column = GetWholeSubitemRect(i, COL_EXT_EXTENSION);
        if (item != nullptr && item->IsExpandable() && item->GetExpanderRect().Contains(CPoint(point.x - column.left, point.y - column.top)))
        {
            SetFocus();
            SetGroupExpanded(item, !IsGroupExpanded(item->GetExtension()));
            return;
        }
    }
    CallDefaultHandler();
}

void CExtensionListControl::OnNMDblclk(NMHDR* pNMHDR, LRESULT* pResult)
{
    // Double-clicking a category expands or collapses it like a folder; other rows search their files
    const auto pNMListView = reinterpret_cast<LPNMITEMACTIVATE>(pNMHDR);
    *pResult = 0;
    if (pNMListView->iItem == -1) return;

    const auto* row = static_cast<const CListItem*>(GetItem(pNMListView->iItem));
    if (row != nullptr && row->IsExpandable()) SetGroupExpanded(row, !IsGroupExpanded(row->GetExtension()));
    else OnSearchExtension();
}

void CExtensionListControl::OnSetFocus(WindowRef /*pOldWnd*/)
{
    CallDefaultHandler();
    CMainFrame::Get()->SetLogicalFocus(LF_EXTLIST);
}

void CExtensionListControl::OnLvnItemChanged(NMHDR* pNMHDR, LRESULT* pResult) const
{
    const auto pNMLV = reinterpret_cast<LPNMLISTVIEW>(pNMHDR);
    if (((pNMLV->uOldState ^ pNMLV->uNewState) & LVIS_SELECTED) != 0)
    {
        // An aggregate row highlights every extension of its group at once
        const auto* row = GetSelectedRow();
        if (row != nullptr) m_extensionView->SetHighlightExtension(row->GetExtension());
        else m_extensionView->SetHighlightExtension({});
    }
    *pResult = false;
}

void CExtensionListControl::OnKeyDown(const UINT nChar, UINT /*nRepCnt*/, UINT /*nFlags*/)
{
    // Right and Left expand and collapse categories as in the folder list; Left on a member returns to its category
    if (const auto* row = GetSelectedRow(); row != nullptr && (nChar == VK_RIGHT || nChar == VK_LEFT))
    {
        if (row->IsExpandable() && (nChar == VK_RIGHT) != IsGroupExpanded(row->GetExtension()))
            return SetGroupExpanded(row, nChar == VK_RIGHT);
        if (const auto* parent = row->GetParentRow(); parent != nullptr && nChar == VK_LEFT)
            return SelectRow(parent->GetExtension());
    }

    if (nChar == VK_ESCAPE) CMainFrame::Get()->MoveFocus(LF_NONE);
    else if (nChar == VK_TAB && !IsKeyDown(VK_SHIFT)) CMainFrame::Get()->MoveFocus(LF_FILETREE);
    else if (nChar == VK_TAB)
    {
        // Shift+Tab prefers visible search and duplicate results before the largest files.
        auto* frame = CMainFrame::Get();
        auto* tabs = frame->GetFileTabbedView();
        if (tabs->IsTabVisible(FileTab::Search))
        {
            tabs->SetActiveTab(FileTab::Search);
            frame->MoveFocus(LF_SEARCHLIST);
        }
        else if (tabs->IsTabVisible(FileTab::Duplicates))
        {
            tabs->SetActiveTab(FileTab::Duplicates);
            frame->MoveFocus(LF_DUPELIST);
        }
        else
        {
            tabs->SetActiveTab(FileTab::Largest);
            frame->MoveFocus(LF_TOPLIST);
        }
    }

    CallDefaultHandler();
}

void CExtensionListControl::OnItemContextMenu(CPoint point)
{
    if (point == CPoint(-1, -1))
    {
        const int i = GetNextItem(-1, LVNI_FOCUSED);
        if (i == -1) return;

        CRect rc;
        if (!GetItemRect(i, rc, LVIR_LABEL)) return;

        point = ToScreen(CPoint(rc.left, rc.bottom));
    }

    // Excluding needs a concrete extension, and catch-all groups are too large to search; categories can be
    // searched. Like the main window's commands, these wait while deletions run.
    const bool deleting = CWinDirStatModel::Get()->IsDeleting();
    const auto* row = GetSelectedRow();
    const UINT aggregateFlags = deleting || row == nullptr || row->IsAggregate() || row->GetExtension().empty() ?
        MF_GRAYED : 0;
    const UINT searchFlags = deleting || row == nullptr || row->IsCatchAllGroup() ||
        !CWinDirStatModel::Get()->IsScanSettled() ? MF_GRAYED : 0;

    CMenu menu = CMenu::CreatePopup();
    menu.Append(MF_STRING | searchFlags, ID_EXTLIST_SEARCH_EXTENSION, std::format(
        L"{} - {}", Localization::Lookup(IDS_COL_EXTENSION), Localization::Lookup(IDS_SEARCH_TITLE)).c_str());
    menu.Append(MF_STRING | (CWinDirStatModel::Get()->IsScanSettled() && !deleting && !COptions::GroupByCategory ?
        MF_ENABLED : MF_GRAYED) | (COptions::GroupUnregisteredTypes ? MF_CHECKED : 0),
        ID_VIEW_GROUP_TYPES, Localization::Lookup(IDS_MENU_GROUP_TYPES).c_str());
    menu.Append(MF_STRING | (CWinDirStatModel::Get()->IsScanSettled() && !deleting ? MF_ENABLED : MF_GRAYED) |
        (COptions::GroupByCategory ? MF_CHECKED : 0),
        ID_VIEW_GROUP_CATEGORIES, Localization::Lookup(IDS_MENU_GROUP_CATEGORIES).c_str());
    menu.Append(MF_STRING | aggregateFlags, ID_FILTER_EXCLUDE_ITEM, Localization::Lookup(IDS_MENU_EXCLUDE_ITEM));
    // Double-clicking a category expands it rather than searching
    if (!searchFlags && !row->IsExpandable()) menu.SetDefaultItem(ID_EXTLIST_SEARCH_EXTENSION);

    // Add search bitmap to menu
    if (!m_searchBitmap)
    {
        m_searchBitmap.Attach(Icons::MakeBitmap(16, Icons::Char(L'⌕', RGB(140, 140, 140)), true));
    }

    const MENUITEMINFO mii{
        .cbSize = sizeof(MENUITEMINFO),
        .fMask = MIIM_BITMAP,
        .hbmpItem = m_searchBitmap
    };
    menu.SetItemInfo(ID_EXTLIST_SEARCH_EXTENSION, &mii, CMenu::ItemLookup::Command);
    if (const UINT id = menu.ShowPopup(TPM_LEFTALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD, point, this))
    {
        if (id == ID_VIEW_GROUP_TYPES || id == ID_VIEW_GROUP_CATEGORIES) GetMainWindow()->RouteCommand(id, CommandCode, nullptr);
        else RouteCommand(id, CommandCode, nullptr);
    }
}

void CExtensionListControl::OnSearchExtension() const
{
    const auto* row = GetSelectedRow();
    auto* model = CWinDirStatModel::Get();
    if (row == nullptr || row->IsCatchAllGroup() || model->IsDeleting() || !model->IsScanSettled()) return;

    // Keep the exact extension keys for searches restored after a refresh, including encoded remote names.
    SearchCriteria criteria{ .includeFolders = false };
    if (row->IsAggregate()) criteria.extensions = model->GetExtensionGroups().at(row->GetExtension()).members;
    else criteria.extensions.insert(row->GetExtension());
    CFileSearchControl::Get()->ProcessSearch(model->GetRootItem(), std::move(criteria));
    CMainFrame::Get()->GetFileTabbedView()->SetActiveTab(FileTab::Search);
}

void CExtensionListControl::OnExcludeExtension() const
{
    const auto* row = GetSelectedRow();
    if (row == nullptr || row->IsAggregate() || row->GetExtension().empty()) return;

    // Store the extension in the active filter syntax.
    auto pattern = L"*" + EscapeGlobLiteral(row->GetExtension());
    if (COptions::FilteringUseRegex) pattern = GlobToRegex(pattern);

    CWinDirStatModel::Get()->StopScanningEngine();
    std::wstring& current = COptions::FilteringExcludeFiles.Obj();
    if (!current.empty() && current.back() != L'\n') current += L"\r\n";
    current += pattern;

    CFiltering::CompileFilters();
    GetMainWindow()->SendMessage(WM_COMMAND, ID_REFRESH_ALL);
}
