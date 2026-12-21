// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "TreeMap.h"
#include "TreeMapLayout.h"
#include "Item.h"

static constexpr COLORREF BGR(auto b, auto g, auto r)
{
    return static_cast<BYTE>(b) | static_cast<BYTE>(g) << 8 | static_cast<BYTE>(r) << 16;
}

// Define the "brightness" of an RGB value as (r+b+g)/3/255.
// The GetDefaultPalette() method creates a palette with colors
// all having the same brightness of 0.6.
// Later in DrawCushion() this number is used again to
// scale the colors.

using Surface = std::array<double, 4>;

struct DrawStateInfo
{
    Surface surface{};
    CRect rc{};
    CItem* item = nullptr;
    double ridgeHeight = 0.0;
    bool asRoot = false;
    TreeMapLayout::State layoutState;
};

struct LayoutScratch
{
    std::vector<ULONGLONG> childWeights;
    std::vector<TreeMapLayout::ChildRegion> childRegions;
};

struct PreparedColor
{
    COLORREF color = RGB(0, 0, 0);
    double brightness = 0.0;
};

constexpr UINT EXTENSION_TEXT_FLAGS = DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
constexpr int EXTENSION_TEXT_PADDING = 4;
const std::array EXTENSION_SHADOW_OFFSETS = {
    CPoint(0, -1),
    CPoint(-1, 0),
    CPoint(1, 0),
    CPoint(0, 1)
};

PreparedColor PrepareRenderColor(const DWORD color, const double brightness, const double saturation)
{
    const COLORREF baseColor = static_cast<COLORREF>(color);
    PreparedColor prepared{ .color = baseColor, .brightness = brightness };

    if (const DWORD flags = color & CTreeMap::COLORFLAG_MASK; flags != 0)
    {
        prepared.color = CColorSpace::MakeBrightColor(baseColor, CColorSpace::GraphPaletteBrightness);
        prepared.brightness = (flags & CTreeMap::COLORFLAG_DARKER) != 0
            ? prepared.brightness * 0.66 : std::min(prepared.brightness * 1.2, 1.0);
    }

    const auto gray = static_cast<BYTE>((GetRValue(prepared.color)
        + GetGValue(prepared.color) + GetBValue(prepared.color)) / 3);
    prepared.color = CColorSpace::BlendColor(prepared.color, RGB(gray, gray, gray),
        1.0 - std::clamp(saturation, 0.0, 1.0));
    return prepared;
}

COLORREF MakeBitmapColor(const COLORREF color, const double brightness)
{
    const double factor = brightness / CColorSpace::GraphPaletteBrightness;

    int red = static_cast<int>(GetRValue(color) * factor);
    int green = static_cast<int>(GetGValue(color) * factor);
    int blue = static_cast<int>(GetBValue(color) * factor);

    CColorSpace::NormalizeColor(red, green, blue);
    return BGR(blue, green, red);
}

COLORREF CFolderColors::GetItemColor(const CItem* item) const
{
    const DWORD rawColor = item->TmiGetGraphColor();
    if ((rawColor & 0x00FFFFFF) == 0 && !item->TmiIsLeaf() && !item->IsTypeOrFlag(IT_FREESPACE, IT_UNKNOWN))
        return GetColor(item);
    return CTreeMap::GetFlatColor(rawColor, COptions::TreeMapOptions);
}

COLORREF CFolderColors::GetColor(const CItem* item) const
{
    const COLORREF background = DarkMode::SystemColor(COLOR_WINDOW);
    if (item == nullptr || item->IsScanRoot())
        return CColorSpace::BlendColor(background, DarkMode::SystemColor(COLOR_WINDOWTEXT), 0.12);

    static constexpr std::array palette{
        RGB(79, 157, 232), RGB(71, 173, 128), RGB(230, 159, 0), RGB(213, 94, 0),
        RGB(168, 135, 224), RGB(86, 180, 233), RGB(204, 121, 167), RGB(230, 205, 70)
    };
    if (m_colors.empty()) m_colors.resize(ColorCacheSize);
    const auto cachedColor = [this](const CItem* folder) -> ColorInfo&
    {
        return m_colors[std::hash<const CItem*>{}(folder) % ColorCacheSize];
    };
    ColorInfo color = cachedColor(item);
    if (color.item != item)
    {
        int depth = 0;
        const CItem* ancestor = item;
        while (ancestor->GetParent() != nullptr && !ancestor->GetParent()->IsScanRoot())
        {
            ancestor = ancestor->GetParent();
            ++depth;
            color = cachedColor(ancestor);
            if (color.item == ancestor) break;
        }

        if (color.item != ancestor)
        {
            auto branch = m_branches.find(ancestor);
            if (branch == m_branches.end())
            {
                std::vector<const CItem*> siblings;
                for (const CItem* sibling : ancestor->GetParent()->GetChildren())
                    if (!sibling->TmiIsLeaf()) siblings.push_back(sibling);
                std::ranges::sort(siblings, [](const CItem* left, const CItem* right)
                {
                    if (left->TmiGetSize() != right->TmiGetSize())
                        return left->TmiGetSize() > right->TmiGetSize();
                    return left->GetNameView() < right->GetNameView();
                });
                unsigned int used = 0;
                for (const CItem* sibling : siblings)
                {
                    if (used == (1u << palette.size()) - 1) used = 0;
                    std::uint32_t hash = 2166136261u;
                    for (const wchar_t character : sibling->GetNameView()) hash = (hash ^ character) * 16777619u;
                    std::size_t index = hash % palette.size();
                    while ((used & (1u << index)) != 0) index = (index + 1) % palette.size();
                    used |= 1u << index;
                    m_branches.emplace(sibling, index);
                }
                branch = m_branches.find(ancestor);
            }
            color = { ancestor, static_cast<std::uint8_t>(branch->second), 0 };
            cachedColor(ancestor) = color;
        }

        const ColorInfo inherited = color;
        color = { item, inherited.index, static_cast<std::uint8_t>(std::min(inherited.depth + depth, 6)) };
        for (const CItem* descendant = item; descendant != ancestor; descendant = descendant->GetParent(), --depth)
            cachedColor(descendant) = { descendant, inherited.index,
                static_cast<std::uint8_t>(std::min(inherited.depth + depth, 6)) };
        cachedColor(item) = color;
    }
    return CColorSpace::BlendColor(palette[color.index], background, 0.22 + std::min<int>(color.depth, 6) * 0.06);
}

void FillSolidRect(HDC dc, const RECT& rc, const COLORREF color)
{
    ScopedBkColor background(dc, color);
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &rc, nullptr, 0, nullptr);
}

bool PrepareRenderArea(HDC dc, CRect& rc, const bool drawOuterFrame)
{
    if (rc.Width() <= 0 || rc.Height() <= 0)
    {
        return false;
    }

    if (drawOuterFrame)
    {
        // We shrink the rectangle here, too.
        // If we didn't do this, the layout of the treemap would
        // change when grid is switched on and off.
        const CPen pen(PS_SOLID, 1, DarkMode::SystemColor(COLOR_3DSHADOW));
        GdiObjectSelection selectPen(dc, &pen);
        MoveToEx(dc, rc.right - 1, rc.top, nullptr);
        LineTo(dc, rc.right - 1, rc.bottom);
        MoveToEx(dc, rc.left, rc.bottom - 1, nullptr);
        LineTo(dc, rc.right, rc.bottom - 1);
    }

    rc.right--;
    rc.bottom--;

    return rc.Width() > 0 && rc.Height() > 0;
}

void BlitBitmap(HDC dc, const CRect& rc, const std::vector<COLORREF>& bitmapBits)
{
    // Use SetDIBitsToDevice for compatibility with Remote Desktop at <32-bit depth
    const BITMAPINFO bmi{ .bmiHeader = { .biSize = sizeof(BITMAPINFOHEADER),
        .biWidth = rc.Width(), .biHeight = -rc.Height(), .biPlanes = 1,
        .biBitCount = 32, .biCompression = BI_RGB } };
    SetDIBitsToDevice(dc, rc.left, rc.top, rc.Width(), rc.Height(),
        0, 0, 0, rc.Height(), bitmapBits.data(), &bmi, DIB_RGB_COLORS);
}

bool CanDrawExtensionLabel(const CRect& rc, const CSize& textSize)
{
    return textSize.cx + EXTENSION_TEXT_PADDING <= rc.Width()
        && textSize.cy + EXTENSION_TEXT_PADDING <= rc.Height();
}

void DrawShadowedExtensionText(HDC dc, const std::wstring_view text, const CRect& rc, const COLORREF background)
{
    ScopedDcState saveDc(dc);
    IntersectClipRect(dc, rc.left, rc.top, rc.right, rc.bottom);

    const bool contrastLabels = background != CLR_INVALID;
    COLORREF foreground = RGB(255, 255, 255);
    if (contrastLabels)
    {
        foreground = CColorSpace::GetContrastingColor(background);
    }

    if (!contrastLabels)
    {
        ScopedTextColor shadowTextColor(dc, RGB(0, 0, 0));
        for (const CPoint& offset : EXTENSION_SHADOW_OFFSETS)
        {
            CRect shadowRc = rc + offset;
            DrawTextW(dc, text.data(), static_cast<int>(text.size()), &shadowRc, EXTENSION_TEXT_FLAGS);
        }
    }

    {
        ScopedTextColor textColor(dc, foreground);
        CRect textRc = rc;
        DrawTextW(dc, text.data(), static_cast<int>(text.size()), &textRc, EXTENSION_TEXT_FLAGS);
    }
}

/////////////////////////////////////////////////////////////////////////////

std::span<const COLORREF> CTreeMap::GetDefaultPalette()
{
    static constexpr auto palette = [] {
        auto colors = DefaultCushionColors;
        for (auto& color : colors) color = CColorSpace::MakeBrightColor(color, CColorSpace::GraphPaletteBrightness);
        return colors;
    }();
    return palette;
}

void CTreeMap::Options::SetAppearance(const Options& appearance)
{
    grid = appearance.grid;
    gridColor = appearance.gridColor;
    brightness = appearance.brightness;
    saturation = appearance.saturation;
    contrastLabels = appearance.contrastLabels;
    ambientLight = appearance.ambientLight;
    height = appearance.height;
    scaleFactor = appearance.scaleFactor;
    lightSourceX = appearance.lightSourceX;
    lightSourceY = appearance.lightSourceY;
}

CTreeMap::Options CTreeMap::GetPreset(const Preset preset)
{
    Options options = DefaultOptions;
    if (preset == Preset::Classic) return options;

    options.grid = true;
    options.gridColor = CLR_DEFAULT;
    options.brightness = 0.72;
    options.saturation = 0.65;
    options.height = 0.15;
    options.scaleFactor = 0.80;
    options.ambientLight = 0.70;
    options.contrastLabels = true;

    switch (preset)
    {
    case Preset::Flat:
        options.saturation = 0.85;
        options.height = 0.0;
        options.ambientLight = 1.0;
        break;
    case Preset::Pastel:
        options.gridColor = CLR_DEFAULT;
        options.brightness = 0.82;
        options.saturation = 0.40;
        options.height = 0.10;
        options.ambientLight = 0.85;
        break;
    case Preset::HighContrast:
        options.gridColor = RGB(0, 0, 0);
        options.brightness = 0.62;
        options.saturation = 1.0;
        options.height = 0.0;
        options.ambientLight = 1.0;
        break;
    default:
        break;
    }
    return options;
}

std::optional<CTreeMap::Preset> CTreeMap::GetMatchingPreset(const Options& options)
{
    const auto appearance = [](const Options& candidate)
    {
        return std::tuple(candidate.grid, candidate.grid ? candidate.gridColor : CLR_INVALID, candidate.contrastLabels,
            candidate.GetBrightnessPercent(), candidate.GetSaturationPercent(), candidate.GetAmbientLightPercent(),
            candidate.GetHeightPercent(), candidate.GetScaleFactorPercent(),
            candidate.GetLightSourceXPercent(), candidate.GetLightSourceYPercent());
    };
    const auto current = appearance(options);
    constexpr auto maxPreset = std::to_underlying(Preset::HighContrast);
    const auto presets = std::views::iota(0, maxPreset + 1);
    const auto it = std::ranges::find_if(presets, [&](const int preset) {
        return current == appearance(GetPreset(static_cast<Preset>(preset)));
    });
    return it != presets.end() ? std::optional(static_cast<Preset>(*it)) : std::nullopt;
}

std::unique_ptr<CItem> CTreeMap::BuildDemoTree()
{
    [[msvc::noinline_calls]]
    {
        const auto colors = GetDefaultPalette();
        int colorIndex = -1;

        auto getNextColor = [&colors, &colorIndex]
        {
            ++colorIndex;
            colorIndex %= static_cast<int>(colors.size());
            return colors[colorIndex];
        };

        auto createLeaf = [](const int size, const COLORREF color) -> CItem*
        {
            const auto item = CItem::Create(IT_FILE | ITF_PREVIEW, L"");
            item->SetSizePhysical(size);
            item->SetSizeLogical(size);
            item->SetIndex(color);
            return item;
        };

        auto createContainer = [](std::vector<CItem*>& children) -> CItem*
        {
            std::ranges::sort(children, [](CItem* a, CItem* b) { return a->GetSizePhysical() > b->GetSizePhysical(); });
            const auto item = CItem::Create(IT_DIRECTORY, L"");
            for (auto* child : children)
            {
                item->AddChild(child);
            }
            return item;
        };

        constexpr auto c4Items = 30;
        std::vector<CItem*> c4;
        c4.reserve(c4Items);
        COLORREF color = getNextColor();
        for (const int i : std::views::iota(0, c4Items))
        {
            c4.emplace_back(createLeaf(1 + 100 * i, color));
        }

        constexpr auto c0Items = 8;
        std::vector<CItem*> c0;
        c0.reserve(c0Items);
        for (const int i : std::views::iota(0, c0Items))
        {
            c0.emplace_back(createLeaf(500 + 600 * i, getNextColor()));
        }

        constexpr auto c1Items = 10;
        std::vector<CItem*> c1;
        c1.reserve(c1Items);
        color = getNextColor();
        for (const int i : std::views::iota(0, c1Items))
        {
            c1.emplace_back(createLeaf(1 + 200 * i, color));
        }
        c0.emplace_back(createContainer(c1));

        constexpr auto c2Items = 160;
        std::vector<CItem*> c2;
        c2.reserve(c2Items);
        color = getNextColor();
        for (const int i : std::views::iota(0, c2Items))
        {
            c2.emplace_back(createLeaf(1 + i, color));
        }

        std::vector<CItem*> c3;
        c3.reserve(5);
        c3.emplace_back(createLeaf(10000, getNextColor()));
        c3.emplace_back(createContainer(c4));
        c3.emplace_back(createContainer(c2));
        c3.emplace_back(createLeaf(6000, getNextColor()));
        c3.emplace_back(createLeaf(1500, getNextColor()));

        std::vector<CItem*> c10;
        c10.reserve(2);
        c10.emplace_back(createContainer(c0));
        c10.emplace_back(createContainer(c3));

        return std::unique_ptr<CItem>(createContainer(c10));
    }
}

COLORREF CTreeMap::GetFlatColor(const DWORD color, const Options& options)
{
    const PreparedColor prepared = PrepareRenderColor(color, options.brightness, options.saturation);
    const COLORREF pixel = MakeBitmapColor(prepared.color, prepared.brightness);
    return RGB(GetBValue(pixel), GetGValue(pixel), GetRValue(pixel));
}

COLORREF CTreeMap::GetGridColor(const Options& options)
{
    return options.gridColor == CLR_DEFAULT
        ? CColorSpace::BlendColor(DarkMode::SystemColor(COLOR_WINDOW),
            DarkMode::SystemColor(COLOR_WINDOWTEXT), 0.12)
        : options.gridColor;
}

CTreeMap::CTreeMap()
{
    const Options options = GetDefaults();
    SetOptions(&options);
}

void CTreeMap::SetOptions(const Options* options)
{
    assert(options != nullptr);
    m_options = *options;
    m_options.saturation = std::clamp(m_options.saturation, 0.0, 1.0);

    // Derive normalized vector here for performance
    const double lx = m_options.lightSourceX; // negative = left
    const double ly = m_options.lightSourceY; // negative = top
    constexpr double lz = 10;

    const double len = sqrt(lx * lx + ly * ly + lz * lz);
    m_lx = lx / len;
    m_ly = ly / len;
    m_lz = lz / len;
}

void CTreeMap::ClearLayout()
{
    m_folderColors.Clear();
    m_layoutRoot = nullptr;
    m_layoutArea.Clear();
    m_hitTestColumns = 0;
    m_visibleItems.clear();
    m_itemToVisibleIndex.clear();
    m_hitTestCellOffsets.clear();
    m_hitTestEntries.clear();
}

void CTreeMap::TrimMemory()
{
    ClearLayout();
    m_folderColors = {};
    decltype(m_visibleItems){}.swap(m_visibleItems);
    decltype(m_itemToVisibleIndex){}.swap(m_itemToVisibleIndex);
    decltype(m_hitTestCellOffsets){}.swap(m_hitTestCellOffsets);
    decltype(m_hitTestEntries){}.swap(m_hitTestEntries);
    decltype(m_bitmapBits){}.swap(m_bitmapBits);
}

std::size_t CTreeMap::VisibleSlot(const CItem* item) const
{
    // Probe the fixed table until we reach this item or the first empty slot.
    const auto mask = m_itemToVisibleIndex.size() - 1;
    auto slot = std::hash<const CItem*>{}(item) & mask;
    while (m_itemToVisibleIndex[slot] != SIZE_MAX && m_visibleItems[m_itemToVisibleIndex[slot]].item != item)
        slot = (slot + 1) & mask;
    return slot;
}

std::size_t CTreeMap::VisibleIndex(const CItem* item) const
{
    return m_itemToVisibleIndex.empty() ? SIZE_MAX : m_itemToVisibleIndex[VisibleSlot(item)];
}

void CTreeMap::BuildHitTestIndex()
{
    // Layout coordinates are relative to the top-left of the bitmap.
    m_hitTestColumns = (m_layoutArea.Width() - 1) / HitTestCellSize + 1;
    const int rows = (m_layoutArea.Height() - 1) / HitTestCellSize + 1;
    m_hitTestCellOffsets.assign(static_cast<std::size_t>(m_hitTestColumns) * rows + 1, 0);
    m_itemToVisibleIndex.assign(std::bit_ceil(2 * m_visibleItems.size()), SIZE_MAX);

    // Visit only the cells where this item can be the deepest match.
    const auto visitExposedCells = [this](const VisibleItem& visible, auto&& visit)
    {
        const auto& rc = visible.rectangle;
        if (!visible.childTopInset) return VisitCells(rc, visit);
        if (*visible.childTopInset == 0) return;

        const LONG top = rc.top + *visible.childTopInset;
        const LONG bottom = rc.bottom - FrameWidth;
        VisitCells(CRect(rc.left, rc.top, rc.right, top), visit);
        VisitCells(CRect(rc.left, bottom, rc.right, rc.bottom), visit);
        VisitCells(CRect(rc.left, top, rc.left + FrameWidth, bottom), visit);
        VisitCells(CRect(rc.right - FrameWidth, top, rc.right, bottom), visit);
    };

    // Count candidates while indexing visible items. Keep at least half the lookup slots empty.
    for (const auto [i, visible] : std::views::enumerate(m_visibleItems)) [[msvc::forceinline_calls]]
    {
        auto& index = m_itemToVisibleIndex[VisibleSlot(visible.item)];
        assert(index == SIZE_MAX);
        index = i;
        visitExposedCells(visible, [this](const std::size_t cell) { ++m_hitTestCellOffsets[cell]; });
    }

    // Accumulate cell counts into end offsets, including a sentinel at the end of the last list.
    for (std::size_t cell = 1; cell < m_hitTestCellOffsets.size(); ++cell)
        m_hitTestCellOffsets[cell] += m_hitTestCellOffsets[cell - 1];

    // Filling backwards leaves each offset at the start of its list, with descendants before parents.
    m_hitTestEntries.resize(m_hitTestCellOffsets.back());
    for (const auto [index, visible] : std::views::enumerate(m_visibleItems))
    {
        visitExposedCells(visible, [this, index](const std::size_t cell)
        {
            m_hitTestEntries[--m_hitTestCellOffsets[cell]] = index;
        });
    }
}

bool CTreeMap::HasValidLayout(const CItem* const root) const
{
    return root != nullptr && root == m_layoutRoot && !m_hitTestCellOffsets.empty();
}

bool CTreeMap::TryGetItemRectangle(const CItem* const item, CRect& rectangle) const
{
    const auto index = VisibleIndex(item);
    if (index == SIZE_MAX) return false;

    rectangle = m_visibleItems[index].rectangle;
    return true;
}

void CTreeMap::RecurseCheckTree(const CItem* item)
{
    if (item->TmiIsLeaf())
    {
        assert(item->TmiGetChildCount() == 0);
    }
    else
    {
        ULONGLONG sum = 0;
        ULONGLONG last = static_cast<ULONGLONG>(-1);
        for (const CItem* child : item->GetChildren())
        {
            const ULONGLONG size = child->TmiGetSize();
            assert(size <= last);
            sum += size;
            last = size;
            RecurseCheckTree(child);
        }
        assert(sum == item->TmiGetSize());
    }
}

void CTreeMap::DrawTreeMap(HDC dc, CRect rc, CItem* root, const Options* options, HDC previewDc)
{
    ClearLayout();

    // Validate parameters and options
    assert(dc != nullptr && root != nullptr);
    if (dc == nullptr || root == nullptr)
    {
        // Parameter check fallback
        return;
    }

    if constexpr (IsDebugBuild) RecurseCheckTree(root);

    if (options != nullptr)
    {
        SetOptions(options);
    }

    if (root->TmiGetSize() == 0)
    {
        FillSolidRect(dc, rc, DarkMode::SystemColor(COLOR_WINDOW));
    }

    if (!PrepareRenderArea(dc, rc, !m_options.grid))
    {
        return;
    }

    GdiObjectSelection selectFont(dc, GetAppFont());

    TEXTMETRIC tm{};
    GetTextMetricsW(dc, &tm);
    const int headerHeight = tm.tmHeight + 2;

    const int renderWidth = rc.Width();
    const int renderHeight = rc.Height();
    m_layoutRoot = root;
    m_layoutArea = CRect(0, 0, renderWidth, renderHeight);

    if (root->TmiGetSize() == 0)
    {
        m_visibleItems.push_back({ root, m_layoutArea });
        BuildHitTestIndex();
        return;
    }

    const size_t pixelCount = static_cast<size_t>(renderWidth) * static_cast<size_t>(renderHeight);
    BitmapView bitmap{};
    bool rendersIntoDc = false;
    DIBSECTION dibSection{};
    const HGDIOBJ selectedBitmap = GetCurrentObject(dc, OBJ_BITMAP);
    if (selectedBitmap != nullptr
        && ::GetObject(selectedBitmap, sizeof(dibSection), &dibSection) == sizeof(dibSection)
        && dibSection.dsBm.bmBits != nullptr && dibSection.dsBm.bmBitsPixel == 32
        && dibSection.dsBmih.biHeight < 0 && rc.left >= 0 && rc.top >= 0
        && rc.right <= dibSection.dsBm.bmWidth && rc.bottom <= dibSection.dsBm.bmHeight)
    {
        GdiFlush();
        bitmap.stride = static_cast<size_t>(dibSection.dsBm.bmWidthBytes) / sizeof(COLORREF);
        bitmap.bits = static_cast<COLORREF*>(dibSection.dsBm.bmBits)
            + static_cast<size_t>(rc.top) * bitmap.stride + rc.left;
        rendersIntoDc = true;
    }
    else
    {
        m_bitmapBits.resize(pixelCount);
        bitmap = { m_bitmapBits.data(), static_cast<size_t>(renderWidth) };
    }
    DrawSolidRect(bitmap, CRect(0, 0, renderWidth, renderHeight),
        m_options.grid ? GetGridColor(m_options) : DarkMode::SystemColor(COLOR_WINDOW),
        CColorSpace::GraphPaletteBrightness);

    const int gridWidth = m_options.grid ? 1 : 0;
    const bool cushionShading = IsCushionShading();

    LayoutScratch layoutScratch;
    std::vector<DrawStateInfo> stack;
    stack.reserve(128);
    stack.push_back({ {}, CRect(0, 0, renderWidth, renderHeight), root, m_options.height, true });

    struct FolderDrawInfo
    {
        const CItem* item;
        CRect rc;
        bool showHeader;
    };
    std::vector<FolderDrawInfo> foldersToDraw;
    foldersToDraw.reserve(128);

    auto pushChildState = [this, &stack](CItem* child, const CRect& childRect,
        const DrawStateInfo& parentState,
        const TreeMapLayout::State layoutState)
    {
        stack.push_back({ parentState.surface, childRect, child,
            parentState.ridgeHeight * m_options.scaleFactor, false, layoutState });
    };

    auto pushChildren = [this, &layoutScratch, &pushChildState](
        CItem* item, const DrawStateInfo& state)
    {
        const auto& children = item->GetChildren();
        layoutScratch.childWeights.resize(children.size());
        for (const auto [i, child] : std::views::enumerate(children))
            layoutScratch.childWeights[i] = child->TmiGetSize();

        TreeMapLayout::ArrangeChildren({
            .style = m_options.style,
            .bounds = state.rc,
            .parentWeight = item->TmiGetSize(),
            .weights = layoutScratch.childWeights,
            .state = state.layoutState,
        }, layoutScratch.childRegions);

        // Nonempty child rectangles partition the content area. Retain the parent for gaps in incomplete data.
        ULONGLONG covered = 0;
        [[msvc::flatten]]
        for (const auto [child, childRegion] : std::views::zip(children, layoutScratch.childRegions))
        {
            const auto& bounds = childRegion.bounds;
            if (bounds.IsEmpty()) continue;
            covered += static_cast<ULONGLONG>(bounds.right - bounds.left) * (bounds.bottom - bounds.top);
            pushChildState(child, bounds, state, childRegion.state);
        }
        if (covered == static_cast<ULONGLONG>(state.rc.Width()) * state.rc.Height())
            m_visibleItems.back().childTopInset = state.rc.top - m_visibleItems.back().rectangle.top;
    };

    // Main layout loop
    while (!stack.empty()) [[msvc::forceinline_calls]]
    {
        DrawStateInfo state = stack.back();
        stack.pop_back();

        CItem* item = state.item;
        if (state.rc.IsEmpty()) continue;
        m_visibleItems.push_back({ item, state.rc });

        if (state.rc.Width() <= gridWidth || state.rc.Height() <= gridWidth)
        {
            continue;
        }

        if (cushionShading && !state.asRoot)
        {
            AddRidge(state.rc, state.surface, state.ridgeHeight);
        }

        if (item->TmiIsLeaf())
        {
            RenderLeaf(bitmap, item, state.rc, state.surface);
            continue;
        }

        // Draw folder frames and headers if the rectangle is large enough
        if (m_options.showFolderFrames && !state.asRoot &&
            std::min(state.rc.Width(), state.rc.Height()) >= m_options.folderFramesDrawThreshold)
        {
            const std::wstring_view name = item->GetNameView(true);
            const int textWidth = state.rc.Width() - 2 * FrameWidth - 6;
            CSize nameSize;
            GetTextExtentPoint32W(dc, name.data(), static_cast<int>(name.size()), &nameSize);
            const bool showHeader = state.rc.Height() > headerHeight + 2 * FrameWidth && nameSize.cx <= textWidth;

            foldersToDraw.push_back({ item, state.rc, showHeader });
            state.rc.Deflate(FrameWidth, FrameWidth);
            if (showHeader) state.rc.top += headerHeight;

            if (state.rc.Width() <= gridWidth || state.rc.Height() <= gridWidth)
            {
                continue;
            }
        }

        pushChildren(item, state);
    }

    BuildHitTestIndex();

    if (!rendersIntoDc) BlitBitmap(dc, rc, m_bitmapBits);

    // Render directory frames and headers
    if (m_options.showFolderFrames)
    {
        const CPoint rcOffset = rc.TopLeft();
        const auto borderBrush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));

        for (auto& folder : foldersToDraw)
        {
            CRect rcFolder = folder.rc + rcOffset;

            if (rcFolder.Width() > 2 && rcFolder.Height() > 2)
            {
                const COLORREF branchColor = m_folderColors.GetColor(folder.item);
                SetDCBrushColor(dc, CColorSpace::DimColor(branchColor));
                FrameRect(dc, &rcFolder, borderBrush);
                rcFolder.Deflate(FrameWidth, FrameWidth);

                if (folder.showHeader)
                {
                    const CRect rcHeader(rcFolder.left, rcFolder.top, rcFolder.right, rcFolder.top + headerHeight);
                    FillSolidRect(dc, rcHeader, branchColor);
                    folder.rc = CRect(rcHeader.left + 3, rcHeader.top, rcHeader.right - 3, rcHeader.bottom);
                }
            }
        }
    }

    if (previewDc != nullptr)
        BitBlt(previewDc, rc.left, rc.top, renderWidth, renderHeight, dc, rc.left, rc.top, SRCCOPY);

    // Render directory names in their headers
    if (m_options.showFolderFrames)
    {
        ScopedBkMode backgroundMode(dc, TRANSPARENT);
        const ScopedTextColor textColor(dc, DarkMode::SystemColor(COLOR_WINDOWTEXT));
        for (auto& folder : foldersToDraw)
        {
            if (!folder.showHeader) continue;
            const std::wstring_view label = folder.item->GetNameView(true);
            DrawTextW(dc, label.data(), static_cast<int>(label.size()), &folder.rc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_PATH_ELLIPSIS);
        }
    }

    if (m_options.showExtensions)
    {
        DrawTreeMapLabels(dc, rc.TopLeft(), bitmap);
    }
}

CItem* CTreeMap::FindItemByPoint(CItem* item, const CPoint point) const
{
    if (item == nullptr || !m_layoutArea.Contains(point) || m_hitTestColumns <= 0) return nullptr;
    if (item != m_layoutRoot)
    {
        const auto start = VisibleIndex(item);
        if (start == SIZE_MAX || !m_visibleItems[start].rectangle.Contains(point)) return nullptr;
    }

    // The first containing tile in reverse layout order owns the point.
    const auto cell = CellAt(point.x, point.y);
    const auto end = m_hitTestCellOffsets[cell + 1];
    for (auto i = m_hitTestCellOffsets[cell]; i < end; ++i)
    {
        const auto& candidate = m_visibleItems[m_hitTestEntries[i]];
        const auto& rc = candidate.rectangle;
        if (rc.left <= point.x && point.x < rc.right && rc.top <= point.y && point.y < rc.bottom)
            return candidate.item;
    }
    return item;
}

void CTreeMap::DrawColorPreview(HDC dc, const CRect& rc, const COLORREF color, const Options* options)
{
    assert(dc != nullptr);
    if (dc == nullptr || rc.Width() <= 0 || rc.Height() <= 0)
    {
        return;
    }

    if (options != nullptr)
    {
        SetOptions(options);
    }

    const CRect local(0, 0, rc.Width(), rc.Height());
    Surface surface{};
    AddRidge(local, surface, m_options.height * m_options.scaleFactor);

    m_bitmapBits.resize(static_cast<size_t>(rc.Width()) * static_cast<size_t>(rc.Height()));
    const BitmapView bitmap{ m_bitmapBits.data(), static_cast<size_t>(rc.Width()) };
    RenderRectangle(bitmap, local, surface, color);

    if (ScopedDcState saveDc(dc); true)
    {
        const CRgn region(rc, 3, 3);
        ExtSelectClipRgn(dc, region, RGN_AND);
        BlitBitmap(dc, rc, m_bitmapBits);
    }

    if (m_options.grid)
    {
        SetDCPenColor(dc, GetGridColor(m_options));
        StockObjectSelection selectPen(dc, DC_PEN);
        StockObjectSelection selectBrush(dc, NULL_BRUSH);
        RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, 3, 3);
    }
}

void CTreeMap::RenderLeaf(const BitmapView bitmap, const CItem* item,
    const CRect& rectangle, const std::array<double, 4>& surface) const
{
    CRect rc = rectangle;

    if (m_options.grid)
    {
        rc.top++;
        rc.left++;
        if (rc.Width() <= 0 || rc.Height() <= 0)
        {
            return;
        }
    }

    RenderRectangle(bitmap, rc, surface, item->TmiGetGraphColor());
}

void CTreeMap::RenderRectangle(const BitmapView bitmap, const CRect& rc, const std::array<double, 4>& surface, const DWORD color) const
{
    if (rc.Width() <= 0 || rc.Height() <= 0)
    {
        return;
    }

    const PreparedColor prepared = PrepareRenderColor(color, m_options.brightness, m_options.saturation);

    if (IsCushionShading())
    {
        DrawCushion(bitmap, rc, surface, prepared.color, prepared.brightness);
    }
    else
    {
        DrawSolidRect(bitmap, rc, prepared.color, prepared.brightness);
    }
}

bool CTreeMap::IsCushionShading() const
{
    return m_options.ambientLight < 1.0
        && m_options.height > 0.0
        && m_options.scaleFactor > 0.0;
}

void CTreeMap::DrawSolidRect(const BitmapView bitmap, const CRect& rc, const COLORREF col, const double brightness) const
{
    const COLORREF pixelColor = MakeBitmapColor(col, brightness);
    const size_t stride = bitmap.stride;
    const size_t width = static_cast<size_t>(rc.Width());
    if (rc.left == 0 && width == stride)
    {
        std::fill_n(bitmap.bits + static_cast<size_t>(rc.top) * stride,
            static_cast<size_t>(rc.Height()) * stride, pixelColor);
        return;
    }

    for (int iy = rc.top; iy < rc.bottom; ++iy)
    {
        std::fill_n(bitmap.bits + static_cast<size_t>(iy) * stride + rc.left,
            width, pixelColor);
    }
}

void CTreeMap::DrawCushion(const BitmapView bitmap, const CRect& rc, const std::array<double, 4>& surface, const COLORREF col, const double brightness) const
{
    // Single precision is ample for 8-bit channels and keeps the per-pixel math fast
    const float Ia = static_cast<float>(m_options.ambientLight);
    const float Is = 1 - Ia;
    const float brightnessFactor = static_cast<float>(brightness / CColorSpace::GraphPaletteBrightness);

    const float colR = GetRValue(col) * brightnessFactor;
    const float colG = GetGValue(col) * brightnessFactor;
    const float colB = GetBValue(col) * brightnessFactor;
    const float lx = static_cast<float>(m_lx);
    const size_t stride = bitmap.stride;
    const float nxStep = static_cast<float>(-2 * surface[0]);

    const auto drawRow = [this, &bitmap, &rc, &surface, Ia, Is, colR, colG, colB, lx, stride, nxStep](const int iy)
    {
        const double ny = -(2 * surface[1] * (iy + 0.5) + surface[3]);
        const float ny_ly_lz = static_cast<float>(ny * m_ly + m_lz);
        const float ny2_1 = static_cast<float>(ny * ny + 1.0);
        COLORREF* const row = bitmap.bits + static_cast<size_t>(iy) * stride;
        float nx = static_cast<float>(-(2 * surface[0] * (rc.left + 0.5) + surface[2]));

        for (int ix = rc.left; ix < rc.right; ++ix) [[msvc::flatten]]
        {
            float cosa = (nx * lx + ny_ly_lz) / std::sqrt(nx * nx + ny2_1);
            cosa = std::min(cosa, 1.0f);

            float pixel = Is * cosa;
            pixel = std::max(pixel, 0.0f);
            pixel += Ia;
            assert(pixel <= 1.0f);

            // Now, pixel is the brightness of the pixel, 0...1.0.
            // Apply contrast.
            // Not implemented.
            // Costs performance and nearly the same effect can be
            // made with the m_options->ambientLight parameter.
            // pixel = pow(pixel, m_options->contrast);

            int red = static_cast<int>(colR * pixel);
            int green = static_cast<int>(colG * pixel);
            int blue = static_cast<int>(colB * pixel);

            CColorSpace::NormalizeColor(red, green, blue);
            row[ix] = BGR(blue, green, red);
            nx += nxStep;
        }
    };

    const std::size_t pixelCount = static_cast<std::size_t>(rc.Width())
        * static_cast<std::size_t>(rc.Height());
    const auto rows = std::views::iota(rc.top, rc.bottom);
    if (pixelCount >= 512u * 1024u && rc.Width() >= 256 && rc.Height() >= 64)
    {
        // MSVC's parallel algorithms use a bounded shared scheduler. Restrict
        // dispatch to large cushions so normal layouts avoid scheduling cost.
        std::for_each(std::execution::par, rows.begin(), rows.end(), drawRow);
    }
    else
    {
        [[msvc::flatten]] std::ranges::for_each(rows, drawRow);
    }
}

void CTreeMap::AddRidge(const CRect& rc, std::array<double, 4>& surface, const double h)
{
    const int width = rc.Width();
    const int height = rc.Height();

    assert(width > 0 && height > 0);

    const double h4 = 4 * h;

    const double wf = h4 / width;
    surface[2] += wf * (rc.right + rc.left);
    surface[0] -= wf;

    const double hf = h4 / height;
    surface[3] += hf * (rc.bottom + rc.top);
    surface[1] -= hf;
}

void CTreeMap::DrawTreeMapLabels(HDC dc, const CPoint& offset, const BitmapView bitmap) const
{
    assert(dc != nullptr);
    if (dc == nullptr) return;
    if (m_options.contrastLabels) GdiFlush();

    GdiObjectSelection selectFont(dc, GetAppFont());
    ScopedBkMode backgroundMode(dc, TRANSPARENT);

    std::unordered_map<std::wstring, CSize> textExtentCache;

    for (const VisibleItem& visible : m_visibleItems)
    {
        const CItem* item = visible.item;
        if (!item->TmiIsLeaf()) continue;

        const CRect rc = visible.rectangle + offset;

        // Fast size check to avoid string copies, lowercasing, and caching for tiny cushions
        if (rc.Height() < 16 || rc.Width() < 16) continue;

        std::wstring label = item->GetExtension();
        if (label.empty()) continue;

        auto [cacheIt, inserted] = textExtentCache.try_emplace(std::move(label));
        if (inserted)
        {
            GetTextExtentPoint32W(dc, cacheIt->first.c_str(),
                static_cast<int>(cacheIt->first.size()), &cacheIt->second);
        }
        if (!CanDrawExtensionLabel(rc, cacheIt->second)) continue;

        COLORREF background = CLR_INVALID;
        if (m_options.contrastLabels)
        {
            const CPoint center = visible.rectangle.Center();
            const COLORREF pixel = bitmap.bits[static_cast<size_t>(center.y) * bitmap.stride + center.x];
            background = RGB(GetBValue(pixel), GetGValue(pixel), GetRValue(pixel));
        }
        DrawShadowedExtensionText(dc, cacheIt->first, rc, background);
    }
}

/////////////////////////////////////////////////////////////////////////////

void CTreeMapPreview::SetOptions(const CTreeMap::Options* options)
{
    m_treeMap.SetOptions(options);
    Invalidate();
}

void CTreeMapPreview::OnPaint()
{
    const CPaintDC dc(this);
    const CRect rc = GetClientRect();
    m_treeMap.DrawTreeMap(dc.Handle(), rc, m_root.get());
}
