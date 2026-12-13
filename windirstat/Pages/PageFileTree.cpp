// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "PageFileTree.h"
#include "FileTreeControl.h"

CPageFileTree::CPageFileTree() : MessageTarget(IDD, L"IDS_PAGE_TREELIST_TITLE")
{
}

void CPageFileTree::InitializePage()
{
    SetChecked(IDC_PACMANANIMATION, COptions::PacmanAnimation);
    SetChecked(IDC_SHOWTIMESPENT, COptions::ShowTimeSpent);
    SetChecked(IDC_GROUPFILES, COptions::GroupFiles);

    const auto& visibility = COptions::FileTreeColumnVisibility.Obj();
    for (const auto [controlId, subItem] : c_columns)
    {
        SetChecked(controlId, COptions::IsColumnVisible(visibility, subItem));
    }

    m_fileTreeColorCount = COptions::FileTreeColorCount;
    for (const auto [i, button] : std::views::enumerate(m_colorButton))
    {
        button.SubclassDlgItem(static_cast<int>(IDC_COLORBUTTON0 + i), this);
        button.SetColor(COptions::FileTreeColors[i]);
    }

    m_slider.SubclassDlgItem(IDC_SLIDER, this);
    m_slider.SetRange(1, TREELISTCOLORCOUNT);
    m_slider.SetPos(m_fileTreeColorCount);

    EnableButtons();
}

std::optional<CPropertyPage::ValidationError> CPageFileTree::PrepareSettings()
{
    const bool animate = IsChecked(IDC_PACMANANIMATION);
    const bool pacmanChanged = COptions::PacmanAnimation != animate;
    Stage(COptions::PacmanAnimation, animate);
    Stage(COptions::ShowTimeSpent, IsChecked(IDC_SHOWTIMESPENT));
    Stage(COptions::GroupFiles, IsChecked(IDC_GROUPFILES));

    auto previousVisibility = COptions::FileTreeColumnVisibility.Obj();
    auto visibility = previousVisibility;
    for (const auto [controlId, subItem] : c_columns)
        COptions::SetColumnVisible(visibility, subItem, IsChecked(controlId));
    Stage(COptions::FileTreeColumnVisibility, visibility);
    Stage(COptions::FileTreeColorCount, m_fileTreeColorCount);
    for (auto&& [button, option] : std::views::zip(m_colorButton, COptions::FileTreeColors))
        Stage(option, button.GetColor());

    StageEffect([previous = std::move(previousVisibility), visibility = std::move(visibility), pacmanChanged]
    {
        if (auto* control = CFileTreeControl::Get())
        {
            control->SetGroupFiles(COptions::GroupFiles);
            for (const auto subItem : c_columns | std::views::values)
            {
                const bool visible = COptions::IsColumnVisible(visibility, subItem);
                if (COptions::IsColumnVisible(previous, subItem) != visible)
                    control->SetColumnVisible(subItem, visible, true);
            }
            if (pacmanChanged) control->SortItems();
        }
        CWinDirStatModel::Get()->NotifyPanes(MODEL_CHANGE_LIST_STYLE);
    });
    return {};
}

void CPageFileTree::EnableButtons()
{
    for (const auto [i, button] : std::views::enumerate(m_colorButton))
        button.EnableWindow(i < m_fileTreeColorCount);
}

void CPageFileTree::OnVScroll(UINT /*nSBCode*/, UINT /*nPos*/, const WindowRef scrollBar)
{
    if (scrollBar.Handle() == m_slider.Handle())
    {
        m_fileTreeColorCount = m_slider.GetPos();
        EnableButtons();
        SetModified();
    }
    CallDefaultHandler();
}
