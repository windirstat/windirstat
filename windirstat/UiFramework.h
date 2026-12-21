// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "UiPanes.h"
#include "resource.h"

void RunTaskWithUiUpdates(const std::function<void()>& task);
bool WaitForHandleWithUiUpdates(HANDLE handle) noexcept;
bool PreTranslateWindowTree(HWND stop, MSG* message);
HWND GetDialogOwner(WindowRef parent = {}) noexcept;

class CDialog : public MessageTarget<CDialog, CWnd>
{
public:
    enum class FilePickerMode : char { Open, Save };

    explicit CDialog(const UINT templateId, WindowRef parent = {}) : m_parent(parent), m_templateId(templateId) {}

    static std::optional<std::wstring> PickFile(FilePickerMode mode, std::wstring filter, WindowRef parent = nullptr);
    static std::optional<std::wstring> PickFolder(WindowRef parent = nullptr);
    static std::vector<std::wstring> PickFolders(WindowRef parent = nullptr, bool multiSelect = true);
    static std::optional<COLORREF> PickColor(COLORREF initial, WindowRef parent = nullptr);

    virtual INT_PTR ShowModal() { return ShowModalTemplate(); }

    bool CreateModeless(HWND parent);
    bool PreprocessMessage(MSG* pMsg) override;

    virtual void InitializeLayout() { InitializeDialogFontAndSize(m_hWnd); }
    virtual bool OnInitDialog() { return true; }
    virtual void OnOK() { CloseModal(IDOK); }
    virtual void OnCancel() { CloseModal(IDCANCEL); }
    void CloseModal(const int result) { EndDialog(m_hWnd, result); }
    HBRUSH OnCtlColor(CDC* pDC, WindowRef pWnd, UINT nCtlColor);

    static std::span<const RouteEntry> Routes()
    {
        static constexpr std::array entries
        {
            Route::Command<&OnOK>(IDOK),
            Route::Command<&OnCancel>(IDCANCEL),
            Route::Window<&OnCtlColor>(WM_CTLCOLOR),
        };
        return entries;
    }

protected:
    INT_PTR ShowModalTemplate(const DLGTEMPLATE* layout = nullptr);
    WindowRef m_parent;

private:
    UINT m_templateId;
};

// -----------------------------------------------------------------------------
//  CPropertyPage / CPropertySheet
// -----------------------------------------------------------------------------
inline constexpr UINT ID_APPLY_NOW = 0x3021;

class CPropertyPage : public CDialog
{
public:
    // The title is a localization key shown on the sheet's tab.
    explicit CPropertyPage(const UINT templateId, const std::wstring_view title = {}) :
        CDialog(templateId), m_title(title) {}

    void InitializeLayout() override;

    struct ValidationError { HWND control; std::wstring message; };
    virtual std::optional<ValidationError> PrepareApply() { return {}; }
    virtual void BeforeApply() {}
    virtual void CommitApply() { OnOK(); }
    virtual void AfterApply() {}
    void SetModified(bool bChanged = true);
    void OnOK() override {}        // a page does not end its own dialog
    void OnCancel() override {}

private:
    friend class CPropertySheet;
    std::wstring_view m_title;
    bool m_bModified = false;
};

class CPropertySheet : public MessageTarget<CPropertySheet, CDialog>
{
public:
    explicit CPropertySheet(std::wstring caption) noexcept : MessageTarget(0), m_caption(std::move(caption)) {}

    template<typename Page, typename... Args>
        requires std::derived_from<Page, CPropertyPage>
    void AddPage(Args&&... args)
    {
        m_pages.push_back(std::make_unique<Page>(std::forward<Args>(args)...));
    }
    int GetPageCount() const { return static_cast<int>(m_pages.size()); }
    int GetActivePageIndex() const { return m_currentPage >= 0 ? m_currentPage : m_tab.GetActiveTab(); }
    bool SelectPage(int i);
    CTabControl& GetTabControl() { return m_tab; }

    void UpdateApplyButton();

    INT_PTR ShowModal() override;

    static std::span<const RouteEntry> Routes();

protected:
    bool OnInitDialog() override;
    virtual bool ConfirmApply(UINT) { return true; }
    virtual void OnApplied(UINT) {}
    bool PreprocessMessage(MSG* pMsg) override;
    bool OnEraseBkgnd(CDC* pDC) const;
    LRESULT OnRequestedPageChanged(WPARAM wParam, LPARAM lParam);
    void OnClose() { if (!m_applying) CloseModal(IDCANCEL); }
    bool OnCommand(WPARAM wParam, LPARAM lParam) override;

private:
    bool EnsurePageCreated(int i);
    bool ActivatePage(int active);
    bool ApplyPages(UINT command);

    std::vector<std::unique_ptr<CPropertyPage>> m_pages;
    CTabControl m_tab;
    HWND m_applyButton = nullptr;
    CRect m_pageRect;
    std::wstring m_caption;
    int m_currentPage = -1;
    bool m_applying = false;
};
