// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"

struct string_hash {
    using is_transparent = void;
    size_t operator()(const std::wstring_view txt) const { return std::hash<std::wstring_view>{}(txt); }
};

class Localization final
{
    static bool m_rightToLeft;
    static const std::wstring& GetResourceData();
    static bool CrackStrings(std::wstring_view data);
    static void UpdateWindowText(WindowRef wnd);
    static std::wstring FormatImpl(std::wstring_view format, std::wformat_args args);

    static std::unordered_map<std::wstring, std::wstring, string_hash, std::equal_to<>> m_map;

    static const std::wstring* FindLabel(const std::wstring_view name)
    {
        if (!name.starts_with(L"ID")) return nullptr;
        const auto it = m_map.find(name);
        assert(it != m_map.end());
        return it == m_map.end() ? nullptr : &it->second;
    }

public:
    static const std::wstring& Lookup(const std::wstring_view name)
    {
        static const std::wstring empty;
        const auto it = m_map.find(name);
        return it != m_map.end() ? it->second : empty;
    }

    static std::wstring LookupNeutral(const UINT res)
    {
        return LoadResourceString(res, MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL));
    }

    template <typename... Args>
    static std::wstring Format(const std::wstring_view format, const Args&... args)
    {
        return FormatImpl(format, std::make_wformat_args(args...));
    }

    static bool IsRightToLeft() noexcept { return m_rightToLeft; }
    static void UpdateMenu(MenuRef menu);
    static std::wstring TabLabel(std::wstring_view name);
    static void UpdateDialogs(const WindowRef& wnd);
    static bool LoadFile(const std::wstring& file);
    static bool LoadResource(LANGID language);
    static std::wstring ConvertToWideString(std::string_view text);
    static std::set<LANGID> GetLanguageList();
};
