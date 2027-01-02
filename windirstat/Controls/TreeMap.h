// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include "Item.h"
#include "TreeMapLayout.h"

// -----------------------------------------------------------------------------
// CColorSpace - Static color conversion and brightness helpers
// -----------------------------------------------------------------------------
class CColorSpace final
{
public:
    static constexpr COLORREF BlendColor(const COLORREF color, const COLORREF background, const double amount)
    {
        return RGB(static_cast<BYTE>(GetRValue(color) * (1.0 - amount) + GetRValue(background) * amount),
            static_cast<BYTE>(GetGValue(color) * (1.0 - amount) + GetGValue(background) * amount),
            static_cast<BYTE>(GetBValue(color) * (1.0 - amount) + GetBValue(background) * amount));
    }

    static COLORREF ContrastingColorForLuminance(const double luminance)
    {
        return luminance > 0.179 ? RGB(0, 0, 0) : RGB(255, 255, 255);
    }

    static COLORREF GetContrastingColor(const COLORREF color)
    {
        return ContrastingColorForLuminance(GetRelativeLuminance(color));
    }

    static COLORREF GetTextColor(const COLORREF background, const COLORREF preferred)
    {
        const double backgroundLuminance = GetRelativeLuminance(background);
        const double textLuminance = GetRelativeLuminance(preferred);
        const double contrast = (std::max(backgroundLuminance, textLuminance) + 0.05)
            / (std::min(backgroundLuminance, textLuminance) + 0.05);

        // Favor consistent theme text until its contrast drops below 3:1.
        return contrast >= 3.0 ? preferred : ContrastingColorForLuminance(backgroundLuminance);
    }

    static constexpr double GraphPaletteBrightness = 0.6;
    static constexpr DWORD GraphColorDarker = 0x01000000;
    static constexpr DWORD GraphColorLighter = 0x02000000;
    static constexpr DWORD GraphColorMask = GraphColorDarker | GraphColorLighter;

    static constexpr COLORREF DimColor(const COLORREF color, float factor = 0.9f) noexcept
    {
        factor = std::clamp(factor, 0.0f, 1.0f);
        return RGB(static_cast<BYTE>(GetRValue(color) * factor),
            static_cast<BYTE>(GetGValue(color) * factor),
            static_cast<BYTE>(GetBValue(color) * factor));
    }

    // Returns the arithmetic brightness used by MakeBrightColor.
    static constexpr double GetColorBrightness(const COLORREF color)
    {
        const unsigned int intensity = GetRValue(color) + GetGValue(color) + GetBValue(color);
        return intensity / 255.0 / 3.0;
    }

    // WCAG relative luminance of an sRGB color (0.0 .. 1.0) for contrast choices.
    static double GetRelativeLuminance(const COLORREF color)
    {
        const auto toLinear = [](const BYTE component)
        {
            const double srgb = component / 255.0;
            return srgb <= 0.04045
                ? srgb / 12.92
                : std::pow((srgb + 0.055) / 1.055, 2.4);
        };

        return 0.2126 * toLinear(GetRValue(color))
            + 0.7152 * toLinear(GetGValue(color))
            + 0.0722 * toLinear(GetBValue(color));
    }

    // Gives a color a defined brightness.
    static constexpr COLORREF MakeBrightColor(const COLORREF color, const double brightness)
    {
        assert(brightness >= 0.0);
        assert(brightness <= 1.0);

        double dred = GetRValue(color) / 255.0;
        double dgreen = GetGValue(color) / 255.0;
        double dblue = GetBValue(color) / 255.0;

        const double f = 3.0 * brightness / (dred + dgreen + dblue);
        dred *= f;
        dgreen *= f;
        dblue *= f;

        int red = static_cast<int>(dred * 255);
        int green = static_cast<int>(dgreen * 255);
        int blue = static_cast<int>(dblue * 255);

        NormalizeColor(red, green, blue);

        return RGB(red, green, blue);
    }

    // Redistribute the excess from a saturated channel to the other two channels.
    static constexpr void NormalizeColor(int& red, int& green, int& blue)
    {
        assert(red + green + blue <= 3 * 255);

        if (red > 255) DistributeFirst(red, green, blue);
        else if (green > 255) DistributeFirst(green, red, blue);
        else if (blue > 255) DistributeFirst(blue, red, green);
    }

protected:
    // Helper function for NormalizeColor()
    static constexpr void DistributeFirst(int& first, int& second, int& third)
    {
        const int h = (first - 255) / 2;
        first = 255;
        second += h;
        third += h;

        if (second > 255)
        {
            const int j = second - 255;
            second = 255;
            third += j;
            assert(third <= 255);
        }
        else if (third > 255)
        {
            const int j = third - 255;
            third = 255;
            second += j;
            assert(second <= 255);
        }
    }
};

// -----------------------------------------------------------------------------
// CFolderColors - Shared branch color assignments across graph renderers
// -----------------------------------------------------------------------------
class CFolderColors final
{
public:
    COLORREF GetColor(const CItem* item) const;
    COLORREF GetItemColor(const CItem* item) const;
    void Clear() { m_branches.clear(); m_colors.clear(); }

private:
    struct ColorInfo
    {
        const CItem* item = nullptr;
        std::uint8_t index = 0;
        std::uint8_t depth = 0;
    };
    static constexpr std::size_t ColorCacheSize = 4096;
    mutable std::vector<ColorInfo> m_colors;
    mutable std::unordered_map<const CItem*, std::size_t> m_branches;
};

// -----------------------------------------------------------------------------
// CTreeMap - Treemap layout and cushion renderer
// -----------------------------------------------------------------------------
class CTreeMap final
{
public:
    // Geometry produced by the most recent layout. This is deliberately kept
    // outside CItem so hidden/pruned descendants can never expose rectangles
    // left over from a previous render generation.
    struct VisibleItem
    {
        CItem* item = nullptr;
        CRect rectangle;

        // An absent inset exposes the entire tile. Zero means children cover it completely.
        std::optional<int> childTopInset;
    };

    // Flags added to TmiGetGraphColor() for darker <Free space> or brighter <Unknown>/hardlink items.
    static constexpr DWORD COLORFLAG_DARKER  = CColorSpace::GraphColorDarker;
    static constexpr DWORD COLORFLAG_LIGHTER = CColorSpace::GraphColorLighter;
    static constexpr DWORD COLORFLAG_MASK    = CColorSpace::GraphColorMask;

    // Collection of all treemap options.
    struct Options
    {
        TreeMapLayout::Style style; // Child layout algorithm
        bool grid;           // Whether to draw grid lines
        bool showExtensions; // Whether to show file extensions in treemap
        bool showFolderFrames; // Whether to draw folder borders and headers
        bool contrastLabels; // Whether to use contrast-aware text with a single shadow
        int folderFramesDrawThreshold; // Minimum folder rectangle edge to draw frames
        COLORREF gridColor;  // Color of grid lines
        double brightness;   // 0..1.0   (default = 0.88)
        double saturation;   // 0..1.0   (default = 1.0)
        double height;       // 0..2.0   (default = 0.38)    Factor "H"
        double scaleFactor;  // 0..1.0   (default = 0.91)    Factor "F"
        double ambientLight; // 0..1.0   (default = 0.13)    Factor "Ia"
        double lightSourceX; // -4.0..+4.0 slider / -2.0..+2.0 persisted (default = -1.0), negative = left
        double lightSourceY; // -4.0..+4.0 slider / -2.0..+2.0 persisted (default = -1.0), negative = top

        constexpr int GetBrightnessPercent() const { return RoundDouble(brightness * 100); }
        constexpr int GetSaturationPercent() const { return RoundDouble(saturation * 100); }
        constexpr int GetHeightPercent() const { return RoundDouble(height * 100); }
        constexpr int GetScaleFactorPercent() const { return RoundDouble(scaleFactor * 100); }
        constexpr int GetAmbientLightPercent() const { return RoundDouble(ambientLight * 100); }
        constexpr int GetLightSourceXPercent() const { return RoundDouble(lightSourceX * 100); }
        constexpr int GetLightSourceYPercent() const { return RoundDouble(lightSourceY * 100); }
        CPoint GetLightSourcePoint() const { return { GetLightSourceXPercent(), GetLightSourceYPercent() }; }

        constexpr void SetBrightnessPercent(const int n) { brightness = n / 100.0; }
        constexpr void SetSaturationPercent(const int n) { saturation = n / 100.0; }
        constexpr void SetHeightPercent(const int n) { height = n / 100.0; }
        constexpr void SetScaleFactorPercent(const int n) { scaleFactor = n / 100.0; }
        constexpr void SetAmbientLightPercent(const int n) { ambientLight = n / 100.0; }
        constexpr void SetLightSourceXPercent(const int n) { lightSourceX = n / 100.0; }
        constexpr void SetLightSourceYPercent(const int n) { lightSourceY = n / 100.0; }
        void SetLightSourcePoint(const CPoint pt) { SetLightSourceXPercent(pt.x); SetLightSourceYPercent(pt.y); }

        void SetAppearance(const Options& appearance);

        static constexpr int RoundDouble(const double d) { return static_cast<int>(d + (d < 0.0 ? -0.5 : 0.5)); }
    };

    // Get a good palette of 18 colors
    static std::span<const COLORREF> GetDefaultPalette();

    // Build the small demo tree used by treemap previews.
    static std::unique_ptr<CItem> BuildDemoTree();

    // Good values
    static Options GetDefaults() { return GetPreset(Preset::Classic); }
    enum class Preset : std::uint8_t
    {
        Classic, Calm, Flat, Pastel, HighContrast
    };
    static Options GetPreset(Preset preset);
    static std::optional<Preset> GetMatchingPreset(const Options& options);
    static COLORREF GetFlatColor(DWORD color, const Options& options);
    static COLORREF GetGridColor(const Options& options);

    // Construct the treemap generator with default options.
    CTreeMap();

    // Alter the options
    void SetOptions(const Options* options);
    Options GetOptions() const { return m_options; }

    void RecurseCheckTree(const CItem* item);

    // Create and draw a treemap, and copy it to previewDc, if any, before drawing text
    void DrawTreeMap(HDC dc, CRect rc, CItem* root, const Options* options = nullptr, HDC previewDc = nullptr);

    // Find the item at the given coordinate, or nullptr if unavailable or outside the item.
    CItem* FindItemByPoint(CItem* item, CPoint point) const;

    // Access and clear only geometry from the most recent treemap render.
    bool HasValidLayout(const CItem* root) const;
    bool TryGetItemRectangle(const CItem* item, CRect& rectangle) const;
    std::span<const VisibleItem> GetVisibleItems() const { return m_visibleItems; }

    // A partial repaint needs only terminal tiles in the affected cells.
    template<typename Visitor>
    void VisitTiles(const CRect& clip, Visitor&& visit) const
    {
        CRect area;
        if (!area.Intersect(clip, m_layoutArea)) return;
        if (area == m_layoutArea)
        {
            for (const auto& tile : GetVisibleItems())
                if (!tile.childTopInset) visit(tile);
            return;
        }

        VisitCells(area, [&](const std::size_t cell)
        {
            for (auto i = m_hitTestCellOffsets[cell]; i < m_hitTestCellOffsets[cell + 1]; ++i)
            {
                const auto& tile = m_visibleItems[m_hitTestEntries[i]];
                if (tile.childTopInset) continue;

                // A tile spanning several cells belongs to the first cell of its clipped rectangle.
                const auto& rc = tile.rectangle;
                const LONG left = std::max(rc.left, area.left);
                const LONG top = std::max(rc.top, area.top);
                if (left < std::min(rc.right, area.right) && top < std::min(rc.bottom, area.bottom)
                    && CellAt(left, top) == cell) visit(tile);
            }
        });
    }

    void ClearLayout();
    void TrimMemory();

    // Draws a sample rectangle in the given style (for color legend)
    void DrawColorPreview(HDC dc, const CRect& rc, COLORREF color, const Options* options = nullptr);

protected:

    struct BitmapView
    {
        COLORREF* bits;
        std::size_t stride;
    };

    // Returns true if height and scaleFactor are > 0 and ambientLight is < 1.0
    bool IsCushionShading() const;

    // Leaves space for grid and then calls RenderRectangle()
    void RenderLeaf(BitmapView bitmap, const CItem* item,
        const CRect& rectangle, const std::array<double, 4>& surface) const;

    // Either calls DrawCushion() or DrawSolidRect()
    void RenderRectangle(BitmapView bitmap, const CRect& rc, const std::array<double, 4>& surface, DWORD color) const;

    // Renders cushion pixels.
    void DrawCushion(BitmapView bitmap, const CRect& rc, const std::array<double, 4>& surface, COLORREF col, double brightness) const;

    // Fills solid pixels.
    void DrawSolidRect(BitmapView bitmap, const CRect& rc, COLORREF col, double brightness) const;

    // Adds a new ridge to surface
    static void AddRidge(const CRect& rc, std::array<double, 4>& surface, double h);

    // Draws file extension/filename labels on leaf items
    void DrawTreeMapLabels(HDC dc, const CPoint& offset, BitmapView bitmap) const;

    std::size_t VisibleSlot(const CItem* item) const;
    std::size_t VisibleIndex(const CItem* item) const;
    void BuildHitTestIndex();

    std::size_t CellAt(const LONG x, const LONG y) const
    {
        return static_cast<std::size_t>(y / HitTestCellSize) * m_hitTestColumns + x / HitTestCellSize;
    }

    template<typename Visitor>
    void VisitCells(const CRect& rc, Visitor&& visit) const
    {
        const int left = std::max<LONG>(rc.left, 0) / HitTestCellSize;
        const int right = (std::min(rc.right, m_layoutArea.right) - 1) / HitTestCellSize;
        const int bottom = (std::min(rc.bottom, m_layoutArea.bottom) - 1) / HitTestCellSize;
        for (int row = std::max<LONG>(rc.top, 0) / HitTestCellSize; row <= bottom; ++row)
        {
            const auto offset = static_cast<std::size_t>(row) * m_hitTestColumns;
            for (int column = left; column <= right; ++column) visit(offset + column);
        }
    }

    // Classic tree map options
    static constexpr Options DefaultOptions = {
        .style = TreeMapLayout::Style::Rows,
        .grid = false,
        .showExtensions = false,
        .showFolderFrames = false,
        .contrastLabels = false,
        .folderFramesDrawThreshold = 5,
        .gridColor = RGB(0, 0, 0),
        .brightness = 0.88,
        .saturation = 1.0,
        .height = 0.38,
        .scaleFactor = 0.91,
        .ambientLight = 0.13,
        .lightSourceX = -1.0,
        .lightSourceY = -1.0
    };

    // Standard palette for WinDirStat
    static constexpr std::array DefaultCushionColors = {
        RGB(  0,   0, 255),  // Blue
        RGB(255,   0,   0),  // Red
        RGB(  0, 255,   0),  // Green
        RGB(255, 255,   0),  // Yellow
        RGB(  0, 255, 255),  // Cyan
        RGB(255,   0, 255),  // Magenta
        RGB(255, 170,   0),  // Orange
        RGB(  0,  85, 255),  // Dodger Blue
        RGB(255,   0,  85),  // Hot Pink
        RGB( 85, 255,   0),  // Lime Green
        RGB(170,   0, 255),  // Violet
        RGB(  0, 255,  85),  // Spring Green
        RGB(255,   0, 170),  // Deep Pink
        RGB(  0, 170, 255),  // Sky Blue
        RGB(255,  85,   0),  // Orange Red
        RGB(  0, 255, 170),  // Aquamarine
        RGB( 85,   0, 255),  // Indigo
        RGB(255, 255, 255),  // White
    };

    static constexpr int FrameWidth = 1;
    static constexpr int HitTestCellSize = 16;
    CFolderColors m_folderColors;
    const CItem* m_layoutRoot = nullptr;
    CRect m_layoutArea;
    int m_hitTestColumns = 0;
    std::vector<VisibleItem> m_visibleItems;
    std::vector<std::size_t> m_itemToVisibleIndex;

    // Compressed per-cell lists avoid a heap allocation per 16px hit-test bucket.
    std::vector<std::size_t> m_hitTestCellOffsets;
    std::vector<std::size_t> m_hitTestEntries;

    // Reused for DCs that cannot expose a compatible top-down DIB.
    std::vector<COLORREF> m_bitmapBits;

    Options m_options; // Current options
    double m_lx = 0.0; // Derived parameters
    double m_ly = 0.0;
    double m_lz = 0.0;
};

// -----------------------------------------------------------------------------
// CTreeMapPreview - Demo treemap preview control for options
// -----------------------------------------------------------------------------
class CTreeMapPreview final : public MessageTarget<CTreeMapPreview, CStatic>
{
public:
    void SetOptions(const CTreeMap::Options* options);

protected:
    std::unique_ptr<CItem> m_root = CTreeMap::BuildDemoTree();
    CTreeMap m_treeMap;             // Our treemap creator

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnPaint();
};

inline std::span<const RouteEntry> CTreeMapPreview::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnPaint>(WM_PAINT),
    };
    return entries;
}
