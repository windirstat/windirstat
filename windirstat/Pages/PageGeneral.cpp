// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "PageGeneral.h"

CPageGeneral::CPageGeneral() : MessageTarget(IDD, L"IDS_PAGE_GENERAL_TITLE")
{
}

bool CPageGeneral::IsContextMenuRegistered(const HKEY root)
{
    return CRegKey().Open(root, std::format(LR"(Software\Classes\Drive\shell\{})",
        wds::strWinDirStat).c_str(), KEY_READ) == ERROR_SUCCESS;
}

bool CPageGeneral::SetContextMenuRegistration(const bool enable)
{
    // A per-user registration is sufficient outside an elevated session.
    const HKEY root = IsElevationActive() ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    const std::wstring exePath = enable ? GetAppFileName() : std::wstring{};

    // Register the COM server that receives a whole item selection in one process
    const std::wstring serverKey = std::format(LR"(Software\Classes\CLSID\{})", wds::strShellVerbClsid);
    if (!enable)
    {
        RegDeleteTree(root, serverKey.c_str());
        RegDeleteTree(HKEY_CURRENT_USER, serverKey.c_str());
    }
    else if (CRegKey key; key.Create(root, (serverKey + LR"(\LocalServer32)").c_str()) != ERROR_SUCCESS ||
        key.SetStringValue(nullptr, std::format(LR"("{}")", exePath).c_str()) != ERROR_SUCCESS)
    {
        SetContextMenuRegistration(false);
        return false;
    }

    // Explorer delegates item selections to the COM server and supplies the open folder for background verbs.
    for (const auto& [rootSubKey, argument, delegate] : {
        std::tuple{ L"Drive", L"%1", true }, std::tuple{ L"Directory", L"%1", true },
        std::tuple{ LR"(Directory\Background)", L"%V", false } })
    {
        const std::wstring baseKey = std::format(LR"(Software\Classes\{}\shell\{})",
            rootSubKey, wds::strWinDirStat);

        if (!enable)
        {
            // Elevated removal also clears any per-user override.
            RegDeleteTree(root, baseKey.c_str());
            RegDeleteTree(HKEY_CURRENT_USER, baseKey.c_str());
            continue;
        }

        // Register the label, icon, and multi-selection policy on the verb.
        CRegKey key;
        if (key.Create(root, baseKey.c_str()) != ERROR_SUCCESS ||
            key.SetStringValue(nullptr, wds::strWinDirStat) != ERROR_SUCCESS ||
            key.SetStringValue(L"Icon", exePath.c_str()) != ERROR_SUCCESS ||
            (delegate && key.SetStringValue(L"MultiSelectModel", L"Player") != ERROR_SUCCESS))
        {
            SetContextMenuRegistration(false);
            return false;
        }

        // Always register a command line, including for verbs handled through COM.
        const std::wstring cmdKey = baseKey + L"\\command";
        const std::wstring cmdVal = std::format(LR"("{}" "{}")", exePath, argument);
        if (key.Create(root, cmdKey.c_str()) != ERROR_SUCCESS ||
            key.SetStringValue(nullptr, cmdVal.c_str()) != ERROR_SUCCESS ||
            (delegate && key.SetStringValue(L"DelegateExecute", wds::strShellVerbClsid) != ERROR_SUCCESS))
        {
            SetContextMenuRegistration(false);
            return false;
        }
    }

    return true;
}

void CPageGeneral::InitializePage()
{
    m_combo.SubclassDlgItem(IDC_COMBO, this);

    LoadBinds(CheckboxBindings);
    const int darkMode = CurrentDarkMode();
    SetCheckedRadioButton(IDC_DARK_MODE_DISABLED, IDC_DARK_MODE_USE_WINDOWS, IDC_DARK_MODE_DISABLED + darkMode);

    SetChecked(IDC_PORTABLE_MODE, CDirStatApp::InPortableMode());

    if (auto pWnd = GetDlgItem(IDC_PORTABLE_MODE); pWnd != nullptr && CDirStatApp::IsForcedPortableMode())
    {
        pWnd.EnableWindow(false);
    }

    // A machine-wide entry can only be changed with elevation.
    const bool systemRegistered = IsContextMenuRegistered(HKEY_LOCAL_MACHINE);
    SetChecked(IDC_CONTEXT_MENU, systemRegistered || IsContextMenuRegistered(HKEY_CURRENT_USER));
    if (systemRegistered && !IsElevationActive()) GetDlgItem(IDC_CONTEXT_MENU).EnableWindow(false);

    for (const auto language : Localization::GetLanguageList())
    {
        const int index = m_combo.AddString(GetLocaleLanguage(language));
        m_combo.SetItemData(index, language);
        if (language == COptions::LanguageId) m_combo.SetCurSel(index);
    }

}

std::optional<CPropertyPage::ValidationError> CPageGeneral::PrepareSettings()
{
    int languageIndex = 0;
    if (auto error = ReadSelection(IDC_COMBO, languageIndex, 0, m_combo.GetCount() - 1)) return error;
    const int language = static_cast<int>(m_combo.GetItemData(languageIndex));
    const int checkedRadio = GetCheckedRadioButton(IDC_DARK_MODE_DISABLED, IDC_DARK_MODE_USE_WINDOWS);
    const int darkMode = checkedRadio == 0
        ? CurrentDarkMode()
        : checkedRadio - IDC_DARK_MODE_DISABLED;
    // Assess whether a restart is required
    const auto sheet = GetParent<CSettingsSheet>();
    assert(sheet != nullptr);
    sheet->SetRestartRequired(darkMode, language);
    const auto checkboxes = ReadBinds(CheckboxBindings).value();
    const bool portableMode = IsChecked(IDC_PORTABLE_MODE);
    const bool contextMenuIntegration = IsChecked(IDC_CONTEXT_MENU);

    const bool formattingChanged = BindsChanged(checkboxes,
        { &COptions::UseWindowsLocaleSetting, &COptions::ShowTimeSeconds });
    const bool listChanged = BindsChanged(checkboxes, { &COptions::ListGrid,
        &COptions::ListStripes, &COptions::ListFullRowSelection, &COptions::UseSizeSuffixes });

    StageBinds(checkboxes);
    Stage(COptions::DarkMode, darkMode);

    Stage(COptions::LanguageId, language);
    StageEffect([portableMode, contextMenuIntegration, listChanged, formattingChanged]
    {
        if (const DWORD error = CDirStatApp::Get()->SetPortableMode(portableMode); error != ERROR_SUCCESS)
        {
            DisplayError(TranslateError(error));
        }

        // Restore the current scan status after updating the title for portable mode.
        auto* frame = CMainFrame::Get();
        frame->SetBaseTitle(CMainFrame::GetFullBaseTitle());
        auto* model = CWinDirStatModel::Get();
        if (model->IsScanRunning()) frame->UpdateProgress();
        else model->SetScanTitlePrefix(wds::strEmpty);

        // Recheck registration when applying the page in case it changed while the dialog was open.
        const bool systemRegistered = IsContextMenuRegistered(HKEY_LOCAL_MACHINE);
        const bool isRegistered = systemRegistered || IsContextMenuRegistered(HKEY_CURRENT_USER);
        if (isRegistered != contextMenuIntegration && (IsElevationActive() || !systemRegistered))
            SetContextMenuRegistration(contextMenuIntegration);

        // Refresh drive space rows before repainting the list with its new formatting.
        if (listChanged)
        {
            if (const auto* root = model->GetRootItem())
                for (auto* drive : root->GetDriveItems()) drive->UpdateSpaceItems();
        }
        model->NotifyPanes(MODEL_CHANGE_LIST_STYLE);
        if (formattingChanged) model->NotifyPanes(MODEL_CHANGE_NONE);
    });
    return {};
}
