// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "Filtering.h"
#include "Property.h"

void COptions::SanitizeRect(RECT& rect)
{
    CRect rc(rect);
    constexpr int visible = 30;

    rc.Normalize();

    const CRect desktop(GetDesktopWindow());
    const auto bounds = desktop.Size();
    if (rc.Width() > bounds.cx) rc.right = rc.left + bounds.cx;
    if (rc.Height() > bounds.cy) rc.bottom = rc.top + bounds.cy;

    if (rc.left < 0) rc.Offset(-rc.left, 0);
    if (rc.left > desktop.right - visible) rc.Offset(-visible, 0);

    if (rc.top < 0) rc.Offset(0, -rc.top);
    if (rc.top > desktop.bottom - visible) rc.Offset(0, -visible);

    rect = rc;
}

void COptions::SetTreeMapOptions(const CTreeMap::Options& options, const bool notify)
{
    TreeMapOptions = options;
    SaveCustomTreeMapPreset(options);

    TreeMapStyle = static_cast<int>(options.style);
    TreeMapGrid = options.grid;
    TreeMapShowExtensions = options.showExtensions;
    TreeMapShowFolderFrames = options.showFolderFrames;
    TreeMapFolderFramesDrawThreshold = options.folderFramesDrawThreshold;
    TreeMapGridColor = options.gridColor;
    TreeMapBrightness = options.GetBrightnessPercent();
    TreeMapSaturation = options.GetSaturationPercent();
    TreeMapContrastLabels = options.contrastLabels;
    TreeMapHeightFactor = options.GetHeightPercent();
    TreeMapScaleFactor = options.GetScaleFactorPercent();
    TreeMapAmbientLightPercent = options.GetAmbientLightPercent();
    TreeMapLightSourceX = options.GetLightSourceXPercent();
    TreeMapLightSourceY = options.GetLightSourceYPercent();

    if (notify) CWinDirStatModel::Get()->NotifyPanes(MODEL_CHANGE_TREEMAP_STYLE);
}

void COptions::SaveCustomTreeMapPreset(const CTreeMap::Options& options)
{
    // Switching to a built-in preset must preserve the last custom appearance.
    if (CTreeMap::GetMatchingPreset(options)) return;

    TreeMapCustomPreset.Obj().assign({ options.grid, static_cast<int>(options.gridColor),
        options.contrastLabels, options.GetBrightnessPercent(), options.GetSaturationPercent(),
        options.GetAmbientLightPercent(), options.GetHeightPercent(), options.GetScaleFactorPercent(),
        options.GetLightSourceXPercent(), options.GetLightSourceYPercent() });
}

std::optional<CTreeMap::Options> COptions::GetCustomTreeMapPreset()
{
    const auto& values = TreeMapCustomPreset.Obj();
    if (values.size() != 10) return std::nullopt;

    auto options = CTreeMap::GetDefaults();
    options.grid = values[0] != 0;
    options.gridColor = static_cast<COLORREF>(values[1]);
    options.contrastLabels = values[2] != 0;
    options.SetBrightnessPercent(std::clamp(values[3], 0, 100));
    options.SetSaturationPercent(std::clamp(values[4], 0, 100));
    options.SetAmbientLightPercent(std::clamp(values[5], 0, 100));
    options.SetHeightPercent(std::clamp(values[6], 0, 200));
    options.SetScaleFactorPercent(std::clamp(values[7], 0, 100));
    options.SetLightSourceXPercent(std::clamp(values[8], -200, 200));
    options.SetLightSourceYPercent(std::clamp(values[9], -200, 200));
    return options;
}

void COptions::PreProcessPersistedSettings()
{
    UserDefinedCleanupCount = -1;
    UserDefinedCleanupCount.ReadPersistedProperty();
    UserDefinedCleanups.clear();
    try
    {
        // A missing count requires reading all ten slots before trailing unused entries can be dropped.
        constexpr int legacyCleanupCount = 10;
        const int count = UserDefinedCleanupCount < 0 ? legacyCleanupCount : UserDefinedCleanupCount.Obj();
        UserDefinedCleanups.reserve(static_cast<size_t>(count));
        for (const int i : std::views::iota(0, count))
        {
            UserDefinedCleanups.emplace_back(std::format(L"{}\\UserDefinedCleanup{:02}", OptionsCleanups, i));
        }
    }
    catch (const std::exception&)
    {
        UserDefinedCleanups.clear();
    }
}

void COptions::PostProcessPersistedSettings()
{
    if (UserDefinedCleanupCount < 0)
    {
        const auto isUnusedLegacyCleanup = [](const USERDEFINEDCLEANUP& cleanup)
        {
            return cleanup.VirginTitle.Obj() && cleanup.CommandLine.Obj().empty() &&
                !cleanup.Enabled.Obj() && !cleanup.WorksForDrives.Obj() && !cleanup.WorksForDirectories.Obj() &&
                !cleanup.WorksForFiles.Obj() && !cleanup.WorksForUncPaths.Obj() &&
                !cleanup.RecurseIntoSubdirectories.Obj() && !cleanup.AskForConfirmation.Obj() &&
                !cleanup.ShowConsoleWindow.Obj() && !cleanup.WaitForCompletion.Obj() &&
                cleanup.RefreshPolicy.Obj() == RP_NO_REFRESH;
        };
        while (!UserDefinedCleanups.empty() && isUnusedLegacyCleanup(UserDefinedCleanups.back()))
        {
            UserDefinedCleanups.pop_back();
        }
    }
    UserDefinedCleanupCount = static_cast<int>(UserDefinedCleanups.size());
    // Zero follows the system scale. Explicit overrides use the supported percentage range.
    for (auto* scale : { &FontSizePercent, &ToolBarSizePercent })
        if (scale->Obj() != 0) scale->Obj() = std::clamp(scale->Obj(), 100, 200);

    // File-tree visibility is also consumed by non-UI exports, so initialize its defaults before any view exists.
    if (auto& visibility = FileTreeColumnVisibility.Obj(); visibility.empty())
    {
        visibility = { 1, 1, 1, 1, 1, 0, 1, 0, 1, 0, 0 };
    }

    // Normalize saved window bounds before creating any windows.
    SanitizeRect(MainWindowPlacement.Obj().rcNormalPosition);
    SanitizeRect(AboutWindowRect.Obj());
    SanitizeRect(DriveSelectWindowRect.Obj());
    SanitizeRect(SearchWindowRect.Obj());

    // Compile filters, if any
    CFiltering::CompileFilters();

    // Fall back to the user's locale, its neutral language, then neutral English.
    if (const auto& languages = Localization::GetLanguageList();
        !languages.contains(static_cast<LANGID>(LanguageId)))
    {
        const LANGID specified = GetUserDefaultLangID();
        const LANGID generic = MAKELANGID(PRIMARYLANGID(specified), SUBLANG_NEUTRAL);
        LanguageId =
            languages.contains(specified) ? specified :
            languages.contains(generic) ? generic : MAKELANGID(LANG_ENGLISH, SUBLANG_NEUTRAL);
    }
    Localization::LoadResource(static_cast<LANGID>(LanguageId));

    // Load treemap settings
    TreeMapOptions.style = static_cast<TreeMapLayout::Style>(static_cast<int>(TreeMapStyle));
    TreeMapOptions.grid = TreeMapGrid;
    TreeMapOptions.showExtensions = TreeMapShowExtensions;
    TreeMapOptions.showFolderFrames = TreeMapShowFolderFrames;
    TreeMapOptions.folderFramesDrawThreshold = TreeMapFolderFramesDrawThreshold;
    TreeMapOptions.gridColor = TreeMapGridColor;
    TreeMapOptions.SetBrightnessPercent(TreeMapBrightness);
    TreeMapOptions.SetSaturationPercent(TreeMapSaturation);
    TreeMapOptions.contrastLabels = TreeMapContrastLabels;
    TreeMapOptions.SetHeightPercent(TreeMapHeightFactor);
    TreeMapOptions.SetScaleFactorPercent(TreeMapScaleFactor);
    TreeMapOptions.SetAmbientLightPercent(TreeMapAmbientLightPercent);
    TreeMapOptions.SetLightSourceXPercent(TreeMapLightSourceX);
    TreeMapOptions.SetLightSourceYPercent(TreeMapLightSourceY);
    SaveCustomTreeMapPreset(TreeMapOptions);

    // Keep custom titles intact when the display language changes.
    for (auto&& [i, cleanup] : std::views::enumerate(UserDefinedCleanups))
        if (cleanup.Title.Obj().empty() || cleanup.VirginTitle)
            cleanup.Title = Localization::Format(IDS_USER_DEFINED_CLEANUPd, i);
}

void COptions::SetUserDefinedCleanups(const std::vector<USERDEFINEDCLEANUP>& cleanups)
{
    UserDefinedCleanups.clear();
    UserDefinedCleanups.reserve(cleanups.size());
    for (const auto [i, cleanup] : std::views::enumerate(cleanups))
    {
        const auto section = std::format(L"{}\\UserDefinedCleanup{:02}", OptionsCleanups, i);
        UserDefinedCleanups.emplace_back(section) = cleanup;
    }
    UserDefinedCleanupCount = static_cast<int>(UserDefinedCleanups.size());
}

bool COptions::IsColumnVisible(const std::vector<int>& visibility, const int subitem) noexcept
{
    // Columns omitted from a saved layout default to visible.
    return subitem >= 0 && (std::cmp_greater_equal(subitem, visibility.size()) || visibility[subitem] != 0);
}

void COptions::SetColumnVisible(std::vector<int>& visibility, const int subitem, const bool visible)
{
    if (subitem < 0) return;

    const auto column = static_cast<size_t>(subitem);
    if (column >= visibility.size()) visibility.resize(column + 1, 1);
    visibility[column] = visible;
}

LCID COptions::GetLocaleForFormatting()
{
    return UseWindowsLocaleSetting ? LOCALE_USER_DEFAULT :
        MAKELCID(LanguageId, SORT_DEFAULT);
}

void COptions::LoadAppSettings()
{
    // Odr-use the final inline Setting to initialize and register all Settings before loading persisted values.
    static_cast<void>(MainWindowPlacement.Obj());
    PreProcessPersistedSettings();
    // Resolve scale overrides before loading settings expressed in pixels.
    FontSizePercent.ReadPersistedProperty();
    ToolBarSizePercent.ReadPersistedProperty();
    ::SetFontSizePercent(ResolveTextScalePercent(FontSizePercent));
    ::SetToolBarSizePercent(ResolveTextScalePercent(ToolBarSizePercent));
    PersistedSetting::ReadPersistedProperties();
    PostProcessPersistedSettings();
}

void COptions::RescaleFontDependentState(const int oldPercent, const int newPercent)
{
    if (oldPercent == newPercent) return;

    for (Setting<RECT>* setting : { &AboutWindowRect, &DriveSelectWindowRect, &SearchWindowRect })
    {
        RECT& rect = setting->Obj();
        rect.right = rect.left + MulDiv(rect.right - rect.left, newPercent, oldPercent);
        rect.bottom = rect.top + MulDiv(rect.bottom - rect.top, newPercent, oldPercent);
        SanitizeRect(rect);
    }

    for (Setting<std::vector<int>>* setting : { &DriveListColumnWidths, &DupeViewColumnWidths,
        &FileTreeColumnWidths, &ExtViewColumnWidths, &TopViewColumnWidths, &SearchViewColumnWidths,
        &WatcherColumnWidths, &PermsViewColumnWidths })
    {
        for (int& width : setting->Obj()) width = MulDiv(width, newPercent, oldPercent);
    }
}
