// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"

class CFiltering final
{
    struct IncludeAnchor
    {
        std::wstring path;
        std::ptrdiff_t depth = 0; // Unmatched levels to traverse below the anchor, or -1 for a regex
    };

    inline static std::vector<IncludeAnchor> IncludeDirsAnchors;
    static bool IncludeDirsMatchDescendants;
    static IncludeAnchor ExtractIncludeAnchor(std::wstring_view pattern, bool useRegex);
    static std::wstring NormalizePathRegex(std::wstring_view pattern);
    static std::wregex CompilePattern(const std::wstring& pattern, bool useRegex, bool pathFilter);

public:
    CFiltering() = delete;

    static std::vector<std::wregex> ExcludeDirsRegex;
    static std::vector<std::wregex> ExcludeFilesRegex;
    static std::vector<std::wregex> IncludeDirsRegex;
    static std::vector<std::wregex> IncludeFilesRegex;
    static ULONGLONG SizeMinimumCalculated;
    static FILETIME MaxAgeFileTimeCutoff;
    static bool FilterActive;

    static void CompileFilters();
    static std::optional<std::wstring> ValidateFilters(const std::wstring& text, bool useRegex, bool pathFilter);
    static bool IsFilterActive() { return FilterActive; }
    static std::wstring_view WithoutTrailingBackslashes(std::wstring_view path);
    static bool MatchesAnyPath(const std::wstring_view path, const std::vector<std::wregex>& patterns);
    static bool CanReuseDirectoryMatch(std::wstring_view childPrefix);
    static bool IsFilteredOut(const std::wstring& directoryName, bool scanRoot = false);
    static bool IsFilteredOut(std::wstring_view fileName, const std::wstring& filePath,
        ULONGLONG fileSizeLogical, const FILETIME& lastWriteTime, bool directoryIncluded = false);
    static bool IsFilteredOut(const CItem* item);
};
