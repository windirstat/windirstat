// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "VisualizationPane.h"
#include "TreeMapView.h"
#include "FlameGraphView.h"
#include "SunburstView.h"

static_assert(std::to_underlying(GraphPane::TreeMap) == 0
    && std::to_underlying(GraphPane::FlameGraph) == 1
    && std::to_underlying(GraphPane::Sunburst) == 2);

CVisualizationPane::~CVisualizationPane()
{
    DestroyWindow();
}

int CVisualizationPane::OnCreate(const LPCREATESTRUCT lpCreateStruct)
{
    if (CWinDirStatPane::OnCreate(lpCreateStruct) == -1) return -1;

    // The native class names identify the graphs independently of their layout.
    const auto addView = [this](GraphPane pane, std::unique_ptr<CGraphView> view, const wchar_t* name, DWORD style = 0)
    {
        const auto index = std::to_underlying(pane);
        m_views[index] = std::move(view);
        return m_views[index]->CreateChild(style, CRect(), this, WDS_PANE_ID_BASE + index, name);
    };
    if (!addView(GraphPane::TreeMap, std::make_unique<CTreeMapView>(), L"WinDirStatTreeMapClass") ||
        !addView(GraphPane::FlameGraph, std::make_unique<CFlameGraphView>(),
            L"WinDirStatFlameGraphClass", WS_VSCROLL) ||
        !addView(GraphPane::Sunburst, std::make_unique<CSunburstView>(), L"WinDirStatSunburstClass")) return -1;

    m_activePane = DecodeGraphPane(COptions::GraphPaneStyle);
    ShowVisualization(COptions::ShowVisualization);
    return 0;
}

void CVisualizationPane::OnDraw(CDC* pDC)
{
    pDC->FillSolidRect(GetClientRect(), CGraphView::GetBackgroundColor());
}

void CVisualizationPane::SelectPane(const GraphPane pane)
{
    CGraphView* previous = GetActiveView();
    if (m_activePane != pane)
    {
        if (previous != nullptr)
        {
            previous->ShowWindow(SW_HIDE);
            previous->TrimRenderCache();
        }
        m_activePane = pane;
    }

    ShowVisualization(m_showVisualization);
}

void CVisualizationPane::ShowVisualization(const bool show)
{
    m_showVisualization = show;
    CGraphView* active = GetActiveView();
    if (active == nullptr) return;

    if (!show)
    {
        active->ShowWindow(SW_HIDE);
        active->TrimRenderCache();
        return;
    }

    active->MoveWindow(GetClientRect(), false);
    active->ShowWindow(SW_SHOW);
    active->Invalidate(false);
}

void CVisualizationPane::OnUpdate(CWnd* sender, const MODEL_CHANGE change, CItem* item)
{
    for (const auto& view : m_views)
    {
        if (view != nullptr && view.get() != sender)
            static_cast<CWinDirStatPane*>(view.get())->OnUpdate(sender, change, item);
    }
}

HoverInfo CVisualizationPane::GetHoverInfo() const
{
    if (!m_showVisualization) return {};
    const CGraphView* active = GetActiveView();
    return active == nullptr ? HoverInfo{} : active->GetHoverInfo();
}

void CVisualizationPane::SuspendRecalculationDrawing(const bool suspend)
{
    // Scans and interactive window resizing can overlap. Keep their paired
    // suspension requests independent so ending one does not resume the views
    // while the other still owns a suspension.
    if (suspend)
    {
        if (m_drawingSuspensionCount++ != 0) return;
    }
    else
    {
        if (m_drawingSuspensionCount == 0)
        {
            assert(false);
            return;
        }
        if (--m_drawingSuspensionCount != 0) return;
    }

    for (const auto& view : m_views)
    {
        if (view != nullptr) view->SuspendRecalculationDrawing(suspend);
    }
}

void CVisualizationPane::OnSetFocus(WindowRef /*pOldWnd*/)
{
    if (CGraphView* active = GetActiveView(); m_showVisualization && active != nullptr)
        active->SetFocus();
}

void CVisualizationPane::OnSize(UINT /*nType*/, const int cx, const int cy)
{
    if (CGraphView* active = GetActiveView(); active != nullptr && active->Handle())
        active->MoveWindow(0, 0, cx, cy);
}
