// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"

class CFiltering final
{
    static bool IncludeDirsMatchDescendants;
    static std::wstring ExtractIncludeAnchor(std::wstring_view pattern, bool useRegex);
    static std::wstring NormalizePathRegex(std::wstring_view pattern);
    static std::wregex CompilePattern(std::wstring_view pattern, bool useRegex, bool pathFilter);

    static std::vector<std::wregex> ExcludeDirsRegex;
    static std::vector<std::wregex> ExcludeFilesRegex;
    static std::vector<std::wregex> IncludeDirsRegex;
    static std::vector<std::wregex> IncludeFilesRegex;
    static std::vector<std::wstring> IncludeDirsAnchors;
    static ULONGLONG SizeThreshold;
    static FILETIME MaxAgeFileTimeCutoff;
    static bool FilterActive;

    static std::wstring_view TrimDirectoryPath(std::wstring_view path);
    static bool MatchesAnyPath(std::wstring_view path, const std::vector<std::wregex>& patterns);

public:
    CFiltering() = delete;

    static void CompileFilters();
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
