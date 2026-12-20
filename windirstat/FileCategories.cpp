// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "FileCategories.h"

namespace FileCategories
{
    static std::vector<Category> BuildDefaults()
    {
        const auto make = [](const std::wstring_view key, std::initializer_list<std::wstring_view> extensions)
        {
            return Category{ std::wstring(key), { extensions.begin(), extensions.end() } };
        };

        // Classification is by extension only. Ambiguous extensions are placed where they are
        // most often large on a typical PC: .ts is a video stream far more often than TypeScript
        // by bytes, and .bin is left uncategorized because it is as often weights or firmware.
        return {
            make(L"IDS_CATEGORY_IMAGES", { L".jpg", L".jpeg", L".jpe", L".jfif", L".png", L".gif", L".bmp",
                L".tif", L".tiff", L".webp", L".heic", L".heif", L".avif", L".jxl", L".raw", L".cr2", L".cr3",
                L".nef", L".arw", L".dng", L".orf", L".rw2", L".raf", L".psd", L".psb", L".xcf", L".svg",
                L".ico", L".exr", L".hdr", L".tga", L".dds", L".kra", L".afphoto" }),
            make(L"IDS_CATEGORY_VIDEO", { L".mp4", L".m4v", L".mkv", L".mov", L".avi", L".wmv", L".webm",
                L".mts", L".m2ts", L".ts", L".mpg", L".mpeg", L".flv", L".3gp", L".vob", L".braw", L".r3d",
                L".prproj", L".veg" }),
            make(L"IDS_CATEGORY_AUDIO", { L".mp3", L".wav", L".flac", L".aac", L".m4a", L".ogg", L".opus",
                L".wma", L".aif", L".aiff", L".mid", L".midi", L".ape", L".alac", L".m4b" }),
            make(L"IDS_CATEGORY_DOCUMENTS", { L".pdf", L".doc", L".docx", L".docm", L".dot", L".dotx",
                L".xls", L".xlsx", L".xlsm", L".xlsb", L".ppt", L".pptx", L".pptm", L".odt", L".ods", L".odp",
                L".rtf", L".txt", L".md", L".csv", L".epub", L".mobi", L".azw3", L".one", L".pst", L".ost",
                L".msg", L".eml", L".vsd", L".vsdx", L".xps", L".oxps", L".pages", L".numbers", L".key",
                L".tex" }),
            make(L"IDS_CATEGORY_ARCHIVES", { L".zip", L".7z", L".rar", L".tar", L".gz", L".tgz", L".bz2",
                L".xz", L".zst", L".lz", L".lzma", L".cab", L".arj", L".z", L".aea" }),
            make(L"IDS_CATEGORY_PROGRAMS", { L".exe", L".dll", L".msi", L".msix", L".msixbundle", L".appx",
                L".appxbundle", L".ocx", L".cpl", L".scr", L".com", L".jar", L".apk", L".so", L".dylib",
                L".node", L".pyd", L".drv", L".efi", L".lib", L".pdb", L".vsix", L".asar", L".nupkg", L".whl", L".msu",
                L".deb", L".rpm" }),
            make(L"IDS_CATEGORY_DISK_IMAGES", { L".iso", L".img", L".vhd", L".vhdx", L".avhdx", L".vmdk",
                L".vdi", L".qcow2", L".wim", L".esd", L".swm", L".dmg", L".ova", L".vmem", L".vmsn", L".vmsd",
                L".nvram", L".vmrs", L".vmgs", L".hc", L".tc" }),
            // Game engines use many container formats; saves and replays are included because they
            // commonly grow to gigabytes in user profiles.
            make(L"IDS_CATEGORY_GAMES", { L".pak", L".pack", L".pck", L".vpk", L".uasset", L".uexp", L".ubulk",
                L".ucas", L".utoc", L".ushaderprecache", L".bsa", L".ba2", L".gcf", L".forge", L".rpf",
                L".assets", L".ress", L".resource", L".unity3d", L".bundle", L".cas", L".big", L".wad",
                L".obb", L".bank", L".wem", L".bik", L".bk2", L".xnb", L".mesh", L".mwm", L".vx2", L".sbc",
                L".sbs", L".sbsb5", L".lsv", L".lsf", L".sav", L".save", L".rbxm", L".hod" }),
            make(L"IDS_CATEGORY_DATA", { L".safetensors", L".ckpt", L".gguf", L".ggml", L".pt", L".pth",
                L".onnx", L".h5", L".hdf5", L".npy", L".npz", L".pkl", L".parquet", L".arrow", L".feather",
                L".db", L".sqlite", L".sqlite3", L".mdb", L".accdb", L".mdf", L".ldf", L".ndf", L".ldb", L".bak",
                L".qbb", L".qbw" }),
            make(L"IDS_CATEGORY_CODE", { L".c", L".cc", L".cpp", L".cxx", L".h", L".hpp", L".cs", L".py",
                L".js", L".mjs", L".tsx", L".jsx", L".java", L".kt", L".go", L".rs", L".rb", L".php", L".swift",
                L".lua", L".html", L".htm", L".css", L".scss", L".json", L".xml", L".yaml", L".yml", L".toml",
                L".ini", L".sh", L".bat", L".cmd", L".ps1", L".psm1", L".sql", L".ipynb", L".vue", L".sln",
                L".vcxproj", L".csproj", L".obj", L".o", L".pch", L".ipch", L".idb", L".ilk", L".class", L".pyc",
                L".pyo" }),
            make(L"IDS_CATEGORY_SYSTEM", { L".sys", L".log", L".etl", L".evtx", L".tmp", L".temp", L".dmp",
                L".mdmp", L".hdmp", L".pf", L".cat", L".mum", L".manifest", L".mui", L".pri", L".dat",
                L".regtrans-ms", L".blf", L".edb", L".jrs", L".chk", L".msp", L".mun", L".cache", L".nvph", L".lock",
                L".old", L".download", L".crdownload", L".part", L".partial", L".ttf", L".ttc", L".otf", L".fon",
                L".woff", L".woff2" }),
        };
    }

    const std::vector<Category>& Defaults()
    {
        // Built once: validation and the settings page consult the defaults often
        static const std::vector<Category> defaults = BuildDefaults();
        return defaults;
    }

    std::vector<Category> Load(const std::vector<std::wstring>& entries)
    {
        std::vector<Category> categories;
        for (const auto& entry : entries)
        {
            const size_t equals = entry.find(L'=');
            if (equals == std::wstring::npos) continue;

            std::wstring name = entry.substr(0, equals);
            TrimString(name);
            if (!IsValidName(name)) continue;
            categories.push_back({ std::move(name), ParseExtensions(std::wstring_view(entry).substr(equals + 1)) });
        }
        return categories.empty() ? Defaults() : categories;
    }

    std::vector<std::wstring> Save(const std::vector<Category>& categories)
    {
        if (IsDefault(categories)) return {};

        std::vector<std::wstring> entries;
        entries.reserve(categories.size());
        for (const auto& category : categories)
            entries.push_back(category.name + L"=" + FormatExtensions(category.extensions));
        return entries;
    }

    bool IsDefault(const std::vector<Category>& categories)
    {
        const auto& defaults = Defaults();
        return std::ranges::equal(categories, defaults, [](const Category& a, const Category& b)
        {
            return a.name == b.name && a.extensions == b.extensions;
        });
    }

    std::wstring DisplayName(const std::wstring& name)
    {
        constexpr std::wstring_view prefix = L"IDS_CATEGORY_";
        if (!name.starts_with(prefix)) return name;

        // A key from an older or newer version may be missing; show it readably rather than empty.
        const auto& localized = Localization::Lookup(name);
        return localized.empty() ? name.substr(prefix.size()) : localized;
    }

    std::vector<std::wstring> Labels(const std::vector<Category>& categories)
    {
        // Reserve translated names first. A language change can give a custom category the same label.
        std::unordered_set<std::wstring> taken{ InvariantLower(DisplayName(OtherKey)) };
        std::vector<std::wstring> labels(categories.size());
        for (const bool builtIn : { true, false })
        {
            for (const auto [index, category] : std::views::enumerate(categories))
            {
                if (category.name.starts_with(L"IDS_CATEGORY_") != builtIn) continue;
                const auto name = DisplayName(category.name);
                auto& label = labels[index];
                label = name;
                for (int n = 2; !taken.insert(InvariantLower(label)).second; ++n)
                    label = std::format(L"{} ({})", name, n);
            }
        }
        return labels;
    }

    bool IsValidName(const std::wstring_view name)
    {
        // Names share the type list with extension keys (".jpg") and are persisted as "name=..."
        // entries in a '|' separated list, so those characters cannot appear in them.
        // The unregistered types row uses its own key, which a category must not shadow.
        // Names with the built-in prefix are translated when shown, so only the built-in ones may use it.
        if (name.starts_with(L"IDS_CATEGORY_") && !std::ranges::contains(Defaults(), name, &Category::name)) return false;
        return !name.empty() && !name.starts_with(L'.') && !name.contains(L'=') && !name.contains(L'|') &&
            name != CWinDirStatModel::UnregisteredGroupKey;
    }

    std::vector<std::wstring> ParseExtensions(const std::wstring_view text)
    {
        std::vector<std::wstring> extensions;
        std::unordered_set<std::wstring> seen;
        std::wstring token;
        const auto flush = [&]
        {
            while (!token.empty() && token.front() == L'*') token.erase(0, 1);
            if (!token.empty() && token != L".")
            {
                if (token.front() != L'.') token.insert(0, 1, L'.');
                token = InvariantLower(token);
                if (seen.insert(token).second) extensions.push_back(token);
            }
            token.clear();
        };
        for (const wchar_t c : text)
        {
            if (c == L' ' || c == L',' || c == L';' || c == L'\t' || c == L'\r' || c == L'\n' || c == L'|') flush();
            else token.push_back(c);
        }
        flush();
        return extensions;
    }

    std::wstring FormatExtensions(const std::vector<std::wstring>& extensions)
    {
        return JoinString(extensions, L' ');
    }
}
