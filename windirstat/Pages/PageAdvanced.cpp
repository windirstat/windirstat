// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "PageAdvanced.h"
#include "FileTopControl.h"

CPageAdvanced::CPageAdvanced() : MessageTarget(IDD, L"IDS_PAGE_ADVANCED_TITLE")
{
}

void CPageAdvanced::InitializePage()
{
    // Populate fixed choices in their persisted selection order.
    const auto threadList = GetDlgItem(IDC_COMBO_THREADS);
    for (int threads = 1; threads <= MAX_SCANNING_THREADS; ++threads)
        threadList.SendMessage(CB_ADDSTRING, 0, std::to_wstring(threads).c_str());
    const auto hashList = GetDlgItem(IDC_HASH_ALGORITHM);
    for (const auto algorithm : { L"MD5", L"SHA1", L"SHA256", L"SHA384", L"SHA512", L"xxHash" })
        hashList.SendMessage(CB_ADDSTRING, 0, algorithm);

    if (m_priorityCombo.SubclassDlgItem(IDC_PROCESS_PRIORITY, this))
        for (const auto& priority : SplitString(Localization::Lookup(IDS_PRIORITY_LEVELS), L','))
            m_priorityCombo.AddString(priority);

    LoadBinds(CheckboxBindings);

    LoadBinds(NumberBindings);
}

std::optional<CPropertyPage::ValidationError> CPageAdvanced::PrepareSettings()
{
    auto numbers = ReadBinds(NumberBindings);
    if (!numbers) return numbers.error();
    const auto& [largeFileCount, folderHistoryCount, priority, threads, fileHashAlgorithm] = *numbers;
    const auto checkboxes = ReadBinds(CheckboxBindings).value();

    const bool refreshReparsepoints = BindsChanged(checkboxes, {
        &COptions::ExcludeJunctions, &COptions::ExcludeSymbolicLinksDirectory,
        &COptions::ExcludeVolumeMountPoints, &COptions::ExcludeSymbolicLinksFile });
    const bool refreshAll = BindsChanged(checkboxes, { &COptions::ExcludeHiddenDirectory,
        &COptions::ExcludeProtectedDirectory, &COptions::ExcludeDropboxIgnored,
        &COptions::ExcludeHiddenFile, &COptions::ExcludeProtectedFile, &COptions::ProcessHardlinks,
        &COptions::ScanWslDisks }) ||
        (COptions::ScanForDuplicates && (fileHashAlgorithm.Changed() ||
            BindsChanged(checkboxes, { &COptions::SampleLargeFiles })));

    StageBinds(checkboxes);
    StageBinds(*numbers);

    // Copy only the folder history entries that survive the new limit.
    const auto& history = COptions::SelectDrivesFolder.Obj();
    const auto count = std::min(static_cast<size_t>(folderHistoryCount.value), history.size());
    Stage(COptions::SelectDrivesFolder, std::vector(history.begin(), history.begin() + count));
    StageEffect([priority = priority.value, refreshAll, refreshReparsepoints, refreshTop = largeFileCount.Changed()]
    {
        SetProcessPriority(priority);

        // A full scan already covers the reparse points.
        auto* model = CWinDirStatModel::Get();
        if (refreshAll) model->StartScan(model->GetScanPathSpec());
        else if (refreshReparsepoints) model->RefreshReparsePointItems();
        if (refreshTop) CFileTopControl::Get()->SortItems();

        model->NotifyPanes(MODEL_CHANGE_LIST_STYLE);
    });
    return {};
}

void CPageAdvanced::OnBnClickedResetPreferences()
{
    CDirStatApp::Get()->RestartApplication(true);
}
