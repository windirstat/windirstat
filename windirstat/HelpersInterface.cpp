// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "HelpersInterface.h"
#include "Item.h"
#include "FinderMtp.h"
#include "FinderWsl.h"
#include "StorageSource.h"
#include "Options.h"
#include "Localization.h"
#include "Version.h"

template<LCTYPE Type>
static wchar_t GetLocaleSeparator() noexcept
{
    thread_local LCID cachedLocale = static_cast<LCID>(-1);
    thread_local wchar_t separator{};
    const LCID locale = COptions::GetLocaleForFormatting();
    if (locale != cachedLocale)
    {
        separator = GetLocaleString(Type, locale)[0];
        cachedLocale = locale;
    }
    return separator;
}

std::wstring FormatCount(ULONGLONG n) noexcept
{
    if (n == 0) return L"0";

    const wchar_t sep = GetLocaleSeparator<LOCALE_STHOUSAND>();
    std::array<WCHAR, 32> buffer;
    size_t pos = buffer.size();

    for (int count = 0; n > 0; ++count, n /= 10)
    {
        if (count && count % 3 == 0) buffer[--pos] = sep;
        buffer[--pos] = L'0' + n % 10;
    }

    return { buffer.begin() + pos, buffer.end() };
}

std::wstring GetLocaleString(const LCTYPE lctype, const LCID lcid)
{
    wchar_t name[LOCALE_NAME_MAX_LENGTH]{};
    if (!LCIDToLocaleName(lcid, name, std::size(name), LOCALE_ALLOW_NEUTRAL_NAMES) || !name[0]) return {};

    const int len = GetLocaleInfoEx(name, lctype, nullptr, 0);
    if (len <= 0) return {};

    std::wstring s(len - 1, L'\0');
    GetLocaleInfoEx(name, lctype, s.data(), len);
    return s;
}

std::wstring GetLocaleLanguage(const LANGID langid)
{
    const bool neutral = SUBLANGID(langid) == SUBLANG_NEUTRAL;
    auto label = GetLocaleString(neutral ? LOCALE_SENGLISHLANGUAGENAME : LOCALE_SENGLISHDISPLAYNAME, langid);
    label += L" - ";
    label += GetLocaleString(neutral ? LOCALE_SNATIVELANGUAGENAME : LOCALE_SNATIVEDISPLAYNAME, langid);
    return label;
}

std::wstring FormatBytes(const ULONGLONG n) noexcept
{
    if (COptions::UseSizeSuffixes) return FormatSizeSuffixes(n);
    return FormatCount(n) + L" " + GetSizeUnitLabels().front();
}

std::wstring FormatSizeSuffixes(const ULONGLONG n) noexcept
{
    using namespace wds;

    // Promote to MiB, GiB or TiB half a smaller unit below the boundary.
    static constexpr struct {
        ULONGLONG bytes;
        ULONGLONG threshold;
        size_t unit;
    } units[] = {
        {Ti, Ti - Gi / 2, 4},
        {Gi, Gi - Mi / 2, 3},
        {Mi, Mi - Ki / 2, 2},
        {Ki, Ki,          1},
    };

    for (const auto& [bytes, threshold, unit] : units) [[msvc::flatten]]
    {
        if (n < threshold) continue;

        return FormatDouble(static_cast<double>(n)
            / static_cast<double>(bytes)) + L" " + GetSizeUnitLabels()[unit];
    }
    return std::to_wstring(n) + L" " + GetSizeUnitLabels().front();
}

std::wstring FormatDouble(const double d) noexcept
{
    assert(d >= 0);
    const int hundredths = std::lround(d * 100);
    const int fraction = hundredths % 100;
    auto result = std::to_wstring(hundredths / 100);
    result += GetLocaleSeparator<LOCALE_SDECIMAL>();
    result += static_cast<wchar_t>(L'0' + fraction / 10);
    result += static_cast<wchar_t>(L'0' + fraction % 10);
    return result;
}

std::wstring FormatFileTime(const FILETIME& t, const bool seconds) noexcept
{
    // Convert with the UTC offset of the date itself. FileTimeToLocalFileTime always applies today's offset.
    SYSTEMTIME utc, st;
    if (FileTimeToSystemTime(&t, &utc) == 0 || SystemTimeToTzSpecificLocalTime(nullptr, &utc, &st) == 0)
    {
        return {};
    }

    const LCID lcid = COptions::GetLocaleForFormatting();

    std::array<WCHAR, 64> date;
    const int dateSize = GetDateFormat(lcid, DATE_SHORTDATE, &st, nullptr, date.data(), std::ssize(date));
    if (dateSize == 0) return {};

    const bool showSeconds = seconds || COptions::ShowTimeSeconds;
    const DWORD timeFlags = showSeconds ? 0 : TIME_NOSECONDS;
    std::wstring timeFormat;
    if (showSeconds)
    {
        timeFormat = GetLocaleString(LOCALE_STIMEFORMAT, lcid);
        bool quoted = false, hasSeconds = false;
        size_t minuteEnd = std::wstring::npos;
        for (const auto [i, c] : std::views::enumerate(timeFormat))
        {
            if (c == L'\'') quoted = !quoted;
            if (quoted) continue;
            if (c == L'm') minuteEnd = i + 1;
            if (c == L's')
            {
                hasSeconds = true;
                break;
            }
        }

        // Custom Windows time formats can omit seconds even without TIME_NOSECONDS.
        if (!hasSeconds)
        {
            if (minuteEnd == std::wstring::npos)
                timeFormat = GetLocaleString(LOCALE_STIMEFORMAT | LOCALE_NOUSEROVERRIDE, lcid);
            else
            {
                std::wstring separator = GetLocaleString(LOCALE_STIME, lcid);
                ReplaceString(separator, L"'", L"''");
                timeFormat.insert(minuteEnd, L"'" + separator + L"'ss");
            }
        }
    }
    const wchar_t* format = timeFormat.empty() ? nullptr : timeFormat.c_str();

    // Most localized times fit on the stack, including the terminator.
    std::array<WCHAR, 64> clock;
    if (GetTimeFormat(lcid, timeFlags, &st, format, clock.data(), std::ssize(clock)) > 0)
        return std::wstring(date.data(), dateSize - 1) + L"  " + clock.data();

    // Custom formats may need a larger buffer.
    std::wstring time(GetTimeFormat(lcid, timeFlags, &st, format, nullptr, 0), L'\0');
    if (time.empty() || GetTimeFormat(lcid, timeFlags, &st, format, time.data(), static_cast<int>(time.size())) == 0)
    {
        return {};
    }
    time.pop_back();

    return std::wstring(date.data(), dateSize - 1) + L"  " + time;
}

static constexpr struct { DWORD flag; wchar_t code; } attributeCodes[] =
{
    { FILE_ATTRIBUTE_READONLY, wds::chrAttributeReadonly },
    { FILE_ATTRIBUTE_HIDDEN, wds::chrAttributeHidden },
    { FILE_ATTRIBUTE_SYSTEM, wds::chrAttributeSystem },
    { FILE_ATTRIBUTE_ARCHIVE, wds::chrAttributeArchive },
    { FILE_ATTRIBUTE_COMPRESSED, wds::chrAttributeCompressed },
    { FILE_ATTRIBUTE_ENCRYPTED, wds::chrAttributeEncrypted },
    { FILE_ATTRIBUTE_OFFLINE, wds::chrAttributeOffline },
    { FILE_ATTRIBUTE_SPARSE_FILE, wds::chrAttributeSparse },
};

std::wstring FormatAttributes(const DWORD attr) noexcept
{
    if (attr == INVALID_FILE_ATTRIBUTES) return wds::strInvalidAttributes;

    std::wstring attributes;
    for (const auto& [flag, code] : attributeCodes)
        if (attr & flag) attributes += code;

    return attributes;
}

std::wstring FormatHex(const std::span<const BYTE> bytes, const bool upper)
{
    if (bytes.empty()) return {};

    const wchar_t* digits = upper ? L"0123456789ABCDEF" : L"0123456789abcdef";

    std::wstring out;
    out.resize_and_overwrite(bytes.size() * 2, [&](wchar_t* buffer, const size_t size) noexcept {
        for (const auto [i, b] : std::views::enumerate(bytes))
        {
            buffer[2 * i] = digits[b >> 4];
            buffer[2 * i + 1] = digits[b & 0x0F];
        }
        return size;
    });
    return out;
}

std::wstring FormatMilliseconds(const ULONGLONG ms) noexcept
{
    const auto totalSeconds = (ms + 500) / 1000;
    const auto hours = totalSeconds / 3600;
    const auto minutes = totalSeconds / 60 % 60;
    const auto seconds = totalSeconds % 60;
    return hours == 0 ? std::format(L"{}:{:02}", minutes, seconds) :
        std::format(L"{}:{:02}:{:02}", hours, minutes, seconds);
}

std::wstring FormatVolumeNameOfRootPath(const std::wstring& rootPath)
{
    const std::wstring volumeName = GetVolumeName(rootPath);
    return volumeName.empty() ? rootPath : FormatVolumeName(rootPath, volumeName);
}

std::wstring FormatVolumeName(const std::wstring& rootPath, const std::wstring& volumeName)
{
    return std::format(L"{} ({:.2})", volumeName, rootPath);
}

// File and path helpers
std::wstring GetFolderNameFromPath(const std::wstring_view path)
{
    return std::filesystem::path(path).parent_path().wstring();
}

std::wstring GetBaseNameFromPath(const std::wstring_view path)
{
    return std::filesystem::path(path).filename().wstring();
}

std::wstring EscapeGlobLiteral(const std::wstring_view value)
{
    std::wstring result;
    result.reserve(value.size());
    for (const wchar_t c : value)
    {
        if (c == L'[' || c == L'*' || c == L'?') result.append({ L'[', c, L']' });
        else result += c;
    }
    return result;
}

std::wstring GlobToRegex(const std::wstring_view glob)
{
    // A bracketed wildcard or opening bracket denotes the literal character.
    std::wstring regex;
    regex.reserve(glob.size());
    for (size_t i = 0; i < glob.size(); ++i)
    {
        wchar_t c = glob[i];
        if (c == L'[' && i + 2 < glob.size() && glob[i + 2] == L']' &&
            std::wstring_view(L"[*?").contains(glob[i + 1]))
        {
            c = glob[i + 1];
            i += 2;
        }
        else if (c == L'*')
        {
            while (i + 1 < glob.size() && glob[i + 1] == L'*') ++i;
            regex += LR"([^\\/:]*)";
            continue;
        }
        else if (c == L'?')
        {
            regex += LR"([^\\/:])";
            continue;
        }
        if (std::wstring_view(LR"(\.^$|()[]{}+*?)").contains(c)) regex += L'\\';
        regex += c;
    }

    return regex;
}

// String helpers
void ReplaceString(std::wstring& subject, const std::wstring_view search, const std::wstring_view replace)
{
    if (search.empty()) return;

    for (size_t i = 0; (i = subject.find(search, i)) != std::wstring::npos; i += replace.length())
    {
        subject.replace(i, search.length(), replace);
    }
}

std::wstring& TrimString(std::wstring& s, const wchar_t c, const bool endOnly) noexcept
{
    s.erase(s.find_last_not_of(c) + 1);
    if (!endOnly && !s.empty()) s.erase(0, s.find_first_not_of(c));
    return s;
}

std::wstring MakeLower(std::wstring lower)
{
    _wcslwr_s(lower.data(), lower.size() + 1);
    return lower;
}

std::wstring InvariantLower(const std::wstring_view text)
{
    // Most file suffixes are short ASCII strings. Only invoke Windows case mapping for Unicode.
    std::wstring lower(text);
    for (auto& c : lower)
    {
        if (c >= 128)
        {
            const int length = static_cast<int>(text.size());
            LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, text.data(), length,
                lower.data(), length, nullptr, nullptr, 0);
            break;
        }
        c = AsciiLower(c);
    }
    return lower;
}

std::wstring JoinString(const std::vector<std::wstring>& items, const WCHAR delim)
{
    if (items.empty()) return {};
    if (items.size() == 1) return items.front();

    // Write a delimiter after every item and exclude the last one from the returned length.
    size_t len = items.size();
    for (const auto& item : items) len += item.size();
    std::wstring result;
    result.resize_and_overwrite(len, [&](wchar_t* out, const size_t size) noexcept {
        for (const auto& item : items)
        {
            out = std::copy(item.begin(), item.end(), out);
            *out++ = delim;
        }
        return size - 1;
    });
    return result;
}

// Quotes one argument so that CommandLineToArgvW-compatible parsers read it back unchanged.
std::wstring QuoteArgument(const std::wstring_view argument)
{
    if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == argument.npos) return std::wstring(argument);

    std::wstring quoted = L"\"";
    quoted.reserve(argument.size() + 2);
    size_t backslashes = 0;
    for (const wchar_t c : argument)
    {
        if (c == L'\\') { ++backslashes; continue; }
        quoted.append(c == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
        backslashes = 0;
        quoted += c;
    }
    quoted.append(backslashes * 2, L'\\').push_back(L'"');
    return quoted;
}

std::vector<std::wstring> SplitString(const std::wstring_view text, const WCHAR delim, const bool trim)
{
    std::vector<std::wstring> selections;
    for (const auto part : std::views::split(text, delim))
    {
        auto& selection = selections.emplace_back(std::from_range, part);
        if (trim) TrimString(selection);
    }
    return selections;
}

std::vector<std::wstring> NormalizeScanPaths(const std::wstring& pathSpec)
{
    std::vector<std::pair<std::wstring, std::wstring>> roots;
    std::vector<RemoteTarget> remote;
    for (auto& path : SplitString(pathSpec, wds::chrPipe, false))
    {
        if (path.empty()) continue;
        if (StorageSource::IsPath(path))
        {
            // Compare remote prefixes on the same connection, respecting WebDAV directory boundaries.
            auto target = StorageSource::Parse(path);
            if (!target) continue;
            target->EndCollection();
            if (std::ranges::any_of(remote, [&](const auto& other)
            {
                return target->SameConnection(other) && target->prefix.starts_with(other.prefix);
            })) continue;
            std::erase_if(remote, [&](const auto& other)
            {
                return target->SameConnection(other) && other.prefix.starts_with(target->prefix);
            });
            remote.push_back(std::move(*target));
            continue;
        }
        const bool isMtp = FinderMtp::IsPath(path);
        if (!isMtp)
        {
            if (path.back() == L':') path += L'\\';

            // Preserve literal trailing dots and spaces instead of resolving a different folder.
            if (!path.starts_with(LR"(\\?\)"))
            {
                std::filesystem::path candidate(path);
                bool preserveNames = false;
                for (const auto& part : candidate)
                {
                    const auto& name = part.native();
                    if (!name.empty() && name != L"." && name != L".." &&
                        (name.back() == L'.' || name.back() == L' ')) preserveNames = true;
                }
                if (preserveNames)
                {
                    std::error_code error;
                    if (!candidate.is_absolute())
                    {
                        auto base = candidate.has_root_name() ? std::filesystem::absolute(candidate.root_name(), error) :
                            std::filesystem::current_path(error);
                        if (error) continue;
                        if (candidate.has_root_directory()) base = base.root_path();
                        candidate = base / candidate.relative_path();
                    }
                    path = Finder::MakeLongPathCompatible(candidate.lexically_normal().wstring());
                }
                else
                {
                    const SmartPointer fullPath(free, _wfullpath(nullptr, path.c_str(), 0));
                    if (fullPath != nullptr) path = fullPath.Get();
                }
            }

            // The shell and change notifications report long names, so a scan never starts from 8.3 aliases
            path = FinderWsl::ExpandShortNames(std::move(path));
        }

        // Compare complete components, treating ordinary and extended paths alike.
        std::wstring key = FinderWsl::GetPathKey(path);
        if (key.empty()) key = MakeLower(isMtp ? path : Finder::MakeLongPathCompatible(path));
        while (key.ends_with(L'\\')) key.pop_back();
        key += L'\\';
        if (std::ranges::any_of(roots, [&key](const auto& root) { return key.starts_with(root.second); })) continue;
        std::erase_if(roots, [&key](const auto& root) { return root.second.starts_with(key); });
        roots.emplace_back(std::move(path), std::move(key));
    }

    std::vector<std::wstring> paths;
    paths.reserve(roots.size() + remote.size());
    for (auto& path : roots | std::views::keys) paths.push_back(std::move(path));
    for (const auto& target : remote) paths.push_back(target.ToString());
    return paths;
}

// Attribute parsing
DWORD ParseAttributes(const std::wstring_view& attributes) noexcept
{
    if (attributes.empty()) return 0;
    if (attributes == wds::strInvalidAttributes) return INVALID_FILE_ATTRIBUTES;

    DWORD attr = 0;
    for (const auto& [flag, code] : attributeCodes)
        if (attributes.contains(code)) attr |= flag;
    return attr;
}

// Size specifiers
const std::array<std::wstring, 5>& GetSizeUnitLabels() noexcept
{
    static const std::array labels{ Localization::Lookup(IDS_SPEC_BYTES), Localization::Lookup(IDS_SPEC_KiB),
        Localization::Lookup(IDS_SPEC_MiB), Localization::Lookup(IDS_SPEC_GiB), Localization::Lookup(IDS_SPEC_TiB) };
    return labels;
}

// System information
FILETIME CurrentSystemFileTime() noexcept
{
    FILETIME result;
    GetSystemTimeAsFileTime(&result); // Windows 7 compatible
    return result;
}

std::wstring GetCOMSPEC()
{
    std::array<WCHAR, MAX_PATH> cmd;
    DWORD size = GetEnvironmentVariable(L"COMSPEC", cmd.data(), std::ssize(cmd));
    if (size != 0 && size < cmd.size()) return { cmd.data(), size };

    for (std::wstring path; size != 0; )
    {
        path.resize(size);
        size = GetEnvironmentVariable(L"COMSPEC", path.data(), size);
        if (size != 0 && size < path.size()) { path.resize(size); return path; }
    }
    VTRACE(L"COMSPEC not set.");
    return L"cmd.exe";
}

const std::wstring& GetSysDirectory() noexcept
{
    static std::wstring s;
    if (!s.empty()) return s;
    s.resize(MAX_PATH), ::GetSystemDirectory(s.data(), MAX_PATH);
    s.resize(wcslen(s.data()));
    return s;
}

// UI helpers
void DisplayError(const std::wstring& error)
{
    ShowMessageBox(error, MB_OK | MB_ICONERROR);
}

std::wstring TranslateError(const HRESULT hr)
{
    SmartPointer lpMsgBuf(LocalFree, static_cast<LPVOID>(nullptr));
    if (FormatMessage(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, hr, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&lpMsgBuf), 0, nullptr) == 0)
    {
        return std::format(L"Windows error {:#08x}", static_cast<DWORD>(hr));

    }
    return static_cast<LPWSTR>(*lpMsgBuf);
}

bool ShellExecuteWrapper(const std::wstring& lpFile, const std::wstring& lpParameters, const std::wstring& lpVerb,
    const HWND hwnd, const std::wstring& lpDirectory, const INT nShowCmd, const ULONG fMask, HANDLE* process)
{
    CWaitCursor wc;

    SHELLEXECUTEINFO sei = {
        .cbSize = sizeof(SHELLEXECUTEINFO),
        .fMask = fMask | (process != nullptr ? SEE_MASK_NOCLOSEPROCESS : 0),
        .hwnd = hwnd,
        .lpVerb = lpVerb.empty() ? nullptr : lpVerb.c_str(),
        .lpFile = lpFile.empty() ? nullptr : lpFile.c_str(),
        .lpParameters = lpParameters.empty() ? nullptr : lpParameters.c_str(),
        .lpDirectory = lpDirectory.empty() ? nullptr : lpDirectory.c_str(),
        .nShow = nShowCmd
    };

    const bool bResult = ::ShellExecuteEx(&sei);
    if (process != nullptr) *process = sei.hProcess;
    if (!bResult && GetLastError() != ERROR_CANCELLED)
    {
        DisplayError(L"ShellExecute failed: " + TranslateError(GetLastError()));
    }
    return bResult;
}

bool ExecuteCommandInConsole(const std::wstring& command, const std::wstring& title)
{
    const std::wstring cmd = GetSysDirectory() + L"\\CMD.EXE";
    const std::wstring cmdline = std::format(LR"(/C "TITLE {} - {} & {} & PAUSE")",
        wds::strWinDirStat, title, command);

    return ShellExecuteWrapper(cmd, cmdline, L"runas");
}

std::wstring GetLocalizedMenuText(const std::wstring_view textId, const std::wstring_view detail)
{
    static const std::wregex decorations(LR"(\s*\(&[^&]\)(?=\.{3}|…|\t|$)|\t.*$|&(&?))",
        std::regex_constants::optimize);
    std::wstring text = ReplaceRegex(Localization::Lookup(textId), decorations, L"$1");
    if (detail.empty()) return text;
    return std::format(L"{} ({})", text, detail);
}

// Shell item array
PIDLIST_ABSOLUTE CreateShellPidl(const std::wstring& path)
{
    // Strip the app's MTP marker so the shell can parse the underlying namespace path
    const std::wstring shellPath = FinderMtp::StripPrefix(path);
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(SHParseDisplayName(shellPath.c_str(), nullptr, &pidl, 0, nullptr))) return nullptr;
    return pidl;
}

PIDLIST_ABSOLUTE CreateShellPidl(const CItem* item)
{
    if (item == nullptr || item->IsTypeOrFlag(ITF_REMOTE)) return nullptr;
    if (item->IsTypeOrFlag(IT_MYCOMPUTER))
    {
        PIDLIST_ABSOLUTE pidl = nullptr;
        return SUCCEEDED(SHGetKnownFolderIDList(FOLDERID_ComputerFolder, 0, nullptr, &pidl)) ? pidl : nullptr;
    }
    if (!item->IsTypeOrFlag(ITF_MTP)) return CreateShellPidl(item->GetPath());

    // Prefer the registered MTP PIDL, then rebuild one from the stored shell path
    if (PIDLIST_ABSOLUTE pidl = FinderMtp::CloneShellPidl(item->GetIndex()); pidl != nullptr) return pidl;
    const std::wstring shellPath = FinderMtp::GetShellPath(item->GetIndex());
    return shellPath.empty() ? nullptr : CreateShellPidl(shellPath);
}

CComPtr<IShellItemArray> CreateShellItemArray(const std::vector<CItem*>& items, const CProgressDlg* progress,
    const bool partial)
{
    // Keep resolved PIDLs alive while collecting the raw pointers required by the shell
    std::vector<SmartPointer<LPITEMIDLIST, decltype(&CoTaskMemFree)>> pidlHolders;
    std::vector<LPCITEMIDLIST> pidls;
    pidlHolders.reserve(items.size());
    pidls.reserve(items.size());

    // Share one parent binding across consecutive sibling files; parse folders in full for shell identity.
    const CItem* boundParent = nullptr;
    SmartPointer<LPITEMIDLIST, decltype(&CoTaskMemFree)> parentPidl(CoTaskMemFree);
    CComPtr<IShellFolder> folder;

    // Resolve each application item, failing rather than returning a partial selection unless asked to skip items
    for (const auto& item : items)
    {
        if (progress && progress->IsCancelled()) return {};
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (const CItem* parent = item->GetParent(); parent != nullptr && item->IsTypeOrFlag(IT_FILE) &&
            item->SupportsFilesystemApis() && parent->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY))
        {
            if (boundParent != parent)
            {
                boundParent = parent;
                folder.Release();
                parentPidl = CreateShellPidl(parent);
                if (parentPidl) SHBindToObject(nullptr, parentPidl, nullptr, IID_PPV_ARGS(&folder));
            }
            PIDLIST_RELATIVE child = nullptr;
            std::wstring name(item->GetNameView());
            if (folder && SUCCEEDED(folder->ParseDisplayName(nullptr, nullptr, name.data(), nullptr, &child, nullptr)))
            {
                pidl = ILCombine(parentPidl, child);
                CoTaskMemFree(child);
            }
        }
        if (pidl == nullptr) pidl = CreateShellPidl(item);
        if (!pidl)
        {
            if (partial) continue;
            return {};
        }
        pidlHolders.emplace_back(CoTaskMemFree, pidl);
        pidls.push_back(pidl);
    }

    // Aggregate the resolved PIDLs into a shell item array
    CComPtr<IShellItemArray> psia;
    if (!pidls.empty())
        SHCreateShellItemArrayFromIDLists(static_cast<UINT>(pidls.size()), pidls.data(), &psia);
    return psia;
}

// Shell file operation
CComPtr<IFileOperation> CreateFileOperation(const HWND owner, const DWORD flags)
{
    CComPtr<IFileOperation> operation;
    if (FAILED(operation.CoCreateInstance(CLSID_FileOperation)) || FAILED(operation->SetOwnerWindow(owner)) ||
        FAILED(operation->SetOperationFlags(flags))) return {};
    return operation;
}

HRESULT PerformFileOperation(IFileOperation* operation, const DWORD flags, const CProgressDlg& progress,
    const ScannedShellFiles* scannedFiles)
{
    // Stops a shell file operation once the dialog is cancelled
    class CFileOperationCancelSink final : public IFileOperationProgressSink
    {
        const CProgressDlg& m_progress;
        const ScannedShellFiles* m_files;
        std::atomic<ULONG> m_refs = 1;

        HRESULT CancelIfRequested() const
        {
            return m_progress.IsCancelled() ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : S_OK;
        }

    public:
        CFileOperationCancelSink(const CProgressDlg& progress, const ScannedShellFiles* files) :
            m_progress(progress), m_files(files) {}

        STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
        {
            if (ppv == nullptr) return E_POINTER;
            if (riid != IID_IUnknown && riid != __uuidof(IFileOperationProgressSink))
            {
                *ppv = nullptr;
                return E_NOINTERFACE;
            }
            *ppv = static_cast<IFileOperationProgressSink*>(this);
            AddRef();
            return S_OK;
        }
        STDMETHODIMP_(ULONG) AddRef() override { return ++m_refs; }
        STDMETHODIMP_(ULONG) Release() override
        {
            const ULONG refs = --m_refs;
            if (refs == 0) delete this;
            return refs;
        }

        // Failing before an item cancels it and every operation still pending
        STDMETHODIMP PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return CancelIfRequested(); }
        STDMETHODIMP PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return CancelIfRequested(); }
        STDMETHODIMP PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return CancelIfRequested(); }
        STDMETHODIMP PreDeleteItem(DWORD, IShellItem* item) override
        {
            // Recheck at the shell callback because a queued entry may have changed during preparation. The scan
            // root may be spelled in another case than the shell's path, so paths compare without case. A refusal
            // ends the whole operation, which then reports a missing file rather than a cancellation.
            if (m_files == nullptr || m_progress.IsCancelled()) return CancelIfRequested();
            CComHeapPtr<wchar_t> path;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path)
            {
                const std::wstring target = Finder::MakeLongPathCompatible(path.m_pData);
                auto [first, last] = m_files->equal_range(MakeLower(target));

                // Expand 8.3 descendant paths only for lookup while still verifying the path being deleted.
                std::wstring expanded;
                if (first == last && target.contains(L'~'))
                {
                    expanded = FinderWsl::ExpandShortNames(target);
                    std::tie(first, last) = m_files->equal_range(MakeLower(expanded));
                }

                // Never accept a different sibling's identity when the shell supplied the exact spelling.
                if (first != last && std::next(first) != last)
                {
                    const auto& spelling = expanded.empty() ? target : expanded;
                    const auto exact = std::find_if(first, last,
                        [&](const auto& entry) { return entry.second->GetPathLong() == spelling; });
                    if (exact != last) { first = exact; last = std::next(exact); }
                }
                for (; first != last; ++first)
                    if (OpenScannedEntry(first->second, target, false,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE).IsValid()) return S_OK;
            }
            else
            {
                // A device entry has no file system path; the walk verified it against the device's own listing
                SFGAOF attributes{};
                if (SUCCEEDED(item->GetAttributes(SFGAO_FILESYSTEM, &attributes)) &&
                    !(attributes & SFGAO_FILESYSTEM)) return S_OK;
            }
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        }
        STDMETHODIMP PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return CancelIfRequested(); }

        // The shell walks the whole selection before its first item and only reports progress meanwhile
        STDMETHODIMP UpdateProgress(UINT, UINT) override { return CancelIfRequested(); }

        STDMETHODIMP StartOperations() override { return S_OK; }
        STDMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
        STDMETHODIMP PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
        STDMETHODIMP PostMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
        STDMETHODIMP PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
        STDMETHODIMP PostDeleteItem(DWORD, IShellItem*, HRESULT, IShellItem*) override { return S_OK; }
        STDMETHODIMP PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
        STDMETHODIMP ResetTimer() override { return S_OK; }
        STDMETHODIMP PauseTimer() override { return S_OK; }
        STDMETHODIMP ResumeTimer() override { return S_OK; }
    };

    if (progress.IsCancelled()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    DWORD cookie = 0;
    CComPtr<IFileOperationProgressSink> sink;
    sink.Attach(new CFileOperationCancelSink(progress, scannedFiles));
    if (const HRESULT result = operation->Advise(sink, &cookie); FAILED(result)) return result;
    const HRESULT result = operation->PerformOperations();
    operation->Unadvise(cookie);

    // Cancelling Microsoft's dialog can still report success
    BOOL aborted = FALSE;
    if (result == COPYENGINE_E_USER_CANCELLED || ((flags & FOF_SILENT) == 0 && SUCCEEDED(result) &&
        SUCCEEDED(operation->GetAnyOperationsAborted(&aborted)) && aborted)) return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    return result;
}

// Context menu
CComPtr<IContextMenu> GetContextMenu(const std::vector<CItem*>& items)
{
    // Require a complete shell selection before requesting its context-menu handler
    const CComPtr<IShellItemArray> shellItems = CreateShellItemArray(items);
    if (shellItems == nullptr) return {};

    CComPtr<IContextMenu> contextMenu;
    if (FAILED(shellItems->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(&contextMenu)))) return {};
    return contextMenu;
}

// Application info
std::wstring GetAppTitle()
{
    auto title = Localization::LookupNeutral(IDS_APP_TITLE);
    if (CDirStatApp::InPortableMode()) title.append(L" ").append(Localization::Lookup(IDS_PORTABLE));
    if constexpr (!PRODUCTION) title += L" Beta";
    std::format_to(std::back_inserter(title), L" {}.{}.{}", PRD_MAJVER, PRD_MINVER, PRD_PATCH);
    return title;
}

std::wstring GetAppFileName(const std::wstring& ext)
{
    static const std::wstring path = [] {
        std::wstring buffer(MAX_PATH, wds::chrNull);
        DWORD length;
        while ((length = GetModuleFileName(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()))) == buffer.size())
            buffer.resize(buffer.size() * 2);
        buffer.resize(length);
        return buffer;
    }();

    // Substitute the extension when requested.
    if (!ext.empty()) return std::filesystem::path(path).replace_extension(ext);
    return path;
}

std::wstring GetAppFolder()
{
    return std::filesystem::path(GetAppFileName()).parent_path().wstring();
}

// Resources
std::wstring GetTextResource(const UINT id)
{
    // Locate the LZX cabinet embedded as a text resource
    const HRSRC resource = ::FindResource(nullptr, MAKEINTRESOURCE(id), L"TEXT");
    const auto data = resource != nullptr ?
        static_cast<const BYTE*>(LockResource(LoadResource(nullptr, resource))) : nullptr;
    if (data == nullptr) return {};

    // FDI callbacks have no context and open the cabinet repeatedly, so hold state per thread.
    thread_local std::span<const BYTE> cabinet;
    thread_local std::vector<size_t> positions;
    thread_local std::string output;
    cabinet = { data, SizeofResource(nullptr, resource) };
    positions.clear();
    output.clear();

    // Decompress the single file in the cabinet into the output buffer
    ERF erf{};
    const SmartPointer hfdi(FDIDestroy, FDICreate(
        +[](const ULONG cb) -> void* { return malloc(cb); },
        +[](void* pv) { free(pv); },
        +[](char*, int, int) -> INT_PTR { positions.push_back(0); return static_cast<INT_PTR>(positions.size()); },
        +[](const INT_PTR hf, void* pv, const UINT cb) -> UINT {
            size_t& pos = positions[hf - 1];
            const size_t read = std::min<size_t>(cb, cabinet.size() - pos);
            memcpy(pv, cabinet.data() + pos, read);
            pos += read;
            return static_cast<UINT>(read);
        },
        +[](INT_PTR, void* pv, const UINT cb) -> UINT { output.append(static_cast<const char*>(pv), cb); return cb; },
        +[](INT_PTR) { return 0; },
        +[](const INT_PTR hf, const long dist, const int seektype) -> long {
            size_t& pos = positions[hf - 1];
            pos = (seektype == SEEK_SET ? 0 : seektype == SEEK_CUR ? pos : cabinet.size()) + dist;
            return static_cast<long>(pos);
        },
        cpu80386, &erf));
    if (!hfdi || !FDICopy(hfdi, std::string().data(), std::string().data(), 0,
        +[](const FDINOTIFICATIONTYPE fdint, PFDINOTIFICATION) -> INT_PTR {
            return fdint == fdintCOPY_FILE || fdint == fdintCLOSE_FILE_INFO;
        }, nullptr, nullptr)) return {};

    return Localization::ConvertToWideString(std::exchange(output, {}));
}

std::wstring_view GetAcceleratorString(const UINT commandID)
{
    static std::vector<std::pair<UINT, std::wstring>> cache;

    // Populate the cache on first use
    if (cache.empty())
    {
        // Define mappings for modifier keys and special keys to their string representations
        struct KeyName { UINT key; std::wstring_view name; };
        static constexpr KeyName Modifiers[] = {
            { FCONTROL,      L"Ctrl"  }, { FALT,        L"Alt"   }, { FSHIFT,      L"Shift" } },
        SpecialKeys[] = {
            // Directional Keys
            { VK_UP,         L"↑"     }, { VK_DOWN,     L"↓"     }, { VK_LEFT,     L"←"     }, { VK_RIGHT,     L"→"     },
            // Numpad Keys
            { VK_ADD,        L"Num +" }, { VK_SUBTRACT, L"Num -" }, { VK_MULTIPLY, L"Num *" }, { VK_DIVIDE,    L"Num /" },
            { VK_DECIMAL,    L"Num ." },
            // Other Special Keys
            { VK_INSERT,     L"Ins"   }, { VK_DELETE,   L"Del"   }, { VK_HOME,     L"Home"  }, { VK_END,       L"End"   },
            { VK_PRIOR,      L"PgUp"  }, { VK_NEXT,     L"PgDn"  }, { VK_OEM_PLUS, L"+"     }, { VK_OEM_MINUS, L"-"     },
            { VK_OEM_PERIOD, L"."     }, { VK_TAB,      L"Tab"   }, { VK_RETURN,   L"Enter" }, { VK_SPACE,     L"Space" }
        };

        // Load all accelerator objects and get count
        const HACCEL hAccel = LoadAccelerators(GetAppInstance(), MAKEINTRESOURCE(IDR_MAINFRAME));
        const int count = CopyAcceleratorTable(hAccel, nullptr, 0);
        if (count == 0) return {};

        // Read all from the table
        std::vector<ACCEL> accels(count);
        CopyAcceleratorTable(hAccel, accels.data(), count);

        // Group shortcuts by command and list numpad operators last within each group.
        std::ranges::sort(accels, [](const ACCEL& firstAccel, const ACCEL& secondAccel) {
            if (firstAccel.cmd != secondAccel.cmd) return firstAccel.cmd < secondAccel.cmd;
            auto isNumpadKey = [](const ACCEL& entry) { return (entry.key >= VK_MULTIPLY && entry.key <= VK_DIVIDE); };
            return !isNumpadKey(firstAccel) && isNumpadKey(secondAccel);
        });

        // Compute strings for all the commands in the table
        cache.reserve(accels.size());
        for (const auto& [virtKey, key, cmd] : accels)
        {
            if (cache.empty() || cache.back().first != cmd) cache.emplace_back(cmd, wds::strEmpty);
            auto& result = cache.back().second;

            if (!result.empty()) result.append(L" / ");

            // Build modifier string
            for (const auto& [keyMod, name] : Modifiers)
            {
                if (virtKey & keyMod) result.append(name).push_back(L'+');
            }

            // Literal characters and alphanumeric virtual keys use their character code directly.
            if (!(virtKey & FVIRTKEY) || (key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9'))
                result.push_back(static_cast<WCHAR>(key));
            else if (key >= VK_F1 && key <= VK_F24)
                std::format_to(std::back_inserter(result), L"F{}", key - VK_F1 + 1);

            // Special keys
            else if (const auto it = std::ranges::find(SpecialKeys, key, &KeyName::key);
                it != std::ranges::end(SpecialKeys))
                result.append(it->name);

            // Fallback for other keys - show hex code
            else std::format_to(std::back_inserter(result), L"VK_{:X}", key);
        }
    }

    // Look up the requested command ID in the cache
    const auto cacheEntry = std::ranges::lower_bound(cache, commandID, {}, &std::pair<UINT, std::wstring>::first);
    if (cacheEntry == cache.end() || cacheEntry->first != commandID) return {};
    return cacheEntry->second;
}

// Return the deleted text when handled, or nullopt when the message does not remove a history entry.
std::optional<std::wstring> RemoveSelectedHistoryEntry(const MSG* pMsg, CComboBox& comboBox,
    std::vector<std::wstring>& history)
{
    if (pMsg == nullptr || pMsg->message != WM_KEYDOWN || pMsg->wParam != VK_DELETE ||
        (pMsg->hwnd != comboBox.m_hWnd && ::GetParent(pMsg->hwnd) != comboBox.m_hWnd) ||
        !comboBox.GetDroppedState()) return std::nullopt;

    const int selection = comboBox.GetCurSel();
    if (selection == CB_ERR) return std::nullopt;

    auto removed = comboBox.GetItemText(selection);
    const auto entry = std::ranges::find(history, removed);
    if (entry == history.end() || comboBox.DeleteString(selection) == CB_ERR) return std::nullopt;

    history.erase(entry);
    const int count = comboBox.GetCount();
    comboBox.SetCurSel(count > 0 ? std::min(selection, count - 1) : -1);
    return removed;
}
