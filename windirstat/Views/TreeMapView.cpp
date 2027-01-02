// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "TreeMapView.h"

void CTreeMapView::DrawEmptyPlaceholder(CDC* pDC, const CRect& rect)
{
    CTreeMap::Options options = COptions::TreeMapOptions;
    options.showExtensions = false;
    options.showFolderFrames = false;
    const bool dark = DarkMode::IsDarkModeActive();
    if (!dark)
    {
        options.brightness = CColorSpace::GraphPaletteBrightness;
        options.ambientLight = 1.0;
    }

    struct Tile { int x, y, w, h, shade; };
    static constexpr std::array tiles = {
        Tile{  0,  0, 25, 58, 58 }, Tile{ 25,  0, 13, 34, 72 }, Tile{ 25, 34, 13, 24, 48 },
        Tile{  0, 58, 18, 42, 76 }, Tile{ 18, 58, 20, 25, 54 }, Tile{ 18, 83, 20, 17, 88 },
        Tile{ 38,  0, 28, 44, 66 }, Tile{ 38, 44, 14, 31, 82 }, Tile{ 52, 44, 14, 31, 52 },
        Tile{ 38, 75, 28, 25, 92 }, Tile{ 66,  0, 19, 62, 60 }, Tile{ 85,  0, 15, 38, 78 },
        Tile{ 66, 62, 16, 38, 50 }, Tile{ 82, 38, 18, 36, 86 }, Tile{ 82, 74, 18, 26, 68 },
    };

    const int width = rect.Width();
    const int height = rect.Height();
    for (const auto& [x, y, w, h, shade] : tiles)
    {
        const CRect tile(rect.left + width * x / 100, rect.top + height * y / 100,
            rect.left + width * (x + w) / 100, rect.top + height * (y + h) / 100);

        if (tile.IsEmpty()) continue;
        const int tileShade = dark ? shade : 255 - shade / 2;
        m_treeMap.DrawColorPreview(pDC->Handle(), tile, RGB(tileShade, tileShade, tileShade), &options);
    }
}

bool CTreeMapView::CreateRenderBitmap(CDC* pDC, const CSize size)
{
    // A top-down DIB lets the treemap renderer write directly into the cached frame.
    const BITMAPINFO bitmapInfo{ .bmiHeader = { .biSize = sizeof(BITMAPINFOHEADER),
        .biWidth = size.cx, .biHeight = -size.cy, .biPlanes = 1,
        .biBitCount = 32, .biCompression = BI_RGB } };
    void* bits = nullptr;
    if (CBitmap bitmap{ CreateDIBSection(pDC->Handle(), &bitmapInfo, DIB_RGB_COLORS, &bits, nullptr, 0) }; bitmap)
    {
        m_bitmap = std::move(bitmap);
        return true;
    }
    return CGraphView::CreateRenderBitmap(pDC, size);
}

void CTreeMapView::RenderVisualization(CDC* pDC, CRect rect, CDC* previewDc)
{
    const auto* model = CWinDirStatModel::Get();
    if (model->IsZoomed()) DrawZoomFrame(pDC, rect);
    m_layoutOrigin = rect.TopLeft();
    m_treeMap.DrawTreeMap(pDC->Handle(), rect, model->GetZoomItem(),
        &COptions::TreeMapOptions, previewDc != nullptr ? previewDc->Handle() : nullptr);
}

void CTreeMapView::DrawZoomFrame(CDC* pdc, CRect& rc) const
{
    const COLORREF color = CWinDirStatModel::Get()->GetZoomColor();
    pdc->FillSolidRect(CRect(rc.left, rc.top, rc.right, rc.top + ZoomFrameWidth), color);
    pdc->FillSolidRect(CRect(rc.left, rc.bottom - ZoomFrameWidth, rc.right, rc.bottom), color);
    pdc->FillSolidRect(CRect(rc.left, rc.top, rc.left + ZoomFrameWidth, rc.bottom), color);
    pdc->FillSolidRect(CRect(rc.right - ZoomFrameWidth, rc.top, rc.right, rc.bottom), color);

    rc.Deflate(ZoomFrameWidth, ZoomFrameWidth);
}

void CTreeMapView::DrawHighlightExtension(CDC* pdc)
{
    CWaitCursor wc;

    const Highlight highlight(pdc);
    const CRect clip = pdc->GetClipBox().value_or(GetClientRect()) - m_layoutOrigin;
    m_treeMap.VisitTiles(clip, [&](const CTreeMap::VisibleItem& tile)
    {
        if (IsExtensionHighlighted(tile.item)) highlight.Draw(tile.rectangle + m_layoutOrigin);
    });
}

void CTreeMapView::DrawHover(CDC* pdc)
{
    HighlightSelectedItem(Highlight(pdc, true), GetDisplayItem(m_hoverItem), false);
}

void CTreeMapView::InvalidateHover(const CItem* previous)
{
    // Repair the previous outline and draw the new one without repainting the full graph.
    for (const CItem* item : { previous, m_hoverItem })
    {
        if (item == nullptr) continue;
        const CRect rect = GetTransitionRect(GetDisplayItem(item));
        if (!rect.IsEmpty()) ::InvalidateRect(Handle(), &rect, FALSE);
    }
}

void CTreeMapView::DrawSelection(CDC* pdc)
{
    const Highlight highlight(pdc);
    auto* model = CWinDirStatModel::Get();
    const CItem* zoom = model->GetZoomItem();
    const auto selectedItems = model->GetSelectedItemsView();
    for (const CItem* item : selectedItems)
    {
        // Only highlight descendants of the current zoom root.
        if (zoom->IsAncestorOf(item)) HighlightSelectedItem(highlight, GetDisplayItem(item), selectedItems.size() == 1);
    }
}

// Expand a single selection around its tile. Multiple selections stay inside their tiles.
void CTreeMapView::HighlightSelectedItem(const Highlight& highlight, const CItem* item, const bool single) const
{
    CRect rc = GetTransitionRect(item);
    if (rc.IsEmpty()) return;

    if (single)
    {
        const CRect rcClient = GetClientRect();
        if (m_treeMap.GetOptions().grid)
        {
            rc.right++;
            rc.bottom++;
        }

        if (rcClient.left < rc.left) rc.left--;
        if (rcClient.top < rc.top) rc.top--;
        if (rc.right < rcClient.right) rc.right++;
        if (rc.bottom < rcClient.bottom) rc.bottom++;
    }

    highlight.Draw(rc);
}

CItem* CTreeMapView::FindItemAtPoint(CPoint point)
{
    // Offset the click point if zoomed
    const auto* model = CWinDirStatModel::Get();
    if (model->IsZoomed()) point.Offset(-ZoomFrameWidth, -ZoomFrameWidth);
    return m_treeMap.FindItemByPoint(model->GetZoomItem(), point);
}

bool CTreeMapView::HasValidLayout() const
{
    return m_treeMap.HasValidLayout(CWinDirStatModel::Get()->GetZoomItem());
}

void CTreeMapView::ClearVisualizationLayout()
{
    m_treeMap.ClearLayout();
}

void CTreeMapView::OnRenderCacheTrimmed()
{
    m_treeMap.TrimMemory();
}

CRect CTreeMapView::GetTransitionRect(const CItem* item) const
{
    CRect rect;
    return m_treeMap.TryGetItemRectangle(item, rect) ? rect + m_layoutOrigin : rect;
}

void CTreeMapView::DrillDown(CItem* item)
{
    if (item != CWinDirStatModel::Get()->GetZoomItem())
    {
        NotifyOtherPanes(MODEL_CHANGE_SELECTION_ACTION, item);
        GetMainWindow()->SendMessage(WM_COMMAND, ID_TREEMAP_ZOOMIN);
    }
}
