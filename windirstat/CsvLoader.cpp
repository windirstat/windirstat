// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "CsvLoader.h"
#include "FinderMtp.h"
#include "FinderWsl.h"
#include "StorageSource.h"
#include <fcntl.h>
#include <io.h>

static bool IsJsonPath(const std::wstring& path)
{
    return path.size() >= 5 && _wcsicmp(path.c_str() + path.size() - 5, L".json") == 0;
}

// Convert report text without initializing bytes that the converter will overwrite.
static std::string WideToUtf8(const std::wstring_view text)
{
    if (text.empty()) return {};
    const int length = static_cast<int>(text.size());
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};

    std::string out;
    out.resize_and_overwrite(static_cast<size_t>(needed), [&](char* data, size_t) noexcept {
        return static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, text.data(),
            length, data, needed, nullptr, nullptr));
    });
    return out;
}

// JSON-escape a UTF-8 string and wrap it in double quotes
static std::string JsonQuote(const std::string_view utf8)
{
    std::string out;
    out.reserve(utf8.size() + 2);
    out.push_back('"');
    for (const unsigned char c : utf8) [[msvc::flatten]]
    {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else out.push_back(static_cast<char>(c));
    }
    out.push_back('"');
    return out;
}

static std::string JsonQuoteW(const std::wstring_view wv)
{
    return JsonQuote(WideToUtf8(wv));
}

// Decode the quote and backslash escapes emitted by JsonQuote.
static void JsonUnescape(const std::string_view text, std::string& decoded)
{
    decoded.clear();
    decoded.reserve(text.size());
    for (size_t i = 0; i < text.size() && text[i] != '"'; ++i)
    {
        if (text[i] == '\\' && i + 1 < text.size()) ++i;
        decoded += text[i];
    }
}

enum : std::uint8_t
{
    FIELD_NAME,
    FIELD_FILES,
    FIELD_FOLDERS,
    FIELD_SIZE_LOGICAL,
    FIELD_SIZE_PHYSICAL,
    FIELD_ATTRIBUTES,
    FIELD_LAST_CHANGE,
    FIELD_ATTRIBUTES_WDS,
    FIELD_INDEX,
    FIELD_OWNER,
    FIELD_COUNT
};

// A UTF-8 input byte can produce at most one UTF-16 code unit. Reuse the destination between records.
static void DecodeReportText(const std::string_view text, std::wstring& value)
{
    if (text.empty() || text.size() > INT_MAX)
    {
        value.clear();
        return;
    }

    const auto length = static_cast<int>(text.size());
    value.resize_and_overwrite(text.size(), [&](wchar_t* data, size_t) noexcept
    {
        return static_cast<size_t>(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            text.data(), length, data, length));
    });
}

// Split blocks on LF, retaining partial lines and a final record without a newline.
struct ReportReader
{
    std::ifstream& input;
    std::unique_ptr<char[]> buffer = std::make_unique_for_overwrite<char[]>(wds::Mi);
    std::string_view remaining;

    bool ReadLine(std::string& line)
    {
        line.clear();
        for (;;)
        {
            if (const auto end = remaining.find('\n'); end != remaining.npos)
            {
                line.append(remaining.data(), end);
                remaining.remove_prefix(end + 1);
                return true;
            }

            line += remaining;
            remaining = {};
            if (input.eof()) return !line.empty();
            input.read(buffer.get(), wds::Mi);
            if (input.bad() || (input.fail() && !input.eof())) return false;
            remaining = { buffer.get(), static_cast<size_t>(input.gcount()) };
        }
    }
};

static std::vector<std::wstring> GetScanColumns()
{
    // Keep localized field names and their order identical across import and export formats.
    return
    {
        Localization::Lookup(IDS_COL_NAME),
        Localization::Lookup(IDS_COL_FILES),
        Localization::Lookup(IDS_COL_FOLDERS),
        Localization::Lookup(IDS_COL_SIZE_LOGICAL),
        Localization::Lookup(IDS_COL_SIZE_PHYSICAL),
        Localization::Lookup(IDS_COL_ATTRIBUTES),
        Localization::Lookup(IDS_COL_LAST_CHANGE),
        Localization::LookupNeutral(IDS_APP_TITLE) + L" " + Localization::Lookup(IDS_COL_ATTRIBUTES),
        Localization::Lookup(IDS_COL_INDEX),
        Localization::Lookup(IDS_COL_OWNER)
    };
}

static std::array<size_t, FIELD_COUNT> ParseHeaderLine(const std::vector<std::wstring_view>& header)
{
    std::array<size_t, FIELD_COUNT> orderMap;
    orderMap.fill(std::wstring::npos);
    const auto columns = GetScanColumns();
    for (const auto [c, name] : std::views::enumerate(header))
    {
        if (const auto it = std::ranges::find(columns, name); it != columns.end())
            orderMap[it - columns.begin()] = static_cast<size_t>(c);
    }
    return orderMap;
}

static std::string ToTimePoint(const FILETIME& fileTime)
{
    SYSTEMTIME sysTime;
    if (!FileTimeToSystemTime(&fileTime, &sysTime)) return {};

    // Only the year has variable width. Emit the two-digit components directly.
    char stamp[sizeof("65535-12-31T23:59:59Z")];
    char* next = std::to_chars(std::begin(stamp), std::end(stamp), sysTime.wYear).ptr;
    const auto append = [&](const char separator, const WORD value)
    {
        *next++ = separator;
        *next++ = static_cast<char>('0' + value / 10);
        *next++ = static_cast<char>('0' + value % 10);
    };
    append('-', sysTime.wMonth);
    append('-', sysTime.wDay);
    append('T', sysTime.wHour);
    append(':', sysTime.wMinute);
    append(':', sysTime.wSecond);
    *next++ = 'Z';
    return { stamp, next };
}

static FILETIME FromTimeString(const std::wstring_view time)
{
    // FILETIME can represent years beyond 9999. Check the separators relative to the year.
    constexpr std::wstring_view fields = L"-MM-DDTHH:MM:SS";
    const auto yearLength = time.find(L'-');
    if ((yearLength != 4 && yearLength != 5) || time.size() < yearLength + fields.size()) return {};
    const auto date = time.substr(yearLength);
    if (date[3] != L'-' || date[6] != L'T' || date[9] != L':' || date[12] != L':') return {};

    const auto read = [](const std::wstring_view digits, WORD& field)
    {
        unsigned int value = 0;
        for (const auto digit : digits)
        {
            if (digit < L'0' || digit > L'9') return false;
            value = value * 10 + static_cast<unsigned int>(digit - L'0');
        }
        if (value > USHRT_MAX) return false;
        field = static_cast<WORD>(value);
        return true;
    };
    SYSTEMTIME utc{};
    if (!read(time.substr(0, yearLength), utc.wYear) ||
        !read(date.substr(1, 2), utc.wMonth) || !read(date.substr(4, 2), utc.wDay) ||
        !read(date.substr(7, 2), utc.wHour) || !read(date.substr(10, 2), utc.wMinute) ||
        !read(date.substr(13, 2), utc.wSecond)) return {};

    FILETIME ft{};
    return SystemTimeToFileTime(&utc, &ft) ? ft : FILETIME{};
}

// Report-only bits distinguish inherited failures and distributions embedded under a host folder.
static constexpr auto InheritedScanError = static_cast<ITEMTYPE>(1u << 11);
static constexpr auto EmbeddedWsl = static_cast<ITEMTYPE>(1u << 12);

// The importer owns the entire tree until the reader reaches a valid end of report.
class ImportedScan final
{
    std::unique_ptr<CItem> m_root;
    CItem* m_lastHostFolder = nullptr;
    std::unordered_map<std::wstring, CItem*, string_hash, std::equal_to<>> m_parents;

public:
    bool Add(const auto& field);
    CItem* Finish();
};

CItem* ImportedScan::Finish()
{
    // Reconstruct known local bytes and scan outcomes after processing each folder's children.
    for (auto* item : CItem::CollectFolders(m_root.get()) | std::views::reverse)
    {
        if (!item->HasSizePhysical())
        {
            ULONGLONG physical = 0;
            for (const auto* child : item->GetChildren()) physical += child->GetSizePhysicalRaw();
            item->SetSizePhysical(physical);
        }
        item->SortItemsBySize(COptions::TreeMapUseLogical);
        item->ReconcileScanResult();
    }
    return m_root.release();
}

// Both readers supply null-terminated fields valid until the item is attached.
bool ImportedScan::Add(const auto& field)
{
    auto* const root = m_root.get();
    const auto namePath = field(FIELD_NAME);
    const auto stored = static_cast<ITEMTYPE>(wcstoull(field(FIELD_ATTRIBUTES_WDS).data(), nullptr, 16));
    const auto type = stored & ~(EmbeddedWsl | InheritedScanError);
    const bool isMtp = (type & ITF_MTP) != 0;
    const bool isRemote = (type & ITF_REMOTE) != 0;

    const auto itType = IT_MASK & type;
    if (isRemote && (isMtp || (itType != IT_DIRECTORY && itType != IT_FILE) ||
        !StorageSource::Parse(namePath))) return false;
    if (itType != IT_MYCOMPUTER && itType != IT_DRIVE && itType != IT_DIRECTORY &&
        itType != IT_FILE && itType != IT_FREESPACE && itType != IT_UNKNOWN) return false;
    const bool isRoot = (type & ITF_ROOTITEM) != 0;
    if (namePath.empty() || isRoot && (root != nullptr || (itType & IT_CONTAINER) == 0) ||
        !isRoot && itType == IT_MYCOMPUTER) return false;

    std::wstring_view displayName = namePath;
    CItem* parent = nullptr;
    if (isRemote && !isRoot)
    {
        // Directory URIs include their delimiter; marker objects can share that exact URI.
        const auto [address, suffix] = StorageSource::SplitOptions(namePath);
        auto leaf = address;
        if (itType == IT_DIRECTORY && leaf.ends_with(L'/')) leaf.remove_suffix(1);
        const auto slash = leaf.rfind(L'/');
        if (slash != leaf.npos)
        {
            const auto found = m_parents.find(std::wstring(leaf.substr(0, slash + 1)).append(suffix));
            if (found != m_parents.end()) { parent = found->second; displayName = leaf.substr(slash + 1); }
        }
        if (parent == nullptr && root != nullptr)
        {
            const auto roots = root->IsTypeOrFlag(IT_MYCOMPUTER) ?
                std::span(root->GetChildren()) : std::span<CItem* const>(&root, 1);
            for (auto* candidate : roots)
            {
                if (!candidate->IsTypeOrFlag(ITF_REMOTE)) continue;
                const auto [rootAddress, rootSuffix] = StorageSource::SplitOptions(candidate->GetNameView());
                if (rootSuffix != suffix ||
                    !leaf.starts_with(rootAddress) || leaf.substr(rootAddress.size()).contains(L'/')) continue;
                parent = candidate;
                displayName = leaf.substr(rootAddress.size());
                break;
            }
        }
    }
    else if (!isRoot && itType != IT_DRIVE)
    {
        if (const auto separator = namePath.rfind(L'\\'); separator != std::wstring_view::npos)
        {
            if (const auto found = m_parents.find(namePath.substr(0, separator)); found != m_parents.end())
            {
                parent = found->second;
                displayName = namePath.substr(separator + 1);
            }
        }

        // A WSL path omits its host folder. Reports place each embedded distribution just after that folder.
        if (parent == nullptr && root && (!root->IsTypeOrFlag(IT_MYCOMPUTER) || (stored & EmbeddedWsl)) &&
            (type & ITF_WSL) != 0 && itType == IT_DIRECTORY &&
            _wcsicmp(FinderWsl::GetRootPath(FinderWsl::GetDistroName(namePath)).c_str(), namePath.data()) == 0)
        {
            parent = m_lastHostFolder;
        }
    }

    // Rows are parent-before-child; an unresolved multi-root child is a scan root and keeps its full path.
    const bool isMultiRoot = parent == nullptr && root != nullptr &&
        root->IsTypeOrFlag(IT_MYCOMPUTER);
    const bool isMtpRoot = isMtp && (isRoot || isMultiRoot);
    const bool isInRoot = isMultiRoot && (itType == IT_DRIVE || itType == IT_DIRECTORY);
    if (parent == nullptr ? !isRoot && !isInRoot : parent->IsLeaf()) return false;

    DWORD attrs = ParseAttributes(field(FIELD_ATTRIBUTES));
    if (type & IT_DIRECTORY) attrs |= FILE_ATTRIBUTE_DIRECTORY;

    // Refresh the device name and register its live shell path for later MTP operations
    std::wstring mtpPath, mtpName;
    if (isMtpRoot)
    {
        if (FinderMtp::IsPath(namePath)) mtpPath = namePath;
        mtpName = FinderMtp::GetDisplayName(mtpPath);
    }
    const auto index = field(FIELD_INDEX);
    if (index.size() != 18 || !index.starts_with(L"0x") ||
        index.find_first_not_of(L"0123456789ABCDEFabcdef", 2) != index.npos) return false;
    const auto logical = wcstoull(field(FIELD_SIZE_LOGICAL).data(), nullptr, 10);
    const auto physical = isRemote ? logical : wcstoull(field(FIELD_SIZE_PHYSICAL).data(), nullptr, 10);
    CItem* newitem = CItem::Create(type, mtpName.empty() ? displayName : std::wstring_view(mtpName),
        FromTimeString(field(FIELD_LAST_CHANGE)), physical, logical, wcstoull(index.data(), nullptr, 16), attrs,
        wcstoul(field(FIELD_FILES).data(), nullptr, 10), wcstoul(field(FIELD_FOLDERS).data(), nullptr, 10));
    if (isMtpRoot)
        newitem->SetIndex(FinderMtp::RegisterPath(mtpPath, !mtpName.empty() ? mtpPath : std::wstring{}));

    if (isRoot) m_root.reset(newitem);
    else if (isInRoot) root->AddChild(newitem, true);
    else parent->AddChild(newitem, true);

    assert(newitem->IsMtpRoot() == isMtpRoot);

    if (!newitem->IsLeaf())
    {
        const bool partial = (type & ITF_SCANERROR) && !(stored & InheritedScanError);
        newitem->SetScanResult({ partial ? ScanOutcome::Partial : ScanOutcome::Complete, {} });
        m_parents[std::wstring(namePath)] = newitem;

        // Also map drive letter without trailing backslash
        if (newitem->IsTypeOrFlag(IT_DRIVE)) m_parents[std::wstring(namePath.substr(0, 2))] = newitem;

        if (!newitem->IsTypeOrFlag(ITF_WSL)) m_lastHostFolder = newitem;
    }

    return true;
}

static CItem* LoadResultsCsv(ReportReader& reader)
{
    ImportedScan scan;
    std::string linebuf;
    std::wstring line;

    std::array<size_t, FIELD_COUNT> orderMap{};
    size_t requiredFields = 0;
    for (std::vector<std::wstring_view> fields; reader.ReadLine(linebuf); fields.clear())
    {
        // Decode the entire record, rejecting embedded terminators and invalid UTF-8.
        if (linebuf.ends_with('\r')) linebuf.pop_back();
        if (linebuf.empty()) continue;
        if (linebuf.contains('\0') || linebuf.contains('\x1a')) return nullptr;
        DecodeReportText(linebuf, line);
        if (line.empty()) return nullptr;

        // Parse all fields
        for (size_t pos = 0; ; ++pos) [[msvc::forceinline_calls]]
        {
            const bool quoted = line[pos] == L'"';
            if (quoted) ++pos;
            const size_t delimiter = line.find(quoted ? L'"' : L',', pos);
            if (quoted && (delimiter == std::wstring::npos ||
                (delimiter + 1 < line.size() && line[delimiter + 1] != L',')))
                return nullptr;
            const size_t end = delimiter == std::wstring::npos ? line.size() : delimiter;
            line[end] = L'\0';
            fields.emplace_back(line.data() + pos, end - pos);
            pos = end + (quoted ? 1 : 0);
            if (pos >= line.size()) break;
        }

        // All columns before Owner are required. A missing column has the largest possible index.
        if (requiredFields == 0)
        {
            orderMap = ParseHeaderLine(fields);
            const size_t last = std::ranges::max(std::span(orderMap).first<FIELD_OWNER>());
            if (last == std::wstring::npos) return nullptr;
            requiredFields = last + 1;
            continue;
        }

        // Reject incomplete rows instead of publishing a partial imported tree.
        if (fields.size() < requiredFields) return nullptr;
        const auto field = [&](const size_t index) { return fields[orderMap[index]]; };
        if (!scan.Add(field)) return nullptr;
    }

    if (reader.input.bad() || !reader.input.eof()) return nullptr;
    return scan.Finish();
}

// ── JSON load ─────────────────────────────────────────────────────────────────

static CItem* LoadResultsJson(ReportReader& reader)
{
    // Build the same column-name → field-index mapping reused from CSV
    const auto columns = GetScanColumns();
    std::unordered_map<std::string, size_t> keyToField;
    for (const auto [index, name] : std::views::enumerate(columns))
        keyToField.emplace(WideToUtf8(name), static_cast<size_t>(index));

    ImportedScan scan;

    // Skip lines until '[' (start of JSON array)
    std::string linebuf, decoded;
    while (reader.ReadLine(linebuf))
    {
        const char* p = linebuf.c_str();
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '[') break;
    }

    // Keep the first occurrence of each recognized field.
    std::wstring fields[FIELD_COUNT];
    std::array<bool, FIELD_COUNT> seen{};
    while (reader.ReadLine(linebuf))
    {
        // Trim leading whitespace
        const char* p = linebuf.c_str();
        while (*p == ' ' || *p == '\t') ++p;

        // Attach a row only after all its fields are available. Reuse the buffers across rows.
        if (*p == ']') return scan.Finish();
        if (*p == '}')
        {
            const auto get = [&](const size_t index) { return std::wstring_view(fields[index]); };
            if (!scan.Add(get)) return nullptr;
            for (auto& field : fields) field.clear();
            seen.fill(false);
            continue;
        }
        if (*p != '"') continue;

        // Parse key then locate ':'
        const char* keyStart = p + 1;
        const char* colon = strchr(keyStart, ':');
        if (!colon) continue;
        JsonUnescape({ keyStart, colon }, decoded);
        const auto field = keyToField.find(decoded);
        if (field == keyToField.end() || std::exchange(seen[field->second], true)) continue;

        // Parse value (quoted string or bare literal/number)
        const char* valp = colon + 1;
        while (*valp == ' ' || *valp == '\t') ++valp;

        std::string_view value;
        if (*valp == '"')
        {
            // Quoted string — unescape inner content
            ++valp;
            JsonUnescape({ valp, linebuf.data() + linebuf.size() }, decoded);
            value = decoded;
        }
        else
        {
            // Bare token (e.g. number or null) — strip trailing comma if present
            value = valp;
            if (value.ends_with(',')) value.remove_suffix(1);
        }
        DecodeReportText(value, fields[field->second]);
    }
    return nullptr;
}

CItem* LoadResults(const std::wstring& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input.is_open()) return nullptr;

    char bom[3] = {};
    if (input.read(bom, 3); std::string_view(bom, 3) != "\xEF\xBB\xBF")
    {
        input.clear();
        input.seekg(0);
    }

    ReportReader reader{ input };
    return IsJsonPath(path) ? LoadResultsJson(reader) : LoadResultsCsv(reader);
}

struct ScanReport
{
    std::vector<const CItem*> items;
    // Apply adjustments in the same unsigned arithmetic as the stored sizes.
    std::unordered_map<const CItem*, ULONGLONG> adjustedSizes;

    struct Fields
    {
        std::wstring name;
        std::string physical;
        ITEMTYPE type;
        ULONGLONG index;
    };

    explicit ScanReport(const CItem* root);
    Fields GetFields(const CItem* item, const char* unknownPhysical) const;
};

ScanReport::ScanReport(const CItem* root)
{
    // Visit parents before their children so the reader can attach each row immediately.
    items.reserve(static_cast<size_t>(root->GetItemsCount()) + 1);
    std::vector stack{ root };
    while (!stack.empty()) [[msvc::forceinline_calls]]
    {
        const CItem* item = stack.back();
        stack.pop_back();
        if (item->IsTypeOrFlag(IT_HLINKS)) continue;
        items.push_back(item);

        // Undo hardlink accounting for the exported folder totals.
        if (item->IsTypeOrFlag(IT_DRIVE))
        {
            if (const auto* links = item->FindHardlinksItem())
            {
                const auto bytes = links->GetSizePhysicalRaw();
                adjustedSizes[item] -= bytes;
                if (const auto* parent = item->GetParent()) adjustedSizes[parent] -= bytes;
            }
        }
        if (item->IsTypeOrFlag(ITF_HARDLINK))
        {
            const auto bytes = item->GetSizePhysicalRaw();
            for (const auto* parent = item->GetParent(); parent != nullptr; parent = parent->GetParent())
                adjustedSizes[parent] += bytes;
        }
        if (item->IsLeaf()) continue;

        // The stack visits WSL trees first so each immediately follows its host folder.
        const size_t firstChild = stack.size();
        stack.append_range(item->GetChildren());
        std::ranges::sort(std::span(stack).subspan(firstChild), [](const CItem* a, const CItem* b)
        {
            if (a->IsWslRoot() != b->IsWslRoot()) return b->IsWslRoot();
            return _wcsicmp(a->GetNameView().data(), b->GetNameView().data()) > 0;
        });
    }
}

static constexpr size_t ReportBufferSize = 64 * 1024;

static bool SaveReport(const std::wstring& path, const auto writeCsv, const auto writeJson, const auto&... args)
{
    // A dash streams CSV directly to the caller.
    if (path == L"-")
    {
        const int fd = _fileno(stdout);
        if (fd < 0 || _setmode(fd, _O_BINARY) == -1) return false;
        std::ofstream out(stdout);
        return writeCsv(out, args...);
    }

    // Publish only a fully written and closed report. Close the stream before cleaning up a failed save.
    const auto temporary = std::filesystem::path(path).parent_path() /
        std::format(L".wds-{:x}-{:x}.tmp", GetCurrentThreadId(), GetTickCount64());
    SmartPointer cleanup(DeleteFileW, LPCWSTR{});
    std::ofstream out(temporary, std::ios::binary | std::ios::noreplace);
    if (!out.is_open()) return false;
    cleanup = temporary.c_str();

    const auto write = IsJsonPath(path) ? writeJson : writeCsv;
    if (!write(out, args...)) return false;
    out.close();
    if (!out || !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return false;
    cleanup.Detach();
    return true;
}

// Write complete rows in chunks while retaining the buffer for the next rows.
static bool FlushReportBuffer(std::ofstream& outf, std::string& buffer, const bool finish = false)
{
    if (buffer.size() < ReportBufferSize && !finish) return true;
    outf.write(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    buffer.clear();
    if (finish) outf.flush();
    return outf.good();
}

static bool SaveCsv(std::ofstream& outf, const std::vector<std::wstring>& cols, const auto& items,
    const bool trailingNewline, const auto& writeItem)
{
    std::string buffer;
    buffer.reserve(ReportBufferSize);
    for (const auto& col : cols)
    {
        if (!buffer.empty()) buffer += ',';
        std::format_to(std::back_inserter(buffer), R"("{}")", WideToUtf8(col));
    }

    // Separate records with CRLF and retain each report's final-line convention.
    for (const auto& item : items)
    {
        buffer += "\r\n";
        writeItem(item, buffer);
        if (!FlushReportBuffer(outf, buffer)) return false;
    }
    if (trailingNewline) buffer += "\r\n";
    return FlushReportBuffer(outf, buffer, true);
}

ScanReport::Fields ScanReport::GetFields(const CItem* item, const char* unknownPhysical) const
{
    // CSV leaves unknown allocation sizes blank. JSON uses null.
    std::string physical;
    if (item->HasSizePhysical())
    {
        auto size = item->GetSizePhysicalRaw();
        if (!adjustedSizes.empty() && !item->IsLeaf())
        {
            if (const auto it = adjustedSizes.find(item); it != adjustedSizes.end()) size += it->second;
        }
        physical = std::to_string(size);
    }
    else physical = unknownPhysical;

    // Omit scan bookkeeping and process-local MTP path registrations.
    auto type = item->GetRawType() & ~(ITF_HARDLINK | ITHASH_MASK | ITF_EXTDATA);
    if (item->IsWslRoot() && !item->IsScanRoot()) type = type | EmbeddedWsl;
    if ((type & ITF_SCANERROR) && item->GetScanResult().outcome == ScanOutcome::Complete)
        type = type | InheritedScanError;
    return { item->IsTypeOrFlag(IT_MYCOMPUTER) ? item->GetName() : item->GetPath(), std::move(physical), type,
        item->IsTypeOrFlag(ITF_MTP) ? 0 : item->GetIndex() };
}

static bool SaveResultsCsv(std::ofstream& outf, const ScanReport& report,
    const std::vector<std::wstring>& cols, const bool includeOwner)
{
    return SaveCsv(outf, cols, report.items, false, [&](const CItem* item, std::string& buffer)
    {
        const auto row = report.GetFields(item, "");

        // Append the full path in bulk before formatting the remaining columns.
        buffer += '"';
        buffer += WideToUtf8(row.name);
        std::format_to(std::back_inserter(buffer), R"(",{},{},{},{},"{}",{},0x{:08X},0x{:016X})",
            item->GetFilesCount(),
            item->GetFoldersCount(),
            item->GetSizeLogical(),
            row.physical,
            WideToUtf8(FormatAttributes(item->GetAttributes())),
            ToTimePoint(item->GetLastChange()),
            std::to_underlying(row.type),
            row.index);
        if (includeOwner) std::format_to(std::back_inserter(buffer), R"(,"{}")", WideToUtf8(item->GetOwner(true)));
    });
}

// ── JSON save ─────────────────────────────────────────────────────────────────

static bool SaveJson(std::ofstream& outf, const std::vector<std::wstring>& cols,
    const auto& items, const auto& writeItem)
{
    // Pre-quote all column key strings once.
    std::vector<std::string> keys;
    for (const auto& col : cols) keys.push_back(JsonQuoteW(col));

    std::string buffer = "[\r\n";
    buffer.reserve(ReportBufferSize);
    bool first = true;
    for (const auto& item : items)
    {
        if (!first) buffer += ",\r\n";
        first = false;
        writeItem(item, keys, buffer);
        if (!FlushReportBuffer(outf, buffer)) return false;
    }
    buffer += "\r\n]\r\n";
    return FlushReportBuffer(outf, buffer, true);
}

static bool SaveResultsJson(std::ofstream& outf, const ScanReport& report,
    const std::vector<std::wstring>& cols, const bool includeOwner)
{
    return SaveJson(outf, cols, report.items, [&](const CItem* item, const auto& keys, std::string& buffer)
    {
        const auto row = report.GetFields(item, "null");
        const auto append = [&](const size_t field, const std::string_view value)
        {
            buffer += field == FIELD_NAME ? "{\r\n  " : ",\r\n  ";
            buffer += keys[field];
            buffer += ": ";
            buffer += value;
        };
        append(FIELD_NAME, JsonQuoteW(row.name));
        append(FIELD_FILES, std::to_string(item->GetFilesCount()));
        append(FIELD_FOLDERS, std::to_string(item->GetFoldersCount()));
        append(FIELD_SIZE_LOGICAL, std::to_string(item->GetSizeLogical()));
        append(FIELD_SIZE_PHYSICAL, row.physical);
        append(FIELD_ATTRIBUTES, JsonQuoteW(FormatAttributes(item->GetAttributes())));
        append(FIELD_LAST_CHANGE, JsonQuote(ToTimePoint(item->GetLastChange())));
        append(FIELD_ATTRIBUTES_WDS, std::format("\"0x{:08X}\"", std::to_underlying(row.type)));
        append(FIELD_INDEX, std::format("\"0x{:016X}\"", row.index));
        if (includeOwner) append(FIELD_OWNER, JsonQuoteW(item->GetOwner(true)));
        buffer += "\r\n}";
    });
}

bool SaveResults(const std::wstring& path, CItem* rootItem)
{
    const ScanReport report(rootItem);
    const bool includeOwner = COptions::IsColumnVisible(COptions::FileTreeColumnVisibility.Obj(), COL_OWNER);

    auto cols = GetScanColumns();
    if (!includeOwner) cols.erase(cols.begin() + FIELD_OWNER);

    return SaveReport(path, SaveResultsCsv, SaveResultsJson, report, cols, includeOwner);
}

static std::vector<std::tuple<std::wstring_view, const CItem*, bool>>
    CollectAndSortDupes(const CItemDupe* rootDupe)
{
    std::vector<std::tuple<std::wstring_view, const CItem*, bool>> dupeItems;
    for (const auto& dupeGroup : rootDupe->GetChildren())
        for (const auto& dupeFile : dupeGroup->GetChildren())
            if (const auto* dupeItem = dupeFile->GetLinkedItem(); dupeItem != nullptr)
                dupeItems.emplace_back(dupeGroup->GetHash(), dupeItem, dupeGroup->IsSampled());

    std::ranges::sort(dupeItems, [](const auto& a, const auto& b)
    {
        const auto& [hashA, itemA, sampledA] = a;
        const auto& [hashB, itemB, sampledB] = b;
        const auto sizeA = itemA->GetSizeLogical();
        const auto sizeB = itemB->GetSizeLogical();
        if (sizeA != sizeB) return sizeA > sizeB;
        if (const int hashCmp = hashA.compare(hashB); hashCmp != 0) return hashCmp < 0;
        return itemA->ComparePath(itemB) < 0;
    });
    return dupeItems;
}

static bool SaveDuplicatesCsv(std::ofstream& outf, const std::vector<std::wstring>& cols,
    const std::vector<std::tuple<std::wstring_view, const CItem*, bool>>& dupeItems)
{
    return SaveCsv(outf, cols, dupeItems, true, [](const auto& dupe, std::string& buffer)
    {
        const auto& [hash, linkedItem, sampled] = dupe;
        std::format_to(std::back_inserter(buffer), R"("{}","{}",{},{},{},"{}",{})",
            WideToUtf8(hash),
            WideToUtf8(linkedItem->GetPath()),
            linkedItem->GetSizeLogical(),
            linkedItem->GetSizePhysicalRaw(),
            ToTimePoint(linkedItem->GetLastChange()),
            WideToUtf8(FormatAttributes(linkedItem->GetAttributes())),
            sampled);
    });
}

// ── JSON dupe save ─────────────────────────────────────────────────────────────

static bool SaveDuplicatesJson(std::ofstream& outf,
    const std::vector<std::wstring>& cols,
    const std::vector<std::tuple<std::wstring_view, const CItem*, bool>>& dupeItems)
{
    // cols order: HASH, NAME, SIZE_LOGICAL, SIZE_PHYSICAL, LAST_CHANGE, ATTRIBUTES, SAMPLED_HASH
    return SaveJson(outf, cols, dupeItems, [&](const auto& dupe, const auto& keys, std::string& buffer)
    {
        const auto& [hash, item, sampled] = dupe;
        std::format_to(std::back_inserter(buffer),
            "{{\r\n  {}: {},\r\n  {}: {},\r\n  {}: {},\r\n  {}: {},\r\n"
            "  {}: {},\r\n  {}: {},\r\n  {}: {}\r\n}}",
            keys[0], JsonQuoteW(hash),
            keys[1], JsonQuoteW(item->GetPath()),
            keys[2], item->GetSizeLogical(),
            keys[3], item->GetSizePhysicalRaw(),
            keys[4], JsonQuote(ToTimePoint(item->GetLastChange())),
            keys[5], JsonQuoteW(FormatAttributes(item->GetAttributes())),
            keys[6], sampled);
    });
}

// ── public dispatcher ─────────────────────────────────────────────────────────

bool SaveDuplicates(const std::wstring& path, const CItemDupe* rootDupe)
{
    const std::vector cols =
    {
        Localization::Lookup(IDS_COL_HASH),
        Localization::Lookup(IDS_COL_NAME),
        Localization::Lookup(IDS_COL_SIZE_LOGICAL),
        Localization::Lookup(IDS_COL_SIZE_PHYSICAL),
        Localization::Lookup(IDS_COL_LAST_CHANGE),
        Localization::Lookup(IDS_COL_ATTRIBUTES),
        Localization::Lookup(IDS_COL_SAMPLED_HASH)
    };

    const auto dupeItems = CollectAndSortDupes(rootDupe);

    return SaveReport(path, SaveDuplicatesCsv, SaveDuplicatesJson, cols, dupeItems);
}

// ── permissions save ──────────────────────────────────────────────────────────

static bool SavePermissionsCsv(std::ofstream& outf, const std::vector<std::wstring>& cols,
    const std::span<const CItemPerm* const> items)
{
    return SaveCsv(outf, cols, items, true, [](const CItemPerm* item, std::string& buffer)
    {
        std::format_to(std::back_inserter(buffer), R"("{}","{}","{}","{}","{}",0x{:08X},"{}")",
            WideToUtf8(item->GetPath()),
            WideToUtf8(item->GetAccount()),
            WideToUtf8(CItemPerm::GetAccessTypeName(item->IsDeny())),
            WideToUtf8(CItemPerm::GetRightsLevelName(item->GetRightsLevel())),
            WideToUtf8(item->GetAppliesText()),
            item->GetAccessMask(),
            WideToUtf8(CItemPerm::GetInheritedName(item->IsInheritanceDisabled())));
    });
}

static bool SavePermissionsJson(std::ofstream& outf, const std::vector<std::wstring>& cols,
    const std::span<const CItemPerm* const> items)
{
    // cols order: NAME, ACCOUNT, ACCESS, RIGHTS, APPLIES_TO, MASK, INHERITANCE
    return SaveJson(outf, cols, items, [&](const CItemPerm* item, const auto& keys, std::string& buffer)
    {
        std::format_to(std::back_inserter(buffer),
            "{{\r\n  {}: {},\r\n  {}: {},\r\n  {}: {},\r\n  {}: {},\r\n"
            "  {}: {},\r\n  {}: \"0x{:08X}\",\r\n  {}: {}\r\n}}",
            keys[0], JsonQuoteW(item->GetPath()),
            keys[1], JsonQuoteW(item->GetAccount()),
            keys[2], JsonQuoteW(CItemPerm::GetAccessTypeName(item->IsDeny())),
            keys[3], JsonQuoteW(CItemPerm::GetRightsLevelName(item->GetRightsLevel())),
            keys[4], JsonQuoteW(item->GetAppliesText()),
            keys[5], item->GetAccessMask(),
            keys[6], JsonQuoteW(CItemPerm::GetInheritedName(item->IsInheritanceDisabled())));
    });
}

bool SavePermissions(const std::wstring& path, const std::span<const CItemPerm* const> items)
{
    const std::vector cols =
    {
        Localization::Lookup(IDS_COL_NAME),
        Localization::Lookup(IDS_COL_ACCOUNT),
        Localization::Lookup(IDS_COL_ACCESS),
        Localization::Lookup(IDS_COL_RIGHTS),
        Localization::Lookup(IDS_COL_APPLIES_TO),
        Localization::Lookup(IDS_COL_MASK),
        Localization::Lookup(IDS_COL_INHERITANCE)
    };

    return SaveReport(path, SavePermissionsCsv, SavePermissionsJson, cols, items);
}
