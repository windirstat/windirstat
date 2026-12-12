// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "FinderBasic.h"

std::unordered_map<std::wstring, std::wstring, string_hash, std::equal_to<>> Localization::m_map;
bool Localization::m_rightToLeft = false;

std::wstring Localization::FormatImpl(const std::wstring_view format, const std::wformat_args args)
{
    const auto& formatString = Lookup(format);
    try
    {
        return std::vformat(formatString, args);
    }
    catch (const std::format_error&)
    {
        // Translation files are user-editable so a malformed
        // substitution must not take down the application
        return formatString;
    }
}

const std::wstring& Localization::GetResourceData()
{
    // Decompress the combined language resource once; the leading newline
    // lets every "[language]" section header be found by searching for "\n["
    static const std::wstring data = L"\n" + GetTextResource(IDR_LANGS);
    return data;
}

bool Localization::CrackStrings(const std::wstring_view data)
{
    // Read the data line by line
    bool loaded = false;
    for (const auto range : std::views::split(data, L'\n'))
    {
        // Parse the string after the first equals
        std::wstring line(std::from_range, range);
        std::erase(line, L'\r');
        ReplaceString(line, L"\\n", L"\n");
        ReplaceString(line, L"\\t", L"\t");
        const auto separator = line.find(wds::chrEqual);
        if (separator == line.npos) continue;
        m_map[line.substr(0, separator)].assign(line, separator + 1);
        loaded = true;
    }
    return loaded;
}

std::set<LANGID> Localization::GetLanguageList()
{
    // Collect the section names from the combined language resource
    std::set<std::wstring> uniqueLangs;
    const std::wstring& data = GetResourceData();
    for (size_t pos = data.find(L"\n["); pos != std::wstring::npos; pos = data.find(L"\n[", pos + 1))
    {
        const auto start = pos + 2;
        uniqueLangs.emplace(data, start, data.find(L']', start) - start);
    }

    // Also check for external language files
    FinderBasic finder;
    for (bool b = finder.FindFile(GetAppFolder(), L"lang_*.txt"); b; b = finder.FindNext())
    {
        auto langString = finder.GetFileName().substr(5);
        langString = langString.substr(0, langString.find_first_of(L'.'));
        uniqueLangs.emplace(langString);
    }

    // Convert to langids
    std::set<LANGID> results;
    for (const auto& lang : uniqueLangs)
    {
        const LCID lcid = LocaleNameToLCID(lang.c_str(), LOCALE_ALLOW_NEUTRAL_NAMES);
        if (lcid == LOCALE_NEUTRAL || lcid == LOCALE_CUSTOM_UNSPECIFIED) continue;

        const LANGID langid = LANGIDFROMLCID(lcid);
        results.emplace(langid);
    }

    return results;
}

bool Localization::LoadResource(const LANGID language)
{
    const LCID lcid = MAKELCID(language, SORT_DEFAULT);

    // Parse a "[language]" section of the combined resource up to the next section
    bool englishLoaded = false;
    const auto crackSection = [&](const std::wstring& name)
    {
        if (englishLoaded && name == L"en") return true;
        const std::wstring_view data = GetResourceData();
        const std::wstring header = L"\n[" + name + L"]";
        const size_t start = data.find(header);
        return start != std::wstring_view::npos &&
            CrackStrings(data.substr(0, data.find(L"\n[", start + 1)).substr(start + header.size()));
    };

    // Load English strings first as a baseline fallback
    englishLoaded = crackSection(L"en");
    m_rightToLeft = false;

    if (GetLocaleInfo(lcid, LOCALE_SLANGUAGE, nullptr, 0) == 0) return true;

    // External translations take precedence. Within each source prefer the full locale name.
    const std::wstring folder = GetAppFolder() + L"\\";
    const auto loadExternal = [&](const std::wstring& name)
    {
        const auto file = L"lang_" + name + L".txt";
        return FinderBasic::DoesFileExist(folder, file) && LoadFile(folder + file);
    };
    const auto locale = GetLocaleString(LOCALE_SNAME, language);
    bool loaded = loadExternal(locale);
    if (!loaded)
    {
        const auto iso = GetLocaleString(LOCALE_SISO639LANGNAME, language);
        loaded = loadExternal(iso) || crackSection(locale) || crackSection(iso);
    }
    m_rightToLeft = loaded && GetLocaleString(LOCALE_IREADINGLAYOUT, lcid) == L"1";
    return loaded;
}

void Localization::UpdateMenu(MenuRef menu)
{
    for (const int i : std::views::iota(0, menu.GetItemCount()))
    {
        const std::wstring text = menu.GetItemText(i);
        if (text.empty()) continue;

        if (const auto* label = FindLabel(text))
        {
            MENUITEMINFOW mi{ .cbSize = sizeof(MENUITEMINFOW) };
            mi.fMask = MIIM_ID;
            menu.GetItemInfo(i, &mi);

            // Build the menu text with localized string and accelerator
            std::wstring menuText = *label;
            if (mi.wID != UINT_MAX)
            {
                const auto accel = GetAcceleratorString(mi.wID);
                if (!accel.empty()) menuText.append(L"\t").append(accel);
            }

            // Set the item text
            mi.fMask = MIIM_STRING;
            mi.dwTypeData = menuText.data();
            menu.SetItemInfo(i, &mi);
        }

        if (const auto sub = menu.GetSubMenu(i); sub != nullptr) UpdateMenu(sub);
    }
}

void Localization::UpdateTabControl(CTabControl& tab)
{
    for (const int i : std::views::iota(0, tab.GetTabCount()))
    {
        if (const auto* label = FindLabel(tab.GetTabLabel(i))) tab.SetTabLabel(i, L" " + *label + L" ");
    }
}

void Localization::UpdateWindowText(WindowRef wnd)
{
    wnd.SetFont(GetAppFont(wnd.Handle()));

    // Update window text if it's a localizable ID
    const auto* label = FindLabel(wnd.GetText());
    if (label != nullptr) wnd.SetText(*label);
    std::array<WCHAR, MAX_CLASS_NAME> className{};
    GetClassNameW(wnd.Handle(), className.data(), static_cast<int>(className.size()));
    if (_wcsicmp(className.data(), WC_BUTTON) == 0 ||
        (label != nullptr && _wcsicmp(className.data(), WC_STATIC) == 0))
        wnd.ModifyStyleEx(WS_EX_RTLREADING, m_rightToLeft ? WS_EX_RTLREADING : 0);
}

void Localization::UpdateDialogs(WindowRef wnd)
{
    UpdateWindowText(wnd);

    for (auto child = wnd.GetWindow(GW_CHILD); child != nullptr;
        child = child.GetWindow(GW_HWNDNEXT))
    {
        UpdateWindowText(child);
    }
}

bool Localization::LoadFile(const std::wstring& file)
{
    // Open the file
    std::ifstream f(file, std::ios::binary | std::ios::ate);
    const std::streamoff size = f.tellg();
    if (size <= 0 || size > std::numeric_limits<int>::max()) return false;

    // Process the data after reading the complete file.
    std::string data(static_cast<size_t>(size), '\0');
    return f.seekg(0) && f.read(data.data(), size) && CrackStrings(ConvertToWideString(data));
}

std::wstring Localization::ConvertToWideString(const std::string_view text)
{
    if (text.empty()) return {};

    const int length = static_cast<int>(text.size());
    const int required = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, nullptr, 0);
    if (required <= 0) return {};

    std::wstring out;
    out.resize_and_overwrite(static_cast<size_t>(required), [&](wchar_t* data, size_t) noexcept {
        return static_cast<size_t>(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
            text.data(), length, data, required));
    });

    return out;
}
