// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include "Layout.h"
#include "RecoveryShared.h"
#include "PacMan.h"

class RecoveryDlg final : public MessageTarget<RecoveryDlg, CLayoutDialog>
{
public:
    explicit RecoveryDlg(CWnd* parent) : MessageTarget(IDD_RECOVERY, nullptr, parent) {}
    ~RecoveryDlg() override;
    static std::span<const RouteEntry> Routes();

protected:
    // The list and the filter and destination fields can give up space before text needs to shrink.
    void InitializeLayout() override { InitializeDialogFontAndSize(m_hWnd, { 460, 180 }); }
    bool OnInitDialog() override;
    void OnCancel() override;
    void OnOK() override {}

private:
    class ProgressAnimation final : public CStatic
    {
    public:
        CPacman pacman;
        bool paused = false;
        void DrawItem(LPDRAWITEMSTRUCT item) override;
    };

    void OnSourceChanged();
    void OnScan();
    void OnPause();
    void OnStop();
    void OnRecover();
    void OnBrowse();
    void OnFilter();
    void OnSelectionChanged(NMHDR* header, LRESULT* result);
    void OnListKeyDown(NMHDR* header, LRESULT* result);
    void UpdateActions();
    void OnTimer(UINT_PTR timer);
    void OnDisplayInfo(NMHDR* header, LRESULT* result);
    void OnColumnClick(NMHDR* header, LRESULT* result);
    HBRUSH OnCtlColor(CDC* dc, WindowRef window, UINT type);
    void SetBusy(bool busy);
    void StartWorker(std::function<void()> work);
    void UpdateList(size_t first = 0, bool append = false);
    std::wstring CellText(size_t index, int column) const;
    static std::wstring ErrorText(const RecoveryShared::Failure& failure);

    CDarkHeaderListCtrl m_list;
    ProgressAnimation m_animation;
    CToolTipCtrl m_tooltips;
    std::array<std::wstring, 4> m_tooltipText;
    std::vector<SmartPointer<HICON, decltype(&DestroyIcon)>> m_icons;
    std::vector<std::wstring> m_roots;
    std::vector<std::wstring> m_confirmedVolumes;
    std::wstring m_root;
    std::unique_ptr<RecoveryShared> m_volume;
    RecoveryShared::ScanResult m_scan;
    RecoveryShared::ScanResult m_completedScan;
    std::vector<std::wstring> m_outcomes;
    std::mutex m_resultMutex;
    std::vector<RecoveryShared::Record> m_pendingRecords;
    std::vector<std::pair<size_t, std::wstring>> m_pendingOutcomes;
    std::vector<size_t> m_visible;
    RecoveryShared::Progress m_progress;
    std::wstring m_error;
    std::wstring m_cell;
    bool m_busy = false;
    bool m_timerActive = false;
    bool m_recovering = false;
    bool m_rebuilding = false;
    bool m_filterPending = false;
    bool m_filterValid = true;
    bool m_closing = false;
    int m_sortColumn = 0;
    bool m_descending = false;
    std::atomic<bool> m_done = false;
    std::jthread m_worker;
};

inline std::span<const RouteEntry> RecoveryDlg::Routes()
{
    static constexpr std::array entries
    {
        Route::Control<&OnSourceChanged>(CBN_SELCHANGE, IDC_RECOVERY_SOURCE),
        Route::Control<&OnScan>(BN_CLICKED, IDC_RECOVERY_PLAY),
        Route::Control<&OnPause>(BN_CLICKED, IDC_RECOVERY_PAUSE),
        Route::Control<&OnStop>(BN_CLICKED, IDC_RECOVERY_STOP),
        Route::Control<&OnRecover>(BN_CLICKED, IDC_RECOVERY_RECOVER),
        Route::Control<&OnBrowse>(BN_CLICKED, IDC_RECOVERY_BROWSE),
        Route::Control<&OnFilter>(EN_CHANGE, IDC_RECOVERY_FILTER),
        Route::Control<&OnFilter>(BN_CLICKED, IDC_RECOVERY_REGEX),
        Route::Control<&UpdateActions>(EN_CHANGE, IDC_RECOVERY_DEST),
        Route::Control<&OnCancel>(BN_CLICKED, IDCANCEL),
        Route::Notify<&OnDisplayInfo>(LVN_GETDISPINFO, IDC_RECOVERY_LIST),
        Route::Notify<&OnColumnClick>(LVN_COLUMNCLICK, IDC_RECOVERY_LIST),
        Route::Notify<&OnSelectionChanged>(LVN_ITEMCHANGED, IDC_RECOVERY_LIST),
        Route::Notify<&OnSelectionChanged>(LVN_ODSTATECHANGED, IDC_RECOVERY_LIST),
        Route::Notify<&OnListKeyDown>(LVN_KEYDOWN, IDC_RECOVERY_LIST),
        Route::Window<&OnTimer>(WM_TIMER),
        Route::Window<&OnCtlColor>(WM_CTLCOLOR),
    };
    return entries;
}
