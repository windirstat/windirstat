// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include "Finder.h"
#include "SmartPointer.h"

class FinderBasicContext final
{
public:
    FinderBasicContext() = default;
    explicit FinderBasicContext(const CItem* root) : FinderBasicContext(root->GetPath()) {}
    explicit FinderBasicContext(std::wstring rootPath) : RootPath(std::move(rootPath))
    {
        if (!RootPath.empty() && RootPath.back() != L'\\') RootPath += L'\\';
    }

    std::atomic<bool> SupportsFileId = false;
    std::wstring RootPath;
    std::optional<ULONGLONG> VolumeCapacity;
    ULONG ClusterSize = 0;
    bool IsRemoteVolume = false;
    std::once_flag InitOnce;
};

class FinderBasic final : public Finder
{
    // Both native directory record formats share the header up to the optional file ID.
    #pragma pack(push, 1)
    using FILE_DIR_INFORMATION = struct
    {
        ULONG NextEntryOffset;
        ULONG FileIndex;
        LARGE_INTEGER CreationTime;
        LARGE_INTEGER LastAccessTime;
        LARGE_INTEGER LastWriteTime;
        LARGE_INTEGER ChangeTime;
        LARGE_INTEGER EndOfFile;
        LARGE_INTEGER AllocationSize;
        ULONG FileAttributes;
        ULONG FileNameLength;
        ULONG ReparsePointTag;
        union
        {
            struct
            {
                WCHAR FileName[1];
            }
            StandardInfo;

            struct
            {
                BYTE Padding[4];
                LARGE_INTEGER FileId;
                WCHAR FileName[1];
            }
            IdInfo;
        };
    };
    #pragma pack(pop)

    std::wstring m_search;
    std::wstring m_base;
    std::wstring m_baseNt;
    std::wstring m_name;
    FILE_DIR_INFORMATION* m_currentInfo = nullptr;
    FinderBasicContext m_default{};
    FinderBasicContext* m_context = &m_default;
    SmartPointer<HANDLE, decltype(&CloseHandle)> m_handle{CloseHandle, HANDLE{}};
    DWORD m_initialAttributes = INVALID_FILE_ATTRIBUTES;
    DWORD m_reparseTag = 0;
    std::optional<ULONGLONG> m_baseCapacity;
    bool m_bufferHasFileId = false; // Layout of this buffer, independent of the shared volume preference
    bool m_statMode = false;
    bool m_isUncPath = false;
    bool m_baseCapacityQueried = false;
    bool m_published = false;
    ScanResult m_result;

    void SetError(DWORD error);

public:

    FinderBasic() = default;
    explicit FinderBasic(const bool statMode) : m_statMode(statMode) {}
    explicit FinderBasic(FinderBasicContext* context) : m_context(context) {}
    FinderBasic(const bool statMode, FinderBasicContext* context) : m_context(context), m_statMode(statMode) {}
    ~FinderBasic() override = default;

    bool FindNext() override;
    bool FindFile(const CItem* item) override;
    bool FindFile(const std::wstring& folder, std::wstring_view name = {}, DWORD attr = INVALID_FILE_ATTRIBUTES);
    DWORD GetAttributes() const override { return m_currentInfo->FileAttributes; }
    std::wstring_view GetFileName() const override { return m_name; }
    ULONGLONG GetFileSizePhysical() const override { return m_currentInfo->AllocationSize.QuadPart; }
    ULONGLONG GetFileSizeLogical() const override { return m_currentInfo->EndOfFile.QuadPart; }
    FILETIME GetLastWriteTime() const override { return std::bit_cast<FILETIME>(m_currentInfo->LastWriteTime); }

    // Keep the NT namespace in m_baseNt so callers receive a Win32 path.
    std::wstring GetFilePath() const override { return m_base + m_name; }
    ULONGLONG GetIndex() const override;
    DWORD GetReparseTag() const override { return m_reparseTag; }
    bool HasIgnoredStream() const override;
    const ScanResult& GetResult() const noexcept override { return m_result; }

    static bool DoesFileExist(const std::wstring& folder, const std::wstring& file = {});
    static bool IsEmptyFolderOnDisk(const CItem* item, std::unordered_map<std::wstring, bool>& checkedFolders);
};
