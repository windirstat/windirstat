// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "SelectDrivesDlg.h"
#include "AboutDlg.h"
#include "CsvLoader.h"
#include "FinderMtp.h"
#include "StorageSource.h"

CIconHandler* GetIconHandler()
{
    return CDirStatApp::Get()->GetIconHandler();
}

// CDirStatApp

CDirStatApp CDirStatApp::s_singleton;

int APIENTRY wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ LPWSTR lpCmdLine, _In_ int nShowCmd)
{
    InitCommonControls();
    CDirStatApp* app = CDirStatApp::Get();
    app->m_lpCmdLine = lpCmdLine;
    app->m_nCmdShow = nShowCmd;
    if (app->InitInstance()) return app->Run();
    if (app->m_pMainWnd != nullptr) app->m_pMainWnd->DestroyWindow();
    return app->ExitInstance();
}

CDirStatApp::CDirStatApp()
{
    m_altColor = GetAlternativeColor(RGB(0x3A, 0x99, 0xE8), L"AltColor");
    m_altEncryptionColor = GetAlternativeColor(RGB(0x00, 0x80, 0x00), L"AltEncryptionColor");
}

CDirStatApp::~CDirStatApp()
{
    if (m_mainFrame != nullptr) m_mainFrame->DestroyWindow();
    m_mainFrame.reset();
}

CIconHandler* CDirStatApp::GetIconHandler()
{
    m_iconList.Initialize();
    return &m_iconList;
}

void CDirStatApp::RestartApplication(const bool resetPreferences)
{
    // Clear preferences if requested
    if (resetPreferences)
    {
        // Only clean up registry preferences if not in portable mode
        if (!InPortableMode())
        {
            RegDeleteTree(HKEY_CURRENT_USER, L"Software\\WinDirStat");
        }

        // Enable portable mode by creating the file
        if (InPortableMode())
        {
            const std::wstring ini = GetAppFileName(L"ini");
            DeleteFile(ini.c_str());
            SetPortableMode(true);
        }
    }

    // First, try to create the suspended process
    STARTUPINFO si = { .cb = sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (const bool success = CreateProcess(GetAppFileName().c_str(), nullptr, nullptr, nullptr, false,
        resetPreferences ? 0 : CREATE_SUSPENDED, nullptr, nullptr, &si, &pi); !success)
    {
        DisplayError(Localization::Format(IDS_PROCESS_FAILEDss, GetAppFileName(), TranslateError()));
        return;
    }

    AllowSetForegroundWindow(pi.dwProcessId);

    // If resetting preference, hard exit to prevent saving settings
    if (resetPreferences)
    {
        ExitProcess(0);
    }

    // We _send_ the WM_CLOSE here to ensure that all COptions settings
    // like column widths and so on are saved before the new instance is resumed.
    // This will post a WM_QUIT message.
    (void)CMainFrame::Get()->SendMessage(WM_CLOSE);

    if (const DWORD dw = ResumeThread(pi.hThread); dw != 1)
    {
        VTRACE(L"ResumeThread() didn't return 1");
    }

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
}

std::tuple<ULONGLONG, ULONGLONG> CDirStatApp::GetFreeDiskSpace(const std::wstring & pszRootPath)
{
    ULARGE_INTEGER u64total = {.QuadPart = 0};
    ULARGE_INTEGER u64free = {.QuadPart = 0};

    if (GetDiskFreeSpaceEx(pszRootPath.c_str(), nullptr, &u64total, &u64free) == 0)
    {
        VTRACE(L"GetDiskFreeSpaceEx({}) failed.", pszRootPath.c_str());
    }

    assert(u64free.QuadPart <= u64total.QuadPart);
    return { u64total.QuadPart, u64free.QuadPart };
}

bool CDirStatApp::IsFollowingAllowed(const DWORD reparseTag) const
{
    if (reparseTag == 0) return true;
    return reparseTag == IO_REPARSE_TAG_MOUNT_POINT && !COptions::ExcludeVolumeMountPoints ||
        reparseTag == IO_REPARSE_TAG_SYMLINK && !COptions::ExcludeSymbolicLinksDirectory ||
        reparseTag == IO_REPARSE_TAG_JUNCTION_POINT && !COptions::ExcludeJunctions ||
        (reparseTag != IO_REPARSE_TAG_MOUNT_POINT && reparseTag != IO_REPARSE_TAG_SYMLINK && reparseTag != IO_REPARSE_TAG_JUNCTION_POINT);
}

// Get the alternative colors for compressed and encrypted files/folders.
// This function uses either the value defined in the Explorer configuration
// or the default color values.
COLORREF CDirStatApp::GetAlternativeColor(const COLORREF clrDefault, const std::wstring & which) const
{
    // Open the explorer key
    CRegKey key;
    key.Open(HKEY_CURRENT_USER, wds::strExplorerKey, KEY_READ);

    // Try to read the REG_BINARY value
    COLORREF x;
    DWORD cbValue = sizeof(x);
    if (ERROR_SUCCESS == key.QueryBinaryValue(which.c_str(), &x, &cbValue))
    {
        // Return the read value upon success
        return x;
    }

    // Return the default upon failure
    return clrDefault;
}

std::wstring CDirStatApp::GetCurrentProcessMemoryInfo()
{
    // Fetch current working set
    PROCESS_MEMORY_COUNTERS pmc = { .cb = sizeof(pmc) };
    if (!::GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
    {
        return wds::strEmpty;
    }

    return Localization::Format(IDS_RAMUSAGEs, FormatBytes(pmc.WorkingSetSize));
}

bool CDirStatApp::IsForcedPortableMode()
{
    static const bool isForced = [] {
        const std::wstring name = std::filesystem::path(GetAppFileName()).filename().wstring();
        constexpr std::wstring_view suffix = L"-portable.exe";
        return std::ranges::ends_with(name, suffix, [](wchar_t a, wchar_t b)
            { return std::towlower(a) == std::towlower(b); });
    }();
    return isForced;
}
bool CDirStatApp::InPortableMode()
{
    return IsForcedPortableMode() || GetFileAttributes(GetAppFileName(L"ini").c_str()) != INVALID_FILE_ATTRIBUTES;
}

DWORD CDirStatApp::SetPortableMode(const bool enable, const bool onlyOpen)
{
    const std::wstring ini = GetAppFileName(L"ini");
    if (enable)
    {
        // Enable portable mode by creating the file
        const SmartPointer iniHandle(CloseHandle, CreateFile(ini.c_str(), GENERIC_WRITE | GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, onlyOpen ? OPEN_EXISTING : OPEN_ALWAYS , 0, nullptr));
        if (iniHandle != INVALID_HANDLE_VALUE)
        {
            // Open successful, set up settings to store to file
            PersistedSetting::UseIniStorage(ini);
            return ERROR_SUCCESS;
        }

        const DWORD error = GetLastError();

        // Forced portable mode must keep using local settings even on read-only media.
        if (IsForcedPortableMode()) PersistedSetting::UseIniStorage(ini);
        else PersistedSetting::UseRegistryStorage();
        return error;
    }

    // Attempt to remove file succeeded
    if (DeleteFile(ini.c_str()) != 0 || GetLastError() == ERROR_FILE_NOT_FOUND)
    {
        PersistedSetting::UseRegistryStorage();
        return ERROR_SUCCESS;
    }

    const DWORD error = GetLastError();

    // Deletion failed  - go back to ini mode
    PersistedSetting::UseIniStorage(ini);
    return error;
}

// Receives the whole Explorer selection when the context menu verb activates this process as its COM server
class CShellVerbServer final : public IClassFactory, public IExecuteCommand, public IObjectWithSelection
{
    CComPtr<IShellItemArray> m_selection;

public:
    std::wstring m_arguments;
    bool m_executed = false;

    // The single instance lives for the whole process, so references are not counted
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (riid == IID_IUnknown || riid == IID_IClassFactory) *ppv = static_cast<IClassFactory*>(this);
        else if (riid == IID_IExecuteCommand) *ppv = static_cast<IExecuteCommand*>(this);
        else if (riid == IID_IObjectWithSelection) *ppv = static_cast<IObjectWithSelection*>(this);
        else { *ppv = nullptr; return E_NOINTERFACE; }
        return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return 2; }
    IFACEMETHODIMP_(ULONG) Release() override { return 1; }
    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override
    {
        return outer == nullptr ? QueryInterface(riid, ppv) : CLASS_E_NOAGGREGATION;
    }
    IFACEMETHODIMP LockServer(BOOL) override { return S_OK; }
    IFACEMETHODIMP SetKeyState(DWORD) override { return S_OK; }
    IFACEMETHODIMP SetParameters(LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP SetPosition(POINT) override { return S_OK; }
    IFACEMETHODIMP SetShowWindow(int) override { return S_OK; }
    IFACEMETHODIMP SetNoShowUI(BOOL) override { return S_OK; }
    IFACEMETHODIMP SetDirectory(LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP SetSelection(IShellItemArray* items) override { m_selection = items; return S_OK; }
    IFACEMETHODIMP GetSelection(REFIID riid, void** ppv) override
    {
        *ppv = nullptr;
        return m_selection == nullptr ? E_NOINTERFACE : m_selection->QueryInterface(riid, ppv);
    }
    IFACEMETHODIMP Execute() override
    {
        // Pass the items as ordinary path arguments so elevation relaunches receive them too
        DWORD count = 0;
        if (m_selection != nullptr) (void)m_selection->GetCount(&count);
        for (DWORD i = 0; i < count; ++i)
        {
            CComPtr<IShellItem> item;
            CComHeapPtr<WCHAR> path;
            if (SUCCEEDED(m_selection->GetItemAt(i, &item)) &&
                SUCCEEDED(item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &path)))
                m_arguments += QuoteArgument(path.m_pData) + L' ';
        }
        m_executed = true;
        return S_OK;
    }

    static std::wstring ReceiveArguments()
    {
        static CShellVerbServer server;
        CLSID clsid{};
        DWORD cookie = 0;
        if (FAILED(CLSIDFromString(wds::strShellVerbClsid, &clsid)) || FAILED(CoRegisterClassObject(clsid,
            static_cast<IClassFactory*>(&server), CLSCTX_LOCAL_SERVER, REGCLS_SINGLEUSE, &cookie))) return {};

        // Explorer executes as soon as the class is registered; stop waiting if it never does
        for (ULONGLONG now = GetTickCount64(), end = now + 30000; !server.m_executed && now < end;
            now = GetTickCount64())
        {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(end - now), QS_ALLINPUT);
            for (MSG msg; PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE);) DispatchMessage(&msg);
        }
        CoRevokeClassObject(cookie);
        return std::move(server.m_arguments);
    }
};

class CWinDirStatCommandLineInfo final
{
    std::wstring m_pendingFlag;
    std::wstring m_operationFlag;
    bool m_hasParsedParam = false;
    bool m_hasPathParam = false;
    bool m_malformedFlag = false;
    bool m_invalidPath = false;
    static constexpr std::wstring_view saveToFlag = L"saveto";
    static constexpr std::wstring_view saveDupesToFlag = L"savedupesto";
    static constexpr std::wstring_view savePermsToFlag = L"savepermsto";
    static constexpr std::wstring_view loadFromFlag = L"loadfrom";
    static constexpr std::wstring_view legacyUninstallFlag = L"legacyuninstall";
    std::wstring m_path;

public:
    CWinDirStatCommandLineInfo()
    {
        int argc = 0;
        const std::unique_ptr<wchar_t*, decltype(&LocalFree)> argv(CommandLineToArgvW(
            std::format(L"_ {}", CDirStatApp::Get()->m_lpCmdLine).c_str(), &argc), LocalFree);
        if (argv == nullptr) return;

        const std::span args(argv.get(), argc);
        for (const auto [i, rawParam] : std::views::enumerate(args.subspan(1)))
        {
            const wchar_t* param = rawParam;
            const bool saveDash = (m_pendingFlag == saveToFlag || m_pendingFlag == saveDupesToFlag ||
                m_pendingFlag == savePermsToFlag) && IsStdoutPath(param);
            const bool flag = !saveDash && (param[0] == L'-' || param[0] == L'/');
            if (flag) ++param;
            ParseParam(param, flag, std::cmp_equal(i + 1, args.size() - 1));
        }
    }

    bool HasMalformedCommandLine() const noexcept
    {
        return m_malformedFlag || !m_pendingFlag.empty() ||
            (m_operationFlag == loadFromFlag && m_hasPathParam);
    }
    bool HasInvalidPath() const noexcept { return m_invalidPath; }
    bool IsLegacyUninstallRequested() const noexcept { return m_operationFlag == legacyUninstallFlag; }
    const std::wstring& GetPath() const noexcept { return m_path; }

private:
    void ParseParam(const WCHAR* pszParam, const bool bFlag, const bool bLast)
    {
        const bool hadPriorParam = m_hasParsedParam;
        m_hasParsedParam = true;

        // Normalize string for parsing
        std::wstring param{ pszParam };
        TrimString(param, wds::chrDoubleQuote);
        TrimString(param, wds::chrBackslash, true);

        // If we have a pending flag, this non-flag param is its value
        if (!m_pendingFlag.empty() && !bFlag)
        {
            if (param.empty())
            {
                m_malformedFlag = true;
            }
            else if (m_pendingFlag == saveToFlag)
            {
                CDirStatApp::Get()->m_saveToPath = param;
            }
            else if (m_pendingFlag == saveDupesToFlag)
            {
                CDirStatApp::Get()->m_saveDupesToPath = param;
            }
            else if (m_pendingFlag == savePermsToFlag)
            {
                CDirStatApp::Get()->m_savePermsToPath = param;
            }
            else if (m_pendingFlag == loadFromFlag)
            {
                CDirStatApp::Get()->m_loadFromPath = param;
            }

            m_pendingFlag.clear();
            return;
        }

        // Handle any non-flags as paths
        if (!bFlag)
        {
            m_hasPathParam = true;
            if (param.empty())
            {
                m_invalidPath = true;
                m_malformedFlag = true;
                return;
            }
            for (const auto& paramSpilt : SplitString(param))
            {
                if (paramSpilt.empty())
                {
                    m_invalidPath = true;
                    continue;
                }

                // Remote targets are validated locally; network access belongs to scan workers.
                if (StorageSource::IsPath(paramSpilt))
                {
                    const auto target = StorageSource::Parse(paramSpilt);
                    if (!target) { m_invalidPath = true; continue; }
                    if (!m_path.empty()) m_path += wds::chrPipe;
                    m_path += target->ToString();
                    continue;
                }

                // Preserve valid MTP shell paths without filesystem normalization.
                if (FinderMtp::IsPath(paramSpilt) && FinderMtp::DoesFileExist(paramSpilt))
                {
                    if (!m_path.empty()) m_path += wds::chrPipe;
                    m_path += paramSpilt;
                    continue;
                }
                std::error_code ec;
                const std::wstring fullPath = std::filesystem::absolute(paramSpilt + L"\\", ec).wstring();
                if (!ec && FolderExists(fullPath))
                {
                    if (!m_path.empty()) m_path += wds::chrPipe;
                    m_path += fullPath;
                }
                else
                {
                    m_invalidPath = true;
                }
            }
            return;
        }

        // Handle flags
        // Value-taking flags require an immediate non-flag value.
        if (!m_pendingFlag.empty())
        {
            m_malformedFlag = true;
            return;
        }
        param = MakeLower(param);
        static constexpr std::array operationFlags{ saveToFlag, saveDupesToFlag, savePermsToFlag, loadFromFlag };
        if (std::ranges::contains(operationFlags, param))
        {
            if (!m_operationFlag.empty()) m_malformedFlag = true;
            else m_operationFlag = param;
            m_pendingFlag = param;
            if (bLast) m_malformedFlag = true;
        }
        else if (param == legacyUninstallFlag)
        {
            // Defer this destructive standalone action until parsing is validated.
            if (hadPriorParam || !bLast || !m_operationFlag.empty()) m_malformedFlag = true;
            else
            {
                m_operationFlag = param;
            }
        }
    }
};

bool CDirStatApp::InitInstance()
{
    // Restrict DLL search to System32 — prevents DLL hijacking from CWD or PATH
    if (const auto pSetDefaultDllDirectories = reinterpret_cast<decltype(&SetDefaultDllDirectories)>(
        GetProcAddress(GetModuleHandle(L"kernel32.dll"), "SetDefaultDllDirectories"));
        pSetDefaultDllDirectories && IsWindows8OrGreater())
    {
        pSetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    }

    // Load default language just to get bootstrapped
    Localization::LoadResource(MAKELANGID(LANG_ENGLISH, SUBLANG_NEUTRAL));

    // A portable executable creates its INI; other executables use an existing INI when available.
    SetPortableMode(true, !IsForcedPortableMode());

    COptions::LoadAppSettings();
    SetProcessPriority(COptions::ProcessPriority);

    // Set app to prefer dark mode
    DarkMode::SetAppDarkMode();

    // Initialize visual controls
    constexpr INITCOMMONCONTROLSEX ctrls = { sizeof(INITCOMMONCONTROLSEX) , ICC_STANDARD_CLASSES };
    (void)CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    (void)InitCommonControlsEx(&ctrls);

    // Initialize GDI Plus
    const Gdiplus::GdiplusStartupInput gdiplusStartupInput;
    ULONG_PTR gdiplusToken;
    Gdiplus::GdiplusStartup(&gdiplusToken, &gdiplusStartupInput, nullptr);

    // Explorer hands a multi-selection to one COM server process instead of starting one process per item
    static std::wstring shellArguments;
    if (_wcsicmp(m_lpCmdLine, L"-Embedding") == 0)
    {
        shellArguments = CShellVerbServer::ReceiveArguments();
        if (shellArguments.empty()) ExitProcess(1);
        m_lpCmdLine = shellArguments.data();
    }

    const CWinDirStatCommandLineInfo cmdInfo;
    if (cmdInfo.HasMalformedCommandLine()) ExitProcess(1);

    const bool hideApp = !m_saveToPath.empty() || !m_saveDupesToPath.empty() || !m_savePermsToPath.empty();
    const bool autoElevate = IsElevationAvailable() && COptions::AutoElevate && !COptions::ShowElevationPrompt;

    // Elevate non-interactive operations before rejecting protected paths or applying changes.
    // A relaunch cannot inherit standard output, so a dash save continues without elevating.
    const bool saveToStdout = IsStdoutPath(m_saveToPath) || IsStdoutPath(m_saveDupesToPath) || IsStdoutPath(m_savePermsToPath);
    if (autoElevate && ((hideApp && !saveToStdout) || cmdInfo.IsLegacyUninstallRequested()))
        RunElevated(m_lpCmdLine, hideApp);

    if (cmdInfo.IsLegacyUninstallRequested())
    {
        LegacyUninstall();
        // Terminate even if cleanup returned early.
        ExitProcess(0);
    }

    // Check if we should hide the app window
    if (hideApp && (cmdInfo.GetPath().empty() || cmdInfo.HasInvalidPath())) ExitProcess(1);
    if (hideApp) m_nCmdShow = SW_HIDE;

    if (hideApp) COptions::ScanForDuplicates = !m_saveDupesToPath.empty();

    m_model = std::make_unique<CWinDirStatModel>();

    m_mainFrame = std::make_unique<CMainFrame>();
    m_pMainWnd = m_mainFrame.get();
    if (!m_mainFrame->CreateFromResource(IDR_MAINFRAME))
    {
        m_pMainWnd = nullptr;
        m_mainFrame.reset();
        return false;
    }

    CWinDirStatModel::Get()->ResetScan();

    // Keep the main window hidden while a zero-size foreground owner hosts UAC.
    SmartPointer elevationOwner(DestroyWindow, HWND{});
    if (autoElevate && !hideApp)
    {
        const CRect rect = m_pMainWnd->GetWindowRect();
        elevationOwner = CreateWindowEx(WS_EX_TOOLWINDOW, WC_STATIC, nullptr, WS_POPUP | WS_VISIBLE,
            (rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2,
            0, 0, nullptr, nullptr, GetAppInstance(), nullptr);
        if (elevationOwner != nullptr)
        {
            ::SetForegroundWindow(elevationOwner);
            RunElevated(m_lpCmdLine);
        }
    }

    CMainFrame::Get()->InitialShowWindow();
    m_pMainWnd->ShowWindow(m_nCmdShow);
    m_pMainWnd->Invalidate();
    m_pMainWnd->UpdateWindow();

    // When called by setup.exe, WinDirStat remained in the
    // background, so force it to the foreground
    if (!hideApp)
    {
        m_pMainWnd->BringWindowToTop();
        m_pMainWnd->SetForegroundWindow();

        // Fall back to the main window if the temporary UAC owner could not be created.
        if (autoElevate && elevationOwner == nullptr) RunElevated(m_lpCmdLine);
    }

    // Attempt to enable backup / restore privileges if running as admin
    if (COptions::UseBackupRestore && !EnableReadPrivileges())
    {
        VTRACE(L"Failed to enable additional privileges.");
    }

    // Enable reading of reparse data for cloud links
    CHAR(WINAPI * RtlSetProcessPlaceholderCompatibilityMode) (CHAR Mode) =
        reinterpret_cast<decltype(RtlSetProcessPlaceholderCompatibilityMode)>(
            static_cast<LPVOID>(GetProcAddress(GetModuleHandle(L"ntdll.dll"), "RtlSetProcessPlaceholderCompatibilityMode")));
    if (RtlSetProcessPlaceholderCompatibilityMode != nullptr)
    {
        constexpr CHAR PHCM_EXPOSE_PLACEHOLDERS = 2;
        RtlSetProcessPlaceholderCompatibilityMode(PHCM_EXPOSE_PLACEHOLDERS);
    }

    // Allow user to elevate if desired
    if (IsElevationAvailable() && COptions::ShowElevationPrompt && !hideApp)
    {
        const auto [nID, isChecked] = CMessageBoxDlg::Show(Localization::Lookup(IDS_ELEVATION_QUESTION),
            Localization::Lookup(IDS_DONT_SHOW_AGAIN),false, MB_YESNO | MB_ICONQUESTION, m_pMainWnd);

        COptions::ShowElevationPrompt = !isChecked;
        if (isChecked) COptions::AutoElevate = (nID == IDYES); // Remember the user's choice if the checkbox is checked

        if (nID == IDYES)
        {
            RunElevated(m_lpCmdLine);
        }
    }

    // Load results if specified via command line
    if (!m_loadFromPath.empty())
    {
        if (CItem* newroot = LoadResults(m_loadFromPath); newroot != nullptr)
        {
            CWinDirStatModel::Get()->OpenLoadedScan(newroot);
        }
        return true;
    }

    // Reject unsupported quiet roots instead of leaving a hidden process idle.
    if (cmdInfo.GetPath().empty())
    {
        OnSelectScanRoots();
    }
    else if (!CWinDirStatModel::Get()->StartScan(cmdInfo.GetPath()))
    {
        if (hideApp) ExitProcess(1);
        OnSelectScanRoots();
    }

    return true;
}

bool CDirStatApp::IsIdleMessage(const MSG* pMsg) const noexcept
{
    // Treat WM_TIMER as an idle message to prevent excessive OnIdle calls
    // The timer is used for UI updates and should not trigger idle processing
    return pMsg->message != WM_TIMER && CWinApp::IsIdleMessage(pMsg);
}

bool CDirStatApp::IsQuietSave() const noexcept
{
    return
        !m_saveToPath.empty() ||
        !m_saveDupesToPath.empty() ||
        !m_savePermsToPath.empty();
}

bool CDirStatApp::IsStdout() const noexcept
{
    return
        IsStdoutPath(CDirStatApp::Get()->GetSaveToPath()) ||
        IsStdoutPath(CDirStatApp::Get()->GetSaveDupesToPath()) ||
        IsStdoutPath(CDirStatApp::Get()->GetSavePermsToPath());;
}

void CDirStatApp::OnAppAbout()
{
    CAboutDlg().ShowModal();
}

void CDirStatApp::OnSelectScanRoots()
{
    CopyAllDriveMappings();

    if (CSelectDrivesDlg dlg; IDOK == dlg.ShowModal())
    {
        const std::wstring path = JoinString(dlg.GetSelectedItems());
        CWinDirStatModel::Get()->StartScan(path);
    }
}

void CDirStatApp::OnSelectCloudRoot()
{
    if (CSelectCloudDlg dlg; IDOK == dlg.ShowModal())
    {
        CWinDirStatModel::Get()->StartScan(dlg.GetSelectedPath());
    }
}

void CDirStatApp::OnUpdateRunElevated(CCmdUI* pCmdUI)
{
    pCmdUI->Enable(!IsElevationActive());
}

void CDirStatApp::OnRunElevated()
{
    const std::wstring& pathSpec = CWinDirStatModel::Get()->GetScanPathSpec();
    RunElevated(pathSpec.empty() ? std::wstring{} : QuoteArgument(pathSpec));
}

void CDirStatApp::OnFilter()
{
    const bool restart = CSettingsSheet::ShowSettings(1); // 1 = Filtering tab
    if (restart) RestartApplication();
}

void CDirStatApp::LaunchHelp()
{
    ShellExecute(GetMainWindowHandle(), L"open", Localization::LookupNeutral(IDS_URL_HELP).c_str(),
        nullptr, nullptr, SW_SHOWNORMAL);
}

void CDirStatApp::OnHelpManual()
{
    LaunchHelp();
}

void CDirStatApp::OnReportBug()
{
    ShellExecute(GetMainWindowHandle(), L"open", Localization::LookupNeutral(IDS_URL_REPORT_BUG).c_str(),
        nullptr, nullptr, SW_SHOWNORMAL);
}

void CDirStatApp::LegacyUninstall()
{
    namespace fs = std::filesystem;
    std::error_code ec;

    // Kill WinDirStat processes based on executable name
    if (const SmartPointer snap(CloseHandle, CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)); snap.IsValid())
    {
        const std::wstring exeName = wds::strWinDirStat;
        PROCESSENTRY32W pe{ .dwSize = sizeof(pe) };
        for (bool hasProcess = Process32First(snap, &pe); hasProcess; hasProcess = Process32Next(snap, &pe))
        {
            if (_wcsnicmp(pe.szExeFile, exeName.c_str(), exeName.size()) != 0 ||
                pe.th32ProcessID == GetCurrentProcessId()) continue;

            SmartPointer h(CloseHandle, OpenProcess(PROCESS_TERMINATE, false, pe.th32ProcessID));
            if (h.IsValid()) TerminateProcess(h, 0);
        }
    }

    // Collect all registry keys from HKLM and HKU
    struct RegInfo { HKEY rootKey; std::wstring subKey; };
    std::vector<RegInfo> regKeys;

    // Add HKLM key
    regKeys.push_back({ HKEY_LOCAL_MACHINE, wds::strUninstall });

    // Add HKU keys for all users
    if (CRegKey key; key.Open(HKEY_USERS, nullptr, KEY_ENUMERATE_SUB_KEYS) == ERROR_SUCCESS)
    {
        std::array<WCHAR, SECURITY_MAX_SID_STRING_CHARACTERS> sidName;
        for (DWORD sidSize = static_cast<DWORD>(sidName.size()), i = 0;
            key.EnumKey(i, sidName.data(), &sidSize) == ERROR_SUCCESS;
            i++, sidSize = static_cast<DWORD>(sidName.size()))
        {
            regKeys.push_back({ HKEY_USERS, std::wstring(sidName.data()) + L"\\" + wds::strUninstall });
        }
    }

    // Process all registry keys - query InstallLocation, clean up files, and delete registry keys
    for (const auto& regInfo : regKeys)
    {
        CRegKey key;
        if (key.Open(regInfo.rootKey, regInfo.subKey.c_str(), KEY_READ) != ERROR_SUCCESS) continue;

        // Query InstallLocation
        std::array<WCHAR, MAX_PATH> installPath;
        ULONG size = static_cast<ULONG>(installPath.size());
        if (key.QueryStringValue(L"InstallLocation", installPath.data(), &size) == ERROR_SUCCESS)
        {
            // Clean up installation directory
            if (fs::path dir(installPath.data()); fs::exists(dir))
            {
                for (auto& file : fs::directory_iterator(dir, ec))
                {
                    auto fname = MakeLower(file.path().filename().wstring());
                    if (fname.starts_with(L"wdsh") || fname.starts_with(L"wdsr") ||
                        fname.starts_with(L"windirstat") || fname == L"uninstall.exe")
                    {
                        fs::remove(file, ec);
                    }
                }
                if (fs::is_empty(dir, ec)) fs::remove(dir, ec);
            }
        }

        // Delete registry key
        SHDeleteKey(regInfo.rootKey, regInfo.subKey.c_str());
    }

    // Remove shortcuts and start menu items for all users
    constexpr auto startMenuLocation = L"Microsoft\\Windows\\Start Menu\\Programs\\WinDirStat";
    CComHeapPtr<wchar_t> usersPath;
    if (SHGetKnownFolderPath(FOLDERID_UserProfiles, 0, nullptr, &usersPath) != S_OK) return;
    if (const fs::path usersDir(static_cast<LPWSTR>(usersPath)); fs::exists(usersDir, ec))
    {
        for (auto& userDir : fs::directory_iterator(usersDir, ec))
        {
            if (!userDir.is_directory()) continue;

            fs::remove(userDir.path() / L"Desktop\\WinDirStat.lnk", ec);
            fs::remove_all(userDir.path() / L"AppData\\Roaming" / startMenuLocation, ec);
        }
    }

    // Remove ProgramData start menu items
    std::array<WCHAR, MAX_PATH> programData;
    if (SHGetFolderPath(nullptr, CSIDL_COMMON_APPDATA, nullptr, 0, programData.data()) != S_OK) return;
    fs::remove_all(fs::path(programData.data()) / startMenuLocation, ec);
    ExitProcess(0);
}
