// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "SelectDrivesDlg.h"
#include "PageShared.h"
#include "AboutDlg.h"
#include "CsvLoader.h"
#include "Filtering.h"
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
    auto* app = CDirStatApp::Get();
    if (!app->InitInstance(lpCmdLine, nShowCmd)) return 1;

    // Refresh toolbar commands once when the message queue drains after input.
    auto* frame = app->GetMainFrame();
    bool updateCommands = true;
    MSG message{};
    for (;;)
    {
        if (updateCommands && !PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE))
        {
            frame->UpdateToolBarCommands();
            updateCommands = false;
        }

        const int result = GetMessageW(&message, nullptr, 0, 0);
        if (result <= 0) return result < 0 ? -1 : static_cast<int>(message.wParam);
        if (!PreTranslateWindowTree(frame->Handle(), &message))
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (message.message != WM_TIMER && message.message != WM_MOUSEMOVE && message.message != WM_NCMOUSEMOVE &&
            message.message != WM_PAINT && message.message != 0x0118 /* WM_SYSTIMER */)
            updateCommands = true;
    }
}

CWnd* GetMainWindow()
{
    auto* frame = CMainFrame::Get();
    return frame && frame->Handle() ? frame : nullptr;
}

HWND GetMainWindowHandle() noexcept
{
    const auto* frame = CMainFrame::Get();
    return frame ? frame->Handle() : nullptr;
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
        // Reset only the active preference store.
        if (InPortableMode())
        {
            DeleteFile(GetAppFileName(L"ini").c_str());
            SetPortableMode(true);
        }
        else
        {
            RegDeleteTree(HKEY_CURRENT_USER, L"Software\\WinDirStat");
        }
    }

    // Suspend a normal restart until the current window has saved its settings.
    const auto executable = GetAppFileName();
    STARTUPINFO si{ .cb = sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (!CreateProcess(executable.c_str(), nullptr, nullptr, nullptr, false,
        resetPreferences ? 0 : CREATE_SUSPENDED, nullptr, nullptr, &si, &pi))
    {
        DisplayError(Localization::Format(IDS_PROCESS_FAILEDss, executable, TranslateError()));
        return;
    }

    AllowSetForegroundWindow(pi.dwProcessId);

    // Avoid saving over freshly reset preferences.
    if (resetPreferences) ExitProcess(0);

    // Close synchronously so column widths and other settings are saved before the new instance resumes.
    (void)CMainFrame::Get()->SendMessage(WM_CLOSE);

    if (ResumeThread(pi.hThread) != 1) VTRACE(L"ResumeThread() didn't return 1");

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
}

std::tuple<ULONGLONG, ULONGLONG> CDirStatApp::GetFreeDiskSpace(const std::wstring& rootPath)
{
    ULARGE_INTEGER total{};
    ULARGE_INTEGER freeBytes{};

    if (GetDiskFreeSpaceEx(rootPath.c_str(), nullptr, &total, &freeBytes) == 0)
    {
        VTRACE(L"GetDiskFreeSpaceEx({}) failed.", rootPath.c_str());
    }

    assert(freeBytes.QuadPart <= total.QuadPart);
    return { total.QuadPart, freeBytes.QuadPart };
}

bool CDirStatApp::IsFollowingAllowed(const DWORD reparseTag) const
{
    switch (reparseTag)
    {
        case IO_REPARSE_TAG_MOUNT_POINT:    return !COptions::ExcludeVolumeMountPoints;
        case IO_REPARSE_TAG_SYMLINK:        return !COptions::ExcludeSymbolicLinksDirectory;
        case IO_REPARSE_TAG_JUNCTION_POINT: return !COptions::ExcludeJunctions;
        default:                            return true;
    }
}

// Explorer stores optional colors for compressed and encrypted items.
COLORREF CDirStatApp::GetAlternativeColor(const COLORREF fallback, const wchar_t* valueName) const
{
    // Open the explorer key
    CRegKey key;
    if (key.Open(HKEY_CURRENT_USER, wds::strExplorerKey, KEY_READ) != ERROR_SUCCESS) return fallback;

    // Only accept a complete binary color value.
    COLORREF color{};
    DWORD bytes = sizeof(color);
    return key.QueryBinaryValue(valueName, &color, &bytes) == ERROR_SUCCESS && bytes == sizeof(color) ?
        color : fallback;
}

std::wstring CDirStatApp::GetCurrentProcessMemoryInfo()
{
    // Fetch current working set
    PROCESS_MEMORY_COUNTERS pmc = { .cb = sizeof(pmc) };
    if (!::GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) return {};

    return Localization::Format(IDS_RAMUSAGEs, FormatBytes(pmc.WorkingSetSize));
}

bool CDirStatApp::IsForcedPortableMode()
{
    static const bool isForced = [] {
        const auto name = GetAppFileName();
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
        // Startup can require an existing INI. Explicitly enabling portable mode may create one.
        const SmartPointer iniHandle(CloseHandle, CreateFile(ini.c_str(), GENERIC_WRITE | GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, onlyOpen ? OPEN_EXISTING : OPEN_ALWAYS, 0, nullptr));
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

    // A missing file also leaves registry storage active.
    if (DeleteFile(ini.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND)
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
        server.m_selection.Release();
        return std::move(server.m_arguments);
    }
};

struct LaunchOptions
{
    std::wstring targets;
    bool invalidPath = false;
    bool legacyUninstall = false;

    bool Parse(const wchar_t* commandLine, CDirStatApp::ReportCommand& report)
    {
        int argc = 0;
        const std::unique_ptr<wchar_t*, decltype(&LocalFree)> argv(CommandLineToArgvW(
            std::format(L"_ {}", commandLine).c_str(), &argc), LocalFree);
        if (!argv) return false;

        for (int i = 1; i < argc; ++i)
        {
            std::wstring param = argv.get()[i];
            if (param.starts_with(L'-') || param.starts_with(L'/'))
            {
                // A single report command consumes its filename immediately.
                if (report.id) return false;
                const auto flag = MakeLower(param.substr(1));
                if (flag == L"legacyuninstall")
                {
                    legacyUninstall = true;
                    return argc == 2;
                }
                if (flag == L"saveto") report.id = ID_SAVE_RESULTS;
                else if (flag == L"savedupesto") report.id = ID_SAVE_DUPLICATES;
                else if (flag == L"savepermsto") report.id = ID_SAVE_PERMISSIONS;
                else if (flag == L"loadfrom") report.id = ID_LOAD_RESULTS;
                else return false;

                // Preserve the destination verbatim. Only export commands accept stdout.
                if (++i == argc) return false;
                report.path = argv.get()[i];
                if (report.path.empty() || report.path.starts_with(L'/') ||
                    (report.path.starts_with(L'-') && !(report.IsExport() && report.path == L"-"))) return false;
                continue;
            }

            // Validate remote syntax locally and preserve the shell identity of MTP targets.
            TrimString(param, wds::chrDoubleQuote);
            TrimString(param, wds::chrBackslash, true);
            if (param.empty()) return false;
            for (auto& path : SplitString(param, wds::chrPipe, false))
            {
                if (path.empty()) { invalidPath = true; continue; }
                if (StorageSource::IsPath(path))
                {
                    const auto target = StorageSource::Parse(path);
                    if (!target) { invalidPath = true; continue; }
                    path = target->ToString();
                }
                else if (!FinderMtp::IsPath(path) || !FinderMtp::DoesFileExist(path))
                {
                    auto roots = NormalizeScanPaths(path);
                    if (roots.size() != 1 || !FolderExists(roots.front())) { invalidPath = true; continue; }
                    path = std::move(roots.front());
                }

                if (targets.empty()) targets = std::move(path);
                else targets.append(1, wds::chrPipe).append(path);
            }
        }
        return report.id != ID_LOAD_RESULTS || (targets.empty() && !invalidPath);
    }
};

bool CDirStatApp::InitInstance(const wchar_t* commandLine, const int showCommand)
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
    std::wstring shellArguments;
    if (_wcsicmp(commandLine, L"-Embedding") == 0)
    {
        shellArguments = CShellVerbServer::ReceiveArguments();
        if (shellArguments.empty()) ExitProcess(1);
        commandLine = shellArguments.data();
    }

    LaunchOptions options;
    if (!options.Parse(commandLine, m_report)) ExitProcess(1);

    const bool hideApp = m_report.IsExport();
    const bool autoElevate = IsElevationAvailable() && COptions::AutoElevate && !COptions::ShowElevationPrompt;

    // Elevate non-interactive operations before rejecting protected paths or applying changes.
    // A relaunch cannot inherit standard output, so a dash save continues without elevating.
    if (autoElevate && ((hideApp && m_report.path != L"-") || options.legacyUninstall))
        RunElevated(commandLine, hideApp);

    if (options.legacyUninstall)
    {
        LegacyUninstall();
        // Terminate even if cleanup returned early.
        ExitProcess(0);
    }

    // An unattended export must never prompt or silently omit a malformed filter.
    if (const auto invalid = CFiltering::CompileFilters(); !invalid.empty())
    {
        if (hideApp) ExitProcess(1);
        DisplayError(Localization::Lookup(IDS_PAGE_FILTERING_INVALID_FILTER) + L" " + invalid);
    }

    // A quiet export requires valid targets. Only a duplicate report needs duplicate detection.
    if (hideApp)
    {
        if (options.targets.empty() || options.invalidPath) ExitProcess(1);
        COptions::ScanForDuplicates = m_report.id == ID_SAVE_DUPLICATES;
    }

    m_model = std::make_unique<CWinDirStatModel>();

    m_mainFrame = std::make_unique<CMainFrame>();
    if (!m_mainFrame->Create())
    {
        m_mainFrame.reset();
        return false;
    }

    m_model->ResetScan();

    // Keep the main window hidden while a zero-size foreground owner hosts UAC.
    SmartPointer elevationOwner(DestroyWindow, HWND{});
    if (autoElevate && !hideApp)
    {
        const CRect rect = m_mainFrame->GetWindowRect();
        elevationOwner = CreateWindowEx(WS_EX_TOOLWINDOW, WC_STATIC, nullptr, WS_POPUP | WS_VISIBLE,
            (rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2,
            0, 0, nullptr, nullptr, GetAppInstance(), nullptr);
        if (elevationOwner != nullptr)
        {
            ::SetForegroundWindow(elevationOwner);
            RunElevated(commandLine);
        }
    }

    m_mainFrame->InitialShowWindow();
    m_mainFrame->ShowWindow(hideApp ? SW_HIDE : showCommand);
    m_mainFrame->Invalidate();
    m_mainFrame->UpdateWindow();

    // Bring interactive launches to the foreground, including launches from setup.
    if (!hideApp)
    {
        m_mainFrame->BringWindowToTop();
        m_mainFrame->SetForegroundWindow();

        // Fall back to the main window if the temporary UAC owner could not be created.
        if (autoElevate && elevationOwner == nullptr) RunElevated(commandLine);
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
    if (!hideApp && COptions::ShowElevationPrompt && IsElevationAvailable())
    {
        const auto [nID, isChecked] = CMessageBoxDlg::Show(Localization::Lookup(IDS_ELEVATION_QUESTION),
            Localization::Lookup(IDS_DONT_SHOW_AGAIN),false, MB_YESNO | MB_ICONQUESTION, m_mainFrame.get());

        if (!m_mainFrame || !m_mainFrame->Handle()) return false;

        COptions::ShowElevationPrompt = !isChecked;
        if (isChecked) COptions::AutoElevate = (nID == IDYES); // Remember the user's choice if the checkbox is checked

        if (nID == IDYES)
        {
            RunElevated(commandLine);
        }
    }

    // Load results if specified via command line
    if (m_report.id == ID_LOAD_RESULTS)
    {
        if (auto* root = LoadResults(m_report.path)) m_model->OpenLoadedScan(root);
        return true;
    }

    // Fall back to the picker only for interactive scans.
    if (options.targets.empty() || !m_model->StartScan(options.targets))
    {
        if (hideApp) ExitProcess(1);
        OnSelectScanRoots();
    }

    return true;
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
        m_model->StartScan(JoinString(dlg.GetSelectedItems()));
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
    if (CSettingsSheet::ShowSettings(1)) RestartApplication(); // Filtering tab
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

    // Check both installer architectures, including when setup is running as a 32-bit process.
    for (const auto& regInfo : regKeys)
    for (const REGSAM view : { KEY_WOW64_32KEY, KEY_WOW64_64KEY })
    {
        CRegKey key;
        if (key.Open(regInfo.rootKey, regInfo.subKey.c_str(), KEY_READ | KEY_WRITE | DELETE | view) != ERROR_SUCCESS)
            continue;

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

        // Remove the entry and its children from the same registry view.
        RegDeleteTreeW(key, nullptr);
        key.Close();
        RegDeleteKeyExW(regInfo.rootKey, regInfo.subKey.c_str(), view, 0);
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
