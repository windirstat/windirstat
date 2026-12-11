// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "Filtering.h"
#include "StorageSource.h"
#include "HelpersInterface.h"
#include "Options.h"

// --- Static member definitions ---

std::vector<std::wregex> CFiltering::ExcludeDirsRegex;
std::vector<std::wregex> CFiltering::ExcludeFilesRegex;
std::vector<std::wregex> CFiltering::IncludeDirsRegex;
std::vector<std::wregex> CFiltering::IncludeFilesRegex;
bool CFiltering::IncludeDirsMatchDescendants = true;
ULONGLONG CFiltering::SizeMinimumCalculated = 0;
FILETIME  CFiltering::MaxAgeFileTimeCutoff  = {};
bool      CFiltering::FilterActive          = false;

// --- Private helpers ---

static bool HasUnescapedTrailingDollar(const std::wstring_view pattern)
{
    if (pattern.empty() || pattern.back() != L'$') return false;

    size_t slashCount = 0;
    for (size_t i = pattern.size() - 1; i > 0 && pattern[i - 1] == L'\\'; --i)
    {
        ++slashCount;
    }
    return slashCount % 2 == 0;
}

static bool IsRemotePattern(const std::wstring_view pattern)
{
    return StorageSource::IsPath(pattern) || pattern.starts_with(L'^') && StorageSource::IsPath(pattern.substr(1));
}

static std::vector<std::wstring> FilterPatterns(const std::wstring& text)
{
    auto patterns = SplitString(text, L'\n');
    for (auto& pattern : patterns) pattern.erase(pattern.find_last_not_of(L"\r\\") + 1);
    std::erase(patterns, L"");
    return patterns;
}

static bool MatchesAny(const std::wstring_view value, const std::vector<std::wregex>& patterns)
{
    return std::ranges::any_of(patterns, [&](const auto& pattern)
    {
        return std::regex_match(value.begin(), value.end(), pattern);
    });
}

// Extracts the longest fixed-path prefix from an include-dir pattern that can
// be used as a scan anchor (i.e., the deepest directory that must exist for
// the pattern to ever match). Examples:
//   "C:\Windows\Sys*" -> "C:\Windows"
//   "*\foo" -> ""
CFiltering::IncludeAnchor CFiltering::ExtractIncludeAnchor(const std::wstring_view pattern, const bool useRegex)
{
    // An alternative can start outside the first branch's literal prefix.
    if (useRegex && pattern.contains(L'|')) return {};

    constexpr std::wstring_view literalEscapes = LR"(\.+*?^$|()[]{}/)";
    constexpr std::wstring_view regexSpecials = LR"(.+*?^$|()[]{})";
    constexpr std::wstring_view globWildcards = L"[*?";

    std::wstring literal;
    bool truncated = false;
    for (size_t i = 0; i < pattern.size(); ++i)
    {
        const wchar_t c = pattern[i];
        if (useRegex)
        {
            if (i == 0 && c == L'^') continue;
            if (c == L'\\' && i + 1 < pattern.size() &&
                (literalEscapes.contains(pattern[i + 1]) || iswspace(pattern[i + 1]) || iswpunct(pattern[i + 1])))
            {
                literal.push_back(pattern[++i]);
                continue;
            }
            if (c == L'$' && i + 1 == pattern.size()) break;
            if (c == L'\\' || regexSpecials.contains(c))
            {
                // A quantifier can make the preceding separator optional.
                if (!literal.empty() && (c == L'?' || c == L'*' || c == L'{')) literal.pop_back();
                truncated = true;
                break;
            }
        }
        else if (globWildcards.contains(c))
        {
            truncated = true;
            break;
        }
        literal.push_back(c);
    }

    const bool remote = StorageSource::IsPath(literal);
    const wchar_t separator = remote ? L'/' : L'\\';
    if (truncated)
    {
        // A partial remote authority provides no fixed directory anchor.
        const auto end = literal.find_last_of(separator);
        if (end == literal.npos || (remote && end < literal.find(L"://") + 3)) return {};
        literal.resize(end);
    }
    literal.resize(WithoutTrailingBackslashes(literal).size());

    // A glob wildcard cannot cross a separator. A regex may span any number of levels.
    std::ptrdiff_t depth = 0;
    if (truncated) depth = useRegex ? -1 : std::ranges::count(pattern.substr(literal.size() + 1), separator);
    return { std::move(literal), depth };
}

// In path filters, treat single backslashes as Windows separators even in regex
// mode, except for valid regex escapes, which retain their regex meaning.
std::wstring CFiltering::NormalizePathRegex(const std::wstring_view pattern)
{
    constexpr std::wstring_view preservedEscapes = LR"(\.+*?()[]{}^$|/bBdDsSwWfnrtv0cux123456789)";
    std::wstring result;
    result.reserve(pattern.size());
    for (size_t i = 0; i < pattern.size(); ++i)
    {
        if (pattern[i] == L'\\' &&
            (i + 1 >= pattern.size() || (!preservedEscapes.contains(pattern[i + 1]) &&
                !iswspace(pattern[i + 1]) && !iswpunct(pattern[i + 1]))))
        {
            result += L"\\\\";
        }
        else if (pattern[i] == L'\\')
        {
            result.push_back(pattern[i]);
            result.push_back(pattern[++i]);
        }
        else
        {
            result.push_back(pattern[i]);
        }
    }
    return result;
}

// --- Public methods ---

std::wregex CFiltering::CompilePattern(const std::wstring& pattern, const bool useRegex, const bool pathFilter)
{
    // In regex mode, normalize lone backslashes in path-based patterns so
    // users can type V:\Folder without having to escape the path separators.
    std::wstring expression = useRegex ? (pathFilter ? NormalizePathRegex(pattern) : pattern) :
        GlobToRegex(pattern, false);

    // Directory filters apply to the directory itself and everything below it, whatever characters names contain.
    const bool remote = IsRemotePattern(pattern);
    if (pathFilter)
    {
        if (HasUnescapedTrailingDollar(expression)) expression.pop_back();
        expression = L"(?:" + expression + (remote ? L")(?:/[\\s\\S]*)?" : L")(?:\\\\[\\s\\S]*)?");
    }
    return std::wregex(expression, std::regex_constants::optimize |
        (remote ? std::regex_constants::ECMAScript : std::regex_constants::icase));
}

std::optional<std::wstring> CFiltering::ValidateFilters(
    const std::wstring& text, const bool useRegex, const bool pathFilter)
{
    for (const auto& token : FilterPatterns(text))
    {
        try { CompilePattern(token, useRegex, pathFilter); }
        catch (const std::regex_error&) { return token; }
    }
    return {};
}

void CFiltering::CompileFilters()
{
    ExcludeDirsRegex.clear();
    ExcludeFilesRegex.clear();
    IncludeDirsRegex.clear();
    IncludeFilesRegex.clear();
    IncludeDirsAnchors.clear();
    IncludeDirsMatchDescendants = true;

    for (const auto& [optionString, optionRegex] : {
        std::pair{std::cref(COptions::FilteringExcludeDirs.Obj()), std::ref(ExcludeDirsRegex)},
        std::pair{std::cref(COptions::FilteringExcludeFiles.Obj()), std::ref(ExcludeFilesRegex)},
        std::pair{std::cref(COptions::FilteringIncludeDirs.Obj()), std::ref(IncludeDirsRegex)},
        std::pair{std::cref(COptions::FilteringIncludeFiles.Obj()), std::ref(IncludeFilesRegex)}})
    {
        const bool isIncludeDirs = &optionRegex.get() == &IncludeDirsRegex;
        const bool isExcludeDirs = &optionRegex.get() == &ExcludeDirsRegex;
        const bool isPathFilter = isIncludeDirs || isExcludeDirs;
        for (const auto& token : FilterPatterns(optionString.get()))
        {
            try
            {
                optionRegex.get().push_back(CompilePattern(token, COptions::FilteringUseRegex, isPathFilter));

                if (isIncludeDirs)
                {
                    // Remote separators and end or lookahead assertions can depend on the appended filename.
                    if (COptions::FilteringUseRegex)
                    {
                        std::wstring_view expression(token);
                        if (HasUnescapedTrailingDollar(expression)) expression.remove_suffix(1);
                        IncludeDirsMatchDescendants &= !IsRemotePattern(expression) && !expression.contains(L'$') &&
                            !expression.contains(L"(?=") && !expression.contains(L"(?!");
                    }
                    IncludeDirsAnchors.emplace_back(ExtractIncludeAnchor(COptions::FilteringUseRegex
                        ? NormalizePathRegex(token) : token, COptions::FilteringUseRegex));
                }
            }
            catch (const std::regex_error&)
            {
                DisplayError(Localization::Lookup(IDS_PAGE_FILTERING_INVALID_FILTER) + L" " + token);
            }
        }
    }

    // Calculate the total number of bytes to test as a scan minimum
    SizeMinimumCalculated = static_cast<ULONGLONG>(COptions::FilteringSizeMinimum) * (1ull << (10 * static_cast<int>(COptions::FilteringSizeUnits)));

    // Calculate the FILETIME cutoff for max-age filtering
    MaxAgeFileTimeCutoff = {};
    if (COptions::FilteringMaxAgeDays > 0)
    {
        uint64_t t = std::bit_cast<uint64_t>(CurrentSystemFileTime());
        t -= COptions::FilteringMaxAgeDays.Obj() * 864'000'000'000ULL; // 100ns ticks per day
        MaxAgeFileTimeCutoff = std::bit_cast<FILETIME>(t);
    }

    // Cache whether any filter is active so callers can short-circuit cheaply
    FilterActive = !ExcludeDirsRegex.empty() || !ExcludeFilesRegex.empty() ||
                   !IncludeDirsRegex.empty()  || !IncludeFilesRegex.empty() ||
                   SizeMinimumCalculated != 0  ||
                   std::bit_cast<ULONGLONG>(MaxAgeFileTimeCutoff) != 0;

    // Rebuild toolbar to reflect status
    if (auto* frame = CMainFrame::Get(); frame != nullptr) frame->RebuildToolBar();
}

std::wstring_view CFiltering::WithoutTrailingBackslashes(std::wstring_view path)
{
    const wchar_t separator = StorageSource::IsPath(path) ? L'/' : L'\\';
    if (separator == L'/') path = StorageSource::SplitOptions(path).first;
    while (!path.empty() && path.back() == separator) path.remove_suffix(1);
    return path;
}

bool CFiltering::MatchesAnyPath(const std::wstring_view path, const std::vector<std::wregex>& patterns)
{
    if (patterns.empty()) return false;

    if (MatchesAny(path, patterns)) return true;

    // Match remote ancestors at URI boundaries, preserving connection options after each candidate path.
    if (StorageSource::IsPath(path))
    {
        auto [candidate, options] = StorageSource::SplitOptions(path);
        if (!options.empty() && MatchesAny(candidate, patterns)) return true;
        const auto rootEnd = candidate.find(L'/', candidate.find(L"://") + 3);
        std::wstring qualified;
        for (;;)
        {
            if (candidate.ends_with(L'/')) candidate.remove_suffix(1);
            else if (const auto slash = candidate.rfind(L'/'); slash != candidate.npos && slash >= rootEnd)
                candidate = candidate.substr(0, slash + 1);
            else return false;
            if (MatchesAny(candidate, patterns) || (!options.empty() &&
                MatchesAny(qualified.assign(candidate).append(options), patterns))) return true;
        }
    }

    const std::wstring_view trimmed = WithoutTrailingBackslashes(path);
    return trimmed != path && MatchesAny(trimmed, patterns);
}

bool CFiltering::IsFilteredOut(const std::wstring& directoryName, const bool scanRoot)
{
    if (!FilterActive) return false;
    if (MatchesAnyPath(directoryName, ExcludeDirsRegex)) return true;
    if (IncludeDirsRegex.empty()) return false;
    if (MatchesAnyPath(directoryName, IncludeDirsRegex)) return false;

    // Object scan roots may end within a key component rather than at a directory boundary.
    const bool objectPrefix = scanRoot &&
        (directoryName.starts_with(L"s3://") || directoryName.starts_with(L"azure://")) &&
        !StorageSource::SplitOptions(directoryName).first.ends_with(L'/');

    // Keep ancestors of the fixed prefix and any descendants that may still reach a match.
    const auto path = WithoutTrailingBackslashes(directoryName);
    const bool remote = StorageSource::IsPath(path);
    return !std::ranges::any_of(IncludeDirsAnchors, [&](const auto& anchor)
    {
        const std::wstring_view prefix = anchor.path;
        if (prefix.empty()) return true;
        if (path.empty()) return false;
        const auto length = std::min(path.size(), prefix.size());
        if (remote ? path.substr(0, length) != prefix.substr(0, length) :
            _wcsnicmp(path.data(), prefix.data(), length) != 0) return false;
        const wchar_t separator = remote ? L'/' : L'\\';
        if (path.size() > length)
            return anchor.depth != 0 && path[length] == separator && (anchor.depth < 0 ||
                std::ranges::count(path.substr(length + 1), separator) < anchor.depth);
        return prefix.size() == length || objectPrefix || prefix[length] == separator;
    });
}

bool CFiltering::CanReuseDirectoryMatch(const std::wstring_view childPrefix)
{
    // Only children filtered by this prefix plus their names can share the directory match.
    if (childPrefix.empty() || IncludeDirsRegex.empty() || !IncludeDirsMatchDescendants) return false;

    // Appending a separator to the trimmed path preserves word-boundary assertions.
    return MatchesAnyPath(WithoutTrailingBackslashes(childPrefix), IncludeDirsRegex);
}

bool CFiltering::IsFilteredOut(const std::wstring_view fileName, const std::wstring& filePath,
    const ULONGLONG fileSizeLogical, const FILETIME& lastWriteTime, const bool directoryIncluded)
{
    if (!FilterActive) return false;

    // Exclude files beyond the size threshold based on comparison selection
    if (SizeMinimumCalculated > 0 && (COptions::FilteringSizeComparison == 1
        ? fileSizeLogical > SizeMinimumCalculated : fileSizeLogical < SizeMinimumCalculated)) return true;

    // Exclude files outside the max-age cutoff based on comparison selection
    if (std::bit_cast<ULONGLONG>(MaxAgeFileTimeCutoff) != 0)
    {
        const auto ageOrder = CompareFileTime(&lastWriteTime, &MaxAgeFileTimeCutoff);
        if (COptions::FilteringMaxAgeComparison == 1 ? ageOrder < 0 : ageOrder > 0) return true;
    }

    // Exclude files matching name filter
    if (MatchesAny(fileName, ExcludeFilesRegex)) return true;

    // Include only files whose path matches the include directory filter
    if (!directoryIncluded && !IncludeDirsRegex.empty() && !MatchesAnyPath(filePath, IncludeDirsRegex))
    {
        return true;
    }

    // Include only files whose name matches the include name filter
    return !IncludeFilesRegex.empty() && !MatchesAny(fileName, IncludeFilesRegex);
}

bool CFiltering::IsFilteredOut(const CItem* item)
{
    if (!FilterActive) return false;
    if (item->IsTypeOrFlag(IT_FILE))
        return IsFilteredOut(item->GetName(), IncludeDirsRegex.empty() ? std::wstring() : item->GetPath(),
            item->GetSizeLogical(), item->GetLastChange());
    return IsFilteredOut(item->GetPath(), item->IsTypeOrFlag(ITF_REMOTE) && item->IsScanRoot());
}
