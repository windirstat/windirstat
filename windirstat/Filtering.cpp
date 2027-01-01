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

// -----------------------------------------------------------------------------
// Static member definitions
// -----------------------------------------------------------------------------

std::vector<CFiltering::Pattern> CFiltering::ExcludeDirsRegex;
std::vector<CFiltering::Pattern> CFiltering::ExcludeFilesRegex;
std::vector<CFiltering::Pattern> CFiltering::IncludeDirsRegex;
std::vector<CFiltering::Pattern> CFiltering::IncludeFilesRegex;
std::vector<CFiltering::IncludeAnchor> CFiltering::IncludeDirsAnchors;
bool CFiltering::IncludeDirsMatchDescendants = true;
ULONGLONG CFiltering::SizeThreshold = 0;
FILETIME  CFiltering::MaxAgeFileTimeCutoff  = {};
bool      CFiltering::FilterActive          = false;

// -----------------------------------------------------------------------------
// Private helpers
// -----------------------------------------------------------------------------

static bool HasUnescapedTrailingDollar(const std::wstring_view pattern)
{
    if (!pattern.ends_with(L'$')) return false;

    // An even run of preceding backslashes leaves the final dollar unescaped.
    const size_t dollar = pattern.size() - 1;
    size_t start = dollar;
    while (start > 0 && pattern[start - 1] == L'\\') --start;
    return (dollar - start) % 2 == 0;
}

static bool IsRemotePattern(std::wstring_view pattern)
{
    if (pattern.starts_with(L'^')) pattern.remove_prefix(1);
    return StorageSource::IsPath(pattern);
}

static std::vector<std::wstring_view> FilterPatterns(const std::wstring_view text)
{
    if (text.empty()) return {};
    std::vector<std::wstring_view> patterns;
    for (const auto line : std::views::split(text, L'\n'))
    {
        std::wstring_view pattern(line);
        while (pattern.starts_with(L' ')) pattern.remove_prefix(1);
        pattern = pattern.substr(0, pattern.find_last_not_of(L" \r\\") + 1);
        if (!pattern.empty()) patterns.push_back(pattern);
    }
    return patterns;
}

bool CFiltering::MatchesAny(const std::wstring_view value, const std::vector<Pattern>& patterns)
{
    for (const auto& pattern : patterns)
    {
        // Check literal glob boundaries and leave non-ASCII case folding to the matcher.
        if (pattern.first && (value.empty() || (value.front() < 128 && AsciiLower(value.front()) != pattern.first)))
            continue;
        if (pattern.last && (value.empty() || (value.back() < 128 && AsciiLower(value.back()) != pattern.last)))
            continue;
        if (MatchesRegex(value, pattern.expression, true)) return true;
    }
    return false;
}

// A scan must descend through the fixed directory prefix even when the parent fails the pattern.
// For C:\Windows\Sys* the prefix is C:\Windows. A leading wildcard leaves no fixed prefix.
CFiltering::IncludeAnchor CFiltering::ExtractIncludeAnchor(const std::wstring_view pattern, const bool useRegex)
{
    // An alternative can match outside the first branch's literal prefix.
    if (useRegex && pattern.contains(L'|')) return {};

    constexpr std::wstring_view literalEscapes = LR"(\.+*?^$|()[]{}/)";
    constexpr std::wstring_view regexSpecials = LR"(\.+*?^$|()[]{})";
    constexpr std::wstring_view globWildcards = L"[*?";
    const auto specials = useRegex ? regexSpecials : globWildcards;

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
        }
        if (specials.contains(c))
        {
            // A quantifier can make the preceding directory separator optional.
            if (useRegex && !literal.empty() && (c == L'?' || c == L'*' || c == L'{')) literal.pop_back();
            truncated = true;
            break;
        }
        literal.push_back(c);
    }

    std::ptrdiff_t depth = 0;
    if (truncated)
    {
        // Drop the partial component, including an incomplete remote authority.
        const bool remote = StorageSource::IsPath(literal);
        const wchar_t separator = remote ? L'/' : L'\\';
        const auto end = literal.find_last_of(separator);
        if (end == literal.npos || (remote && end < literal.find(L"://") + 3)) return {};
        literal.resize(end);

        // A glob wildcard cannot cross a separator. A regex can span any number of levels.
        depth = useRegex ? -1 : std::ranges::count(pattern.substr(end + 1), separator);
    }
    while (literal.ends_with(L'\\')) literal.pop_back();
    literal.resize(TrimDirectoryPath(literal).size());
    return { std::move(literal), depth };
}

// Treat single backslashes as Windows separators even in regex mode, preserving valid regex escapes.
std::wstring CFiltering::NormalizePathRegex(const std::wstring_view pattern)
{
    constexpr std::wstring_view preservedEscapes = LR"(\.+*?()[]{}^$|/bBdDsSwWfnrtv0cux123456789)";
    std::wstring result;
    result.reserve(pattern.size());
    for (size_t i = 0; i < pattern.size(); ++i)
    {
        result += pattern[i];
        if (pattern[i] != L'\\') continue;

        // Consume a recognized escape as a pair. Double a literal path separator.
        if (i + 1 < pattern.size() && (preservedEscapes.contains(pattern[i + 1]) ||
            iswspace(pattern[i + 1]) || iswpunct(pattern[i + 1])))
        {
            result += pattern[++i];
        }
        else result += L'\\';
    }
    return result;
}

// -----------------------------------------------------------------------------
// Public methods
// -----------------------------------------------------------------------------

std::wregex CFiltering::CompilePattern(const std::wstring_view pattern, const bool useRegex, const bool pathFilter)
{
    const bool remote = IsRemotePattern(pattern);
    const auto flags = std::regex_constants::optimize |
        (remote ? std::regex_constants::ECMAScript : std::regex_constants::icase);
    if (useRegex && !pathFilter) return std::wregex(pattern.begin(), pattern.end(), flags);

    // Directory patterns cover the matched directory and its descendants.
    std::wstring expression = useRegex ? NormalizePathRegex(pattern) : GlobToRegex(pattern);
    if (pathFilter)
    {
        if (HasUnescapedTrailingDollar(expression)) expression.pop_back();
        expression.insert(0, L"(?:").append(remote ? L")(?:/[\\s\\S]*)?" : L")(?:\\\\[\\s\\S]*)?");
    }
    return std::wregex(expression, flags);
}

std::optional<std::wstring> CFiltering::ValidateFilters(
    const std::wstring_view text, const bool useRegex, const bool pathFilter)
{
    for (const auto token : FilterPatterns(text))
    {
        try { CompilePattern(token, useRegex, pathFilter); }
        catch (const std::regex_error&) { return std::wstring(token); }
    }
    return {};
}

int CFiltering::MaximumSize(const int units)
{
    return static_cast<int>(std::min<ULONGLONG>(INT_MAX, ULLONG_MAX >> (10 * units)));
}

int CFiltering::MaximumAgeDays()
{
    return static_cast<int>(std::bit_cast<ULONGLONG>(CurrentSystemFileTime()) / wds::FileTimeTicksPerDay);
}

std::wstring CFiltering::CompileFilters()
{
    IncludeDirsAnchors.clear();
    IncludeDirsMatchDescendants = true;

    // Only directory inclusions supply anchors for descending into unmatched parents.
    enum class Target : std::uint8_t { File, Directory, IncludedDirectory };
    const bool useRegex = COptions::FilteringUseRegex;
    std::wstring invalid;
    const auto compile = [&](const std::wstring_view text, std::vector<Pattern>& patterns, Target target)
    {
        patterns.clear();
        const auto tokens = FilterPatterns(text);
        patterns.reserve(tokens.size());
        if (target == Target::IncludedDirectory) IncludeDirsAnchors.reserve(tokens.size());
        for (auto token : tokens)
        {
            try
            {
                Pattern pattern{ CompilePattern(token, useRegex, target != Target::File) };
                if (!useRegex && target == Target::File)
                {
                    const auto literal = [](wchar_t c) { return c < 128 && std::iswalnum(c) ? AsciiLower(c) : L'\0'; };
                    pattern.first = literal(token.front());
                    pattern.last = literal(token.back());
                }
                patterns.push_back(std::move(pattern));
            }
            catch (const std::regex_error&)
            {
                if (invalid.empty()) invalid = token;
                continue;
            }
            if (target != Target::IncludedDirectory) continue;

            IncludeDirsAnchors.push_back(useRegex ? ExtractIncludeAnchor(NormalizePathRegex(token), true) :
                ExtractIncludeAnchor(token, false));
            if (!useRegex || !IncludeDirsMatchDescendants) continue;

            // Remote separators and end or lookahead assertions can depend on the appended filename.
            if (HasUnescapedTrailingDollar(token)) token.remove_suffix(1);
            IncludeDirsMatchDescendants = !IsRemotePattern(token) && !token.contains(L'$') &&
                !token.contains(L"(?=") && !token.contains(L"(?!");
        }
    };
    compile(COptions::FilteringExcludeDirs.Obj(), ExcludeDirsRegex, Target::Directory);
    compile(COptions::FilteringExcludeFiles.Obj(), ExcludeFilesRegex, Target::File);
    compile(COptions::FilteringIncludeDirs.Obj(), IncludeDirsRegex, Target::IncludedDirectory);
    compile(COptions::FilteringIncludeFiles.Obj(), IncludeFilesRegex, Target::File);

    // Apply the dialog bounds to persisted filters before converting units.
    const int units = COptions::FilteringSizeUnits;
    COptions::FilteringSizeMinimum = std::clamp(COptions::FilteringSizeMinimum.Obj(), 0, MaximumSize(units));
    COptions::FilteringMaxAgeDays = std::clamp(COptions::FilteringMaxAgeDays.Obj(), 0, MaximumAgeDays());
    SizeThreshold = static_cast<ULONGLONG>(COptions::FilteringSizeMinimum) << (10 * units);

    // Cache whether any filter is active so callers can short-circuit cheaply.
    FilterActive = HasDirectoryFilters() || !ExcludeFilesRegex.empty() || !IncludeFilesRegex.empty() ||
        SizeThreshold != 0 || COptions::FilteringMaxAgeDays > 0;

    // Rebuild the toolbar to reflect the applied filters.
    if (auto* frame = CMainFrame::Get()) frame->RebuildToolBar();
    return invalid;
}

void CFiltering::UpdateAgeCutoff()
{
    // Pruning and enumeration use one reference time for the whole scan.
    const auto days = COptions::FilteringMaxAgeDays.Obj();
    const auto age = days * wds::FileTimeTicksPerDay;
    const auto now = std::bit_cast<ULONGLONG>(CurrentSystemFileTime());
    MaxAgeFileTimeCutoff = std::bit_cast<FILETIME>(age && age < now ? now - age : 0ull);
}

std::wstring_view CFiltering::TrimDirectoryPath(std::wstring_view path)
{
    const wchar_t separator = StorageSource::IsPath(path) ? L'/' : L'\\';
    if (separator == L'/') path = StorageSource::SplitOptions(path).first;
    while (path.ends_with(separator)) path.remove_suffix(1);
    return path;
}

bool CFiltering::MatchesAnyPath(const std::wstring_view path, const std::vector<Pattern>& patterns)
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

    const std::wstring_view trimmed = TrimDirectoryPath(path);
    return trimmed.size() != path.size() && MatchesAny(trimmed, patterns);
}

bool CFiltering::IsFilteredOut(const std::wstring_view directoryName, const bool scanRoot)
{
    if (!FilterActive) return false;
    if (MatchesAnyPath(directoryName, ExcludeDirsRegex)) return true;
    if (!HasDirectoryIncludes() || MatchesAnyPath(directoryName, IncludeDirsRegex)) return false;

    // Object scan roots may end within a key component rather than at a directory boundary.
    const bool objectPrefix = scanRoot &&
        (directoryName.starts_with(L"s3://") || directoryName.starts_with(L"azure://")) &&
        !StorageSource::SplitOptions(directoryName).first.ends_with(L'/');

    // Keep ancestors of the fixed prefix and descendants that can still reach a match.
    const auto directory = TrimDirectoryPath(directoryName);
    const bool remote = StorageSource::IsPath(directory);
    const wchar_t separator = remote ? L'/' : L'\\';
    return std::ranges::none_of(IncludeDirsAnchors, [&](const IncludeAnchor& anchor)
    {
        const std::wstring_view prefix = anchor.path;
        if (prefix.empty()) return true;
        if (directory.empty() || (directory.size() > prefix.size() && anchor.depth == 0)) return false;
        const auto length = std::min(directory.size(), prefix.size());
        if (remote ? directory.substr(0, length) != prefix.substr(0, length) :
            _wcsnicmp(directory.data(), prefix.data(), length) != 0) return false;

        if (directory.size() <= prefix.size())
            return directory.size() == prefix.size() || objectPrefix || prefix[length] == separator;
        return directory[length] == separator && (anchor.depth < 0 ||
            std::ranges::count(directory.substr(length + 1), separator) < anchor.depth);
    });
}

bool CFiltering::CanReuseDirectoryMatch(const std::wstring_view childPrefix)
{
    // Only children filtered by this prefix plus their names can share the directory match.
    if (childPrefix.empty() || !HasDirectoryIncludes() || !IncludeDirsMatchDescendants) return false;

    return MatchesAnyPath(TrimDirectoryPath(childPrefix), IncludeDirsRegex);
}

bool CFiltering::IsFilteredOut(const std::wstring_view fileName, const std::wstring_view filePath,
    const ULONGLONG fileSizeLogical, const FILETIME& lastWriteTime, const bool directoryIncluded)
{
    if (!FilterActive) return false;

    // A file exactly at the size boundary is retained in either comparison mode.
    if (SizeThreshold > 0 && (COptions::FilteringSizeComparison == 1
        ? fileSizeLogical > SizeThreshold : fileSizeLogical < SizeThreshold)) return true;

    // A smaller last-write timestamp denotes an older file.
    if (std::bit_cast<ULONGLONG>(MaxAgeFileTimeCutoff) != 0)
    {
        const auto ageOrder = CompareFileTime(&lastWriteTime, &MaxAgeFileTimeCutoff);
        if (COptions::FilteringMaxAgeComparison == 1 ? ageOrder < 0 : ageOrder > 0) return true;
    }

    // Exclude files matching name filter
    [[msvc::forceinline_calls]] if (MatchesAny(fileName, ExcludeFilesRegex)) return true;

    // Skip the full file path match when the parent already covers all descendants.
    if (!directoryIncluded && HasDirectoryIncludes() && !MatchesAnyPath(filePath, IncludeDirsRegex)) return true;

    // Include only files whose name matches the include name filter
    [[msvc::forceinline_calls]] return !IncludeFilesRegex.empty() && !MatchesAny(fileName, IncludeFilesRegex);
}

bool CFiltering::IsFilteredOut(const CItem* item)
{
    if (!FilterActive) return false;
    if (item->IsTypeOrFlag(IT_FILE))
    {
        // Materialize remote names and full paths only when the filter needs them.
        [[msvc::forceinline_calls]]
        return IsFilteredOut(item->IsTypeOrFlag(ITF_REMOTE) ? std::wstring_view(item->GetName()) : item->GetNameView(),
            HasDirectoryIncludes() ? std::wstring_view(item->GetPath()) : std::wstring_view{},
            item->GetSizeLogical(), item->GetLastChange());
    }
    return HasDirectoryFilters() &&
        IsFilteredOut(item->GetPath(), item->IsTypeOrFlag(ITF_REMOTE) && item->IsScanRoot());
}
