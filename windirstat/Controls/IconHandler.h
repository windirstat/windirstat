// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "SmartPointer.h"

#include "pch.h"

// -----------------------------------------------------------------------------
// CIconHandler - Shell icon and file-type info lookup
// -----------------------------------------------------------------------------
class CIconHandler final
{
    static constexpr UINT WDS_SHGFI_DEFAULTS = SHGFI_USEFILEATTRIBUTES | SHGFI_ICON | SHGFI_ADDOVERLAYS |
        SHGFI_SYSICONINDEX | SHGFI_OVERLAYINDEX;
    static constexpr auto MAX_ICON_THREADS = 2;

    std::mutex m_cachedIconMutex;
    std::map<std::pair<int, bool>, HICON> m_cachedIcons; // Keyed by system image index and small icon size

public:
    CIconHandler() = default;
    ~CIconHandler();

    using IconLookup = std::tuple<CWdsListItem*, CWdsListControl*,
        std::wstring, DWORD, HICON*, std::wstring*>;

    void Initialize();
    void DoAsyncShellInfoLookup(IconLookup&& lookupInfo);
    void ForgetAsyncShellInfoLookup(const CWdsListItem* item);
    void DrawIcon(CDC* hdc, HICON image, const CPoint& pt, const CSize& sz);
    void ClearAsyncShellInfoQueue();
    void StopAsyncShellInfoQueue();

    HICON FetchShellIcon(const std::wstring& path, UINT flags = 0, DWORD attr = FILE_ATTRIBUTE_NORMAL, std::wstring* psTypeName = nullptr);

private:
    using PendingIconLookup = std::pair<IconLookup, std::uint64_t>;
    BlockingQueue<PendingIconLookup> m_fastQueue{ false };
    BlockingQueue<PendingIconLookup> m_slowQueue{ false };

    // Only the UI thread accesses request identities; completed requests retain no item state.
    std::unordered_map<const CWdsListItem*, std::uint64_t> m_pendingLookups;
    std::uint64_t m_nextLookupId = 0;
    std::map<std::pair<HICON, int>, SmartPointer<HICON, decltype(&DestroyIcon)>> m_sizedIcons;
    COLORREF m_iconColor = CLR_INVALID;

    HICON m_freeSpaceImage = nullptr;    // <Free Space>
    HICON m_unknownImage = nullptr;      // <Unknown>
    HICON m_scanErrorImage = nullptr;    // Incomplete scan
    HICON m_hardlinksImage = nullptr;    // <Hardlinks>
    HICON m_filesImage = nullptr;        // <Files>
    HICON m_dupesImage = nullptr;        // <Duplicates>
    HICON m_searchImage = nullptr;       // <Search>
    HICON m_largestImage = nullptr;      // <Largest>
    HICON m_emptyImage = nullptr;        // For items whose icon cannot be found
    HICON m_defaultFileImage = nullptr;  // Generic file icon while loading
    HICON m_defaultFolderImage = nullptr;// Generic folder icon while loading
    HICON m_junctionImage = nullptr;     // For normal junctions
    HICON m_symlinkImage = nullptr;      // For symbolic links
    HICON m_junctionProtected = nullptr; // For protected junctions
    HICON m_mountPointImage = nullptr;   // Mount point icon
    HICON m_myComputerImage = nullptr;   // My computer icon

public:
    HICON GetMyComputerImage() const { return m_myComputerImage; }
    HICON GetMountPointImage() const { return m_mountPointImage; }
    HICON GetJunctionImage() const { return m_junctionImage; }
    HICON GetSymbolicLinkImage() const { return m_symlinkImage; }
    HICON GetJunctionProtectedImage() const { return m_junctionProtected; }
    HICON GetFreeSpaceImage() const { return m_freeSpaceImage; }
    HICON GetUnknownImage() const { return m_unknownImage; }
    HICON GetScanErrorImage() const { return m_scanErrorImage; }
    HICON GetEmptyImage() const { return m_emptyImage; }
    HICON GetHardlinksImage() const { return m_hardlinksImage; }
    HICON GetFilesImage() const { return m_filesImage; }
    HICON GetDupesImage() const { return m_dupesImage; }
    HICON GetSearchImage() const { return m_searchImage; }
    HICON GetLargestImage() const { return m_largestImage; }
};

namespace Icons
{
    using namespace Gdiplus;

    inline COLORREF NeutralRef()
    {
        if (DarkMode::IsHighContrastActive()) return DarkMode::Color(DarkMode::ColorRole::ControlText);
        return DarkMode::IsDarkModeActive() ? RGB(210, 210, 210) : RGB(90, 90, 90);
    }
    inline Color C(const BYTE r, const BYTE g, const BYTE b, const BYTE a = 255) { return Color(a, r, g, b); }
    inline Color C(const COLORREF clr) { return C(GetRValue(clr), GetGValue(clr), GetBValue(clr)); }
    inline Color Neutral() { return C(NeutralRef()); }

    void PaintDelete(Graphics& g);
    void PaintDeleteBin(Graphics& g);
    void PaintExplorerSelect(Graphics& g);
    void PaintOpenInConsole(Graphics& g);
    void PaintOpenSelected(Graphics& g);
    void PaintRefreshSelected(Graphics& g);
    void PaintProperties(Graphics& g);
    void PaintEditCopyClipboard(Graphics& g);
    void PaintFileSelect(Graphics& g);
    void PaintFiles(Graphics& g);
    void PaintFolderAppend(Graphics& g);
    void PaintFilter(Graphics& g, bool active = false);
    void PaintHelp(Graphics& g);
    void PaintPause(Graphics& g);
    void PaintMagnifier(Graphics& g, bool plus);
    void PaintGear(Graphics& g);
    void PaintWindowLayout(Graphics& g);
    void PaintCharacter(Graphics& g, WCHAR ch, COLORREF clr, bool bold = true);

    std::function<void(Graphics&)> Char(WCHAR ch, COLORREF clr);

    HBITMAP MakeBitmap(int size, const std::function<void(Graphics&)>& painter, bool premultiplied = false);
    HICON   MakeIcon(int size, const std::function<void(Graphics&)>& painter);
    HICON   IconFromFontChar(WCHAR ch, COLORREF clr, bool bold = false, int iconSize = 0);
    HICON   ScaleIcon(HICON icon, int size);

    template <auto Painter>
    HBITMAP Make(int size) { return MakeBitmap(size, Painter); }
}
