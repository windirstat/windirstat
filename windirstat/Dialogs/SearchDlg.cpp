// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "SearchDlg.h"
#include "FileSearchControl.h"
#include "FileTabbedView.h"

SearchDlg::SearchDlg(CWnd* pParent)
    : MessageTarget(IDD_SEARCH, COptions::SearchWindowRect.Ptr(), pParent)
{
}

bool SearchDlg::OnInitDialog()
{
    CDialog::OnInitDialog();
    m_searchTerm.SubclassDlgItem(IDC_SEARCH_TERM, this);

    Localization::UpdateDialogs(*this);
    DarkMode::AdjustControls(Handle());

    ModifyStyle(0, WS_CLIPCHILDREN);

    // Size the label column to the translated text using the dialog's label font.
    CClientDC dc(this);
    const auto label = GetDlgItem(IDC_SEARCH_SIZE_LABEL);
    const GdiObjectSelection font(&dc, label.GetFont());
    const CRect labelRect = GetChildWindowRect(label.Handle());
    LONG labelWidth = 0;
    for (auto child = GetWindow(GW_CHILD); child != nullptr; child = child.GetWindow(GW_HWNDNEXT))
    {
        if (GetChildWindowRect(child.Handle()).right > labelRect.right) continue;
        std::wstring text = child.GetText();
        if (!text.ends_with(L':'))
        {
            text += L':';
            child.SetText(text);
        }
        labelWidth = std::max(labelWidth, dc.GetTextExtent(text).cx);
    }
    const int shift = labelRect.Width() - labelWidth - ScaleForDpi(2);
    for (auto child = GetWindow(GW_CHILD); child != nullptr; child = child.GetWindow(GW_HWNDNEXT))
    {
        CRect rect = GetChildWindowRect(child.Handle());
        if (rect.right <= labelRect.right) rect.right -= shift;
        else rect.Offset(-shift, 0);
        child.MoveWindow(rect);
    }
    const CRect windowRect = GetWindowRect();
    SetWindowPos(nullptr, 0, 0, windowRect.Width() - shift, windowRect.Height(), SWP_NOMOVE | SWP_NOZORDER);

    for (const int button : { IDOK, IDCANCEL }) m_layout.AddControl(button, 1, 1, 0, 0);
    for (const int field : { IDC_SEARCH_TERM, IDC_SEARCH_WHOLE_PHRASE, IDC_SEARCH_REGEX, IDC_SEARCH_CASE })
        m_layout.AddControl(field, 0, 0, 1, 0);
    for (const auto& [minimum, maximum, separator, units] : {
        std::array{ IDC_SEARCH_SIZE_MIN, IDC_SEARCH_SIZE_MAX, IDC_SEARCH_SIZE_SEPARATOR, IDC_SEARCH_SIZE_UNITS },
        std::array{ IDC_SEARCH_PHYSICAL_MIN, IDC_SEARCH_PHYSICAL_MAX,
            IDC_SEARCH_PHYSICAL_SEPARATOR, IDC_SEARCH_PHYSICAL_UNITS } })
    {
        for (const int id : { minimum, separator, maximum, units }) m_layout.AddControl(id, 0, 0, 0, 0);
        GetDlgItem(minimum).SendMessage(EM_SETCUEBANNER, true, L"0");
        GetDlgItem(maximum).SendMessage(EM_SETCUEBANNER, true, L"\u221E");
        const auto combo = GetDlgItem(units);
        for (const auto& unit : GetSizeUnitLabels()) combo.SendMessage(CB_ADDSTRING, 0, unit.c_str());
    }
    m_layout.AddControl(IDC_SEARCH_FILES, 1, 0, 0, 0);
    m_layout.AddControl(IDC_SEARCH_FOLDERS, 1, 0, 0, 0);
    m_layout.AddControl(IDC_SEARCH_OWNER, 0, 0, 1, 0);

    m_minimumSize = GetWindowRect().Size();
    m_layout.OnInitDialog(true);

    const size_t historyLimit = static_cast<size_t>(COptions::SearchHistoryCount.Obj());
    const DWORD_PTR defaultFlags = CombineSearchFlags(COptions::SearchRegex.Obj(),
        COptions::SearchWholePhrase.Obj(), COptions::SearchCase.Obj());
    for (const auto line : std::views::split(COptions::SearchHistory.Obj(), L'\n'))
    {
        if (m_searchHistory.size() >= historyLimit) break;
        std::wstring_view term(line);
        if (term.ends_with(L'\r')) term.remove_suffix(1);
        auto flags = defaultFlags;
        if (term.size() >= 2 && term[0] == L'\x1F' && term[1] >= L'0' && term[1] <= L'7')
        {
            flags = term[1] - L'0';
            term.remove_prefix(2);
        }
        if (term.empty() || std::ranges::contains(m_searchHistory, term)) continue;
        const auto& saved = m_searchHistory.emplace_back(term);
        m_searchTerm.SetItemData(m_searchTerm.AddString(saved), flags);
    }
    // Persist the bounded, deduplicated history before restoring the editable fields.
    SaveSearchHistory();
    SetText(IDC_SEARCH_TERM, COptions::SearchTerm.Obj());
    SetChecked(IDC_SEARCH_WHOLE_PHRASE, COptions::SearchWholePhrase);
    SetChecked(IDC_SEARCH_CASE, COptions::SearchCase);
    SetChecked(IDC_SEARCH_REGEX, COptions::SearchRegex);
    SetText(IDC_SEARCH_SIZE_MIN, COptions::SearchSizeMinimum.Obj());
    SetText(IDC_SEARCH_SIZE_MAX, COptions::SearchSizeMaximum.Obj());
    SetComboSelection(IDC_SEARCH_SIZE_UNITS, COptions::SearchSizeUnits);
    SetText(IDC_SEARCH_PHYSICAL_MIN, COptions::SearchPhysicalMinimum.Obj());
    SetText(IDC_SEARCH_PHYSICAL_MAX, COptions::SearchPhysicalMaximum.Obj());
    SetComboSelection(IDC_SEARCH_PHYSICAL_UNITS, COptions::SearchPhysicalUnits);
    SetChecked(IDC_SEARCH_FILES, COptions::SearchIncludeFiles);
    SetChecked(IDC_SEARCH_FOLDERS, COptions::SearchIncludeFolders);
    SetText(IDC_SEARCH_OWNER, COptions::SearchOwner.Obj());

    UpdateControlStatus();
    return true;
}

bool SearchDlg::PreprocessMessage(MSG* pMsg)
{
    if (const auto removed = RemoveSelectedHistoryEntry(pMsg, m_searchTerm, m_searchHistory))
    {
        if (COptions::SearchTerm.Obj() == *removed) COptions::SearchTerm.Obj().clear();
        SaveSearchHistory();
        OnSelectSearchTerm();
        return true;
    }

    return CLayoutDialog::PreprocessMessage(pMsg);
}

bool SearchDlg::ReadCriteria(SearchCriteria& criteria) const
{
    criteria = {
        .term = GetText(IDC_SEARCH_TERM),
        .caseSensitive = IsChecked(IDC_SEARCH_CASE),
        .wholePhrase = IsChecked(IDC_SEARCH_WHOLE_PHRASE),
        .regex = IsChecked(IDC_SEARCH_REGEX),
        .includeFiles = IsChecked(IDC_SEARCH_FILES),
        .includeFolders = IsChecked(IDC_SEARCH_FOLDERS),
        .owner = GetText(IDC_SEARCH_OWNER)
    };

    if (!criteria.includeFiles && !criteria.includeFolders) return false;

    const auto readBound = [this](const int controlId, const int unitsId, std::optional<ULONGLONG>& bound)
    {
        const std::wstring text = GetText(controlId);
        if (text.empty()) return true;

        // Check against the largest value that can still be scaled to bytes.
        const int shift = 10 * std::clamp(GetComboSelection(unitsId), 0, 4);
        const ULONGLONG maximum = std::numeric_limits<ULONGLONG>::max() >> shift;

        ULONGLONG value = 0;
        for (const wchar_t character : text)
        {
            const auto digit = static_cast<ULONGLONG>(character - L'0');
            if (digit > 9 || value > (maximum - digit) / 10) return false;
            value = value * 10 + digit;
        }
        bound = value << shift;
        return true;
    };

    const auto readRange = [&](int minId, int maxId, int unitsId, auto& minimum, auto& maximum)
    {
        return readBound(minId, unitsId, minimum) && readBound(maxId, unitsId, maximum) &&
            (!minimum || !maximum || *minimum <= *maximum);
    };
    return readRange(IDC_SEARCH_SIZE_MIN, IDC_SEARCH_SIZE_MAX, IDC_SEARCH_SIZE_UNITS,
            criteria.sizeMinimum, criteria.sizeMaximum) &&
        readRange(IDC_SEARCH_PHYSICAL_MIN, IDC_SEARCH_PHYSICAL_MAX, IDC_SEARCH_PHYSICAL_UNITS,
            criteria.physicalMinimum, criteria.physicalMaximum) && criteria.CompilePattern();
}

void SearchDlg::OnBnClickedOk()
{
    SearchCriteria criteria;
    if (!ReadCriteria(criteria)) return;

    COptions::SearchTerm = criteria.term;
    SaveSearchHistory(&criteria);
    COptions::SearchWholePhrase = criteria.wholePhrase;
    COptions::SearchCase = criteria.caseSensitive;
    COptions::SearchRegex = criteria.regex;
    COptions::SearchSizeMinimum.Obj() = GetText(IDC_SEARCH_SIZE_MIN);
    COptions::SearchSizeMaximum.Obj() = GetText(IDC_SEARCH_SIZE_MAX);
    COptions::SearchSizeUnits = std::clamp<int>(GetComboSelection(IDC_SEARCH_SIZE_UNITS), 0, 4);
    COptions::SearchPhysicalMinimum.Obj() = GetText(IDC_SEARCH_PHYSICAL_MIN);
    COptions::SearchPhysicalMaximum.Obj() = GetText(IDC_SEARCH_PHYSICAL_MAX);
    COptions::SearchPhysicalUnits = std::clamp<int>(GetComboSelection(IDC_SEARCH_PHYSICAL_UNITS), 0, 4);
    COptions::SearchIncludeFiles = criteria.includeFiles;
    COptions::SearchIncludeFolders = criteria.includeFolders;
    COptions::SearchOwner = criteria.owner;

    CLayoutDialog::OnOK();

    // Process search request
    CFileSearchControl::Get()->ProcessSearch(CWinDirStatModel::Get()->GetRootItem(), std::move(criteria));

    CMainFrame::Get()->GetFileTabbedView()->SetActiveTab(FileTab::Search);
}

void SearchDlg::SaveSearchHistory(const SearchCriteria* criteria) const
{
    // Prefix each term with U+001F and the digit encoding its search flags.
    auto& history = COptions::SearchHistory.Obj();
    history.clear();
    size_t remaining = static_cast<size_t>(COptions::SearchHistoryCount.Obj());
    if (remaining == 0) return;

    if (criteria != nullptr && !criteria->term.empty())
    {
        const int flags = CombineSearchFlags(criteria->regex, criteria->wholePhrase, criteria->caseSensitive);
        std::format_to(std::back_inserter(history), L"\x1F{}{}", flags, criteria->term);
        --remaining;
    }

    if (remaining == 0) return;
    const int count = m_searchTerm.GetCount();
    for (int i = 0; i < count && remaining > 0; ++i)
    {
        const auto term = m_searchTerm.GetItemText(i);
        if (criteria != nullptr && term == criteria->term) continue;
        if (!history.empty()) history += L'\n';
        std::format_to(std::back_inserter(history), L"\x1F{}{}", m_searchTerm.GetItemData(i), term);
        --remaining;
    }
}

void SearchDlg::OnSelectSearchTerm()
{
    const int selection = m_searchTerm.GetCurSel();
    if (selection != CB_ERR)
    {
        const DWORD_PTR flags = m_searchTerm.GetItemData(selection);
        m_searchTerm.SetCurSel(selection);
        SetChecked(IDC_SEARCH_REGEX, (flags & 1) != 0);
        SetChecked(IDC_SEARCH_WHOLE_PHRASE, (flags & 2) != 0);
        SetChecked(IDC_SEARCH_CASE, (flags & 4) != 0);
    }
    UpdateControlStatus();
}

void SearchDlg::OnChangeSearchTerm()
{
    // A glob containing an asterisk defaults to whole-phrase matching.
    if (!IsChecked(IDC_SEARCH_REGEX) && GetText(IDC_SEARCH_TERM).contains(L'*'))
        SetChecked(IDC_SEARCH_WHOLE_PHRASE, true);

    UpdateControlStatus();
}

void SearchDlg::UpdateControlStatus()
{
    SearchCriteria criteria;
    GetDlgItem(IDOK).EnableWindow(ReadCriteria(criteria));
}

void SearchDlg::OnGetMinMaxInfo(MINMAXINFO* pMMI)
{
    if (pMMI && m_minimumSize.cy > 0)
    {
        pMMI->ptMinTrackSize = { m_minimumSize.cx, m_minimumSize.cy };
        pMMI->ptMaxTrackSize.y = m_minimumSize.cy;
    }
}
