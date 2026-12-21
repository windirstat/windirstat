// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include "WinDirStatPane.h"

// Shared window, interaction, and bitmap-cache lifecycle for the disk-usage
// visualizations. Derived classes supply only their renderer-specific drawing
// and geometry operations.
class CGraphView : public MessageTarget<CGraphView, CWinDirStatPane>
{
public:
    CGraphView() = default;
    ~CGraphView() override = default;

    static COLORREF GetBackgroundColor()
    {
        return DarkMode::SystemColor(COLOR_WINDOW);
    }

    void SuspendRecalculationDrawing(bool suspend) final;
    void TrimRenderCache();
    HoverInfo GetHoverInfo() const final;

protected:
    void OnUpdate(CWnd* sender, MODEL_CHANGE change, CItem* item) override;
    void OnDraw(CDC* pDC) final;

    virtual void DrawEmptyPlaceholder(CDC* pDC, const CRect& rect) = 0;
    virtual bool CreateRenderBitmap(CDC* pDC, CSize size);
    virtual bool PrepareDrawing(CDC* pDC, CRect& rect);
    // Draws the graph, and again without text into previewDc, if any
    virtual void RenderVisualization(CDC* pDC, CRect rect, CDC* previewDc) = 0;
    virtual void DrawSelection(CDC* pDC) = 0;
    virtual void DrawHover(CDC* pDC) = 0;
    virtual void DrawHighlightExtension(CDC* pDC) = 0;
    virtual CItem* FindItemAtPoint(CPoint point) = 0;
    virtual bool HasValidLayout() const { return IsDrawn(); }

    virtual void ClearVisualizationLayout() {}
    virtual void OnViewEmptied() {}
    virtual void OnSuspending() {}
    virtual void OnBeforeSizeChanged() {}
    virtual void OnInputStateReset() {}
    virtual void OnRenderCacheTrimmed() {}
    virtual bool UpdateHoverDetails(const CItem* item, bool itemChanged);
    virtual void InvalidateHover(const CItem* /*previous*/) { Invalidate(false); }
    virtual bool CanReuseVisualizationLayout(MODEL_CHANGE /*change*/) const
    {
        return false;
    }
    // Area of an item in the current layout, empty when it is not drawn
    virtual CRect GetTransitionRect(const CItem* /*item*/) const { return {}; }
    // Whether children are drawn below their folder rather than inside it. If so, the preview starts at the folder.
    virtual bool StacksChildren() const { return false; }
    virtual void OnVisualizationChanged(MODEL_CHANGE change, const CItem* previousZoom);
    virtual void DrillDown(CItem* item);
    void ResetZoom(CPoint point);

    bool IsReadyToDraw() const;
    bool IsDrawn() const { return m_bitmap.m_hObject != nullptr; }
    void DrawHighlights(CDC* pDC);
    void Inactivate(bool clearLayout = true);
    void EmptyView();
    void CancelZoomTransition();
    CRect GetZoomRect(const CItem* item) const;
    void OnAppearanceChanged() override
    {
        CancelZoomTransition();
        DiscardRenderCache(false);
        m_dimmed.Reset();
        Invalidate();
    }

    CItem* ResolveItemAtPoint(CPoint point, bool isScreenCoords = false);
    void ClearHover();
    static bool IsExtensionHighlighted(const CItem* item);
    static const CItem* GetDisplayItem(const CItem* item);

    // Share DPI and contrast calculations across the rectangles in one overlay.
    class Highlight
    {
    public:
        explicit Highlight(CDC* target, bool hover = false);
        void Draw(CRect rect) const;

        CDC* const dc;

    private:
        int m_scale;
        bool m_hover;
        COLORREF m_color;
        COLORREF m_outer;
    };

private:
    void PaintEmptyView(CDC* pDC);
    bool DrawDimmedView(CDC* pDC);
    bool StartZoomTransition(const CItem* previousZoom);
    CRect GetZoomHighlight(const CRect& folder) const;
    void DrawZoomTransition(CDC* pDC, CDC* memoryDc, const CRect& rect);
    void DiscardRenderCache(bool clearLayout = true);
    void ResetInputState();

protected:
    std::wstring m_paneTextOverride;
    ULONGLONG m_paneSizeOverride = 0;
    bool m_drawingSuspended = false;
    bool m_trackingMouse = false;
    int m_navigationWheelDeltaRemainder = 0;
    int m_zoomWheelDeltaRemainder = 0;
    const CItem* m_hoverItem = nullptr;
    CSize m_size{ 0, 0 };
    CBitmap m_bitmap;
    CSize m_dimmedSize{ 0, 0 };
    CBitmap m_dimmed;

    // Graph shown before a zoom, the new graph without text, and the areas of the zoomed folder and the highlight
    // in both. The text appears after the folder has moved.
    static constexpr UINT_PTR ZoomTimerId = 1;
    static constexpr int ZoomTextLength = 100;
    CBitmap m_zoomBitmap;
    CBitmap m_zoomPreview;
    CSize m_zoomBitmapSize{ 0, 0 };
    const CItem* m_zoomFolder = nullptr;
    bool m_zoomingIn = false;
    CRect m_zoomBefore;
    CRect m_zoomAfter;
    CRect m_highlightBefore;
    CRect m_highlightAfter;
    std::chrono::steady_clock::time_point m_zoomStart;

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnSize(UINT nType, int cx, int cy);
    void OnLButtonDblClk(UINT nFlags, CPoint point);
    void OnLButtonDown(UINT nFlags, CPoint point);
    void OnMButtonDown(UINT nFlags, CPoint point);
    void OnSetFocus(WindowRef pOldWnd);
    void OnContextMenu(WindowRef pWnd, CPoint point);
    void OnMouseMove(UINT nFlags, CPoint point);
    void OnMouseLeave();
    bool OnMouseWheel(UINT nFlags, short zDelta, CPoint pt);
    void OnTimer(UINT_PTR nIDEvent);
    void OnFontSizeChanged(int, int) override { TrimRenderCache(); Invalidate(false); }
};

inline std::span<const RouteEntry> CGraphView::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnSize>(WM_SIZE),
        Route::Window<&OnLButtonDblClk>(WM_LBUTTONDBLCLK),
        Route::Window<&OnLButtonDown>(WM_LBUTTONDOWN),
        Route::Window<&OnMButtonDown>(WM_MBUTTONDOWN),
        Route::Window<&OnSetFocus>(WM_SETFOCUS),
        Route::Window<&OnContextMenu>(WM_CONTEXTMENU),
        Route::Window<&OnMouseMove>(WM_MOUSEMOVE),
        Route::Window<&OnMouseLeave>(WM_MOUSELEAVE),
        Route::Window<&OnMouseWheel>(WM_MOUSEWHEEL),
        Route::Window<&OnTimer>(WM_TIMER),
    };
    return entries;
}
