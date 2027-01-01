// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "FinderBasic.h"

#pragma comment(lib,"ntdll.lib")

using NtQueryDirectoryFileFn = NTSTATUS(WINAPI*)(HANDLE, HANDLE, PVOID, PVOID, PIO_STATUS_BLOCK, PVOID,
    ULONG, FILE_INFORMATION_CLASS, BOOLEAN, PUNICODE_STRING, BOOLEAN);
static const auto NtQueryDirectoryFile = reinterpret_cast<NtQueryDirectoryFileFn>(
    GetProcAddress(GetModuleHandle(L"ntdll.dll"), "NtQueryDirectoryFile"));

bool FinderBasic::FindNext()
{
    // Only the first record and the end of a batch need a directory query.
    const bool firstRun = m_currentInfo == nullptr;
    if (firstRun || m_currentInfo->NextEntryOffset == 0)
    {
        UNICODE_STRING uSearch
        {
            .Length = static_cast<USHORT>(m_search.size() * sizeof(WCHAR)),
            .MaximumLength = static_cast<USHORT>((m_search.size() + 1) * sizeof(WCHAR)),
            .Buffer = m_search.data()
        };

        // Bound the directory buffer retained by each scan worker, including single-file lookups.
        constexpr auto LOCAL_BUFFER_SIZE = static_cast<ULONG>(128 * wds::Ki);
        constexpr auto REMOTE_BUFFER_SIZE = static_cast<ULONG>(64 * wds::Ki);
        thread_local std::vector<LARGE_INTEGER> directoryInfo(LOCAL_BUFFER_SIZE / sizeof(LARGE_INTEGER));
        constexpr auto FileFullDirectoryInformation = static_cast<FILE_INFORMATION_CLASS>(2);
        constexpr auto FileIdFullDirectoryInformation = static_cast<FILE_INFORMATION_CLASS>(38);
        IO_STATUS_BLOCK IoStatusBlock{};

        const auto queryDirectory = [&](const FILE_INFORMATION_CLASS infoClass)
        {
            const ULONG bufferSize = m_context->IsRemoteVolume ? REMOTE_BUFFER_SIZE : LOCAL_BUFFER_SIZE;
            return NtQueryDirectoryFile(m_handle, nullptr, nullptr, nullptr, &IoStatusBlock,
                directoryInfo.data(), bufferSize, infoClass, false, uSearch.Length ? &uSearch : nullptr, firstRun);
        };
        std::call_once(m_context->InitOnce, [&]
        {
            // Some network redirectors reject directory queries larger than 64 KiB.
            m_context->IsRemoteVolume = m_isUncPath || (m_base.size() >= 3 && m_base[1] == L':' && m_base[2] == L'\\' &&
                GetDriveType(m_base.substr(0, 3).c_str()) == DRIVE_REMOTE);

            FILE_REMOTE_PROTOCOL_INFO protocolInfo = {};
            if (m_context->IsRemoteVolume &&
                GetFileInformationByHandleEx(m_handle, FileRemoteProtocolInfo,
                    &protocolInfo, sizeof(protocolInfo)) && protocolInfo.Protocol == WNNC_NET_9P)
            {
                ULARGE_INTEGER volumeCapacity;
                const std::wstring& rootPath = m_context->RootPath.empty() ? m_base : m_context->RootPath;
                if (GetDiskFreeSpaceEx(rootPath.c_str(), nullptr, &volumeCapacity, nullptr))
                    m_context->VolumeCapacity = volumeCapacity.QuadPart;
            }

            if (!m_isUncPath)
            {
                // Only an unsupported information class disables file IDs for the volume.
                m_context->SupportsFileId = true;

                DWORD sectorsPerCluster, bytesPerSector, numberOfFreeClusters, totalNumberOfClusters;
                if (GetDiskFreeSpace(m_base.c_str(), &sectorsPerCluster, &bytesPerSector,
                    &numberOfFreeClusters, &totalNumberOfClusters))
                {
                    m_context->ClusterSize = sectorsPerCluster * bytesPerSector;
                }
            }
        });

        constexpr NTSTATUS STATUS_INVALID_INFO_CLASS = static_cast<NTSTATUS>(0xC0000003L);
        constexpr NTSTATUS STATUS_NOT_SUPPORTED = static_cast<NTSTATUS>(0xC00000BBL);

        // Another finder can change the volume preference while this buffer is being consumed.
        m_bufferHasFileId = m_context->SupportsFileId;
        NTSTATUS status = queryDirectory(
            m_bufferHasFileId ? FileIdFullDirectoryInformation : FileFullDirectoryInformation);

        if (status == STATUS_INVALID_PARAMETER || status == STATUS_INVALID_INFO_CLASS || status == STATUS_NOT_SUPPORTED)
        {
            m_context->SupportsFileId = false;
            m_bufferHasFileId = false;
            status = queryDirectory(FileFullDirectoryInformation);
        }

        // Distinguish an exhausted directory from a failed or incomplete enumeration.
        if (status != 0 || IoStatusBlock.Information == 0)
        {
            const DWORD error = status != 0 ? RtlNtStatusToDosError(status) : ERROR_INVALID_DATA;
            if ((error == ERROR_NO_MORE_FILES || error == ERROR_FILE_NOT_FOUND) && (!m_statMode || m_published))
                m_result = { ScanOutcome::Complete, {} };
            else SetError(error == ERROR_NO_MORE_FILES ? ERROR_FILE_NOT_FOUND : error);
            return false;
        }
        m_currentInfo = std::assume_aligned<8>(reinterpret_cast<FILE_DIR_INFORMATION*>(directoryInfo.data()));
    }
    else
    {
        const auto next = ByteOffset<FILE_DIR_INFORMATION>(m_currentInfo, m_currentInfo->NextEntryOffset);
        m_currentInfo = std::assume_aligned<8>(next);
    }

    // Materialize the extended path only when a record needs an additional filesystem query.
    {
        std::optional<std::wstring> filePathLong;
        const auto GetFilePathLongCached = [&]() -> const std::wstring&
        {
            if (!filePathLong) filePathLong = GetFilePathLong();
            return *filePathLong;
        };

        // FileNameLength counts bytes and can include a trailing terminator on some filesystems.
        const auto* name = m_bufferHasFileId ? m_currentInfo->IdInfo.FileName : m_currentInfo->StandardInfo.FileName;
        size_t length = m_currentInfo->FileNameLength / sizeof(*name);
        if (length && name[length - 1] == L'\0') --length;
        m_name.assign(name, length);

        // The first dot entry describes the target. Prefer the original reparse point's attributes.
        if (firstRun)
        {
            if (m_name == L".") m_currentInfo->FileAttributes = m_initialAttributes;

            // Query the path when the caller had no usable attributes.
            if (m_currentInfo->FileAttributes == INVALID_FILE_ATTRIBUTES)
            {
                std::wstring initialPath = GetFilePathLongCached();
                if (m_name == L"." || m_name == L"..") initialPath.pop_back();
                m_currentInfo->FileAttributes = GetFileAttributes(initialPath.c_str());
            }
        }

        // Handle reparse points
        m_reparseTag = (m_currentInfo->FileAttributes != INVALID_FILE_ATTRIBUTES &&
            m_currentInfo->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ?
            m_currentInfo->ReparsePointTag : 0;

        // WOF files can omit the compressed attribute even when their contents are compressed.
        if (m_reparseTag == IO_REPARSE_TAG_WOF) m_currentInfo->FileAttributes |= FILE_ATTRIBUTE_COMPRESSED;

        // Mount points and junctions share a tag. The substitute path distinguishes them for filtering.
        if (m_reparseTag == IO_REPARSE_TAG_MOUNT_POINT && IsDirectory() &&
            m_name != L"." && m_name != L"..")
        {
            if (const SmartPointer handle(CloseHandle, CreateFile(GetFilePathLongCached().c_str(),
                FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                handle != INVALID_HANDLE_VALUE)
            {
                DWORD returned = 0;
                if (const auto buf = std::make_unique<std::array<BYTE, MAXIMUM_REPARSE_DATA_BUFFER_SIZE>>();
                    DeviceIoControl(handle, FSCTL_GET_REPARSE_POINT, nullptr, 0,
                        buf->data(), static_cast<DWORD>(buf->size()), &returned, nullptr))
                {
                    if (auto& rp = *reinterpret_cast<REPARSE_DATA_BUFFER*>(buf->data()); IsJunction(rp))
                        m_reparseTag = IO_REPARSE_TAG_JUNCTION_POINT;
                }
            }
        }

        // The WSL 9P redirector can replace a valid zero allocation with the logical
        // size. Drop impossible values, querying the current mount only when the cached
        // root capacity is exceeded. Zero-capacity filesystems have no disk-backed size.
        const auto allocation = m_currentInfo->AllocationSize.QuadPart;
        if (m_context->VolumeCapacity && !IsDirectory() && allocation > 0 &&
            static_cast<ULONGLONG>(allocation) > *m_context->VolumeCapacity)
        {
            if (!m_baseCapacityQueried)
            {
                m_baseCapacityQueried = true;
                if (*m_context->VolumeCapacity == 0) m_baseCapacity = 0;
                else
                {
                    ULARGE_INTEGER baseCapacity;
                    if (GetDiskFreeSpaceEx(m_base.c_str(), nullptr, &baseCapacity, nullptr))
                        m_baseCapacity = baseCapacity.QuadPart;
                }
            }
            if (m_baseCapacity && static_cast<ULONGLONG>(allocation) > *m_baseCapacity)
            {
                m_currentInfo->AllocationSize.QuadPart = 0;
                if (*m_baseCapacity == 0) m_currentInfo->EndOfFile.QuadPart = 0;
            }
        }

        // Offline cloud placeholders report their locally allocated ranges in the directory entry.
        const DWORD attributes = m_currentInfo->FileAttributes;
        constexpr DWORD offlineFlags = FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
        const bool offlineCloudFile = (attributes & offlineFlags) == offlineFlags &&
            (m_reparseTag & ~IO_REPARSE_TAG_CLOUD_MASK) == IO_REPARSE_TAG_CLOUD;

        // Avoid compression queries on UNC redirectors that may block on unsupported requests.
        if (!m_isUncPath && attributes != INVALID_FILE_ATTRIBUTES && !IsDirectory() &&
            m_currentInfo->AllocationSize.QuadPart == 0 && !offlineCloudFile &&
            (m_currentInfo->EndOfFile.QuadPart > m_context->ClusterSize ||
            (attributes & (FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_COMPRESSED)) != 0))
        {
            DWORD highPart;
            if (const DWORD lowPart = GetCompressedFileSize(GetFilePathLongCached().c_str(), &highPart);
                lowPart != INVALID_FILE_SIZE || GetLastError() == NO_ERROR)
            {
                m_currentInfo->AllocationSize.LowPart = lowPart;
                m_currentInfo->AllocationSize.HighPart = static_cast<LONG>(highPart);
            }
        }

        // Query the logical length only when the record reports allocated bytes but no contents.
        if (m_currentInfo->EndOfFile.QuadPart == 0 && m_currentInfo->AllocationSize.QuadPart != 0)
        {
            const SmartPointer handle(CloseHandle, CreateFile(GetFilePathLongCached().c_str(), FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));

            if (handle != INVALID_HANDLE_VALUE) GetFileSizeEx(handle, &m_currentInfo->EndOfFile);
        }
    }

    if (!m_statMode && (m_name == L"." || m_name == L"..")) return FindNext();
    m_published = true;
    if (m_statMode) m_result = { ScanOutcome::Complete, {} };
    return true;
}

void FinderBasic::SetError(const DWORD error)
{
    const bool missing = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    const auto failure = missing ? ScanOutcome::Missing : ScanOutcome::EnumerationError;
    m_result = { m_published ? ScanOutcome::Partial : failure, m_base + m_search + L": " + TranslateError(error) };
}

bool FinderBasic::FindFile(const CItem* item)
{
    return FindFile(item->GetPath(), {}, item->GetAttributes());
}

bool FinderBasic::FindFile(const std::wstring& folder, const std::wstring_view name, const DWORD attr)
{
    // Reset per-directory state while retaining the shared volume capabilities.
    m_initialAttributes = attr;
    m_currentInfo = nullptr;
    m_reparseTag = 0;
    m_baseCapacity.reset();
    m_baseCapacityQueried = false;
    m_published = false;
    m_result = {};

    // A metadata lookup can supply the full path or a separate folder and filename.
    if (m_statMode && name.empty())
    {
        const std::filesystem::path path(folder);
        m_base = path.parent_path().native();
        m_search = path.filename().native();
    }
    else
    {
        m_base = folder;
        m_search = name;
    }

    // Normalize display paths before deriving the native path for NtOpenFile.
    if (m_base.starts_with(s_longUNCPath)) m_base.replace(0, s_longUNCPath.size(), L"\\\\");
    else if (m_base.starts_with(s_longPath)) m_base.erase(0, s_longPath.length());

    if (!m_base.ends_with(L'\\')) m_base += L'\\';

    // Keep the Win32 base for display and use the NT namespace only when opening the directory.
    m_isUncPath = m_base.starts_with(L"\\\\");
    if (m_isUncPath) m_baseNt.assign(s_dosUNCPath).append(m_base, 2);
    else if ((m_base.size() >= 3 && m_base[1] == L':' && m_base[2] == L'\\') ||
        m_base.starts_with(L"Volume{")) m_baseNt.assign(s_dosPath).append(m_base);
    else m_baseNt = m_base;

    UNICODE_STRING path
    {
        .Length = static_cast<USHORT>(m_baseNt.size() * sizeof(WCHAR)),
        .MaximumLength = static_cast<USHORT>((m_baseNt.size() + 1) * sizeof(WCHAR)),
        .Buffer = m_baseNt.data()
    };

    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE, nullptr, nullptr);

    // Close the previous directory before handing the output slot to NtOpenFile.
    m_handle.Release();
    IO_STATUS_BLOCK statusBlock = {};
    if (const NTSTATUS status = NtOpenFile(&m_handle, FILE_LIST_DIRECTORY | SYNCHRONIZE,
        &attributes, &statusBlock, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT | FILE_OPEN_FOR_BACKUP_INTENT); status != 0)
    {
        VTRACE(L"File Access Error {:#08X}: {}", static_cast<DWORD>(status), m_baseNt.data());
        SetError(RtlNtStatusToDosError(status));
        return false;
    }

    // Publish the first matching entry or record why enumeration ended.
    return FindNext();
}

ULONGLONG FinderBasic::GetIndex() const
{
    return m_bufferHasFileId ? m_currentInfo->IdInfo.FileId.QuadPart : 0;
}

bool FinderBasic::HasIgnoredStream() const
{
    WIN32_FILE_ATTRIBUTE_DATA data{};
    return GetFileAttributesExW((GetFilePathLong() + L":com.dropbox.ignored").c_str(),
        GetFileExInfoStandard, &data) && (data.nFileSizeHigh != 0 || data.nFileSizeLow != 0);
}

bool FinderBasic::DoesFileExist(const std::wstring& folder, const std::wstring& file)
{
    std::filesystem::path path(folder);
    if (!file.empty()) path /= file;

    // A directory listing can confirm locked files even when querying their attributes fails.
    return FinderBasic(true).FindFile(path.parent_path().native(), path.filename().native());
}

// Check on disk that a folder holds no files
bool FinderBasic::IsEmptyFolderOnDisk(const CItem* item, std::unordered_map<std::wstring, bool>& checkedFolders)
{
    if (item == nullptr || !item->IsTypeOrFlag(IT_DIRECTORY) || CWinDirStatModel::IsUnsafeDirectory(item)
        || item->IsRootItem() || item->IsWslRoot() || item->GetFilesCount() != 0) return false;

    const auto isEmptySubtree = [&](auto& self, const CItem* folder) -> bool
    {
        const std::wstring path = folder->GetPathLong();
        if (const auto found = checkedFolders.find(path); found != checkedFolders.end()) return found->second;

        // Treat a link as not empty
        const DWORD attributes = GetFileAttributes(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes &
            (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != FILE_ATTRIBUTE_DIRECTORY)
            return checkedFolders.emplace(path, false).first->second;

        const auto& children = folder->GetChildren();
        for (const CItem* child : children)
        {
            if (!child->IsTypeOrFlag(IT_DIRECTORY) || child->IsWslRoot() ||
                CWinDirStatModel::IsUnsafeDirectory(child) || !self(self, child))
                return checkedFolders.emplace(path, false).first->second;
        }

        // Count disk entries against the scanned subfolders
        std::error_code ec;
        std::filesystem::directory_iterator it(path, ec);
        if (ec) return checkedFolders.emplace(path, false).first->second;

        size_t entries = 0;
        for (; it != std::filesystem::directory_iterator(); it.increment(ec))
        {
            if (ec || ++entries > children.size()) return checkedFolders.emplace(path, false).first->second;
        }

        return checkedFolders.emplace(path, !ec && entries == children.size()).first->second;
    };

    return isEmptySubtree(isEmptySubtree, item);
}
