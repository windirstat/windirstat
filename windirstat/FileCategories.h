// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"

//
// FileCategories. User-editable groups of extensions (Images, Video, Documents, ...)
// that the file type list can show in place of individual extensions.
//
namespace FileCategories
{
    struct Category
    {
        // Built-in names are string keys (IDS_CATEGORY_*) so they follow the interface
        // language until the user renames them; other names are shown as typed.
        std::wstring name;
        std::vector<std::wstring> extensions; // Lowercase, with the leading dot
    };

    // The string key for the implicit group that holds every uncategorized extension.
    inline const std::wstring OtherKey = L"IDS_CATEGORY_OTHER";

    const std::vector<Category>& Defaults();

    // Persisted form: one "name=.ext .ext" entry per category. An empty list means the defaults,
    // so users who never customize categories receive improved defaults in later versions.
    std::vector<Category> Load(const std::vector<std::wstring>& entries);
    std::vector<std::wstring> Save(const std::vector<Category>& categories);
    bool IsDefault(const std::vector<Category>& categories);

    std::wstring DisplayName(const std::wstring& name);
    std::vector<std::wstring> Labels(const std::vector<Category>& categories);
    bool IsValidName(std::wstring_view name);

    // Accepts extensions separated by spaces, commas, semicolons or new lines, with or without dots.
    std::vector<std::wstring> ParseExtensions(std::wstring_view text);
    std::wstring FormatExtensions(const std::vector<std::wstring>& extensions);
}
