// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "Layout.h"

/////////////////////////////////////////////////////////////////////////////
// CLayoutDialog

void CLayoutDialog::OnSize(UINT /*nType*/, int /*cx*/, int /*cy*/)
{
    // Derived dialogs also call this directly to re-run the layout, so it does not forward the current message.
    m_layout.OnSize();
}

void CLayoutDialog::OnGetMinMaxInfo(MINMAXINFO* lpMMI)
{
    m_layout.OnGetMinMaxInfo(lpMMI);
    CallDefaultHandler();
}

void CLayoutDialog::OnDestroy()
{
    m_layout.OnDestroy();
    CallDefaultHandler();
}

/////////////////////////////////////////////////////////////////////////////
// CLayout

CLayout::CLayout(CWnd* dialog, RECT* placement)
    : m_placement(placement), m_dialog(dialog)
{
    assert(dialog != nullptr);
}

void CLayout::AddControl(const UINT id, const double movex, const double movey, const double stretchx, const double stretchy)
{
    m_control.emplace_back(GetDlgItem(m_dialog->Handle(), id), movex, movey, stretchx, stretchy);
}

void CLayout::OnInitDialog(const bool centerWindow)
{
    m_dialog->SetIcon(LoadIconW(GetAppInstance(), MAKEINTRESOURCEW(IDR_MAINFRAME)), false);

    // Controls keep their positions for the full scaled size, including any part the work area clipped.
    const auto deficit = static_cast<DWORD>(reinterpret_cast<INT_PTR>(
        GetPropW(m_dialog->Handle(), DialogSizeDeficitProperty)));
    m_originalDialogSize = m_dialog->GetWindowRect().Size();
    m_originalDialogSize.cx += LOWORD(deficit);
    m_originalDialogSize.cy += HIWORD(deficit);

    for (auto& info : m_control)
    {
        info.originalRectangle = m_dialog->GetChildWindowRect(info.control);
    }

    // Anchor the grip to the full dialog size even when the work area clips the window.
    CRect grip = m_dialog->GetClientRect();
    grip.left = grip.right - m_sizeGripper.m_width;
    grip.top = grip.bottom - m_sizeGripper.m_width;
    m_sizeGripper.Create(m_dialog, grip);
    grip.Offset(LOWORD(deficit), HIWORD(deficit));
    m_control.emplace_back(m_sizeGripper.Handle(), 1, 1, 0, 0, grip);

    // Fit the full size to the work area, regaining clipped space the dialog's own adjustments freed.
    const CRect work = GetWorkArea(m_dialog->Handle());
    m_dialog->SetWindowPos(nullptr, 0, 0, std::min<int>(m_originalDialogSize.cx, work.Width()),
        std::min<int>(m_originalDialogSize.cy, work.Height()), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    m_minimumDialogSize = m_dialog->GetWindowRect().Size();
    if (m_minimumDialogSize != m_originalDialogSize) OnSize();

    // A size saved on a larger desktop must not undo the fit above.
    if (m_placement)
    {
        CRect saved(*m_placement);
        saved.right = saved.left + std::min(work.Width(), std::max<int>(saved.Width(), m_minimumDialogSize.cx));
        saved.bottom = saved.top + std::min(work.Height(), std::max<int>(saved.Height(), m_minimumDialogSize.cy));
        m_dialog->MoveWindow(saved);
    }
    if (centerWindow)
    {
        m_dialog->CenterWindow();
    }
}

void CLayout::OnDestroy() const
{
    if (m_placement) *m_placement = m_dialog->GetWindowRect();
}

void CLayout::OnSize()
{
    const CSize diff = m_dialog->GetWindowRect().Size() - m_originalDialogSize;

    HDWP positions = BeginDeferWindowPos(static_cast<int>(m_control.size()));

    for (const auto& [control, movex, movey, stretchx, stretchy, originalRectangle] : m_control)
    {
        if (!positions) break;
        CRect rc = originalRectangle;

        rc.Offset(static_cast<int>(diff.cx * movex), static_cast<int>(diff.cy * movey));
        rc.right = std::max(rc.left, rc.right + static_cast<int>(diff.cx * stretchx));
        rc.bottom = std::max(rc.top, rc.bottom + static_cast<int>(diff.cy * stretchy));

        positions = DeferWindowPos(positions, control, nullptr, rc.left, rc.top, rc.Width(), rc.Height(),
            SWP_NOOWNERZORDER | SWP_NOZORDER);
    }

    m_dialog->Invalidate();
    if (positions) EndDeferWindowPos(positions);
}

void CLayout::OnGetMinMaxInfo(MINMAXINFO* mmi) const
{
    // A dialog still arranging itself is not limited by the screen until OnInitDialog fits it to the work area.
    if (m_minimumDialogSize.cx == 0) mmi->ptMaxTrackSize = { SHRT_MAX, SHRT_MAX };
    else mmi->ptMinTrackSize = { m_minimumDialogSize.cx, m_minimumDialogSize.cy };
}

/////////////////////////////////////////////////////////////////////////////

void CLayout::CSizeGripper::Create(CWnd* parent, const CRect rc)
{
    CWnd::Create(RegisterWindowClass(0),
        wds::strEmpty, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, rc, parent, IDC_SIZEGRIPPER);
}

void CLayout::CSizeGripper::OnPaint()
{
    // Paint the parent background beneath the three diagonal ridges.
    CPaintDC dc(this);
    DrawThemeParentBackgroundEx(Handle(), dc.Handle(),
        DTPB_USEERASEBKGND | DTPB_USECTLCOLORSTATIC, nullptr);

    const CPen light(PS_SOLID, 1, DarkMode::SystemColor(COLOR_3DHIGHLIGHT));
    const CPen dark(PS_SOLID, 1, DarkMode::SystemColor(COLOR_3DSHADOW));
    for (const int offset : { 1, 5, 9 })
    {
        // Draw the highlight followed by two shadow strokes.
        const GdiObjectSelection highlight(&dc, &light);
        dc.MoveTo(offset, m_width);
        dc.LineTo(m_width, offset);

        const GdiObjectSelection shadow(&dc, &dark);
        for (const int i : { 1, 2 })
        {
            dc.MoveTo(offset + i, m_width + i);
            dc.LineTo(m_width + i, offset + i);
        }
    }
}

LRESULT CLayout::CSizeGripper::OnNcHitTest(CPoint point) const
{
    point = ToClient(point);
    return point.x + point.y >= m_width ? HTBOTTOMRIGHT : HTNOWHERE;
}
