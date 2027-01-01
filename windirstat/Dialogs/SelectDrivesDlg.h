// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include "WdsListControl.h"
#include "Layout.h"

inline constexpr UINT WM_WDS_SELECT_DRIVES_OK = WM_APP + 0x110;
inline constexpr UINT WM_WDS_APPLY_BROWSE_FOLDER = WM_APP + 0x111;

// Radio button choices for the drive selection dialog.
enum RADIO : std::uint8_t
{
    RADIO_TARGET_DRIVES_ALL,
    RADIO_TARGET_DRIVES_SUBSET,
    RADIO_TARGET_FOLDER
};

class CDrivesList;
class CSelectDrivesDlg;

//
// CBrowseComboBox. Folder history dropdown with checkbox gutter and multi-select.
//
class CBrowseComboBox final : public CComboBox
{
public:
    void Initialize();
    void DrawItem(LPDRAWITEMSTRUCT item) override;
    bool HandleKeyDown(const MSG* pMsg);
    void OnDropdown();
    void OnDropdownEnd();
    void OnEditChange();
    void OnHistoryEntryRemoved();
    void FlushPendingText();

private:
    struct DropdownSession
    {
        std::wstring initialText;
        std::wstring activeText;
        bool preserveText = false;
        bool listFocus = true;
        std::optional<int> pressedRow;
    };

    int CheckGutterWidth() const { return ScaleForDpi(24); }
    int HitTestRow(HWND listBox, POINT point) const;
    int MatchCheckState(const std::wstring& itemText) const;
    std::wstring ActiveText() const;
    void ApplyText(const std::wstring& text);
    void ToggleRow(int row);
    void DeferApplyText(std::wstring text);
    bool MoveHighlight(WPARAM key);
    bool HandleListMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK ListSubclassProc(HWND window, UINT message,
        WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR refData);

    HWND m_listBox = nullptr;
    std::optional<DropdownSession> m_dropdown;
    std::optional<std::wstring> m_pendingText;
};

// -----------------------------------------------------------------------------
// CDriveItem - Row item in CDrivesList (GUI thread only)
// -----------------------------------------------------------------------------
class CDriveItem final : public CWdsListItem
{
public:
    CDriveItem(CDrivesList* list, std::wstring path, std::wstring name = {});

    void StartQuery();
    bool UpdateDriveInformation();
    bool IsQuerying() const { return m_query.valid(); }

    int Compare(const CWdsListItem* baseOther, int subitem) const override;

    std::wstring GetDrive() const;
    bool IsLocalVolume() const { return !m_mtp && !m_wsl && !m_isRemote && !m_subst; }
    bool IsSUBSTed() const { return m_subst; }
    bool DrawSubItem(int subitem, CDC* pdc, CRect rc, UINT state, int* width, int* focusLeft) override;
    std::wstring GetText(int subitem) const override;
    HICON GetIcon() override { return m_icon; }

private:
    CDrivesList* m_driveList; // Backpointer
    std::wstring m_path; // e.g. "C:\"
    bool m_mtp = false;
    bool m_wsl = false; // A WSL distribution, listed by its \\wsl.localhost share
    HICON m_icon = nullptr; // Cached icon
    bool m_isRemote; // Whether the drive type is DRIVE_REMOTE (network drive)

    bool m_success = false; // The last completed query returned capacity data.
    bool m_subst = false; // Drive is subst'd

    std::wstring m_name; // e.g. "BOOT (C:)"
    ULONGLONG m_totalBytes = 0; // Capacity
    ULONGLONG m_freeBytes = 0;  // Free space

    double m_used = 0.0; // used space / total space

    struct DriveInformation
    {
        bool success = false;
        std::wstring name;
        ULONGLONG total = 0;
        ULONGLONG free = 0;
    };

    std::shared_future<DriveInformation> m_query;
};

// -----------------------------------------------------------------------------
// CDrivesList - Drive selection list control
// -----------------------------------------------------------------------------
class CDrivesList final : public MessageTarget<CDrivesList, CWdsListControl>
{
    friend class CSelectDrivesDlg;
public:
    CDrivesList();
    CDriveItem* GetItem(const int i) const { return static_cast<CDriveItem*>(CWdsListControl::GetItem(i)); }
    void SelectItem(const CDriveItem* item);
    bool IsItemSelected(const int i) const { return LVIS_SELECTED == GetItemState(i, LVIS_SELECTED); }
    bool IsSorting() const { return m_sortInProgress; }
    void SortItems() override;

static std::span<const RouteEntry> Routes();

protected:
    void OnLvnDeleteItem(NMHDR* pNMHDR, LRESULT* pResult) const;
    void OnDoubleClick(NMHDR* pNMHDR, LRESULT* pResult);

private:
    bool m_sortInProgress = false;
};

// -----------------------------------------------------------------------------
// CSelectDrivesDlg - Drive and folder selection dialog
// -----------------------------------------------------------------------------
class CSelectDrivesDlg final : public MessageTarget<CSelectDrivesDlg, CLayoutDialog>
{
public:
    enum : std::uint8_t { IDD = IDD_SELECTDRIVES };
    static constexpr UINT_PTR QUERY_TIMER_ID = 1;

    CSelectDrivesDlg(CWnd* pParent = nullptr);

    std::vector<std::wstring> GetSelectedItems() const;
    bool OnInitDialog() override;
    void OnOK() override;
    void UpdateButtons(const std::wstring* folderOverride = nullptr);
    void UpdateFilterButton();
    void SetActiveRadio(int radio);

protected:

    // Dialog Data
    int m_radio = RADIO_TARGET_DRIVES_ALL;
    std::wstring m_folderName; // Pipe-separated targets in folder mode
    std::vector<std::wstring> m_drives; // Scan targets in either drive mode
    CDrivesList m_driveList;
    CBrowseComboBox m_browseList;
    CButton m_okButton;
    CStatic m_browseButton;
    CStatic m_addFolderButton;
    CStatic m_filterButton;
    CToolTipCtrl m_toolTip;
    SmartPointer<HICON, decltype(&DestroyIcon)> m_browseIcon{ &DestroyIcon };
    SmartPointer<HICON, decltype(&DestroyIcon)> m_addFolderIcon{ &DestroyIcon };
    SmartPointer<HICON, decltype(&DestroyIcon)> m_filterIcon{ &DestroyIcon };
    bool m_suppressItemChanged = false;

public:
    static std::span<const RouteEntry> Routes();

protected:
    int SelectedMode() const;
    bool SaveSelection();
    void OnBnClickedUpdateButtons();
    void OnBnClickedFastScanCheckbox();
    void OnLvnItemChangedDrives(NMHDR* pNMHDR, LRESULT* pResult);
    LRESULT OnWmuOk(WPARAM, LPARAM);
    LRESULT OnApplyBrowseFolder(WPARAM, LPARAM);
    void OnTimer(UINT_PTR nIDEvent);
    void OnSysColorChange();
    void OnTargetClicked(UINT id);
    void OnBnDoubleclickedRadio();
    void OnNMSetfocusTargetDrivesList(NMHDR*, LRESULT* pResult);
    void BrowseFolders(bool append);
    void OnBnClickedBrowseButton() { BrowseFolders(false); }
    void OnBnClickedAddFolder() { BrowseFolders(true); }
    void OnBnClickedFilterButton();
    bool PreprocessMessage(MSG* pMsg) override;
    void OnEditchangeBrowseFolder();
    void OnSelchangeBrowseFolder();
    void OnDropdownBrowseFolder();
    void OnBrowseDropdownEnd();
};

// -----------------------------------------------------------------------------
// CSelectCloudDlg - Cloud storage connection selection and editor dialog
// -----------------------------------------------------------------------------
class CSelectCloudDlg final : public MessageTarget<CSelectCloudDlg, CLayoutDialog>
{
public:
    CSelectCloudDlg(CWnd* parent = nullptr);

    const std::wstring& GetSelectedPath() const { return m_path; }
    bool OnInitDialog() override;
    void OnOK() override;
    static std::span<const RouteEntry> Routes();

protected:
    void OnNew();
    void OnEdit();
    void OnRemove();
    void OnSelectionChanged(NMHDR*, LRESULT* result);
    void OnDoubleClick(NMHDR*, LRESULT* result);
    void OnListKeyDown(NMHDR* header, LRESULT* result);
    void OnDisplayInfo(NMHDR* header, LRESULT* result);
    void OnSize(UINT type, int width, int height);
    void OnDestroy();
    void SavePersistentAttributes() const override;

private:
    CDarkHeaderListCtrl m_recent;
    bool ShowEditor(int index);
    void ReloadRecentTargets();
    void RefreshRecentList(int index);
    void UpdateButtons();
    std::vector<std::wstring> m_recentTargets;
    std::wstring m_path, m_cell;
    CFont m_headingFont;
    bool m_initialized = false;
};

inline std::span<const RouteEntry> CDrivesList::Routes()
{
    static constexpr std::array entries
    {
        Route::ReflectNotify<&OnLvnDeleteItem>(LVN_DELETEITEM),
        Route::ReflectNotify<&OnDoubleClick>(NM_DBLCLK),
    };
    return entries;
}

inline std::span<const RouteEntry> CSelectDrivesDlg::Routes()
{
    static constexpr std::array entries
    {
        Route::Control<&OnBnClickedBrowseButton>(STN_CLICKED, IDC_BROWSE_BUTTON),
        Route::Control<&OnBnClickedAddFolder>(STN_CLICKED, IDC_ADD_FOLDER),
        Route::Control<&OnBnClickedFilterButton>(STN_CLICKED, IDC_FILTER_BUTTON),
        Route::Control<&OnBnClickedFastScanCheckbox>(BN_CLICKED, IDC_FAST_SCAN_CHECKBOX),
        Route::Control<&OnTargetClicked>(BN_CLICKED, IDC_RADIO_TARGET_DRIVES_ALL, IDC_RADIO_TARGET_FOLDER),
        Route::Control<&OnBnClickedUpdateButtons>(BN_CLICKED, IDC_SCAN_DUPLICATES),
        Route::Control<&OnBnDoubleclickedRadio>(BN_DOUBLECLICKED, IDC_RADIO_TARGET_DRIVES_ALL, IDC_RADIO_TARGET_FOLDER),
        Route::Control<&OnEditchangeBrowseFolder>(CBN_EDITCHANGE, IDC_BROWSE_FOLDER),
        Route::Control<&OnSelchangeBrowseFolder>(CBN_SELCHANGE, IDC_BROWSE_FOLDER),
        Route::Control<&OnDropdownBrowseFolder>(CBN_DROPDOWN, IDC_BROWSE_FOLDER),
        Route::Control<&OnBrowseDropdownEnd>(CBN_SELENDOK, IDC_BROWSE_FOLDER),
        Route::Control<&OnBrowseDropdownEnd>(CBN_SELENDCANCEL, IDC_BROWSE_FOLDER),
        Route::Notify<&OnLvnItemChangedDrives>(LVN_ITEMCHANGED, IDC_TARGET_DRIVES_LIST),
        Route::Notify<&OnNMSetfocusTargetDrivesList>(NM_SETFOCUS, IDC_TARGET_DRIVES_LIST),
        Route::Window<&OnWmuOk>(WM_WDS_SELECT_DRIVES_OK),
        Route::Window<&OnApplyBrowseFolder>(WM_WDS_APPLY_BROWSE_FOLDER),
        Route::Window<&OnTimer>(WM_TIMER),
        Route::Window<&OnSysColorChange>(WM_SYSCOLORCHANGE),
    };
    return entries;
}

inline std::span<const RouteEntry> CSelectCloudDlg::Routes()
{
    static constexpr std::array entries
    {
        Route::Control<&OnNew>(BN_CLICKED, IDC_REMOTE_NEW),
        Route::Control<&OnEdit>(BN_CLICKED, IDC_REMOTE_EDIT),
        Route::Control<&OnRemove>(BN_CLICKED, IDC_REMOTE_REMOVE),
        Route::Notify<&OnSelectionChanged>(LVN_ITEMCHANGED, IDC_REMOTE_RECENT),
        Route::Notify<&OnSelectionChanged>(LVN_ODSTATECHANGED, IDC_REMOTE_RECENT),
        Route::Notify<&OnDoubleClick>(NM_DBLCLK, IDC_REMOTE_RECENT),
        Route::Notify<&OnListKeyDown>(LVN_KEYDOWN, IDC_REMOTE_RECENT),
        Route::Notify<&OnDisplayInfo>(LVN_GETDISPINFO, IDC_REMOTE_RECENT),
        Route::Window<&OnSize>(WM_SIZE),
        Route::Window<&OnDestroy>(WM_DESTROY),
    };
    return entries;
}
