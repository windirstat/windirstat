// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "ProgressDlg.h"

CProgressDlg::CProgressDlg(const ULONGLONG total, const Flags flags, CWnd* pParent,
    std::function<void(CProgressDlg*)> task)
    : MessageTarget(IDD, pParent)
    , m_message(Localization::Lookup(IDS_PROGRESS))
    , m_task(std::move(task))
    , m_total(total)
    , m_flags(flags)
{
}

bool CProgressDlg::OnInitDialog()
{
    CDialog::OnInitDialog();

    Localization::UpdateDialogs(*this);
    DarkMode::AdjustControls(Handle());

    m_messageCtrl.SubclassDlgItem(IDC_PROGRESS_MESSAGE, this);
    m_progressCtrl.SubclassDlgItem(IDC_PROGRESS_BAR, this);
    m_cancelButton.SubclassDlgItem(IDCANCEL, this);

    // Render the initial reading before the worker starts.
    SetText(wds::strWinDirStat);
    UpdateDisplay();

    // Configure cancel button
    if (HasFlag(Flags::NoCancel)) m_cancelButton.ShowWindow(SW_HIDE);

    // Start timer for progress updates or marquee repaints.
    SetTimer(TIMER_ID, TIMER_INTERVAL);

    // A modeless dialog sits in the owner's corner, clear of the items the user can still select
    RECT owner{}, own{};
    if (!m_closed || !::GetWindowRect(GetDialogOwner(m_parent), &owner) || !::GetWindowRect(m_hWnd, &own))
        CenterWindow();
    else
    {
        const int margin = GetSystemMetrics(SM_CYCAPTION);
        ::SetWindowPos(m_hWnd, nullptr, owner.right - (own.right - own.left) - margin,
            owner.bottom - (own.bottom - own.top) - margin, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    // Start worker thread
    StartWorkerThread();

    // A modeless dialog leaves the focus with its owner, where the user can keep working
    return !m_closed;
}

void CProgressDlg::StartWorkerThread()
{
    m_workerThread = std::jthread([this]
    {
        // Execute the task, passing the dialog pointer
        m_task(this);

        // Show the last reading before closing the dialog.
        if (!m_cancelRequested)
        {
            PostMessage(WM_TIMER, TIMER_ID);
            PostMessage(WM_COMMAND, IDOK);
        }
    });
}

void CProgressDlg::Queue(const ULONGLONG estimate)
{
    const std::scoped_lock lock(m_progressMutex);
    m_queued += estimate;
}

void CProgressDlg::NextBatch(const ULONGLONG estimate)
{
    // Carry completed work forward when the next selection starts.
    const std::scoped_lock lock(m_progressMutex);
    m_done += std::max(m_current.load(), m_total);
    m_queued -= std::min(estimate, m_queued);
    m_current = 0;
    m_total = estimate;
}

void CProgressDlg::UpdateDisplay()
{
    ULONGLONG current, total;
    {
        // Count earlier and queued batches around the current one, whose estimate can run short
        const std::scoped_lock lock(m_progressMutex);
        total = m_total == 0 ? 0 : m_done + m_total + m_queued;
        current = m_done + std::min(m_current.load(), m_total);
    }

    // Work without a total shows the generic message over a marquee
    std::wstring progressText;
    if (total == 0)
    {
        if (m_progressCtrl.ModifyStyle(0, PBS_MARQUEE)) m_progressCtrl.SetMarquee(true, 30);
        m_progressCtrl.Invalidate(false);
        progressText = m_message;
    }
    else
    {
        // Switch to a determinate bar as soon as the total is known.
        if (m_progressCtrl.GetStyle() & PBS_MARQUEE)
        {
            m_progressCtrl.SetMarquee(false, 0);
            m_progressCtrl.ModifyStyle(PBS_MARQUEE, 0);
            m_progressCtrl.Invalidate(false);
        }
        const double percent = (static_cast<double>(current) * 100) / total;
        m_progressCtrl.SetPos(static_cast<int>(std::clamp(percent, 0.0, 100.0)));
        progressText = HasFlag(Flags::PercentageOnly) ?
            std::format(L"{}: {}%", m_message, FormatDouble(percent)) :
            std::format(L"{}: {}% ({} / {})", m_message, FormatDouble(percent), FormatCount(current),
                FormatCount(total));
    }

    if (m_messageCtrl.GetText() == progressText) return;
    m_messageCtrl.SetRedraw(false);
    m_messageCtrl.SetText(progressText);
    m_messageCtrl.SetRedraw(true);
    m_messageCtrl.RedrawWindow(RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
}

void CProgressDlg::OnTimer(const UINT_PTR nIDEvent)
{
    if (nIDEvent == TIMER_ID) UpdateDisplay();
    CallDefaultHandler();
}

void CProgressDlg::OnCancel()
{
    // Request cancellation
    CWaitCursor wc;
    m_cancelRequested = true;

    // Disable cancel button to prevent multiple clicks
    m_cancelButton.EnableWindow(false);

    // Wait for worker thread to complete
    if (m_workerThread.joinable())
    {
        CWinApp::WaitForHandleWithUiUpdates(m_workerThread.native_handle());
        m_workerThread.join();
        m_workerThread = {};
    }

    if (!m_closed) return CDialog::OnCancel();
    CloseModeless();
}

void CProgressDlg::OnOK()
{
    // A modeless dialog can take on work that arrived after its task ended
    if (!m_closed) return CDialog::OnOK();
    if (m_again && !m_cancelRequested && m_again()) return StartWorkerThread();
    CloseModeless();
}

void CProgressDlg::CloseModeless()
{
    // A completion that arrives while cancelling has already closed the dialog
    if (m_hWnd == nullptr) return;
    DestroyWindow();
    m_closed();
}

bool CProgressDlg::ShowModeless(std::function<bool()> again, std::function<void()> closed)
{
    m_again = std::move(again);
    m_closed = std::move(closed);
    return CreateDialogParamW(GetAppInstance(), MAKEINTRESOURCEW(m_nIDTemplate), GetDialogOwner(m_parent),
        FrameworkDialogProc, reinterpret_cast<LPARAM>(static_cast<CWnd*>(this))) != nullptr;
}

INT_PTR CProgressDlg::ShowModal()
{
    const INT_PTR result = CDialog::ShowModal();

    // Clean up worker thread if still running
    if (m_workerThread.joinable())
    {
        m_workerThread.join();
        m_workerThread = {};
    }

    return result;
}

void CWdsProgressCtrl::OnPaint()
{
    CPaintDC dc(this);
    const CRect rect = GetClientRect();

    // Draw track background and border
    {
        const COLORREF trackPenColor = DarkMode::IsDarkModeActive()
            ? DarkMode::SystemColor(COLOR_WINDOWFRAME) : GetSysColor(COLOR_3DSHADOW);
        const COLORREF trackBrushColor = DarkMode::IsDarkModeActive()
            ? DarkMode::SystemColor(COLOR_WINDOWFRAME) : GetSysColor(COLOR_WINDOW);
        const CPen trackPen(PS_SOLID, 1, trackPenColor);
        const CBrush trackBrush(trackBrushColor);
        const GdiObjectSelection soPen(&dc, &trackPen);
        const GdiObjectSelection soBrush(&dc, &trackBrush);
        dc.RoundRect(rect, CPoint(4, 4));
    }

    // Draw progress fill (square)
    const COLORREF progColor = DarkMode::SystemColor(COLOR_HIGHLIGHT);
    CRect progRect = rect;
    progRect.Deflate(1, 1);

    CRgn clipRgn(rect.left + 2, rect.top + 2, rect.right - 1, rect.bottom - 1, 2, 2);
    dc.SelectClipRgn(&clipRgn);

    if (GetStyle() & PBS_MARQUEE)
    {
        const ULONGLONG tick = GetTickCount64();
        const float cycle = static_cast<float>(tick % 1500) / 1500.0f;
        const int blockWidth = std::max(10, progRect.Width() / 5);
        const int xOffset = static_cast<int>(cycle * (progRect.Width() + blockWidth)) - blockWidth;

        const int origLeft = progRect.left;
        const int origRight = progRect.right;

        progRect.left = std::clamp(origLeft + xOffset, origLeft, origRight);
        progRect.right = std::clamp(origLeft + xOffset + blockWidth, origLeft, origRight);

        if (progRect.left < progRect.right)
        {
            dc.FillSolidRect(progRect, progColor);
        }
    }
    else
    {
        const auto [lower, upper] = GetRange();
        if (const float percent = upper > lower
                ? std::clamp(static_cast<float>(GetPos() - lower) / (upper - lower), 0.0f, 1.0f)
                : 0.0f;
            percent > 0.0f)
        {
            progRect.right = std::max(progRect.left, progRect.left + static_cast<int>(progRect.Width() * percent));
            dc.FillSolidRect(progRect, progColor);
        }
    }

    dc.SelectClipRgn(nullptr);
}
