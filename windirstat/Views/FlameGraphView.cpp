// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "FlameGraphView.h"

void CFlameGraphView::DrawEmptyPlaceholder(CDC* pDC, const CRect& rect)
{
    constexpr int cols = 8;
    constexpr int rows = 5;
    const int cellW = rect.Width() / cols;
    const int cellH = rect.Height() / rows;

    for (const int r : std::views::iota(0, rows))
    {
        const int y = rect.top + r * cellH;
        const int height = (r == rows - 1) ? rect.bottom - y : cellH;
        if (height <= 0) continue;

        constexpr int labelWidth = 30;
        int x = rect.left + labelWidth;
        if (height >= 10) pDC->FillSolidRect(CRect(rect.left, y, x, y + height), RGB(30, 30, 30));

        const int colsThisRow = cols - r;
        for (const int c : std::views::iota(0, colsThisRow))
        {
            const int shade = 40 + r * 30 + c * 10;
            const int w = (c == colsThisRow - 1) ? rect.right - x : cellW;

            if (w > 0)
                pDC->FillSolidRect(CRect(x, y, x + w, y + height), RGB(shade, shade, shade));
            x += w;
        }
    }
}

bool CFlameGraphView::PrepareDrawing(CDC* pDC, CRect& rect)
{
    assert(m_size == rect.Size());
    assert(rect.TopLeft() == CPoint(0, 0));
    if (rect.IsEmpty()) return false;

    if (const int rowHeight = ComputeRowHeight(pDC); rowHeight != m_rowHeight)
    {
        ClearHover();
        if (m_scrollPos > 0)
        {
            m_scrollPos = MulDiv(m_scrollPos, rowHeight, m_rowHeight);
        }
        m_rowHeight = rowHeight;
        DiscardBase(true);
    }

    // Geometry preparation also determines visible depth for the current pixel width.
    int fullHeight = ComputeFlameFullHeight(rect.Width());

    // Showing a scrollbar changes client width and sends WM_SIZE synchronously.
    // Keep the height local while OnSize clears the cache, then allocate the bitmap at the settled width.
    const auto updateScroll = [&]
    {
        const int height = rect.Height();
        m_scrollPos = std::clamp(m_scrollPos, 0, std::max(0, fullHeight - height));
        UpdateScrollBar(fullHeight, height);
    };
    bool scrollInfoCurrent = false;
    for (int pass = 0; pass < 2; ++pass)
    {
        updateScroll();
        scrollInfoCurrent = true;

        const CRect updatedRc = GetClientRect();
        if (updatedRc == rect) break;
        const bool scrollBarAppeared = updatedRc.Width() < rect.Width();
        rect = updatedRc;
        scrollInfoCurrent = false;
        if (rect.IsEmpty())
        {
            m_fullHeight = fullHeight;
            return false;
        }

        // Visible depth depends on pixel width, so a scrollbar transition must
        // recompute height for the width that will actually be laid out.
        fullHeight = ComputeFlameFullHeight(rect.Width());

        // A narrow layout can lose the deep one-pixel branch that made the
        // scrollbar necessary at the wider width. Keep a disabled scrollbar
        // in that boundary case; otherwise hide/show would oscillate forever.
        if (scrollBarAppeared && fullHeight <= rect.Height())
        {
            m_forceScrollBarVisible = true;
            break;
        }
    }

    if (!scrollInfoCurrent)
    {
        updateScroll();
        assert(GetClientRect() == rect);
    }

    if (const CSize size = rect.Size(); m_size != size)
    {
        // OnSize normally keeps this synchronized. This fallback also ensures
        // a cache can never survive an unexpected non-client geometry change.
        ClearHover();
        DiscardBase(false);
        m_size = size;
        fullHeight = ComputeFlameFullHeight(rect.Width());
    }
    m_fullHeight = fullHeight;
    return true;
}

void CFlameGraphView::RenderVisualization(CDC* pDC, const CRect rect, CDC* previewDc)
{
    RenderViewport(pDC, rect);
    if (previewDc == nullptr) return;

    // Start at the zoomed folder, whose rows can end up below the view
    const ScopedDcState dcState(previewDc);
    previewDc->SetViewportOrg(0, -m_scrollPos - GetZoomRect(m_zoomFolder).top);
    m_flameGraph.Draw(previewDc, false, false);
}

void CFlameGraphView::RenderViewport(CDC* pDC, CRect clip) const
{
    CRect client = GetClientRect();
    if (!clip.Intersect(clip, client)) return;

    const ScopedDcState dcState(pDC);
    pDC->IntersectClipRect(clip);
    pDC->FillSolidRect(clip, GetBackgroundColor());

    const int breadcrumbHeight = std::min(m_flameGraph.GetBreadcrumbHeight(),
        client.Height());
    CRect graphClip = clip;
    graphClip.top = std::max<LONG>(graphClip.top, breadcrumbHeight);
    if (!graphClip.IsEmpty())
    {
        const ScopedDcState graphState(pDC);
        pDC->IntersectClipRect(graphClip);

        // Layout coordinates cover the full graph; the cached bitmap contains
        // only the visible client-sized viewport below the sticky header.
        pDC->SetViewportOrg(0, -m_scrollPos);
        m_flameGraph.Draw(pDC, false);
    }

    if (CRect breadcrumbClip(0, 0, client.Width(), breadcrumbHeight);
        breadcrumbHeight > 0 && breadcrumbClip.Intersect(breadcrumbClip, clip))
    {
        const ScopedDcState breadcrumbState(pDC);
        pDC->IntersectClipRect(breadcrumbClip);
        m_flameGraph.Draw(pDC, true);
    }
}

void CFlameGraphView::DrawHighlightExtension(CDC* pdc)
{
    CWaitCursor wc;

    const CRect client = GetClientRect();
    const ScopedDcState dcState(pdc);
    pdc->IntersectClipRect(CRect(0, m_flameGraph.GetBreadcrumbHeight(),
        client.Width(), client.Height()));

    const CRect rcClip = pdc->GetClipBox().value_or(client);

    const Highlight highlight(pdc);
    m_flameGraph.VisitItemsIntersecting(rcClip, CPoint(0, -m_scrollPos),
        [&](const CItem* item, const CRect& itemRectangle)
    {
        if (IsExtensionHighlighted(item)) highlight.Draw(itemRectangle);
    });
}

void CFlameGraphView::DrawHover(CDC* pdc)
{
    HighlightSelectedItem(Highlight(pdc, true), GetDisplayItem(m_hoverItem), false);
}

void CFlameGraphView::DrawSelection(CDC* pdc)
{
    const Highlight highlight(pdc);
    const auto items = CWinDirStatModel::Get()->GetSelectedItemsView();
    for (const CItem* item : items)
    {
        HighlightSelectedItem(highlight, GetDisplayItem(item), items.size() == 1);
    }
}

void CFlameGraphView::HighlightSelectedItem(const Highlight& highlight, const CItem* item, const bool single) const
{
    const auto* entry = m_flameGraph.FindLayoutEntry(item);
    if (!entry) return;

    CRect rc = entry->rectangle;
    const bool breadcrumb = entry->breadcrumb;
    if (!breadcrumb) rc.Offset(0, -m_scrollPos);

    CRect clip = GetClientRect();
    if (single)
    {
        if (clip.left < rc.left) rc.left--;
        if (clip.top < rc.top) rc.top--;
        if (rc.right < clip.right) rc.right++;
        if (rc.bottom < clip.bottom) rc.bottom++;
    }

    if (!breadcrumb)
        clip.top = std::max<LONG>(clip.top, m_flameGraph.GetBreadcrumbHeight());
    CRect visible;
    if (rc.IsEmpty() || !visible.Intersect(rc, clip)) return;

    const ScopedDcState dcState(highlight.dc);
    highlight.dc->IntersectClipRect(visible);
    highlight.Draw(rc);
}

CItem* CFlameGraphView::FindItemAtPoint(CPoint point)
{
    if (point.y >= m_flameGraph.GetBreadcrumbHeight()) point.y += m_scrollPos;

    return m_flameGraph.FindItemByPoint(CWinDirStatModel::Get()->GetZoomItem(), point);
}

bool CFlameGraphView::HasValidLayout() const
{
    return m_flameGraph.FindLayoutEntry(CWinDirStatModel::Get()->GetZoomItem()) != nullptr;
}

void CFlameGraphView::DiscardBase(const bool invalidateFullHeight)
{
    m_bitmap.Reset();
    m_flameGraph.ClearLayout();
    if (invalidateFullHeight)
    {
        m_fullHeight = 0;
        m_forceScrollBarVisible = false;
    }
}

bool CFlameGraphView::ScrollCachedViewport(const int oldPosition)
{
    if (!IsDrawn() || m_size.cx <= 0 || m_size.cy <= 0 || !HasValidLayout()) return false;

    const int delta = m_scrollPos - oldPosition;
    if (delta == 0) return true;

    const int fixedTop = std::min(m_flameGraph.GetBreadcrumbHeight(),
        static_cast<int>(m_size.cy));
    const int scrollableHeight = static_cast<int>(m_size.cy) - fixedTop;
    if (scrollableHeight <= 0) return true;

    CClientDC windowDc(this);
    CDC memoryDc(&windowDc);
    if (!memoryDc) return false;
    GdiObjectSelection selectBitmap(&memoryDc, &m_bitmap);

    const int distance = std::abs(delta);
    const CRect scrollRectangle(0, fixedTop, m_size.cx, m_size.cy);
    if (distance >= scrollableHeight ||
        !ScrollDC(memoryDc.Handle(), 0, -delta, &scrollRectangle, &scrollRectangle, nullptr, nullptr))
    {
        RenderViewport(&memoryDc, scrollRectangle);
        return true;
    }

    // Scrolling toward deeper rows moves retained pixels upward.
    CRect exposed = scrollRectangle;
    if (delta > 0) exposed.top = exposed.bottom - distance;
    else exposed.bottom = exposed.top + distance;
    RenderViewport(&memoryDc, exposed);
    return true;
}

void CFlameGraphView::SetScrollPosition(const int position)
{
    const int maxScroll = std::max(0, m_fullHeight - static_cast<int>(m_size.cy));
    const int newPosition = std::clamp(position, 0, maxScroll);
    if (newPosition == m_scrollPos) return;

    // The status-pane item beneath the cursor becomes stale when the logical
    // viewport moves, so clear it before updating the scroll position.
    ClearHover();
    CancelZoomTransition();
    const int oldPosition = std::exchange(m_scrollPos, newPosition);
    if (!ScrollCachedViewport(oldPosition)) m_bitmap.Reset();

    UpdateScrollBar(m_fullHeight, m_size.cy);
    Invalidate(false);
}

void CFlameGraphView::UpdateScrollBar(const int fullHeight, const int pageHeight)
{
    SCROLLINFO si{
        .cbSize = sizeof(SCROLLINFO),
        .fMask = SIF_RANGE | SIF_PAGE | SIF_POS,
        .nMax = std::max(0, fullHeight - 1),
        .nPage = static_cast<UINT>(std::max(0, pageHeight)),
        .nPos = m_scrollPos
    };
    if (m_forceScrollBarVisible) si.fMask |= SIF_DISABLENOSCROLL;

    m_updatingScrollBar = true;
    SetScrollInfo(SB_VERT, &si, true);
    if (!m_forceScrollBarVisible && fullHeight <= pageHeight)
    {
        // A disabled standard scrollbar stays visible until explicitly hidden.
        ShowScrollBar(SB_VERT, false);
    }
    m_updatingScrollBar = false;
}

bool CFlameGraphView::EnsureFullHeightForInput()
{
    const auto* model = CWinDirStatModel::Get();
    if (m_drawingSuspended || !IsWindowVisible() || model == nullptr || !model->IsRootDone())
    {
        return false;
    }
    if (m_fullHeight > 0) return true;

    // Input can arrive before paint rebuilds the cached height after a resize or model update.
    m_fullHeight = ComputeFlameFullHeight(m_size.cx);
    return m_fullHeight > 0;
}

int CFlameGraphView::ComputeRowHeight(CDC* pDC) const
{
    int rowHeight = ScaleForDpi(CFlameGraph::ROW_HEIGHT);

    GdiObjectSelection soFont(pDC, GetAppFont(m_hWnd));
    if (const auto metrics = pDC->GetTextMetrics())
    {
        // Keep enough vertical padding for breadcrumb labels at the current text scale.
        const int verticalPadding = ScaleForDpi(1) * 4;
        rowHeight = std::max(rowHeight, static_cast<int>(metrics->tmHeight) + verticalPadding);
    }

    return std::max(1, rowHeight);
}

int CFlameGraphView::ComputeFlameFullHeight(const int width)
{
    const CItem* zoomItem = CWinDirStatModel::Get()->GetZoomItem();
    return m_flameGraph.PrepareLayout(zoomItem, width, m_rowHeight);
}

void CFlameGraphView::ClearVisualizationLayout()
{
    m_flameGraph.ClearLayout();
    m_fullHeight = 0;
}

void CFlameGraphView::OnViewEmptied()
{
    m_scrollPos = 0;
    m_forceScrollBarVisible = false;
    UpdateScrollBar(m_fullHeight, m_size.cy);
}

void CFlameGraphView::OnRenderCacheTrimmed()
{
    m_flameGraph.TrimMemory();
    m_fullHeight = 0;
}

bool CFlameGraphView::CanReuseVisualizationLayout(const MODEL_CHANGE change) const
{
    // Palette/style changes alter pixels but not size-proportional geometry.
    return change == MODEL_CHANGE_TREEMAP_STYLE;
}

CRect CFlameGraphView::GetTransitionRect(const CItem* item) const
{
    const auto* entry = m_flameGraph.FindLayoutEntry(item);
    if (!entry) return {};
    return entry->breadcrumb ? entry->rectangle : entry->rectangle + CPoint(0, -m_scrollPos);
}

void CFlameGraphView::OnVisualizationChanged(const MODEL_CHANGE change, const CItem* previousZoom)
{
    m_forceScrollBarVisible = false;
    CGraphView::OnVisualizationChanged(change, previousZoom);

    // Capture the transition at the current scroll position before showing the new root at the top.
    if (change == MODEL_CHANGE_ZOOM) m_scrollPos = 0;
}

bool CFlameGraphView::OnMouseWheel(const UINT nFlags, const short zDelta, const CPoint pt)
{
    if (!CMainFrame::Get())
        return CWinDirStatPane::OnMouseWheel(nFlags, zDelta, pt);
    if (nFlags & MK_CONTROL)
        return CGraphView::OnMouseWheel(nFlags, zDelta, pt);
    if (!EnsureFullHeightForInput()) return true;

    const int totalDelta = m_scrollWheelDeltaRemainder + static_cast<int>(zDelta);
    const int clicks = totalDelta / WHEEL_DELTA;
    m_scrollWheelDeltaRemainder = totalDelta % WHEEL_DELTA;
    if (clicks == 0) return true;

    const int requested = m_scrollPos - clicks * m_rowHeight * 3;
    SetScrollPosition(requested);
    return true;
}

void CFlameGraphView::OnVScroll(const UINT nSBCode, const UINT nPos, WindowRef)
{
    // A scrollbar gesture discards any fractional wheel movement.
    m_scrollWheelDeltaRemainder = 0;
    if (nSBCode == SB_ENDSCROLL || !EnsureFullHeightForInput()) return;

    const int cy = static_cast<int>(m_size.cy);
    int requested = m_scrollPos;

    switch (nSBCode)
    {
    case SB_LINEUP:        requested -= m_rowHeight; break;
    case SB_LINEDOWN:      requested += m_rowHeight; break;
    case SB_PAGEUP:        requested -= cy; break;
    case SB_PAGEDOWN:      requested += cy; break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION:
        {
            SCROLLINFO si{
                .cbSize = sizeof(SCROLLINFO),
                .fMask = SIF_TRACKPOS,
            };
            requested = GetScrollInfo(SB_VERT, &si)
                ? si.nTrackPos : static_cast<int>(nPos);
        }
        break;
    case SB_TOP:           requested = 0; break;
    case SB_BOTTOM:        requested = INT_MAX; break;
    }
    SetScrollPosition(requested);
}
