// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "FlameGraph.h"
#include "TreeMap.h"

static constexpr int MIN_LABEL_WIDTH = 40;
static constexpr int MIN_LABEL_HEIGHT = 14;

static int ScaleMetric(const int value, const int rowHeight) noexcept
{
    return std::max(1, MulDiv(value, rowHeight, CFlameGraph::ROW_HEIGHT));
}

int CFlameGraph::PrepareLayout(const CItem* root, const int width, const int rowHeight)
{
    if (root == nullptr || width <= 0)
    {
        ClearLayout();
        return 0;
    }

    if (const int effectiveRowHeight = std::max(1, rowHeight);
        m_layoutRoot != root || m_renderArea.Width() != width || m_rowHeight != effectiveRowHeight)
    {
        BuildLayout(root, width, effectiveRowHeight);
    }
    return m_renderArea.Height();
}

void CFlameGraph::BuildLayout(const CItem* root, const int width, const int rowHeight)
{
    ClearLayout();

    m_layoutRoot = root;
    m_renderArea.SetBounds(0, 0, width, 0);
    m_rowHeight = rowHeight;
    m_minLabelWidth = ScaleMetric(MIN_LABEL_WIDTH, m_rowHeight);
    m_minLabelHeight = ScaleMetric(MIN_LABEL_HEIGHT, m_rowHeight);
    m_textInsetX = ScaleMetric(5, m_rowHeight);
    m_textInsetY = ScaleMetric(1, m_rowHeight);

    // Collect breadcrumb ancestors when zoomed (root is not the model root)
    const CItem* modelRoot = CWinDirStatModel::Get()->GetRootItem();
    if (root != modelRoot)
    {
        for (CItem* p = root->GetParent(); p != nullptr; p = p->GetParent())
        {
            m_breadcrumbs.push_back(p);
            if (p == modelRoot) break;
        }
        std::ranges::reverse(m_breadcrumbs);
    }
    LayoutBreadcrumbs(width);

    // Keep the root available for hit testing even when it has no drawable children.
    const int graphTop = GetBreadcrumbHeight();
    LayoutItem(root, CRect(0, graphTop, width, graphTop + m_rowHeight));

    if (!m_rows.empty())
    {
        m_renderArea.bottom = m_rows.back().front().rectangle.bottom;
    }
}

void CFlameGraph::LayoutBreadcrumbs(const int width)
{
    if (m_breadcrumbs.empty() || width <= 0) return;

    // Each ancestor needs at least one pixel. Keep those nearest the zoom root when space runs out.
    const auto visibleCount = std::min(m_breadcrumbs.size(), static_cast<std::size_t>(width));
    const auto visibleBreadcrumbs = std::span(m_breadcrumbs).last(visibleCount);
    const auto weight = [](const CItem* item) {
        return std::clamp<std::size_t>(item->GetNameView(true).size() + 2, 4, 32);
    };
    std::size_t totalWeight = 0;
    for (const auto* ancestor : visibleBreadcrumbs) totalWeight += weight(ancestor);

    LONG left = 0;
    std::size_t cumulativeWeight = 0;
    for (const auto [i, ancestor] : std::views::enumerate(visibleBreadcrumbs))
    {
        cumulativeWeight += weight(ancestor);

        const LONG remaining = static_cast<LONG>(visibleCount - i - 1);
        LONG right = width;
        if (remaining > 0)
        {
            right = static_cast<LONG>(std::llround(
                static_cast<long double>(cumulativeWeight) * width / totalWeight));
            right = std::clamp<LONG>(right, left + 1, width - remaining);
        }

        AddLayoutEntry(ancestor, CRect(left, 0, right, m_rowHeight), true);
        left = right;
    }
}

void CFlameGraph::ClearLayout()
{
    m_folderColors.Clear();
    m_layoutRoot = nullptr;
    m_renderArea.Clear();
    m_layout.clear();
    m_rows.clear();
    m_breadcrumbs.clear();
}

void CFlameGraph::TrimMemory()
{
    ClearLayout();
    m_folderColors = {};
    decltype(m_layout){}.swap(m_layout);
    decltype(m_rows){}.swap(m_rows);
    decltype(m_breadcrumbs){}.swap(m_breadcrumbs);
}

const CFlameGraph::LayoutEntry* CFlameGraph::FindLayoutEntry(const CItem* item) const
{
    const auto found = m_layout.find(item);
    return found == m_layout.end() ? nullptr : &found->second;
}

void CFlameGraph::AddLayoutEntry(const CItem* item, const CRect rectangle, const bool breadcrumb)
{
    const bool inserted = m_layout.emplace(item, LayoutEntry{ rectangle, breadcrumb }).second;
    assert(inserted);
    if (!inserted) return;

    const LONG relativeTop = rectangle.top - m_renderArea.top;
    assert(relativeTop >= 0);
    if (relativeTop < 0) return;

    const auto rowIndex = static_cast<std::size_t>(relativeTop / m_rowHeight);
    if (m_rows.size() <= rowIndex) m_rows.resize(rowIndex + 1);

    auto& row = m_rows[rowIndex];
    assert(row.empty() || row.back().rectangle.right <= rectangle.left);
    row.push_back({ item, rectangle, breadcrumb });
}

void CFlameGraph::ComputeChildSpans(const CItem* item, const ULONGLONG totalSize,
    const LONG left, const LONG right, std::vector<ChildSpan>& spans)
{
    spans.clear();

    // Child collections are size-sorted, so the first zero-sized child ends
    // the drawable range. The last child absorbs harmless aggregate mismatch.
    const auto& children = item->GetChildren();
    if (children.empty()) return;
    const auto firstEmpty = children.back()->TmiGetSize() ? children.end() :
        std::ranges::partition_point(children, [](const CItem* child) { return child->TmiGetSize() != 0; });
    const auto childCount = static_cast<std::size_t>(firstEmpty - children.begin());
    if (childCount == 0) return;

    const LONG width = right - left;
    spans.reserve(std::min(static_cast<std::size_t>(width), childCount));

    LONG x = left;
    ULONGLONG cumulativeSize = 0;
    for (std::size_t i = 0; i < childCount && x < right; ++i) [[msvc::flatten]]
    {
        CItem* child = children[i];
        const ULONGLONG childSize = child->TmiGetSize();

        // A transient mismatch between parent and child totals must not overflow the running sum.
        cumulativeSize += std::min(childSize, totalSize - cumulativeSize);

        LONG nextX = right;
        if (i + 1 < childCount && cumulativeSize < totalSize)
        {
            const long double scaledWidth = static_cast<long double>(cumulativeSize) * width
                / static_cast<long double>(totalSize);
            nextX = left + std::lround(scaledWidth);
        }
        nextX = std::clamp<LONG>(nextX, x, right);

        // Rounding the cumulative width carries subpixel contributions into later siblings.
        if (nextX > x) spans.push_back({ child, x, nextX });
        x = nextX;
    }
}

void CFlameGraph::LayoutItem(const CItem* item, const CRect& rc)
{
    struct PendingItem
    {
        const CItem* item;
        CRect rectangle;
    };

    std::vector<PendingItem> pending;
    pending.reserve(128);
    pending.push_back({ item, rc });

    std::vector<ChildSpan> childSpans;
    while (!pending.empty()) [[msvc::forceinline_calls]]
    {
        const PendingItem current = pending.back();
        pending.pop_back();
        if (current.item == nullptr || current.rectangle.IsEmpty()) continue;

        AddLayoutEntry(current.item, current.rectangle, false);

        if (current.item->TmiIsLeaf() || current.rectangle.bottom > LONG_MAX - m_rowHeight) continue;
        const auto totalSize = current.item->TmiGetSize();
        if (totalSize == 0) continue;

        const LONG childRowTop = current.rectangle.bottom;
        const LONG childRowBottom = childRowTop + m_rowHeight;

        ComputeChildSpans(current.item, totalSize, current.rectangle.left, current.rectangle.right, childSpans);

        // Push right to left so the stack visits siblings from left to right.
        for (const auto& [spanitem, left, right] : childSpans | std::views::reverse)
        {
            pending.push_back({ .item = spanitem,
                .rectangle = CRect(left, childRowTop, right, childRowBottom) });
        }
    }
}

void CFlameGraph::Draw(CDC* pdc, const bool breadcrumbs, const bool details) const
{
    if (!pdc || (breadcrumbs ? m_breadcrumbs.empty() : !m_layoutRoot || m_renderArea.IsEmpty())) return;
    GdiObjectSelection font(pdc, GetAppFont());
    ScopedBkMode bkMode(pdc, TRANSPARENT);
    const CRect clip = pdc->GetClipBox().value_or(m_renderArea);

    VisitRowItems(clip, CPoint(0, 0), [this, pdc, breadcrumbs, details](const RowItem& entry,
        const CRect& rectangle)
    {
        if (entry.breadcrumb != breadcrumbs) return;
        if (breadcrumbs) RenderBreadcrumb(pdc, entry.item, rectangle);
        else RenderItem(pdc, entry.item, rectangle, details);
    });
}

void CFlameGraph::RenderItem(CDC* pdc, const CItem* item, const CRect& rc, const bool details) const
{
    if (rc.IsEmpty()) return;

    const COLORREF drawColor = m_folderColors.GetItemColor(item);
    pdc->FillSolidRect(rc, drawColor);

    if (details) RenderLabel(pdc, item, rc, drawColor);

    // Each item owns its right and bottom separators. Solid strips avoid a GDI
    // pen allocation per tile and remain crisp at every scaled row height.
    if (rc.Width() <= SEPARATOR_THICKNESS || rc.Height() <= SEPARATOR_THICKNESS) return;
    const auto separatorColor = DarkMode::SystemColor(COLOR_WINDOW);
    if (details) pdc->FillSolidRect(CRect(rc.right - SEPARATOR_THICKNESS, rc.top,
        rc.right, rc.bottom), separatorColor);
    pdc->FillSolidRect(CRect(rc.left, rc.bottom - SEPARATOR_THICKNESS, rc.right, rc.bottom), separatorColor);
}

void CFlameGraph::RenderBreadcrumb(CDC* pdc, const CItem* item, const CRect& rc) const
{
    if (rc.IsEmpty()) return;

    const auto separatorColor = DarkMode::SystemColor(COLOR_WINDOW);
    CRect fillRc = rc;
    fillRc.right -= SEPARATOR_THICKNESS;
    fillRc.bottom -= SEPARATOR_THICKNESS;
    if (!fillRc.IsEmpty())
    {
        const auto color = m_folderColors.GetItemColor(item);
        pdc->FillSolidRect(fillRc, color);
        RenderLabel(pdc, item, fillRc, color);
    }

    pdc->FillSolidRect(CRect(fillRc.right, rc.top, rc.right, rc.bottom), separatorColor);
    pdc->FillSolidRect(CRect(rc.left, fillRc.bottom, rc.right, rc.bottom), separatorColor);
}

void CFlameGraph::RenderLabel(CDC* pdc, const CItem* item,
    const CRect& rc, const COLORREF background) const
{
    if (rc.Width() < m_minLabelWidth || rc.Height() < m_minLabelHeight) return;

    const auto name = item->GetNameView(true);
    if (name.empty()) return;

    const ScopedTextColor textColor(pdc->Handle(),
        CColorSpace::GetTextColor(background, DarkMode::SystemColor(COLOR_WINDOWTEXT)));
    CRect textRc = rc;
    textRc.Deflate(m_textInsetX, m_textInsetY);
    pdc->DrawText(name, &textRc,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

CItem* CFlameGraph::FindItemByPoint(CItem* item, const CPoint point) const
{
    if (item == nullptr || item != m_layoutRoot || !m_renderArea.Contains(point)
        || m_rows.empty()) return nullptr;

    const auto rowIndex = static_cast<std::size_t>(
        (point.y - m_renderArea.top) / m_rowHeight);
    if (rowIndex >= m_rows.size()) return nullptr;

    const auto& row = m_rows[rowIndex];
    const auto found = std::ranges::upper_bound(row, point.x, std::ranges::less{}, &RowItem::RightEdge);
    return found != row.end() && found->rectangle.Contains(point)
        ? const_cast<CItem*>(found->item)
        : nullptr;
}
