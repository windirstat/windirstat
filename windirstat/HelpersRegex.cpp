// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "HelpersRegex.h"

// Keep the standard library's matcher in one translation unit across all uses.
bool MatchesRegex(const std::wstring_view value, const std::wregex& pattern, const bool whole)
{
    return whole ? std::regex_match(value.begin(), value.end(), pattern) :
        std::regex_search(value.begin(), value.end(), pattern);
}

std::wstring ReplaceRegex(const std::wstring& value, const std::wregex& pattern, const wchar_t* replacement)
{
    return std::regex_replace(value, pattern, replacement);
}

std::vector<std::wstring> FindRegexMatches(const std::wstring_view value, const std::wregex& pattern)
{
    std::vector<std::wstring> matches;
    for (std::wcregex_iterator it(value.data(), value.data() + value.size(), pattern), end; it != end; ++it)
        matches.push_back(it->str());
    return matches;
}
