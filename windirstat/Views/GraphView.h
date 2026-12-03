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
    bool PreCreateWindow(CREATESTRUCT& cs) final;
    void OnUpdate(CWnd* sender, MODEL_CHANGE change, CItem* item) override;
    void OnDraw(CDC* pDC) final;

    virtual const wchar_t* GetWindowClassName() const = 0;
    virtual void DrawEmptyPlaceholder(CDC* pDC, const CRect& rect) = 0;
    virtual bool CreateRenderBitmap(CDC* pDC, CSize size);
    virtual bool PrepareDrawing(CDC* pDC, CRect& rect);
    // Renders the view into pDC; when targetDc is non-null, also writes a label-free full-rect snapshot into targetDc (including on empty-root early exits).
    virtual void RenderVisualization(CDC* pDC, CRect rect, CDC* targetDc = nullptr) = 0;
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
    virtual bool CanReuseVisualizationLayout(MODEL_CHANGE /*change*/) const
    {
        return false;
    }
    virtual std::optional<CRect> GetTransitionRect(const CItem* /*item*/) const { return std::nullopt; }
    virtual CRect GetTransitionBounds(const CRect& viewport) const { return viewport; }
    virtual void OnVisualizationChanged(MODEL_CHANGE change);
    virtual void DrillDown(CItem* item);
    void ResetZoom(CPoint point);

    bool IsReadyToDraw() const;
    bool IsDrawn() const { return m_bitmap.m_hObject != nullptr; }
    void DrawHighlights(CDC* pDC);
    void Inactivate(bool clearLayout = true);
    void EmptyView();
    void CancelZoomTransition(bool clearZoomItem = false) noexcept;
    void OnAppearanceChanged() override { CancelZoomTransition(); DiscardRenderCache(false); m_dimmed.Reset(); Invalidate(); }

    CItem* ResolveItemAtPoint(CPoint point, bool isScreenCoords = false);
    void ClearHover();
    static bool IsExtensionHighlighted(const CItem* item);
    static const CItem* GetDisplayItem(const CItem* item);
    static void RenderHighlightRectangle(CDC* pDC, CRect rect, bool hover = false);

private:
    void PaintEmptyView(CDC* pDC);
    bool DrawDimmedView(CDC* pDC);
    void DiscardRenderCache(bool clearLayout = true);
    void ResetInputState();
    void ResolvePendingZoomTransition(const CRect& rect, CBitmap target);
    bool StartZoomTransition();
    static const CItem* GetSingleSelectedDisplayItem();

protected:
    struct PendingTransition
    {
        enum class Kind : std::uint8_t { None, ZoomIn, ZoomOut };
        Kind kind = Kind::None;
        const CItem* item = nullptr; // ZoomIn: optional settle descendant; ZoomOut: old zoom root
        bool buildTarget = false;
    };

    static constexpr UINT_PTR ZoomTransitionTimerId = 1;
    std::wstring m_paneTextOverride;
    ULONGLONG m_paneSizeOverride = 0;
    bool m_drawingSuspended = false;
    bool m_trackingMouse = false;
    int m_navigationWheelDeltaRemainder = 0;
    int m_zoomWheelDeltaRemainder = 0;
    const CItem* m_hoverItem = nullptr;
    const CItem* m_lastZoomItem = nullptr;
    PendingTransition m_pendingTransition;
    CSize m_size{ 0, 0 };
    CBitmap m_bitmap;
    CSize m_dimmedSize{ 0, 0 };
    CBitmap m_dimmed;
    CViewTransition m_zoomTransition;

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
