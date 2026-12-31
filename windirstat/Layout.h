// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"

// Recompute every placement if Windows discards a batch, including controls already submitted.
template<typename Controls, typename Placement>
void PositionDialogControls(const Controls& controls, const UINT flags, Placement placement)
{
    if (controls.empty()) return;
    HDWP batch = BeginDeferWindowPos(static_cast<int>(controls.size()));
    for (const auto& item : controls)
    {
        if (!batch) break;
        const auto [control, rect] = placement(item);
        batch = DeferWindowPos(batch, control, nullptr, rect.left, rect.top, rect.Width(), rect.Height(), flags);
    }
    if (batch && EndDeferWindowPos(batch)) return;

    for (const auto& item : controls)
    {
        const auto [control, rect] = placement(item);
        SetWindowPos(control, nullptr, rect.left, rect.top, rect.Width(), rect.Height(), flags);
    }
}

// -----------------------------------------------------------------------------
// CLayout - Fractional control move/stretch layout manager
// -----------------------------------------------------------------------------
class CLayout final
{
    struct SControlInfo
    {
        HWND control;
        double movex, movey, stretchx, stretchy;
        CRect originalRectangle;
    };

    class CSizeGripper final : public MessageTarget<CSizeGripper, CWnd>
    {
    public:
        const int m_width = ScaleForDpi(14);

        CSizeGripper() = default;
        void Create(CWnd* parent, CRect rc);

    public:
        static std::span<const RouteEntry> Routes();

    protected:
        void OnPaint();
        LRESULT OnNcHitTest(CPoint point) const;
    };

public:
    CLayout(CWnd* dialog, RECT* placement);
    void AddControl(UINT id, double movex, double movey, double stretchx, double stretchy);

    void OnInitDialog(bool centerWindow);
    void OnSize();
    void OnGetMinMaxInfo(MINMAXINFO* mmi) const;
    void OnDestroy() const;

protected:
    RECT* m_placement;
    CWnd* m_dialog;
    CSize m_originalDialogSize;
    CSize m_minimumDialogSize;
    std::vector<SControlInfo> m_control;
    CSizeGripper m_sizeGripper;
};

// -----------------------------------------------------------------------------
// CLayoutDialog - Dialog base with automatic CLayout resizing
// -----------------------------------------------------------------------------
class CLayoutDialog : public MessageTarget<CLayoutDialog, CDialog>
{
protected:
    CLayout m_layout;

    // Constructor that takes dialog ID and window placement
    CLayoutDialog(const UINT nIDTemplate, RECT* placement, WindowRef pParent = nullptr)
        : MessageTarget(nIDTemplate, pParent)
        , m_layout(this, placement)
    {
    }

    // Message handlers
public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnSize(UINT nType, int cx, int cy);
    void OnGetMinMaxInfo(MINMAXINFO* lpMMI);
    void OnDestroy();
    void SavePersistentAttributes() const override { m_layout.OnDestroy(); }
};

inline std::span<const RouteEntry> CLayoutDialog::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnSize>(WM_SIZE),
        Route::Window<&OnGetMinMaxInfo>(WM_GETMINMAXINFO),
        Route::Window<&OnDestroy>(WM_DESTROY),
    };
    return entries;
}

inline std::span<const RouteEntry> CLayout::CSizeGripper::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnPaint>(WM_PAINT),
        Route::Window<&OnNcHitTest>(WM_NCHITTEST),
    };
    return entries;
}
