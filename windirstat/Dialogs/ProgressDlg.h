// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
class CWdsProgressCtrl final : public MessageTarget<CWdsProgressCtrl, CProgressCtrl>
{
public:
    CWdsProgressCtrl() = default;
    void AdvanceMarquee();
    void SetPercentage(int percent);
    static std::span<const RouteEntry> Routes();

private:
    float m_marqueePhase = 0;
    void OnPaint();
    bool OnEraseBkgnd(CDC*) { return true; }
};

// -----------------------------------------------------------------------------
// CProgressDlg - Modal or modeless progress dialog for background tasks
// -----------------------------------------------------------------------------
class CProgressDlg final : public MessageTarget<CProgressDlg, CDialog>
{
public:
    enum class Flags : std::uint8_t { None = 0, NoCancel = 1, PercentageOnly = 2 };
    friend constexpr Flags operator|(const Flags lhs, const Flags rhs) noexcept
    {
        return static_cast<Flags>(std::to_underlying(lhs) | std::to_underlying(rhs));
    }

    CProgressDlg(ULONGLONG total, Flags flags, CWnd* pParent, std::function<void(CProgressDlg*)> task);
    ~CProgressDlg() override = default;

    INT_PTR ShowModal() override;

    // The task can show the initially hidden dialog. On completion the UI thread calls again
    // to check for more work on success, then reports the result after destroying the window.
    bool ShowModeless(std::function<bool()> again, std::function<void(DWORD)> closed);

    // Methods for task lambda to interact with the dialog
    bool IsCancelled() const noexcept { return m_cancelRequested.load(); }
    void Increment() noexcept { ++m_current; }

    // Queuing increases the total immediately. Starting a new batch preserves completed work.
    void Queue(ULONGLONG estimate);
    void NextBatch(ULONGLONG estimate);
protected:
    enum : std::uint8_t { IDD = IDD_PROGRESS };

    bool OnInitDialog() override;
    void OnOK() override {}

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnTimer(UINT_PTR nIDEvent);
    void OnCancel() override;

private:
    bool HasFlag(const Flags flag) const noexcept
    {
        return (std::to_underlying(m_flags) & std::to_underlying(flag)) != 0;
    }

    void StartWorkerThread();
    void OnWorkerComplete();
    void UpdateDisplay();
    void CloseModeless();

    std::wstring m_message;
    std::function<void(CProgressDlg*)> m_task;

    CStatic m_messageCtrl;
    CWdsProgressCtrl m_progressCtrl;
    CButton m_cancelButton;

    std::atomic<bool> m_cancelRequested = false;
    std::mutex m_progressMutex;
    std::atomic<ULONGLONG> m_current = 0;
    ULONGLONG m_total = 0;
    ULONGLONG m_done = 0;
    ULONGLONG m_queued = 0;
    const Flags m_flags = Flags::None;
    std::function<bool()> m_again;
    std::function<void(DWORD)> m_closed;
    std::atomic<bool> m_workerComplete = false;
    DWORD m_error = ERROR_SUCCESS;

    // Destroy the worker before the state accessed by its task.
    std::jthread m_workerThread;
    static constexpr UINT WM_WORKER_COMPLETE = WM_APP + 1;
    static constexpr UINT_PTR TIMER_ID = 1;
    static constexpr UINT TIMER_INTERVAL_MS = 50;
};

inline std::span<const RouteEntry> CProgressDlg::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnTimer>(WM_TIMER),
        Route::Window<&OnWorkerComplete>(WM_WORKER_COMPLETE),
    };
    return entries;
}

inline std::span<const RouteEntry> CWdsProgressCtrl::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnPaint>(WM_PAINT),
        Route::Window<&OnEraseBkgnd>(WM_ERASEBKGND),
    };
    return entries;
}
