// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "ExtensionView.h"
#include "ExtensionListControl.h"
#include "FileSearchControl.h"
#include "Filtering.h"
#include "Options.h"

/////////////////////////////////////////////////////////////////////////////

CExtensionListControl::CListItem::CListItem(CExtensionListControl* list, std::wstring extension, const SExtensionRecord& r, const bool aggregate,
    std::wstring description)
    : m_extension(std::move(extension))
    , m_description(std::move(description))
    , m_extensionList(list)
    , m_bytes(r.GetBytes())
    , m_files(r.GetFiles())
    , m_color(r.color)
    , m_aggregate(aggregate)
{
    // Aggregate rows have no shell type; unregistered groups get a fixed description, categories list their members
    if (aggregate && m_description.empty()) m_description = Localization::Lookup(IDS_EXTENSION_GROUPED);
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
        case COL_EXT_EXTENSION: return GetExtension();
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
    return m_aggregate && (m_extension == CWinDirStatModel::UnregisteredGroupKey ||
        m_extension == CWinDirStatModel::Get()->GetOtherCategoryName());
}

HICON CExtensionListControl::CListItem::GetIcon()
{
    if (m_icon != nullptr) return m_icon;

    // The aggregate row covers many extensions, so use a generic icon and skip the shell lookup
    if (m_aggregate)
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
    return (m_aggregate || m_icon != nullptr) ? m_description : empty;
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
    if (result != 0 || !COptions::GroupByCategory) return result;

    // Order tied categories by name so that their member rows cannot interleave
    int order = _wcsicmp(top->GetExtension().c_str(), otherTop->GetExtension().c_str());
    if (order == 0) order = top->GetExtension().compare(otherTop->GetExtension());
    return order == 0 ? 0 : order < 0 ? -2 : 2;
}

int CExtensionListControl::CListItem::CompareRow(const CListItem* other, const int subitem) const
{
    switch (subitem)
    {
        case COL_EXT_COLOR:
        case COL_EXT_BYTES: return usignum(m_bytes, other->m_bytes);
        case COL_EXT_EXTENSION: return signum(_wcsicmp(GetExtension().c_str(),other->GetExtension().c_str()));
        case COL_EXT_FILES: return usignum(m_files, other->m_files);
        case COL_EXT_DESCRIPTION: return signum(_wcsicmp(GetDescription().c_str(), other->GetDescription().c_str()));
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

void CExtensionListControl::SetExtensionData(const CExtensionData* ed)
{
    // Replace all existing rows; with no results there is nothing left to keep expanded
    const ScopedRedrawPause lock(this);
    DeleteAllItems();
    if (ed == nullptr) m_expandedGroups.clear();

    if (ed != nullptr)
    {
        const auto* model = CWinDirStatModel::Get();

        // Running totals for each aggregate row (unregistered types or a category)
        struct GroupTotals
        {
            ULONGLONG bytes = 0, files = 0, largestBytes = 0;
            COLORREF color = 0;
            std::vector<std::pair<ULONGLONG, std::wstring>> members;
            std::vector<std::pair<std::wstring, const SExtensionRecord*>> records;
        };
        std::unordered_map<std::wstring, GroupTotals> groups;

        std::vector<CWdsListItem*> items;
        items.reserve(ed->size());
        for (const auto& [ext, rec] : *ed)
        {
            // An extension whose group key is itself gets its own row
            std::wstring key = model->GetGroupKey(ext);
            if (key == ext)
            {
                items.emplace_back(new CListItem(this, ext, rec));
                continue;
            }

            auto& group = groups[std::move(key)];
            const ULONGLONG bytes = rec.GetBytes();
            group.bytes += bytes;
            group.files += rec.GetFiles();
            if (rec.GetFiles() != 0) group.members.emplace_back(bytes, ext);
            group.records.emplace_back(ext, &rec);

            // Show the group with its largest contributor's color
            if (bytes >= group.largestBytes) { group.largestBytes = bytes; group.color = rec.color; }
        }

        // Append one aggregate row per group that received any files
        for (auto& [key, group] : groups)
        {
            if (group.files == 0) continue;

            SExtensionRecord r;
            r.bytes = group.bytes;
            r.files = group.files;
            r.color = group.color;

            // Categories describe themselves by their largest member extensions
            std::wstring description;
            if (key != CWinDirStatModel::UnregisteredGroupKey)
            {
                constexpr size_t shown = 6;
                std::ranges::sort(group.members, std::greater{});
                for (const auto& [bytes, ext] : group.members | std::views::take(shown))
                {
                    if (!description.empty()) description += L", ";
                    description += ext.empty() ? Localization::Lookup(IDS_EXTENSION_MISSING) : ext;
                }
                if (group.members.size() > shown) description += L", …";
            }

            auto* row = new CListItem(this, key, r, true, std::move(description));
            items.emplace_back(row);

            // An expanded category lists each member extension beneath it
            if (!row->IsExpandable() || !IsGroupExpanded(key)) continue;
            for (const auto& [ext, record] : group.records)
            {
                if (record->GetFiles() == 0) continue;
                auto* member = new CListItem(this, ext, *record);
                member->SetParentRow(row);
                items.emplace_back(member);
            }
        }

        InsertListItem(0, items);
    }

    SortItems();

    // Category names and member rows are wider than extensions, so widen (never narrow) the first column to
    // fit them, up to half the list so that an unusually long extension cannot push the other columns away
    if (COptions::GroupByCategory && !m_items.empty())
    {
        CClientDC dc(this);
        GdiObjectSelection font(&dc, GetFont());
        int width = 0;
        for (auto* item : m_items) width = std::max(width, GetSubItemWidth(item, COL_EXT_EXTENSION, &dc));
        constexpr int padding = 3;
        const int wanted = std::min(width + padding, GetClientRect().Width() / 2);
        if (wanted > GetColumnWidth(COL_EXT_EXTENSION)) SetColumnWidth(COL_EXT_EXTENSION, wanted);
    }
}

void CExtensionListControl::SelectExtension(const std::wstring & ext)
{
    // Select the row that holds the extension: its own row (also within an expanded category), or its group's row
    const std::wstring key = CWinDirStatModel::Get()->GetGroupKey(ext);
    const bool shown = key == ext || IsGroupExpanded(key);
    SelectRow([&](const CListItem* item)
    {
        return shown ? !item->IsAggregate() && _wcsicmp(item->GetExtension().c_str(), ext.c_str()) == 0 :
            _wcsicmp(item->GetExtension().c_str(), key.c_str()) == 0;
    });
}

void CExtensionListControl::SelectRow(const std::function<bool(const CListItem*)>& matches)
{
    const auto it = std::ranges::find_if(m_items, [&](const CWdsListItem* listItem) {
        return matches(static_cast<const CListItem*>(listItem));
    });

    if (it != m_items.end())
    {
        const int index = static_cast<int>(std::ranges::distance(m_items.begin(), it));
        SetItemState(-1, 0, LVIS_SELECTED);
        SetItemState(index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        EnsureVisible(index, false);
    }
}

const CExtensionListControl::CListItem* CExtensionListControl::GetSelectedRow() const
{
    return static_cast<const CListItem*>(GetItem(GetFirstSelectedIndex()));
}

std::wstring CExtensionListControl::GetSelectedExtension() const
{
    const auto* row = GetSelectedRow();
    return row == nullptr ? std::wstring{} : row->GetExtension();
}

void CExtensionListControl::OnLvnDeleteItem(NMHDR* pNMHDR, LRESULT* pResult)
{
    const auto lv = reinterpret_cast<LPNMLISTVIEW>(pNMHDR);
    delete std::bit_cast<CListItem*>(lv->lParam);
    *pResult = false;
}

void CExtensionListControl::SetGroupExpanded(std::wstring key, const bool expanded)
{
    auto* model = CWinDirStatModel::Get();
    if (expanded == IsGroupExpanded(key) || !model->IsScanSettled()) return;
    if (expanded) m_expandedGroups.insert(key);
    else m_expandedGroups.erase(key);

    // Rebuilding the rows drops the selection, so note which row was selected: a member row of a
    // category that stays expanded keeps its selection; one that gets hidden passes it to its category
    const auto* selected = GetSelectedRow();
    if (selected == nullptr)
    {
        SetExtensionData(model->GetExtensionData());
        return;
    }
    const bool member = selected->GetParentRow() != nullptr;
    const std::wstring target = member && !IsGroupExpanded(selected->GetParentRow()->GetExtension()) ?
        selected->GetParentRow()->GetExtension() : selected->GetExtension();
    const bool targetIsMember = member && target == selected->GetExtension();

    // Keep the rows in view where they were rather than letting the rebuild scroll to the top
    const int top = GetTopIndex();
    SetExtensionData(model->GetExtensionData());
    if (top > 0 && !m_items.empty())
    {
        EnsureVisible(static_cast<int>(m_items.size()) - 1, false);
        EnsureVisible(std::min(top, static_cast<int>(m_items.size()) - 1), false);
    }
    SelectRow([&](const CListItem* item) { return item->IsAggregate() != targetIsMember && item->GetExtension() == target; });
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
            SetGroupExpanded(item->GetExtension(), !IsGroupExpanded(item->GetExtension()));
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
    if (row != nullptr && row->IsExpandable()) SetGroupExpanded(row->GetExtension(), !IsGroupExpanded(row->GetExtension()));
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
    if ((pNMLV->uNewState & LVIS_SELECTED) != 0)
    {
        // An aggregate row highlights every extension of its group at once
        const auto* row = GetSelectedRow();
        if (row != nullptr) m_extensionView->SetHighlightExtension(row->GetExtension(), row->IsAggregate());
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
            return SetGroupExpanded(row->GetExtension(), nChar == VK_RIGHT);
        if (const auto* parent = row->GetParentRow(); parent != nullptr && nChar == VK_LEFT)
        {
            const std::wstring key = parent->GetExtension();
            return SelectRow([&](const CListItem* item) { return item->IsAggregate() && item->GetExtension() == key; });
        }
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
    const UINT aggregateFlags = deleting || (row != nullptr && row->IsAggregate()) ? MF_GRAYED : 0;
    const UINT searchFlags = deleting || (row != nullptr && (row->IsCatchAllGroup() ||
        (row->IsAggregate() && !CWinDirStatModel::Get()->IsScanSettled()))) ? MF_GRAYED : 0;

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
    if (row == nullptr || !row->IsExpandable()) menu.SetDefaultItem(ID_EXTLIST_SEARCH_EXTENSION);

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
    if ((row != nullptr && row->IsCatchAllGroup()) || model->IsDeleting()) return;

    // A single extension, or for a category row every extension the category holds
    const auto patternFor = [](const std::wstring_view extension)
    {
        return extension.empty() ? std::wstring(LR"(^[^\.]+$)") : GlobToRegex(EscapeGlobLiteral(extension)) + L"$";
    };
    std::wstring term;
    if (row != nullptr && row->IsAggregate())
    {
        // Group membership is read from the extension data, which a running scan may still change
        const auto* extensionData = model->GetExtensionData();
        if (extensionData == nullptr || !model->IsScanSettled()) return;
        for (const auto& ext : *extensionData | std::views::keys)
        {
            if (model->GetGroupKey(ext) != row->GetExtension()) continue;
            term += (term.empty() ? L"" : L"|") + std::wstring(L"(?:") + patternFor(ext) + L")";
        }
        if (term.empty()) return;
    }
    else term = patternFor(row == nullptr ? std::wstring_view{} : row->GetExtension());

    SearchCriteria criteria{
        .term = std::move(term),
        .regex = true,
        .includeFolders = false
    };
    if (!criteria.CompilePattern()) return;
    CFileSearchControl::Get()->ProcessSearch(CWinDirStatModel::Get()->GetRootItem(), std::move(criteria));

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
