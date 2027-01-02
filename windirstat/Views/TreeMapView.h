// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include "GraphView.h"
#include "TreeMap.h"

class CWinDirStatModel;
class CItem;

// -----------------------------------------------------------------------------
// CTreeMapView - Treemap visualization view pane
// -----------------------------------------------------------------------------
class CTreeMapView final : public CGraphView
{
public:
    CTreeMapView() = default;

    ~CTreeMapView() override = default;

    void DrawEmptyPlaceholder(CDC* pDC, const CRect& rect) override;
    bool CreateRenderBitmap(CDC* pDC, CSize size) override;
    void RenderVisualization(CDC* pDC, CRect rect, CDC* previewDc) override;

    void DrawZoomFrame(CDC* pdc, CRect& rc) const;
    void DrawHighlightExtension(CDC* pdc) override;
    void DrawSelection(CDC* pdc) override;
    void DrawHover(CDC* pdc) override;
    void InvalidateHover(const CItem* previous) override;

    void HighlightSelectedItem(const Highlight& highlight, const CItem* item, bool single) const;
    CItem* FindItemAtPoint(CPoint point) override;
    bool HasValidLayout() const override;
    void ClearVisualizationLayout() override;
    void OnRenderCacheTrimmed() override;
    void DrillDown(CItem* item) override;
    CRect GetTransitionRect(const CItem* item) const override;

    static constexpr int ZoomFrameWidth = 4;
    CPoint m_layoutOrigin{ 0, 0 };

    CTreeMap m_treeMap;               // Treemap generator

};
