// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include "IconHandler.h"

class CMainFrame;
class CWinDirStatModel;

// Frequently used "globals"
CIconHandler* GetIconHandler();

// -----------------------------------------------------------------------------
// CDirStatApp - Application singleton and startup helpers
// -----------------------------------------------------------------------------
class CDirStatApp final : public MessageTarget<CDirStatApp, CCmdTarget>
{
public:

    struct ReportCommand
    {
        UINT id = 0;
        std::wstring path;
        bool IsExport() const { return id != 0 && id != ID_LOAD_RESULTS; }
    };

    CDirStatApp();
    ~CDirStatApp() override;
    bool InitInstance(const wchar_t* commandLine, int showCommand);
    CMainFrame* GetMainFrame() const { return m_mainFrame.get(); }

    static bool InPortableMode();
    static bool IsForcedPortableMode();
    DWORD SetPortableMode(bool enable, bool onlyOpen = false);

    bool IsFollowingAllowed(DWORD reparseTag = 0) const;

    COLORREF AltColor() const { return m_altColor; } // Coloring of compressed items
    COLORREF AltEncryptionColor() const { return m_altEncryptionColor; } // Coloring of encrypted items

    static std::wstring GetCurrentProcessMemoryInfo();
    CIconHandler* GetIconHandler();

    static void LaunchHelp();
    void RestartApplication(bool resetPreferences = false);

    static void LegacyUninstall();
    static std::tuple<ULONGLONG, ULONGLONG> GetFreeDiskSpace(const std::wstring& rootPath);
    static CDirStatApp* Get() { return &s_singleton; }
    const ReportCommand& GetReportCommand() const { return m_report; }

protected:

    // Get the alternative color from Explorer configuration
    COLORREF GetAlternativeColor(COLORREF fallback, const wchar_t* valueName) const;

    std::unique_ptr<CWinDirStatModel> m_model;
    std::unique_ptr<CMainFrame> m_mainFrame;

    CIconHandler m_iconList;        // Central icon list
    COLORREF m_altColor;            // Coloring of compressed items
    COLORREF m_altEncryptionColor;  // Coloring of encrypted items
    ReportCommand m_report;
    static CDirStatApp s_singleton; // Singleton application instance

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnSelectScanRoots();
    void OnSelectCloudRoot();
    void OnRunElevated();
    void OnFilter();
    void OnUpdateRunElevated(CCmdUI* pCmdUI);
    void OnHelpManual();
    void OnReportBug();
    void OnAppAbout();
};

inline std::span<const RouteEntry> CDirStatApp::Routes()
{
    static constexpr std::array entries
    {
        Route::Command<&OnAppAbout>(ID_APP_ABOUT),
        Route::Command<&OnSelectScanRoots>(ID_FILE_SELECT),
        Route::Command<&OnSelectCloudRoot>(ID_FILE_SELECT_CLOUD),
        Route::Command<&OnFilter>(ID_FILTER),
        Route::Command<&OnRunElevated>(ID_RUN_ELEVATED),
        Route::Update<&OnUpdateRunElevated>(ID_RUN_ELEVATED),
        Route::Command<&OnHelpManual>(ID_HELP_MANUAL),
        Route::Command<&OnReportBug>(ID_HELP_REPORTBUG),
    };
    return entries;
}
