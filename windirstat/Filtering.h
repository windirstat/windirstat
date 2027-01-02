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
        std::ptrdiff_t depth = 0; // Unmatched levels to traverse below the prefix, or -1 for a regex.
    };

    static bool IncludeDirsMatchDescendants;
    static IncludeAnchor ExtractIncludeAnchor(std::wstring_view pattern, bool useRegex);
    static std::wstring NormalizePathRegex(std::wstring_view pattern);
    static std::wregex CompilePattern(std::wstring_view pattern, bool useRegex, bool pathFilter);

    struct Pattern
    {
        std::wregex expression;
        wchar_t first = 0;
        wchar_t last = 0;
    };

    static bool MatchesAny(std::wstring_view value, const std::vector<Pattern>& patterns);
    static std::vector<Pattern> ExcludeDirsRegex;
    static std::vector<Pattern> ExcludeFilesRegex;
    static std::vector<Pattern> IncludeDirsRegex;
    static std::vector<Pattern> IncludeFilesRegex;
    static std::vector<IncludeAnchor> IncludeDirsAnchors;
    static ULONGLONG SizeThreshold;
    static FILETIME MaxAgeFileTimeCutoff;
    static bool FilterActive;

    static std::wstring_view TrimDirectoryPath(std::wstring_view path);
    static bool MatchesAnyPath(std::wstring_view path, const std::vector<Pattern>& patterns);

public:
    CFiltering() = delete;

    static int MaximumSize(int units);
    static int MaximumAgeDays();
    static std::wstring CompileFilters();
    static void UpdateAgeCutoff();
    static std::optional<std::wstring> ValidateFilters(std::wstring_view text, bool useRegex, bool pathFilter);
    static bool IsFilterActive() { return FilterActive; }
    static bool HasDirectoryIncludes() { return !IncludeDirsRegex.empty(); }
    static bool HasDirectoryFilters() { return HasDirectoryIncludes() || !ExcludeDirsRegex.empty(); }
    static bool CanReuseDirectoryMatch(std::wstring_view childPrefix);
    static bool IsFilteredOut(std::wstring_view directoryName, bool scanRoot = false);
    static bool IsFilteredOut(std::wstring_view fileName, std::wstring_view filePath,
        ULONGLONG fileSizeLogical, const FILETIME& lastWriteTime, bool directoryIncluded = false);
    static bool IsFilteredOut(const CItem* item);
};
