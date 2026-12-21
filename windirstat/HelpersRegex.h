// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include <regex>
#include <string>
#include <string_view>
#include <vector>

bool MatchesRegex(std::wstring_view value, const std::wregex& pattern, bool whole = false);
std::wstring ReplaceRegex(const std::wstring& value, const std::wregex& pattern, const wchar_t* replacement);
std::vector<std::wstring> FindRegexMatches(std::wstring_view value, const std::wregex& pattern);
