// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "Filtering.h"
#include "SelectDrivesDlg.h"
#include "PageShared.h"
#include "FinderBasic.h"
#include "FinderMtp.h"
#include "FinderWsl.h"
#include "StorageSource.h"

static void RememberCloudTarget(const std::wstring& path)
{
    auto& history = COptions::SelectDrivesCloud.Obj();
    std::erase(history, path);
    history.insert(history.begin(), path);

    // Each cloud provider retains ten targets independently of the local folder limit.
    std::array<unsigned, 3> counts{};
    std::erase_if(history, [&counts](const std::wstring& entry) {
        const auto target = StorageSource::Parse(entry);
        return !target || ++counts[static_cast<size_t>(target->protocol)] > 10;
    });
}

class CStorageSelectionPage;

class CCloudConnectionDlg final : public MessageTarget<CCloudConnectionDlg, CLayoutDialog>
{
public:
    CCloudConnectionDlg(std::wstring path, CWnd* parent);
    ~CCloudConnectionDlg() override;

    const std::wstring& GetSelectedPath() const { return m_path; }
    bool OnInitDialog() override;
    void OnOK() override;
    void UpdateButtons();
    void FitEditor();
    static std::span<const RouteEntry> Routes();

private:
    int EditorHeight(const CStorageSelectionPage& page, const CRect& workArea) const;
    void OnSourceChanged();
    void OnSize(UINT type, int width, int height);
    void OnGetMinMaxInfo(MINMAXINFO* info);
    CStorageSelectionPage* ActivePage() const;
    std::vector<std::unique_ptr<CStorageSelectionPage>> m_storagePages;
    std::wstring m_path;
    CRect m_pageRect;
    CSize m_minimumSize, m_frameSize;
    int m_footerSpace = 0;
};

class CStorageSelectionPage final : public MessageTarget<CStorageSelectionPage, CDialog>
{
public:
    CStorageSelectionPage(CCloudConnectionDlg* owner, const RemoteProtocol protocol) :
        MessageTarget(protocol == RemoteProtocol::S3 ? IDD_S3_CONNECTION :
            protocol == RemoteProtocol::Azure ? IDD_AZURE_CONNECTION : IDD_WEBDAV_CONNECTION),
        m_owner(*owner), m_target{ .protocol = protocol }
    {
    }

    bool OnInitDialog() override
    {
        Localization::UpdateDialogs(*this);
        DarkMode::AdjustControls(Handle());
        m_headingFont.Attach(CFont(GetDlgItem(IDC_REMOTE_CREDENTIALS).GetFont(), FW_BOLD).Detach());
        for (const int id : { IDC_REMOTE_TARGET, IDC_REMOTE_CREDENTIALS }) GetDlgItem(id).SetFont(m_headingFont);
        m_size = GetClientRect().Size();

        // Rounded scaling can place the last row just beyond the original page height.
        for (HWND child = ::GetWindow(Handle(), GW_CHILD); child; child = ::GetWindow(child, GW_HWNDNEXT))
        {
            const CRect rect = GetChildWindowRect(child);
            m_controls.emplace_back(child, rect);
            m_size.cy = std::max<int>(m_size.cy, rect.bottom);
        }
        m_credentialsTop = GetChildWindowRect(GetDlgItem(IDC_REMOTE_CREDENTIALS).Handle()).top;
        const CRect summary = GetChildWindowRect(GetDlgItem(IDC_REMOTE_STATUS).Handle());
        m_collapsedHeight = summary.bottom;
        if (m_target.protocol == RemoteProtocol::S3)
        {
            m_tokenOffset = GetChildWindowRect(GetDlgItem(IDC_REMOTE_REMEMBER).Handle()).top -
                GetChildWindowRect(GetDlgItem(IDC_S3_TOKEN).Handle()).top;
            auto label = GetText(IDC_S3_TOKEN_TOGGLE);
            if (label.ends_with(L':')) label.pop_back();
            SetText(IDC_S3_TOKEN_TOGGLE, label);
        }
        LoadTarget({ .protocol = m_target.protocol });
        return true;
    }

    void LoadTarget(const RemoteTarget& target)
    {
        // Replace all fields so a new target cannot inherit another connection's credentials.
        m_loading = true;
        m_target = target;
        const auto credentials = StorageSource::GetCredentials(target);
        const bool s3 = target.protocol == RemoteProtocol::S3;
        const bool webdav = target.protocol == RemoteProtocol::WebDav;
        SetText(IDC_REMOTE_ENDPOINT, webdav && !target.endpoint.empty() ? target.ToString() : target.endpoint);
        SetText(IDC_REMOTE_SECRET, credentials.secret);
        SetChecked(IDC_REMOTE_REMEMBER, false);
        if (s3)
        {
            SetText(IDC_S3_BUCKET, target.bucket);
            SetText(IDC_S3_REGION, target.region);
            SetText(IDC_S3_ACCESS, credentials.user);
            SetText(IDC_S3_TOKEN, credentials.token);
            SetChecked(IDC_S3_TOKEN_TOGGLE, !credentials.token.empty());
        }
        else SetText(IDC_REMOTE_ACCOUNT, webdav ? credentials.user : target.account);
        if (!webdav) SetText(IDC_REMOTE_PREFIX, target.prefix);
        if (target.protocol == RemoteProtocol::Azure) SetText(IDC_REMOTE_CONTAINER, target.bucket);
        m_expanded = !credentials.IsComplete();
        m_loading = false;
        ArrangeControls();
    }

    std::optional<RemoteTarget> ReadTarget() const
    {
        // Validate explicit settings and credentials without contacting the server.
        const bool s3 = m_target.protocol == RemoteProtocol::S3;
        if (GetText(s3 ? IDC_S3_ACCESS : IDC_REMOTE_ACCOUNT).empty() || GetText(IDC_REMOTE_SECRET).empty()) return {};
        return ReadConnection();
    }

    bool SaveSelection(std::wstring& path)
    {
        auto target = ReadTarget();
        if (!target) return false;
        target->EndCollection();
        const bool s3 = target->protocol == RemoteProtocol::S3;
        const RemoteCredentials credentials{ GetText(s3 ? IDC_S3_ACCESS : IDC_REMOTE_ACCOUNT),
            GetText(IDC_REMOTE_SECRET), s3 && IsChecked(IDC_S3_TOKEN_TOGGLE) ? GetText(IDC_S3_TOKEN) : std::wstring{} };
        const DWORD error = StorageSource::SetCredentials(*target, credentials, IsChecked(IDC_REMOTE_REMEMBER));
        if (error != ERROR_SUCCESS) { DisplayError(TranslateError(error)); return false; }
        path = target->ToString();
        return true;
    }

    int ContentHeight() const
    {
        if (!m_expanded) return m_collapsedHeight;
        const bool hideToken = m_target.protocol == RemoteProtocol::S3 && !IsChecked(IDC_S3_TOKEN_TOGGLE);
        return m_size.cy - (hideToken ? m_tokenOffset : 0);
    }

    void UpdateScroll()
    {
        // When the screen limits the editor height, the form scrolls instead of reaching under the buttons.
        if (m_updatingScroll) return;
        m_updatingScroll = true;
        const int height = GetClientRect().Height();
        const int content = ContentHeight();
        m_scroll = std::clamp(m_scroll, 0, std::max(0, content - height));
        SCROLLINFO info{ .fMask = SIF_PAGE | SIF_POS | SIF_RANGE, .nMax = content - 1,
            .nPage = static_cast<UINT>(height), .nPos = m_scroll };
        SetScrollInfo(SB_VERT, &info);
        m_updatingScroll = false;
        ArrangeControls();
    }

    void FocusInput()
    {
        const int user = m_target.protocol == RemoteProtocol::S3 ? IDC_S3_ACCESS : IDC_REMOTE_ACCOUNT;
        const int field = ReadConnection() && m_expanded ?
            (GetText(user).empty() ? user : IDC_REMOTE_SECRET) : IDC_REMOTE_ENDPOINT;
        GetDlgItem(field).SetFocus();
    }

    void OnOK() override { m_owner.OnOK(); }
    void OnCancel() override { m_owner.OnCancel(); }

    bool OnCommand(const WPARAM wParam, const LPARAM lParam) override
    {
        if (m_loading || lParam == 0) return CDialog::OnCommand(wParam, lParam);
        const auto notification = HIWORD(wParam);
        if (notification == EN_SETFOCUS || notification == BN_SETFOCUS)
        {
            ScrollIntoView(reinterpret_cast<HWND>(lParam));
            return CDialog::OnCommand(wParam, lParam);
        }
        if (notification == EN_CHANGE)
        {
            // Hidden credentials belong only to the displayed connection, including the WebDAV folder.
            if (const auto target = m_expanded ? std::nullopt : ReadConnection();
                !m_expanded && (!target || !target->SameConnection(m_target) ||
                    (target->protocol == RemoteProtocol::WebDav && target->prefix != m_target.prefix)))
            {
                m_expanded = true;
                SetText(IDC_REMOTE_SECRET, L"");
                if (m_target.protocol == RemoteProtocol::S3)
                {
                    SetText(IDC_S3_ACCESS, L"");
                    SetText(IDC_S3_TOKEN, L"");
                    SetChecked(IDC_S3_TOKEN_TOGGLE, false);
                }
                else if (m_target.protocol == RemoteProtocol::WebDav) SetText(IDC_REMOTE_ACCOUNT, L"");
                m_owner.FitEditor();
            }
            m_owner.UpdateButtons();
            return true;
        }
        if (notification == BN_CLICKED &&
            (LOWORD(wParam) == IDC_REMOTE_CHANGE || LOWORD(wParam) == IDC_S3_TOKEN_TOGGLE))
        {
            m_expanded = true;
            m_owner.FitEditor();
            if (LOWORD(wParam) == IDC_REMOTE_CHANGE) FocusInput();
            return true;
        }
        return CDialog::OnCommand(wParam, lParam);
    }

    static std::span<const RouteEntry> Routes()
    {
        static constexpr std::array entries{
            Route::Window<&OnSize>(WM_SIZE),
            Route::Window<&OnVScroll>(WM_VSCROLL),
            Route::Window<&OnMouseWheel>(WM_MOUSEWHEEL)
        };
        return entries;
    }

private:
    std::optional<RemoteTarget> ReadConnection() const
    {
        auto endpoint = GetText(IDC_REMOTE_ENDPOINT);
        TrimString(endpoint);
        if (m_target.protocol == RemoteProtocol::WebDav)
        {
            auto parsed = StorageSource::Parse(endpoint);
            if (!parsed || parsed->protocol != m_target.protocol) return {};
            return parsed;
        }

        RemoteTarget target = m_target;
        target.endpoint = std::move(endpoint);
        const bool s3 = target.protocol == RemoteProtocol::S3;
        target.bucket = GetText(s3 ? IDC_S3_BUCKET : IDC_REMOTE_CONTAINER);
        target.prefix = GetText(IDC_REMOTE_PREFIX);
        if (s3) target.region = GetText(IDC_S3_REGION);
        else target.account = GetText(IDC_REMOTE_ACCOUNT);
        for (auto* value : { &target.bucket, &target.region, &target.account }) TrimString(*value);
        return StorageSource::Parse(target);
    }

    void ArrangeControls()
    {
        // Keep labels next to their fields and stretch paired columns evenly.
        const int delta = GetClientRect().Width() - m_size.cx;
        const bool token = m_target.protocol != RemoteProtocol::S3 || IsChecked(IDC_S3_TOKEN_TOGGLE);
        for (const auto& [window, original] : m_controls)
        {
            const int id = ::GetDlgCtrlID(window);
            CRect rect = original;
            if (id == IDC_REMOTE_CHANGE) rect.Offset(delta, 0);
            else
            {
                const bool right = original.left > m_size.cx / 2;
                const bool half = right || original.right < m_size.cx;
                rect.Offset(right ? delta / 2 : 0, 0);
                rect.right += half ? delta / 2 : delta;
            }
            rect.right = std::min(rect.right, GetClientRect().right);
            if (!token && id == IDC_REMOTE_REMEMBER) rect.Offset(0, -m_tokenOffset);
            rect.Offset(0, -m_scroll);
            ::MoveWindow(window, rect.left, rect.top, rect.Width(), rect.Height(), true);
            const bool visible = id == IDC_REMOTE_CHANGE || id == IDC_REMOTE_STATUS ? !m_expanded :
                (original.top <= m_credentialsTop || m_expanded) && (id != IDC_S3_TOKEN || token);
            ::ShowWindow(window, visible ? SW_SHOW : SW_HIDE);
        }
    }

    void OnSize(UINT, int, int) { if (m_size.cx != 0) UpdateScroll(); }

    void ScrollTo(const int position)
    {
        m_scroll = position;
        UpdateScroll();
    }

    void ScrollIntoView(const HWND control)
    {
        const CRect rect = GetChildWindowRect(control);
        if (rect.top < 0) ScrollTo(m_scroll + rect.top);
        else if (const int bottom = GetClientRect().bottom; rect.bottom > bottom)
            ScrollTo(m_scroll + rect.bottom - bottom);
    }

    void OnVScroll(const UINT code, UINT, WindowRef)
    {
        SCROLLINFO info{};
        GetScrollInfo(SB_VERT, &info);
        const int page = static_cast<int>(info.nPage);
        switch (code)
        {
        case SB_LINEUP: ScrollTo(info.nPos - ScaleForDpi(16)); break;
        case SB_LINEDOWN: ScrollTo(info.nPos + ScaleForDpi(16)); break;
        case SB_PAGEUP: ScrollTo(info.nPos - page); break;
        case SB_PAGEDOWN: ScrollTo(info.nPos + page); break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: ScrollTo(info.nTrackPos); break;
        case SB_TOP: ScrollTo(0); break;
        case SB_BOTTOM: ScrollTo(info.nMax); break;
        default: break;
        }
    }

    bool OnMouseWheel(UINT, const short delta, CPoint)
    {
        // Keep fractional pixels across high-resolution wheel messages.
        m_wheelRemainder += delta * ScaleForDpi(48);
        const int distance = m_wheelRemainder / WHEEL_DELTA;
        m_wheelRemainder %= WHEEL_DELTA;
        if (distance != 0) ScrollTo(m_scroll - distance);
        return true;
    }

    CCloudConnectionDlg& m_owner;
    RemoteTarget m_target;
    CFont m_headingFont;
    std::vector<std::pair<HWND, CRect>> m_controls;
    CSize m_size;
    int m_credentialsTop = 0;
    int m_collapsedHeight = 0;
    int m_tokenOffset = 0;
    int m_scroll = 0;
    int m_wheelRemainder = 0;
    bool m_expanded = true;
    bool m_loading = false;
    bool m_updatingScroll = false;
};

CCloudConnectionDlg::CCloudConnectionDlg(std::wstring path, CWnd* parent) :
    MessageTarget(IDD_CLOUD_CONNECTION, nullptr, parent), m_path(std::move(path))
{
}

CCloudConnectionDlg::~CCloudConnectionDlg() = default;

bool CCloudConnectionDlg::OnInitDialog()
{
    CLayoutDialog::OnInitDialog();
    Localization::UpdateDialogs(*this);
    DarkMode::AdjustControls(Handle());
    ModifyStyle(0, WS_CLIPCHILDREN);
    const auto placeholder = GetDlgItem(IDC_STORAGE_PAGE);
    m_pageRect = GetChildWindowRect(placeholder.Handle());
    placeholder.DestroyWindow();

    // Independent pages retain unfinished input while choosing a provider.
    const auto providerList = GetDlgItem(IDC_REMOTE_PROVIDER);
    constexpr std::array providers{ RemoteProtocol::S3, RemoteProtocol::Azure, RemoteProtocol::WebDav };
    m_storagePages.reserve(providers.size());
    for (const auto protocol : providers)
    {
        auto page = std::make_unique<CStorageSelectionPage>(this, protocol);
        if (!page->CreateModeless(m_hWnd)) { CloseModal(-1); return false; }
        providerList.SendMessage(CB_ADDSTRING, 0, page->GetText().c_str());
        page->ShowWindow(SW_HIDE);
        page->EnableWindow(false);
        page->SetWindowPos(providerList, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        m_storagePages.push_back(std::move(page));
    }
    int provider = COptions::SelectCloudProvider;
    if (const auto target = StorageSource::Parse(m_path))
    {
        provider = static_cast<int>(target->protocol);
        m_storagePages[provider]->LoadTarget(*target);
    }
    SetComboSelection(IDC_REMOTE_PROVIDER, provider);
    m_minimumSize = GetWindowRect().Size();
    m_frameSize = m_minimumSize - GetClientRect().Size();

    for (const int id : { IDOK, IDCANCEL }) m_layout.AddControl(id, 1, 1, 0, 0);
    m_layout.OnInitDialog(false);

    // Measure footer margins after layout brings the confirmation buttons into the visible window.
    const CRect confirm = GetChildWindowRect(GetDlgItem(IDOK).Handle());
    m_footerSpace = confirm.Height() + 2 * (GetClientRect().Height() - confirm.bottom);
    OnSourceChanged();
    CenterWindow();
    if (m_path.empty()) providerList.SetFocus();
    else ActivePage()->FocusInput();
    return false;
}

CStorageSelectionPage* CCloudConnectionDlg::ActivePage() const
{
    const int index = GetComboSelection(IDC_REMOTE_PROVIDER);
    return index >= 0 && static_cast<size_t>(index) < m_storagePages.size() ? m_storagePages[index].get() : nullptr;
}

void CCloudConnectionDlg::OnOK()
{
    if (auto* page = ActivePage(); page && page->SaveSelection(m_path)) CLayoutDialog::OnOK();
}

void CCloudConnectionDlg::OnSourceChanged()
{
    const auto* selected = ActivePage();
    for (const auto& page : m_storagePages)
    {
        const bool active = page.get() == selected;
        page->EnableWindow(active);
        page->ShowWindow(active ? SW_SHOW : SW_HIDE);
    }
    FitEditor();
    UpdateButtons();
}

int CCloudConnectionDlg::EditorHeight(const CStorageSelectionPage& page, const CRect& workArea) const
{
    // Limit the editor to the work area and scroll the form if necessary.
    const int height = m_pageRect.top + page.ContentHeight() + m_footerSpace + m_frameSize.cy;
    return std::min(height, workArea.Height());
}

void CCloudConnectionDlg::FitEditor()
{
    const auto* page = ActivePage();
    if (!page) return;

    // Move a tall editor up to keep its footer on screen.
    const CRect workArea = GetWorkArea(Handle());
    const int height = EditorHeight(*page, workArea);
    const CRect window = GetWindowRect();
    const int top = std::min<int>(window.top, workArea.bottom - height);
    SetWindowPos(nullptr, window.left, top, window.Width(), height, SWP_NOZORDER | SWP_NOACTIVATE);
    OnSize(0, 0, 0);
}

void CCloudConnectionDlg::UpdateButtons()
{
    const auto* page = ActivePage();
    GetDlgItem(IDOK).EnableWindow(page && page->ReadTarget().has_value());
}

void CCloudConnectionDlg::OnSize(const UINT type, const int width, const int height)
{
    if (m_minimumSize.cx == 0) return;
    CLayoutDialog::OnSize(type, width, height);
    auto* page = ActivePage();
    if (!page) return;
    const CRect client = GetClientRect();
    CRect rect = m_pageRect;
    rect.right = client.right - rect.left;
    rect.bottom = std::min(rect.top + page->ContentHeight(), client.bottom - m_footerSpace);
    page->MoveWindow(rect);
    page->UpdateScroll();
}

void CCloudConnectionDlg::OnGetMinMaxInfo(MINMAXINFO* info)
{
    CLayoutDialog::OnGetMinMaxInfo(info);
    if (m_minimumSize.cx == 0) return;
    const auto* page = ActivePage();
    if (!page) return;
    info->ptMinTrackSize.x = m_minimumSize.cx;
    info->ptMinTrackSize.y = EditorHeight(*page, GetWorkArea(Handle()));
}

std::span<const RouteEntry> CCloudConnectionDlg::Routes()
{
    static constexpr std::array entries{
        Route::Control<&OnSourceChanged>(CBN_SELCHANGE, IDC_REMOTE_PROVIDER),
        Route::Window<&OnSize>(WM_SIZE),
        Route::Window<&OnGetMinMaxInfo>(WM_GETMINMAXINFO)
    };
    return entries;
}

namespace
{
    enum : std::uint8_t
    {
        COL_DRIVES_NAME,
        COL_DRIVES_TOTAL,
        COL_DRIVES_FREE,
        COL_DRIVES_GRAPH,
        COL_DRIVES_PERCENT_USED
    };

    // Stopped distributions and volumes without reported capacity have no usage data.
    bool RetrieveDriveInformation(const std::wstring& path, std::wstring& name, ULONGLONG& total, ULONGLONG& freeBytes)
    {
        // Query MTP devices through their Shell storage metadata
        if (FinderMtp::IsPath(path)) return FinderMtp::GetDriveInfo(path, name, total, freeBytes);

        // Reading a stopped distribution's share would start it, so its sizes stay blank
        if (FinderWsl::IsPath(path))
        {
            if (!FinderWsl::IsDistroRunning(FinderWsl::GetDistroName(path)))
            {
                total = freeBytes = 0;
                return false;
            }
        }
        else name = FormatVolumeNameOfRootPath(path);

        std::tie(total, freeBytes) = CDirStatApp::GetFreeDiskSpace(path);
        return total != 0;
    }
}

/////////////////////////////////////////////////////////////////////////////

CDriveItem::CDriveItem(CDrivesList* list, std::wstring path, std::wstring name)
    : m_driveList(list)
    , m_path(std::move(path))
    , m_mtp(FinderMtp::IsPath(m_path))
    , m_wsl(FinderWsl::IsPath(m_path))
    , m_icon(m_wsl ? GetIconHandler()->FetchShellIcon(m_path, SHGFI_USEFILEATTRIBUTES, FILE_ATTRIBUTE_DIRECTORY) :
        GetIconHandler()->FetchShellIcon(m_path))
    , m_isRemote(!m_mtp && !m_wsl && DRIVE_REMOTE == ::GetDriveType(m_path.c_str()))
    , m_subst(!m_mtp && !m_wsl && IsSUBSTedDrive(m_path))
    , m_name((m_mtp || m_wsl) && !name.empty() ? std::move(name) : m_path) {}

void CDriveItem::StartQuery()
{
    // Only the GUI thread accesses this registry; reuse queries still pending when the dialog is reopened.
    static std::map<std::wstring, std::shared_future<DriveInformation>> queries;
    std::erase_if(queries, [](const auto& entry) {
        return entry.second.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    });
    if (const auto it = queries.find(m_path); it != queries.end())
    {
        m_query = it->second;
        return;
    }

    try
    {
        std::packaged_task<DriveInformation()> query([path = m_path]
        {
            SetThreadErrorMode(GetThreadErrorMode() | SEM_FAILCRITICALERRORS, nullptr);
            DriveInformation info;
            info.success = RetrieveDriveInformation(path, info.name, info.total, info.free);
            return info;
        });
        m_query = query.get_future().share();
        queries.emplace(m_path, m_query);

        // The worker owns its inputs and result; neither dialog teardown nor future destruction waits for it.
        std::thread(std::move(query)).detach();
    }
    catch (...)
    {
        queries.erase(m_path);
        m_query = {};
    }
}

bool CDriveItem::UpdateDriveInformation()
{
    if (!IsQuerying() || m_query.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;

    try
    {
        const auto& info = m_query.get();
        m_success = info.success;
        if (m_success)
        {
            if (!info.name.empty()) m_name = info.name;
            m_totalBytes = info.total;
            m_freeBytes = info.free;

            // A quota can report more free space than total capacity.
            m_used = m_totalBytes > m_freeBytes ?
                static_cast<double>(m_totalBytes - m_freeBytes) / m_totalBytes : 0.0;
        }
    }
    catch (...)
    {
        m_success = false;
    }
    m_query = {};

    return true;
}

int CDriveItem::Compare(const CWdsListItem* baseOther, const int subitem) const
{
    const auto* other = static_cast<const CDriveItem*>(baseOther);

    switch (subitem)
    {
        case COL_DRIVES_NAME: return signum(_wcsicmp(m_path.c_str(), other->m_path.c_str()));
        case COL_DRIVES_TOTAL: return usignum(m_totalBytes, other->m_totalBytes);
        case COL_DRIVES_FREE: return usignum(m_freeBytes, other->m_freeBytes);
        case COL_DRIVES_GRAPH:
        case COL_DRIVES_PERCENT_USED: return signum(m_used - other->m_used);
        default: assert(false);
    }

    return 0;
}

bool CDriveItem::DrawSubItem(const int subitem, CDC* pdc, CRect rc, const UINT state, int* width, int* focusLeft)
{
    if (subitem == COL_DRIVES_NAME)
    {
        DrawLabel(m_driveList, pdc, rc, state, width, focusLeft);
        return true;
    }

    if (subitem != COL_DRIVES_GRAPH || !m_success || IsSUBSTed()) return false;

    if (width)
    {
        *width = 100;
        return true;
    }

    DrawSelection(m_driveList, pdc, rc, state);
    rc.Deflate(3, 5);
    DrawPercentage(pdc, rc, m_used, RGB(80, 80, 170));
    return true;
}

std::wstring CDriveItem::GetText(const int subitem) const
{
    switch (subitem)
    {
        case COL_DRIVES_NAME:
            return m_name;
        case COL_DRIVES_TOTAL:
            if (m_success && !IsSUBSTed()) return FormatBytes(m_totalBytes);
            break;
        case COL_DRIVES_FREE:
            if (m_success) return FormatBytes(m_freeBytes);
            break;
        case COL_DRIVES_GRAPH:
            if (IsQuerying()) return Localization::Lookup(IDS_QUERYING);
            if (!m_success && !m_wsl) return Localization::Lookup(IDS_NOTACCESSIBLE);
            break;
        case COL_DRIVES_PERCENT_USED:
            if (m_success && !IsSUBSTed()) return FormatDouble(m_used * 100) + L"%";
            break;
        default:
            assert(false);
    }
    return {};
}

std::wstring CDriveItem::GetDrive() const
{
    return m_mtp || m_wsl ? m_path : ::GetDrive(m_path);
}

/////////////////////////////////////////////////////////////////////////////

CDrivesList::CDrivesList()
    : MessageTarget(COptions::DriveListColumnOrder.Ptr(), COptions::DriveListColumnWidths.Ptr(), COptions::DriveListColumnVisibility.Ptr())
{
}

void CDrivesList::SortItems()
{
    const ScopedValue sorting(m_sortInProgress, true);
    CWdsListControl::SortItems();
}

void CDrivesList::SelectItem(const CDriveItem* item)
{
    const int i = FindListItem(item);
    SetItemState(i, LVIS_SELECTED, LVIS_SELECTED);
}

void CDrivesList::OnDoubleClick(NMHDR* pNMHDR, LRESULT* pResult)
{
    *pResult = false;

    const int i = HitTest(reinterpret_cast<NMITEMACTIVATE*>(pNMHDR)->ptAction);
    if (i < 0) return;

    constexpr UINT selection = LVIS_SELECTED | LVIS_FOCUSED;
    SetItemState(-1, 0, selection);
    SetItemState(i, selection, selection);

    (void) GetParent().SendMessage(WM_WDS_SELECT_DRIVES_OK);
}

void CDrivesList::OnLvnDeleteItem(NMHDR* pNMHDR, LRESULT* pResult) const
{
    const auto* notification = reinterpret_cast<const NMLISTVIEW*>(pNMHDR);
    delete GetItem(notification->iItem);
    *pResult = false;
}

/////////////////////////////////////////////////////////////////////////////

static bool HandleFolderPaste(const HWND edit)
{
    // Native paste can delete the selection when the clipboard is unavailable.
    if (!OpenClipboard(edit)) return true;

    // Prefer Explorer's file list and release the clipboard before querying any paths.
    const CLIPFORMAT format = IsClipboardFormatAvailable(CF_HDROP) ? CF_HDROP : CF_UNICODETEXT;
    const HANDLE source = GetClipboardData(format);
    const SmartPointer data(GlobalFree, source ? OleDuplicateData(source, format, 0) : nullptr);
    CloseClipboard();
    if (!data) return true;

    std::vector<std::wstring> paths;
    if (format == CF_HDROP)
    {
        const auto drop = static_cast<HDROP>(data.Get());
        const UINT count = DragQueryFileW(drop, UINT_MAX, nullptr, 0);
        for (UINT i = 0; i < count; ++i)
        {
            std::wstring path;
            path.resize_and_overwrite(DragQueryFileW(drop, i, nullptr, 0) + 1, [&](wchar_t* buffer, size_t size) {
                return DragQueryFileW(drop, i, buffer, static_cast<UINT>(size));
            });

            // A share root is a directory even when GetFileAttributes cannot query it.
            if (path.size() >= MAX_PATH || !PathIsUNCServerShareW(path.c_str()))
            {
                const DWORD attrs = GetFileAttributesW(Finder::MakeLongPathCompatible(path).c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) continue;
            }
            paths.push_back(std::move(path));
        }
    }
    else
    {
        const auto* text = static_cast<const wchar_t*>(GlobalLock(data));
        if (!text) return true;
        const SmartPointer unlock(GlobalUnlock, data.Get());
        const std::wstring_view input(text, wcsnlen(text, GlobalSize(data) / sizeof(wchar_t)));
        if (input.empty()) return true;
        if (input.find_first_of(L"\r\n\"") == input.npos) return false;

        // Keep each nonblank line without its outer whitespace and quotes.
        static const std::wregex path(LR"([^\s"](?:[^\r\n]*[^\s"])?)");
        paths = FindRegexMatches(input, path);
    }

    // Leave the selection intact if no usable paths remain.
    if (!paths.empty()) WindowRef(edit).SendMessage(EM_REPLACESEL, TRUE, JoinString(paths).c_str());
    return true;
}

static LRESULT CALLBACK BrowseFolderPasteSubclass(const HWND window, const UINT message,
    const WPARAM wParam, const LPARAM lParam, const UINT_PTR id, DWORD_PTR)
{
    if (message == WM_PASTE && HandleFolderPaste(window)) return 0;

    // The native edit menu disables Paste when Explorer supplies only a file list.
    if (message == WM_ENTERIDLE && wParam == MSGF_MENU && IsClipboardFormatAvailable(CF_HDROP))
    {
        const HWND popup = reinterpret_cast<HWND>(lParam);
        MENUBARINFO menu{ .cbSize = sizeof(menu) };
        if (GetMenuBarInfo(popup, OBJID_CLIENT, 0, &menu) && EnableMenuItem(menu.hMenu, WM_PASTE, MF_ENABLED) > 0)
            InvalidateRect(popup, nullptr, false);
    }

    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, BrowseFolderPasteSubclass, id);
    return DefSubclassProc(window, message, wParam, lParam);
}

CSelectDrivesDlg::CSelectDrivesDlg(CWnd* pParent) :
    MessageTarget(IDD, COptions::DriveSelectWindowRect.Ptr(), pParent)
{
}

bool CSelectDrivesDlg::OnInitDialog()
{
    CWaitCursor wc;

    CLayoutDialog::OnInitDialog();

    m_driveList.SubclassDlgItem(IDC_TARGET_DRIVES_LIST, this);
    m_okButton.SubclassDlgItem(IDOK, this);
    m_browseList.SubclassDlgItem(IDC_BROWSE_FOLDER, this);
    m_browseList.SendMessage(CB_LIMITTEXT);
    COMBOBOXINFO info{ .cbSize = sizeof(info) };
    if (GetComboBoxInfo(m_browseList.Handle(), &info) && info.hwndItem)
        SetWindowSubclass(info.hwndItem, BrowseFolderPasteSubclass, 1, 0);
    m_browseButton.SubclassDlgItem(IDC_BROWSE_BUTTON, this);
    m_addFolderButton.SubclassDlgItem(IDC_ADD_FOLDER, this);
    m_filterButton.SubclassDlgItem(IDC_FILTER_BUTTON, this);

    Localization::UpdateDialogs(*this);
    DarkMode::AdjustControls(Handle());
    m_browseList.Initialize();

    // Restore local scan preferences.
    SetChecked(IDC_SCAN_DUPLICATES, COptions::ScanForDuplicates);
    SetChecked(IDC_FAST_SCAN_CHECKBOX, COptions::UseFastScanEngine);
    SetActiveRadio(IDC_RADIO_TARGET_DRIVES_ALL + COptions::SelectDrivesRadio);

    ModifyStyle(0, WS_CLIPCHILDREN);

    for (const int id : { IDOK, IDCANCEL }) m_layout.AddControl(id, 1, 1, 0, 0);
    m_layout.AddControl(IDC_TARGET_DRIVES_LIST, 0, 0, 1, 1);
    m_layout.AddControl(IDC_RADIO_TARGET_DRIVES_ALL, 0, 0, 1, 0);
    m_layout.AddControl(IDC_RADIO_TARGET_DRIVES_SUBSET, 0, 0, 1, 0);
    m_layout.AddControl(IDC_RADIO_TARGET_FOLDER, 0, 1, 0, 0);
    m_layout.AddControl(IDC_BROWSE_BUTTON, 1, 1, 0, 0);
    m_layout.AddControl(IDC_ADD_FOLDER, 1, 1, 0, 0);
    m_layout.AddControl(IDC_BROWSE_FOLDER, 0, 1, 1, 0);
    m_layout.AddControl(IDC_FAST_SCAN_CHECKBOX, 0, 1, 1, 0);
    m_layout.AddControl(IDC_SCAN_DUPLICATES, 0, 1, 1, 0);
    m_layout.AddControl(IDC_FILTER_BUTTON, 0, 1, 0, 0);

    // Update checkbox text based on elevation status
    if (!IsElevationActive())
    {
        // Show unavailable message when user is not elevated
        if (auto checkbox = GetDlgItem(IDC_FAST_SCAN_CHECKBOX); checkbox != nullptr)
        {
            checkbox.SetText(std::format(L"{} ({})",
                Localization::Lookup(IDS_FAST_SCAN_CHECKBOX),
                Localization::Lookup(IDS_ELEVATION_REQUIRED)).c_str());
        }
    }

    m_driveList.ApplyListOptions();
    m_driveList.SetExtendedStyle(m_driveList.GetExtendedStyle() | LVS_EX_HEADERDRAGDROP | LVS_EX_FULLROWSELECT);

    const int bytesWidth = ScaleForDpi(65);
    m_driveList.InsertColumn(CHAR_MAX, Localization::Lookup(IDS_COL_NAME),
        LVCFMT_LEFT, ScaleForDpi(150), COL_DRIVES_NAME);
    m_driveList.InsertColumn(CHAR_MAX, Localization::Lookup(IDS_COL_TOTAL), LVCFMT_RIGHT, bytesWidth, COL_DRIVES_TOTAL);
    m_driveList.InsertColumn(CHAR_MAX, Localization::Lookup(IDS_COL_FREE), LVCFMT_RIGHT, bytesWidth, COL_DRIVES_FREE);
    m_driveList.InsertColumn(CHAR_MAX, Localization::Lookup(IDS_COL_USED_TOTAL),
        LVCFMT_LEFT, ScaleForDpi(100), COL_DRIVES_GRAPH);
    m_driveList.InsertColumn(CHAR_MAX, Localization::Lookup(IDS_COL_USED_TOTAL),
        LVCFMT_RIGHT, ScaleForDpi(75), COL_DRIVES_PERCENT_USED);

    m_driveList.OnColumnsInserted();

    // Restore local folder history independently of cloud selections.
    for (const auto& folder : COptions::SelectDrivesFolder.Obj())
    {
        if (folder.empty() || StorageSource::IsPath(folder)) continue;
        m_browseList.AddString(folder);
    }
    m_browseList.SetCurSel(0);

    // Keep restored window sizes large enough for the current text scale.
    const CSize minimum = GetWindowRect().Size();
    m_layout.OnInitDialog(true);
    const CSize restored = GetWindowRect().Size();
    if (restored.cx < minimum.cx || restored.cy < minimum.cy)
    {
        SetWindowPos(nullptr, 0, 0, std::max(restored.cx, minimum.cx), std::max(restored.cy, minimum.cy),
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        CenterWindow();
    }

    const int iconSize = ScaleForDpi(16);
    m_browseIcon = Icons::MakeIcon(iconSize, Icons::PaintFileSelect);
    m_browseButton.SetIcon(m_browseIcon);
    m_addFolderIcon = Icons::MakeIcon(iconSize, Icons::PaintFolderAppend);
    m_addFolderButton.SetIcon(m_addFolderIcon);
    UpdateFilterButton();

    // Describe the icon-only actions when the pointer hovers over them.
    if (m_toolTip.Create(this))
    {
        m_toolTip.AddTool(&m_browseButton, GetLocalizedMenuText(IDS_MENU_SELECT));
        m_toolTip.AddTool(&m_addFolderButton, Localization::Lookup(IDS_DRIVES_ADD_FOLDERS));
        m_toolTip.AddTool(&m_filterButton, Localization::Lookup(IDS_PAGE_FILTERING_TITLE));
    }

    ShowWindow(SW_SHOWNORMAL);
    UpdateWindow();
    BringWindowToTop();
    SetForegroundWindow();

    {
        const auto driveList = GetDriveList({ DRIVE_REMOVABLE, DRIVE_FIXED,
            DRIVE_REMOTE, DRIVE_CDROM, DRIVE_RAMDISK }, false, false);
        const ScopedValue suppressItemChanged(m_suppressItemChanged, true);

        // Filesystem selection keys omit the trailing backslash. Special sources use the full path.
        const auto addDrive = [this](CDriveItem* item, const std::wstring& key)
        {
            item->StartQuery();
            m_driveList.InsertListItem(m_driveList.GetItemCount(), item);
            if (std::ranges::contains(COptions::SelectDrivesDrives.Obj(), key)) m_driveList.SelectItem(item);
        };
        for (const auto& drive : driveList)
            addDrive(new CDriveItem(&m_driveList, drive + L'\\'), drive);

        // Add WSL 2 distributions, which the share path scans through the helper inside each one
        for (const auto& distro : FinderWsl::GetDistros())
        {
            const std::wstring path = FinderWsl::GetRootPath(distro.name) + L'\\';
            addDrive(new CDriveItem(&m_driveList, path, distro.name + L" (WSL)"), path);
        }

        // Add shell-backed portable devices alongside the filesystem drive list
        for (const auto& device : FinderMtp::GetDevices())
        {
            addDrive(new CDriveItem(&m_driveList, device.path, device.name), device.path);
        }
        m_driveList.SortItems();
    }

    // Create list of local drives to append "All Local Drives" option
    std::vector<std::wstring> localDrives;
    for (const int i : std::views::iota(0, m_driveList.GetItemCount()))
    {
        if (const CDriveItem* item = m_driveList.GetItem(i); item->IsLocalVolume())
        {
            localDrives.emplace_back(item->GetDrive());
        }
    }

    // Append list of local drives to "All Local Drives" option
    SetText(IDC_RADIO_TARGET_DRIVES_ALL, std::format(L"{} (\u200E{}\u200E)",
        Localization::Lookup(IDS_DRIVES_ALL), JoinString(localDrives, L' ')));

    if (COptions::SelectDrivesRadio == RADIO_TARGET_DRIVES_SUBSET)
    {
        m_driveList.SetFocus();
        if (const int selected = m_driveList.GetFirstSelectedIndex(); selected >= 0)
            m_driveList.EnsureVisible(selected, false);
    }
    else
        m_okButton.SetFocus();

    UpdateButtons();
    SetTimer(QUERY_TIMER_ID, 100);
    return false; // we have set the focus.
}

void CSelectDrivesDlg::OnOK()
{
    m_browseList.FlushPendingText();
    if (!SaveSelection()) return;

    // Switch focus to file tree view
    CMainFrame::Get()->GetFileTabbedView()->SetActiveTab(FileTab::Tree);

    CLayoutDialog::OnOK();
}

int CSelectDrivesDlg::SelectedMode() const
{
    return GetCheckedRadioButton(IDC_RADIO_TARGET_DRIVES_ALL, IDC_RADIO_TARGET_FOLDER) - IDC_RADIO_TARGET_DRIVES_ALL;
}

bool CSelectDrivesDlg::SaveSelection()
{
    m_radio = SelectedMode();

    m_drives.clear();
    std::vector<std::wstring> selectedDrives;
    if (m_radio == RADIO_TARGET_FOLDER)
    {
        // Normalize every pipe-separated path on its own and rebuild the spec from the results
        const auto folders = NormalizeScanPaths(GetText(IDC_BROWSE_FOLDER));
        if (folders.empty()) return false;
        m_folderName = JoinString(folders);

        // Store each target independently, preserving exact cloud keys and local path comparisons.
        auto& history = COptions::SelectDrivesFolder.Obj();
        for (const auto& folder : folders | std::views::reverse)
        {
            if (StorageSource::IsPath(folder)) { RememberCloudTarget(folder); continue; }
            std::erase_if(history, [&folder](const std::wstring& previous) {
                return _wcsicmp(previous.c_str(), folder.c_str()) == 0;
            });
            history.insert(history.begin(), folder);
        }

        std::erase_if(history, StorageSource::IsPath);
        history.resize(std::min(static_cast<size_t>(COptions::FolderHistoryCount), history.size()));
    }

    for (const int i : std::views::iota(0, m_driveList.GetItemCount()))
    {
        const CDriveItem* item = m_driveList.GetItem(i);
        const bool selected = m_driveList.IsItemSelected(i);

        // Persist manual selection independently of the active scan mode.
        if (selected) selectedDrives.emplace_back(item->GetDrive());

        // Keep m_drives ("All Local Drives") limited to direct filesystem volumes passed to the scanner.
        if ((m_radio == RADIO_TARGET_DRIVES_ALL && item->IsLocalVolume()) ||
            (m_radio == RADIO_TARGET_DRIVES_SUBSET && selected))
        {
            m_drives.emplace_back(item->GetDrive());
        }
    }

    COptions::SelectDrivesRadio = m_radio;
    COptions::SelectDrivesDrives.Obj() = std::move(selectedDrives);
    COptions::ScanForDuplicates = IsChecked(IDC_SCAN_DUPLICATES);
    COptions::UseFastScanEngine = IsChecked(IDC_FAST_SCAN_CHECKBOX);
    return true;
}

void CSelectDrivesDlg::UpdateButtons(const std::wstring* const folderOverride)
{
    bool enableOk = false, remoteOnly = false;
    switch (SelectedMode())
    {
    case RADIO_TARGET_DRIVES_ALL:
        enableOk = true;
        break;
    case RADIO_TARGET_DRIVES_SUBSET:
        enableOk = m_driveList.GetSelectedCount() > 0;
        break;
    case RADIO_TARGET_FOLDER:
        {
            const std::wstring currentFolder = folderOverride ? std::wstring{} : GetText(IDC_BROWSE_FOLDER);
            const auto& folder = folderOverride ? *folderOverride : currentFolder;
            if (folder.empty()) break;

            // Validate remote targets locally and check filesystem paths without blocking on network shares.
            auto folders = SplitString(folder, wds::chrPipe, false);
            std::erase(folders, std::wstring{});
            if (folders.empty()) break;
            remoteOnly = std::ranges::all_of(folders, StorageSource::IsPath);
            enableOk = std::ranges::all_of(folders, [](const std::wstring& part)
            {
                return StorageSource::IsPath(part) ? StorageSource::Parse(part).has_value() :
                    part.starts_with(L"\\\\") || FinderBasic::DoesFileExist(part);
            });
            break;
        }
    default:
        assert(false);
    }
    m_okButton.EnableWindow(enableOk);
    for (const int id : { IDC_FAST_SCAN_CHECKBOX, IDC_SCAN_DUPLICATES })
        GetDlgItem(id).ShowWindow(remoteOnly ? SW_HIDE : SW_SHOW);
}

void CSelectDrivesDlg::UpdateFilterButton()
{
    const bool active = CFiltering::IsFilterActive();
    m_filterIcon = Icons::MakeIcon(ScaleForDpi(20), [active](auto& g) { Icons::PaintFilter(g, active); });
    m_filterButton.SetIcon(m_filterIcon);
}

void CSelectDrivesDlg::OnBnClickedFastScanCheckbox()
{
    // Prompt to re-launch elevated if the user just enabled Fast Scan without elevation
    if (IsChecked(IDC_FAST_SCAN_CHECKBOX) && IsElevationAvailable())
    {
        if (ShowMessageBox(*this, Localization::Lookup(IDS_ELEVATION_QUESTION),
            wds::strWinDirStat, MB_YESNO | MB_ICONQUESTION) == IDYES)
        {
            auto previousSettings = std::tuple{ COptions::UseFastScanEngine.Obj(), COptions::SelectDrivesRadio.Obj(),
                COptions::SelectDrivesDrives.Obj(), COptions::SelectDrivesFolder.Obj(),
                COptions::ScanForDuplicates.Obj(), COptions::SelectDrivesCloud.Obj() };
            COptions::UseFastScanEngine = true;
            (void)SaveSelection();
            RunElevated({});
            std::tie(COptions::UseFastScanEngine.Obj(), COptions::SelectDrivesRadio.Obj(),
                COptions::SelectDrivesDrives.Obj(), COptions::SelectDrivesFolder.Obj(),
                COptions::ScanForDuplicates.Obj(), COptions::SelectDrivesCloud.Obj()) = std::move(previousSettings);
            PersistedSetting::WritePersistedProperties();
            return;
        }
    }
    UpdateButtons();
}

void CSelectDrivesDlg::OnTargetClicked(const UINT id)
{
    SetActiveRadio(id);
    UpdateButtons();
}

void CSelectDrivesDlg::OnBnDoubleclickedRadio()
{
    UpdateButtons();

    if (m_okButton.IsWindowEnabled())
    {
        SendMessage(WM_WDS_SELECT_DRIVES_OK);
    }
}

void CSelectDrivesDlg::OnLvnItemChangedDrives(NMHDR* /*pNMHDR*/, LRESULT* pResult)
{
    *pResult = false;
    if (m_suppressItemChanged || m_driveList.IsSorting()) return;

    SetActiveRadio(IDC_RADIO_TARGET_DRIVES_SUBSET);
    UpdateButtons();
}

void CSelectDrivesDlg::OnBnClickedUpdateButtons()
{
    UpdateButtons();
}

LRESULT CSelectDrivesDlg::OnWmuOk(WPARAM, LPARAM)
{
    OnOK();
    return 0;
}

void CSelectDrivesDlg::OnTimer(const UINT_PTR nIDEvent)
{
    if (nIDEvent != QUERY_TIMER_ID)
    {
        CallDefaultHandler();
        return;
    }

    bool updated = false;
    bool querying = false;
    for (const int i : std::views::iota(0, m_driveList.GetItemCount()))
    {
        CDriveItem* item = m_driveList.GetItem(i);
        updated |= item->UpdateDriveInformation();
        querying |= item->IsQuerying();
    }
    if (!querying) ::KillTimer(m_hWnd, QUERY_TIMER_ID);
    if (!updated) return;

    const ScopedValue suppressItemChanged(m_suppressItemChanged, true);
    m_driveList.SortItems();
}

void CSelectDrivesDlg::OnSysColorChange()
{
    CallDefaultHandler();
    m_driveList.SysColorChanged();
}

void CSelectDrivesDlg::OnNMSetfocusTargetDrivesList(NMHDR*, LRESULT* pResult)
{
    if (m_driveList.GetItemCount() > 0 && m_driveList.GetSelectedCount() == 0)
    {
        m_driveList.SetItemState(0, LVIS_SELECTED, LVIS_SELECTED);
    }

    *pResult = 0;
}

bool CSelectDrivesDlg::PreprocessMessage(MSG* pMsg)
{
    if (pMsg->message == WM_LBUTTONDOWN &&
        (m_browseList.m_hWnd == pMsg->hwnd || m_browseList.m_hWnd == ::GetParent(pMsg->hwnd)))
    {
        SetActiveRadio(IDC_RADIO_TARGET_FOLDER);
        UpdateButtons();
    }

    // Intercept VK_DELETE to remove the highlighted history item from both UI and persistent options
    else if (RemoveSelectedHistoryEntry(pMsg, m_browseList, COptions::SelectDrivesFolder.Obj()))
    {
        m_browseList.OnHistoryEntryRemoved();
        UpdateButtons();
        return true;
    }

    else if (m_browseList.HandleKeyDown(pMsg))
    {
        return true;
    }

    return CLayoutDialog::PreprocessMessage(pMsg);
}

std::vector<std::wstring> CSelectDrivesDlg::GetSelectedItems() const
{
    if (m_radio == RADIO_TARGET_FOLDER)
    {
        return { m_folderName };
    }
    return m_drives; // valid for both RADIO_TARGET_DRIVES_ALL and RADIO_TARGET_DRIVES_SUBSET
}

void CSelectDrivesDlg::BrowseFolders(const bool append)
{
    // Show dialog and validate results
    const auto folders = PickFolders(this);
    if (folders.empty()) return;

    const std::wstring selected = JoinString(folders);
    const std::wstring current = append ? GetText(IDC_BROWSE_FOLDER) : std::wstring{};
    SetText(IDC_BROWSE_FOLDER, JoinString(NormalizeScanPaths(
        current.empty() ? selected : current + wds::chrPipe + selected)));

    SetActiveRadio(IDC_RADIO_TARGET_FOLDER);
    UpdateButtons();
}

void CSelectDrivesDlg::OnBnClickedFilterButton()
{
    const bool restart = CSettingsSheet::ShowSettings(1, false); // 1 = Filtering tab
    if (restart)
    {
        CDirStatApp::Get()->RestartApplication();
        return;
    }
    UpdateFilterButton();
}

static std::wstring_view TrimTrailingSlashes(std::wstring_view path) noexcept
{
    while (!path.empty() && path.back() == wds::chrBackslash) path.remove_suffix(1);
    return path;
}

// Lightweight path match without filesystem normalization.
static bool SameScanPath(std::wstring_view a, std::wstring_view b) noexcept
{
    a = TrimTrailingSlashes(a);
    b = TrimTrailingSlashes(b);
    return a.size() == b.size() && _wcsnicmp(a.data(), b.data(), a.size()) == 0;
}

static bool ContainsScanPath(const std::vector<std::wstring>& paths, const std::wstring_view target) noexcept
{
    return std::ranges::any_of(paths, [&](const std::wstring& path)
    {
        return SameScanPath(path, target);
    });
}

void CBrowseComboBox::Initialize()
{
    COMBOBOXINFO info{ .cbSize = sizeof(info) };
    if (GetComboBoxInfo(Handle(), &info) && info.hwndList != nullptr)
    {
        m_listBox = info.hwndList;
        SetWindowSubclass(info.hwndList, ListSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
    }

    if (CClientDC dc(this); dc.m_hDC != nullptr)
    {
        const GdiObjectSelection font(&dc, GetAppFont(Handle()));
        if (const auto metrics = dc.GetTextMetrics())
        {
            const int rowHeight = std::max<int>(metrics->tmHeight, GetCheckGlyphSize(Handle(), dc).cy) + ScaleForDpi(4);
            SendMessage(CB_SETITEMHEIGHT, 0, rowHeight);
            const int minEditHeight = metrics->tmHeight + ScaleForDpi(2);
            if (SendMessage(CB_GETITEMHEIGHT, static_cast<WPARAM>(-1), 0) < minEditHeight)
                SendMessage(CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), minEditHeight);
        }
    }
}

void CBrowseComboBox::DrawItem(const LPDRAWITEMSTRUCT item)
{
    if (item == nullptr || item->itemID == static_cast<UINT>(-1) || (item->itemState & ODS_COMBOBOXEDIT) != 0)
        return;

    const bool selected = (item->itemState & ODS_SELECTED) != 0;
    const bool disabled = (item->itemState & ODS_DISABLED) != 0;
    const COLORREF windowBackground = DarkMode::Color(DarkMode::ColorRole::Window);
    const COLORREF background = selected ? DarkMode::Color(DarkMode::ColorRole::Selection) : windowBackground;
    const COLORREF foreground = DarkMode::Color(selected ? DarkMode::ColorRole::SelectionText :
        disabled ? DarkMode::ColorRole::DisabledText : DarkMode::ColorRole::WindowText);

    auto dc = CDC::Borrow(item->hDC);
    const ScopedDcState restore(&dc);
    const CRect rect(item->rcItem);
    const int gutterWidth = CheckGutterWidth();
    const CRect gutterRect(rect.left, rect.top, std::min(rect.right, rect.left + gutterWidth), rect.bottom);
    const CRect contentRect(gutterRect.right, rect.top, rect.right, rect.bottom);
    dc.FillSolidRect(gutterRect, windowBackground);
    dc.FillSolidRect(contentRect, background);

    const std::wstring text = GetItemText(static_cast<int>(item->itemID));
    const SIZE glyph = GetCheckGlyphSize(Handle(), dc);
    const CRect glyphRect(
        gutterRect.left + (gutterRect.Width() - glyph.cx) / 2,
        gutterRect.top + (gutterRect.Height() - glyph.cy) / 2,
        gutterRect.left + (gutterRect.Width() - glyph.cx) / 2 + glyph.cx,
        gutterRect.top + (gutterRect.Height() - glyph.cy) / 2 + glyph.cy);
    DrawCheckGlyph(Handle(), dc, glyphRect, MatchCheckState(text), !disabled);

    CRect textRect(contentRect);
    textRect.left += ScaleForDpi(4);
    textRect.right -= ScaleForDpi(4);
    dc.SetTextColor(foreground);
    dc.SetBkMode(TRANSPARENT);
    dc.DrawText(text, &textRect, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

    if ((item->itemState & ODS_FOCUS) != 0 && (item->itemState & ODS_NOFOCUSRECT) == 0)
        DarkMode::DrawFocusRect(&dc, contentRect);
}

int CBrowseComboBox::HitTestRow(const HWND listBox, const POINT point) const
{
    const WindowRef list(listBox);
    const int count = static_cast<int>(list.SendMessage(LB_GETCOUNT));
    if (count <= 0) return -1;

    RECT clientRect{};
    ::GetClientRect(listBox, &clientRect);
    if (!PtInRect(&clientRect, point)) return -1;

    const LRESULT hit = list.SendMessage(LB_ITEMFROMPOINT, 0, MAKELPARAM(point.x, point.y));
    return HIWORD(hit) == 0 ? static_cast<int>(LOWORD(hit)) : -1;
}

int CBrowseComboBox::MatchCheckState(const std::wstring& itemText) const
{
    const auto activePaths = SplitString(ActiveText(), wds::chrPipe, false);
    if (activePaths.empty()) return BST_UNCHECKED;

    size_t total = 0;
    size_t matched = 0;
    for (const auto& candidate : SplitString(itemText, wds::chrPipe, false))
    {
        if (candidate.empty()) continue;
        ++total;
        if (ContainsScanPath(activePaths, candidate)) ++matched;
    }

    if (total == 0 || matched == 0) return BST_UNCHECKED;
    return matched == total ? BST_CHECKED : BST_INDETERMINATE;
}

std::wstring CBrowseComboBox::ActiveText() const
{
    return m_dropdown && GetDroppedState() ? m_dropdown->activeText : GetText();
}

void CBrowseComboBox::ApplyText(const std::wstring& text)
{
    SetText(text);
    COMBOBOXINFO info{ .cbSize = sizeof(info) };
    if (GetComboBoxInfo(Handle(), &info) && info.hwndItem)
        WindowRef(info.hwndItem).SendMessage(EM_SETSEL, text.size(), text.size());
    if (auto* dlg = GetParent<CSelectDrivesDlg>(); dlg != nullptr)
    {
        dlg->SetActiveRadio(IDC_RADIO_TARGET_FOLDER);
        dlg->UpdateButtons();
    }
}

void CBrowseComboBox::DeferApplyText(std::wstring text)
{
    m_pendingText = std::move(text);
    if (auto* dlg = GetParent<CSelectDrivesDlg>(); dlg != nullptr)
        dlg->PostMessage(WM_WDS_APPLY_BROWSE_FOLDER);
}

void CBrowseComboBox::FlushPendingText()
{
    if (const auto pending = std::exchange(m_pendingText, std::nullopt))
        ApplyText(*pending);
}

void CBrowseComboBox::ToggleRow(const int row)
{
    if (row < 0 || row >= GetCount()) return;

    const auto rowPaths = NormalizeScanPaths(GetItemText(row));
    if (rowPaths.empty()) return;

    auto resultPaths = NormalizeScanPaths(ActiveText());
    const bool wasSelected = std::ranges::any_of(rowPaths, [&](const std::wstring& target)
    {
        return ContainsScanPath(resultPaths, target);
    });

    std::wstring nextText;
    if (wasSelected)
    {
        std::erase_if(resultPaths, [&](const std::wstring& path)
        {
            return ContainsScanPath(rowPaths, path);
        });
        nextText = JoinString(resultPaths);
    }
    else
    {
        resultPaths.insert(resultPaths.end(), rowPaths.begin(), rowPaths.end());
        nextText = JoinString(NormalizeScanPaths(JoinString(resultPaths)));
    }

    if (m_dropdown)
    {
        m_dropdown->activeText = nextText;
        m_dropdown->preserveText = true;
    }
    ApplyText(nextText);
    if (m_dropdown) m_dropdown->listFocus = true;
}

bool CBrowseComboBox::MoveHighlight(const WPARAM key)
{
    if (m_listBox == nullptr) return false;
    const WindowRef list(m_listBox);
    const int count = static_cast<int>(list.SendMessage(LB_GETCOUNT));
    if (count <= 0) return true;

    const int current = static_cast<int>(list.SendMessage(LB_GETCURSEL));
    int step = 1;
    if (key == VK_PRIOR || key == VK_NEXT)
    {
        RECT rect{};
        ::GetClientRect(m_listBox, &rect);
        const int itemHeight = std::max(1, static_cast<int>(list.SendMessage(LB_GETITEMHEIGHT)));
        step = std::max(1, static_cast<int>((rect.bottom - rect.top) / itemHeight) - 1);
    }

    const int delta = (key == VK_UP || key == VK_PRIOR) ? -step : step;
    const int next = current < 0 ? (delta < 0 ? count - 1 : 0) :
        std::clamp(current + delta, 0, count - 1);
    if (next != current) list.SendMessage(LB_SETCURSEL, static_cast<WPARAM>(next));
    if (m_dropdown)
    {
        m_dropdown->preserveText = true;
        m_dropdown->listFocus = true;
    }
    return true;
}

bool CBrowseComboBox::HandleKeyDown(const MSG* pMsg)
{
    if (pMsg == nullptr || pMsg->message != WM_KEYDOWN ||
        (pMsg->hwnd != Handle() && ::GetParent(pMsg->hwnd) != Handle()) ||
        !GetDroppedState() || IsKeyDown(VK_MENU))
        return false;

    const WPARAM key = pMsg->wParam;
    const bool ctrlDown = IsKeyDown(VK_CONTROL);

    // Caret and editing keys return Space to normal text entry.
    if (key == VK_LEFT || key == VK_RIGHT || key == VK_HOME || key == VK_END || key == VK_BACK)
    {
        if (m_dropdown) m_dropdown->listFocus = false;
        return false;
    }

    if (key == VK_UP || key == VK_DOWN || key == VK_PRIOR || key == VK_NEXT)
    {
        if (m_dropdown) m_dropdown->listFocus = true;
        return ((m_dropdown && m_dropdown->preserveText) || ctrlDown) && MoveHighlight(key);
    }

    if ((key == VK_SPACE && ((m_dropdown && m_dropdown->listFocus) || ctrlDown)) || (key == VK_RETURN && ctrlDown))
    {
        const int selection = GetCurSel();
        if (selection == CB_ERR) return ctrlDown;
        if ((pMsg->lParam & 0x40000000) == 0)
        {
            ToggleRow(selection);
            if (m_listBox != nullptr) ::InvalidateRect(m_listBox, nullptr, FALSE);
        }
        return true;
    }

    if (key == VK_RETURN && m_dropdown && m_dropdown->preserveText)
    {
        const std::wstring keep = m_dropdown->activeText;
        m_dropdown.reset();
        SendMessage(CB_SHOWDROPDOWN, FALSE);
        ApplyText(keep);
        return true;
    }

    if (key == VK_ESCAPE && m_dropdown && (m_dropdown->preserveText || m_dropdown->listFocus))
    {
        if (!m_dropdown->preserveText && GetText() == m_dropdown->initialText)
            return false;
        const std::wstring initial = m_dropdown->initialText;
        m_dropdown.reset();
        SendMessage(CB_SHOWDROPDOWN, FALSE);
        ApplyText(initial);
        return true;
    }

    return false;
}

bool CBrowseComboBox::HandleListMessage(const HWND window, const UINT message,
    const WPARAM wParam, const LPARAM lParam)
{
    if (message == WM_CAPTURECHANGED || message == WM_RBUTTONDOWN ||
        (message == WM_SHOWWINDOW && wParam == FALSE))
    {
        if (m_dropdown) m_dropdown->pressedRow.reset();
        return false;
    }

    if (message != WM_LBUTTONDOWN && message != WM_LBUTTONDBLCLK && message != WM_LBUTTONUP)
        return false;

    RECT clientRect{};
    ::GetClientRect(window, &clientRect);
    const POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };

    if (message == WM_LBUTTONUP)
    {
        if (m_dropdown && m_dropdown->pressedRow)
        {
            const int pressed = *std::exchange(m_dropdown->pressedRow, std::nullopt);
            if (pressed >= 0 && HitTestRow(window, pt) == pressed)
            {
                ToggleRow(pressed);
                ::InvalidateRect(window, nullptr, FALSE);
            }
            return true;
        }

        if (PtInRect(&clientRect, pt) && m_dropdown)
            m_dropdown->preserveText = false;
        return false;
    }

    if (!PtInRect(&clientRect, pt))
    {
        if (m_dropdown) m_dropdown->pressedRow.reset();
        return false;
    }

    if (!IsKeyDown(VK_CONTROL) && pt.x >= CheckGutterWidth())
    {
        if (m_dropdown) m_dropdown->pressedRow.reset();
        return false;
    }

    const int index = HitTestRow(window, pt);
    if (m_dropdown) m_dropdown->pressedRow = index;
    if (index >= 0) WindowRef(window).SendMessage(LB_SETCURSEL, static_cast<WPARAM>(index));
    return true;
}

LRESULT CALLBACK CBrowseComboBox::ListSubclassProc(const HWND window, const UINT message,
    const WPARAM wParam, const LPARAM lParam, const UINT_PTR id, const DWORD_PTR refData)
{
    auto* combo = reinterpret_cast<CBrowseComboBox*>(refData);
    if (message == WM_NCDESTROY)
    {
        if (combo != nullptr) combo->m_listBox = nullptr;
        RemoveWindowSubclass(window, ListSubclassProc, id);
        return DefSubclassProc(window, message, wParam, lParam);
    }

    if (combo != nullptr && combo->HandleListMessage(window, message, wParam, lParam))
        return 0;

    return DefSubclassProc(window, message, wParam, lParam);
}

void CBrowseComboBox::OnDropdown()
{
    FlushPendingText();
    const std::wstring text = GetText();
    m_dropdown = DropdownSession{
        .initialText = text,
        .activeText = text,
        .preserveText = false,
        .listFocus = true,
    };
}

void CBrowseComboBox::OnDropdownEnd()
{
    if (!m_dropdown) return;
    const bool preserve = m_dropdown->preserveText;
    std::wstring previous = std::move(m_dropdown->activeText);
    m_dropdown.reset();
    // Win32 overwrites edit text after CBN_SELENDOK, so defer restoring multi-select edits.
    if (preserve) DeferApplyText(std::move(previous));
}

void CBrowseComboBox::OnEditChange()
{
    if (!m_dropdown) return;
    m_dropdown->listFocus = false;
    m_dropdown->activeText = GetText();
    if (m_listBox != nullptr) ::InvalidateRect(m_listBox, nullptr, FALSE);
}

void CBrowseComboBox::OnHistoryEntryRemoved()
{
    if (m_dropdown)
    {
        m_dropdown->pressedRow.reset();
        m_dropdown->activeText = GetText();
    }
    if (m_listBox != nullptr) ::InvalidateRect(m_listBox, nullptr, FALSE);
}

void CSelectDrivesDlg::OnEditchangeBrowseFolder()
{
    // Revalidate the typed path as soon as the folder edit changes.
    SetActiveRadio(IDC_RADIO_TARGET_FOLDER);
    UpdateButtons();
    m_browseList.OnEditChange();
}

void CSelectDrivesDlg::OnDropdownBrowseFolder()
{
    m_browseList.OnDropdown();
}

void CSelectDrivesDlg::OnBrowseDropdownEnd()
{
    m_browseList.OnDropdownEnd();
}

LRESULT CSelectDrivesDlg::OnApplyBrowseFolder(WPARAM, LPARAM)
{
    m_browseList.FlushPendingText();
    return 0;
}

void CSelectDrivesDlg::OnSelchangeBrowseFolder()
{
    SetActiveRadio(IDC_RADIO_TARGET_FOLDER);

    const int selection = m_browseList.GetCurSel();
    if (selection == CB_ERR)
    {
        UpdateButtons();
        return;
    }

    const std::wstring selectedFolder = m_browseList.GetItemText(selection);
    UpdateButtons(&selectedFolder);
}

void CSelectDrivesDlg::SetActiveRadio(const int radio)
{
    SetCheckedRadioButton(IDC_RADIO_TARGET_DRIVES_ALL, IDC_RADIO_TARGET_FOLDER, radio);

    // Keep the active mode's input first in the keyboard order.
    const bool folderFirst = radio == IDC_RADIO_TARGET_FOLDER;
    const auto first = GetDlgItem(folderFirst ? IDC_BROWSE_FOLDER : IDC_TARGET_DRIVES_LIST);
    const auto second = GetDlgItem(folderFirst ? IDC_TARGET_DRIVES_LIST : IDC_BROWSE_FOLDER);
    second.SetWindowPos(first, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

CSelectCloudDlg::CSelectCloudDlg(CWnd* parent) : MessageTarget(IDD_SELECTCLOUD, nullptr, parent)
{
}

bool CSelectCloudDlg::OnInitDialog()
{
    CLayoutDialog::OnInitDialog();
    Localization::UpdateDialogs(*this);
    DarkMode::AdjustControls(Handle());
    ModifyStyle(0, WS_CLIPCHILDREN);
    m_recent.SubclassDlgItem(IDC_REMOTE_RECENT, this);
    m_recent.SetExtendedStyle(LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    const COLORREF background = DarkMode::SystemColor(COLOR_WINDOW);
    m_recent.SetBkColor(background);
    m_recent.SetTextBkColor(background);
    m_recent.SetTextColor(DarkMode::SystemColor(COLOR_WINDOWTEXT));
    const auto heading = GetDlgItem(IDC_REMOTE_RECENT_LABEL);
    m_headingFont.Attach(CFont(heading.GetFont(), FW_BOLD).Detach());
    heading.SetFont(m_headingFont);
    constexpr std::array columns{ IDS_REMOTE_TARGET, IDS_REMOTE_PROVIDER, IDS_S3_ENDPOINT };
    for (const auto [index, key] : std::views::enumerate(columns))
    {
        auto label = Localization::Lookup(key);
        std::erase(label, L'&');
        if (label.ends_with(L':')) label.pop_back();
        m_recent.InsertColumn(static_cast<int>(index), label);
    }

    // Size the picker actions to their translated captions.
    CClientDC dc(this);
    const GdiObjectSelection font(&dc, GetDlgItem(IDC_REMOTE_NEW).GetFont());
    const CRect confirm = GetChildWindowRect(GetDlgItem(IDOK).Handle());
    const int buttonGap = GetChildWindowRect(GetDlgItem(IDCANCEL).Handle()).left - confirm.right;
    const int margin = GetChildWindowRect(m_recent.Handle()).left;
    int left = margin;
    for (const int id : { IDC_REMOTE_NEW, IDC_REMOTE_EDIT, IDC_REMOTE_REMOVE })
    {
        const auto button = GetDlgItem(id);
        auto label = button.GetText();
        std::erase(label, L'&');
        CRect rect = GetChildWindowRect(button.Handle());
        rect.left = left;
        rect.right = left + std::max<int>(confirm.Width(), dc.GetTextExtent(label).cx + 2 * margin);
        button.MoveWindow(rect);
        left = rect.right + buttonGap;
    }
    const CSize minimumSize = GetWindowRect().Size();
    m_layout.AddControl(IDC_REMOTE_RECENT, 0, 0, 1, 1);
    m_layout.AddControl(IDC_REMOTE_STATUS, 0, 1, 1, 0);
    for (const int id : { IDC_REMOTE_NEW, IDC_REMOTE_EDIT, IDC_REMOTE_REMOVE })
        m_layout.AddControl(id, 0, 1, 0, 0);
    for (const int id : { IDOK, IDCANCEL }) m_layout.AddControl(id, 1, 1, 0, 0);
    m_layout.OnInitDialog(true);
    m_initialized = true;
    const CRect saved = COptions::CloudSelectWindowRect.Obj();
    if (saved.Width() > 0 && saved.Height() > 0)
        SetWindowPos(nullptr, 0, 0, std::max<int>(saved.Width(), minimumSize.cx),
            std::max<int>(saved.Height(), minimumSize.cy), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    OnSize(0, 0, 0);
    ReloadRecentTargets();
    CenterWindow();
    return false;
}

void CSelectCloudDlg::ReloadRecentTargets()
{
    // One chronological list covers all providers, retaining the exact target identities.
    m_recent.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    m_recentTargets.clear();
    for (const auto& path : COptions::SelectDrivesCloud.Obj())
        if (StorageSource::Parse(path)) m_recentTargets.push_back(path);
    RefreshRecentList(0);
}

void CSelectCloudDlg::OnOK()
{
    const int index = m_recent.GetFirstSelectedIndex();
    if (index < 0 || static_cast<size_t>(index) >= m_recentTargets.size()) return;
    const auto target = StorageSource::Parse(m_recentTargets[index]);
    if (!target) return;
    const auto credentials = StorageSource::GetCredentials(*target);
    if (!credentials.IsComplete())
    {
        if (!ShowEditor(index)) return;
        m_path = m_recentTargets.front();
    }
    else m_path = target->ToString();

    // Scanning a connection promotes it without changing local scan preferences.
    RememberCloudTarget(m_path);
    COptions::SelectCloudProvider = static_cast<int>(StorageSource::Parse(m_path)->protocol);
    CMainFrame::Get()->GetFileTabbedView()->SetActiveTab(FileTab::Tree);
    CLayoutDialog::OnOK();
}

bool CSelectCloudDlg::ShowEditor(const int index)
{
    if (index >= 0 && static_cast<size_t>(index) >= m_recentTargets.size()) return false;
    CCloudConnectionDlg dialog(index < 0 ? std::wstring{} : m_recentTargets[index], this);
    if (dialog.ShowModal() != IDOK) return false;

    // Only confirmed connections enter history.
    const auto& path = dialog.GetSelectedPath();
    RememberCloudTarget(path);
    COptions::SelectCloudProvider = static_cast<int>(StorageSource::Parse(path)->protocol);
    ReloadRecentTargets();
    return true;
}

void CSelectCloudDlg::OnNew() { ShowEditor(-1); }
void CSelectCloudDlg::OnEdit()
{
    const int index = m_recent.GetFirstSelectedIndex();
    if (index >= 0) ShowEditor(index);
}

void CSelectCloudDlg::OnRemove()
{
    const int index = m_recent.GetFirstSelectedIndex();
    if (index < 0 || static_cast<size_t>(index) >= m_recentTargets.size()) return;
    std::erase(COptions::SelectDrivesCloud.Obj(), m_recentTargets[index]);
    m_recent.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);

    // Revoke the saved secret once no remaining connection shares it.
    const auto removed = *StorageSource::Parse(m_recentTargets[index]);
    m_recentTargets.erase(m_recentTargets.begin() + index);
    StorageSource::ForgetCredentials(removed, m_recentTargets);
    RefreshRecentList(index);
    }

    void CSelectCloudDlg::RefreshRecentList(const int index)
    {
        m_recent.SetItemCountEx(static_cast<int>(m_recentTargets.size()));
    if (!m_recentTargets.empty())
    {
        const int next = std::min(index, static_cast<int>(m_recentTargets.size()) - 1);
        m_recent.SetItemState(next, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        m_recent.EnsureVisible(next, false);
    }
    m_recent.Invalidate();
    UpdateButtons();
    GetDlgItem(m_recentTargets.empty() ? IDC_REMOTE_NEW : IDC_REMOTE_RECENT).SetFocus();
}

void CSelectCloudDlg::UpdateButtons()
{
    const int index = m_recent.GetFirstSelectedIndex();
    const bool selected = index >= 0 && static_cast<size_t>(index) < m_recentTargets.size();
    for (const int id : { IDOK, IDC_REMOTE_EDIT, IDC_REMOTE_REMOVE }) GetDlgItem(id).EnableWindow(selected);
    std::wstring status;
    if (selected)
    {
        const auto credentials = StorageSource::GetCredentials(*StorageSource::Parse(m_recentTargets[index]));
        status = Localization::Lookup(credentials.IsComplete() ?
            IDS_REMOTE_CREDENTIALS_AVAILABLE : IDS_REMOTE_CREDENTIALS_REQUIRED);
    }
    else if (m_recentTargets.empty()) status = Localization::Lookup(IDS_REMOTE_EMPTY);
    SetText(IDC_REMOTE_STATUS, status);
}

void CSelectCloudDlg::OnSelectionChanged(NMHDR*, LRESULT* result) { *result = 0; UpdateButtons(); }
void CSelectCloudDlg::OnDoubleClick(NMHDR* header, LRESULT* result)
{
    *result = 0;
    if (reinterpret_cast<NMITEMACTIVATE*>(header)->iItem >= 0) OnOK();
}
void CSelectCloudDlg::OnListKeyDown(NMHDR* header, LRESULT* result)
{
    *result = 0;
    if (reinterpret_cast<NMLVKEYDOWN*>(header)->wVKey == VK_DELETE) OnRemove();
}

void CSelectCloudDlg::OnDisplayInfo(NMHDR* header, LRESULT* result)
{
    *result = 0;
    auto& item = reinterpret_cast<NMLVDISPINFO*>(header)->item;
    if (!(item.mask & LVIF_TEXT) || item.iItem < 0 || static_cast<size_t>(item.iItem) >= m_recentTargets.size()) return;
    const auto parsed = StorageSource::Parse(m_recentTargets[item.iItem]);
    if (!parsed) return;
    const auto& target = *parsed;
    if (item.iSubItem == 0)
        m_cell = target.protocol == RemoteProtocol::WebDav ? L"/" + target.prefix :
            (target.account.empty() ? L"" : target.account + L"/") + target.bucket + L"/" + target.prefix;
    else if (item.iSubItem == 1)
        m_cell = target.protocol == RemoteProtocol::S3 ? L"S3" :
            target.protocol == RemoteProtocol::Azure ? L"Azure Blob" : L"WebDAV";
    else m_cell = target.endpoint + (target.region.empty() ? L"" : L" (" + target.region + L")");
    item.pszText = m_cell.data();
}

void CSelectCloudDlg::OnSize(const UINT type, const int width, const int height)
{
    if (!m_initialized) return;
    CLayoutDialog::OnSize(type, width, height);
    const int available = m_recent.GetClientRect().Width() - ScaleForDpi(4);
    const int pathWidth = available * 42 / 100;
    const int providerWidth = available * 20 / 100;
    m_recent.SetColumnWidth(0, pathWidth);
    m_recent.SetColumnWidth(1, providerWidth);
    m_recent.SetColumnWidth(2, available - pathWidth - providerWidth);
}

void CSelectCloudDlg::SavePersistentAttributes() const
{
    COptions::CloudSelectWindowRect.Obj() = GetWindowRect();
}

void CSelectCloudDlg::OnDestroy()
{
    SavePersistentAttributes();
    CLayoutDialog::OnDestroy();
}
