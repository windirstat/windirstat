// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"

// -----------------------------------------------------------------------------
// CLayoutPopup - 3x4 grid of layout cards anchored to a toolbar button
// -----------------------------------------------------------------------------
class CLayoutPopup final : public MessageTarget<CLayoutPopup, CWnd>
{
public:
    struct Pane
    {
        LAYOUT_VIEW_TYPE viewType;
        float x, y, w, h;
    };

    struct LayoutDef
    {
        CSplitterWnd::Orientation orientation;
        CSplitterWnd::Orientation subOrientation;
        int subPane;
        std::array<LAYOUT_VIEW_TYPE, 3> views; // Standalone pane, then the two nested panes.
        double ratio, subRatio;
        float previewRatio, previewSubRatio;

        std::array<Pane, 3> PreviewPanes() const;
    };

    static const std::array<LayoutDef, LayoutCount> LAYOUTS;

    static const LayoutDef& CurrentLayout() { return LAYOUTS[COptions::WindowLayout]; }
    bool Create(CWnd* parent);
    void ShowAtButton(const CRect& buttonScreenRect);
    void DismissPopup(bool cancel = false, bool resetPositions = false);

protected:
    int m_selectedLayout = 0;  // currently active layout index
    int m_hoveredLayout  = -1; // -1 = none

    static constexpr int CARD_W_BASE = 192;
    static constexpr int CARD_H_BASE = CARD_W_BASE * 9 / 16;
    static constexpr int GAP_BASE    =  12;
    static constexpr int MARGIN_BASE =  14;
    static constexpr int COLS        =   3;
    static constexpr int ROWS        =   4;

    CRect CardRect(int idx) const;
    int   CardAtPoint(CPoint pt) const;
    void PaintCard(CDC& dc, int idx) const;
    void DrawListPane(CDC& dc, CRect r, LAYOUT_VIEW_TYPE viewType) const;
    void DrawVisualizationPane(CDC& dc, CRect r) const;

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnPaint();
    bool OnEraseBkgnd(CDC* pDC) const;
    void OnMouseMove(UINT nFlags, CPoint point);
    void OnLButtonDown(UINT nFlags, CPoint point);
    void OnLButtonUp(UINT nFlags, CPoint point);
    void OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags);
    void OnKillFocus(WindowRef pNewWnd);
    void OnActivateApp(bool bActive, DWORD dwThreadID);
    void OnCaptureChanged(WindowRef pWnd);
    LRESULT OnMouseLeave(WPARAM, LPARAM);
};

inline std::span<const RouteEntry> CLayoutPopup::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnPaint>(WM_PAINT),
        Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
        Route::Window<&OnMouseMove>(WM_MOUSEMOVE),
        Route::Window<&OnLButtonDown>(WM_LBUTTONDOWN),
        Route::Window<&OnLButtonUp>(WM_LBUTTONUP),
        Route::Window<&OnKeyDown>(WM_KEYDOWN),
        Route::Window<&OnKillFocus>(WM_KILLFOCUS),
        Route::Window<&OnActivateApp>(WM_ACTIVATEAPP),
        Route::Window<&OnCaptureChanged>(WM_CAPTURECHANGED),
        Route::Window<&OnMouseLeave>(WM_MOUSELEAVE),
    };
    return entries;
}
