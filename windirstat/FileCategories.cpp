// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "FileCategories.h"

namespace FileCategories
{
    const std::vector<Category>& Defaults()
    {
        // Classification is by extension only. Ambiguous extensions are placed where they are
        // most often large on a typical PC: .ts is a video stream far more often than TypeScript
        // by bytes, and .bin is left uncategorized because it is as often weights or firmware.
        static const std::vector<Category> defaults = {
            { L"IDS_CATEGORY_IMAGES", ParseExtensions(
                L".jpg .jpeg .jpe .jfif .png .gif .bmp .tif .tiff .webp .heic .heif .avif .jxl .raw .cr2 .cr3 "
                L".nef .arw .dng .orf .rw2 .raf .psd .psb .xcf .svg .ico .exr .hdr .tga .dds .kra .afphoto") },
            { L"IDS_CATEGORY_VIDEO", ParseExtensions(
                L".mp4 .m4v .mkv .mov .avi .wmv .webm .mts .m2ts .ts .mpg .mpeg .flv .3gp .vob .braw .r3d "
                L".prproj .veg") },
            { L"IDS_CATEGORY_AUDIO", ParseExtensions(
                L".mp3 .wav .flac .aac .m4a .ogg .opus .wma .aif .aiff .mid .midi .ape .alac .m4b") },
            { L"IDS_CATEGORY_DOCUMENTS", ParseExtensions(
                L".pdf .doc .docx .docm .dot .dotx .xls .xlsx .xlsm .xlsb .ppt .pptx .pptm .odt .ods .odp .rtf "
                L".txt .md .csv .epub .mobi .azw3 .one .pst .ost .msg .eml .vsd .vsdx .xps .oxps .pages .numbers "
                L".key .tex") },
            { L"IDS_CATEGORY_ARCHIVES", ParseExtensions(
                L".zip .7z .rar .tar .gz .tgz .bz2 .xz .zst .lz .lzma .cab .arj .z .aea") },
            { L"IDS_CATEGORY_PROGRAMS", ParseExtensions(
                L".exe .dll .msi .msix .msixbundle .appx .appxbundle .ocx .cpl .scr .com .jar .apk .so .dylib "
                L".node .pyd .drv .efi .lib .pdb .vsix .asar .nupkg .whl .msu .deb .rpm") },
            { L"IDS_CATEGORY_DISK_IMAGES", ParseExtensions(
                L".iso .img .vhd .vhdx .avhdx .vmdk .vdi .qcow2 .wim .esd .swm .dmg .ova .vmem .vmsn .vmsd "
                L".nvram .vmrs .vmgs .hc .tc") },
            // Game engines use many container formats; saves and replays are included because they
            // commonly grow to gigabytes in user profiles.
            { L"IDS_CATEGORY_GAMES", ParseExtensions(
                L".pak .pack .pck .vpk .uasset .uexp .ubulk .ucas .utoc .ushaderprecache .bsa .ba2 .gcf .forge "
                L".rpf .assets .ress .resource .unity3d .bundle .cas .big .wad .obb .bank .wem .bik .bk2 .xnb "
                L".mesh .mwm .vx2 .sbc .sbs .sbsb5 .lsv .lsf .sav .save .rbxm .hod") },
            { L"IDS_CATEGORY_DATA", ParseExtensions(
                L".safetensors .ckpt .gguf .ggml .pt .pth .onnx .h5 .hdf5 .npy .npz .pkl .parquet .arrow "
                L".feather .db .sqlite .sqlite3 .mdb .accdb .mdf .ldf .ndf .ldb .bak .qbb .qbw") },
            { L"IDS_CATEGORY_CODE", ParseExtensions(
                L".c .cc .cpp .cxx .h .hpp .cs .py .js .mjs .tsx .jsx .java .kt .go .rs .rb .php .swift .lua "
                L".html .htm .css .scss .json .xml .yaml .yml .toml .ini .sh .bat .cmd .ps1 .psm1 .sql .ipynb "
                L".vue .sln .vcxproj .csproj .obj .o .pch .ipch .idb .ilk .class .pyc .pyo") },
            { L"IDS_CATEGORY_SYSTEM", ParseExtensions(
                L".sys .log .etl .evtx .tmp .temp .dmp .mdmp .hdmp .pf .cat .mum .manifest .mui .pri .dat "
                L".regtrans-ms .blf .edb .jrs .chk .msp .mun .cache .nvph .lock .old .download .crdownload .part "
                L".partial .ttf .ttc .otf .fon .woff .woff2") },
        };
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
        if (categories.empty()) return Defaults();
        return categories;
    }

    std::vector<std::wstring> Save(const std::vector<Category>& categories)
    {
        if (categories == Defaults()) return {};

        std::vector<std::wstring> entries;
        entries.reserve(categories.size());
        for (const auto& category : categories)
            entries.push_back(category.name + L"=" + FormatExtensions(category.extensions));
        return entries;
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
        for (size_t start = 0; start < text.size();)
        {
            const auto end = text.find_first_of(L" ,;\t\r\n|", start);
            auto token = text.substr(start, end - start);
            start += token.size() + 1;

            // Accept jpg, .jpg and *.jpg as the same extension.
            while (token.starts_with(L'*')) token.remove_prefix(1);
            if (token.empty() || token == L".") continue;

            auto extension = InvariantLower(token);
            if (extension.front() != L'.') extension.insert(0, 1, L'.');
            if (seen.insert(extension).second) extensions.push_back(std::move(extension));
        }
        return extensions;
    }

    std::wstring FormatExtensions(const std::vector<std::wstring>& extensions)
    {
        return JoinString(extensions, L' ');
    }
}
