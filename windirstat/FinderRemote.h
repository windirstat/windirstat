// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "Finder.h"
#include "StorageSource.h"

class CProgressDlg;

struct RemoteDeleteResult
{
    std::wstring error;
    std::vector<CItem*> refresh;
};

class FinderRemote final : public Finder
{
public:
    FinderRemote(std::shared_ptr<StorageSource> source, BlockingQueue<CItem*>* queue) :
        m_source(std::move(source)), m_queue(queue) {}
    bool FindFile(const CItem* item) override;
    bool FindNext() override;
    DWORD GetAttributes() const override
    {
        return Current().directory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    }

    ULONGLONG GetFileSizePhysical() const override { return Current().size; }
    ULONGLONG GetFileSizeLogical() const override { return Current().size; }
    FILETIME GetLastWriteTime() const override { return Current().modified; }
    ULONGLONG GetIndex() const override { return Current().index; }
    FILETIME GetDirectoryTime() const { return m_directoryTime; }
    std::wstring GetFilePath() const override;
    std::wstring_view GetFileName() const override { return m_name; }
    std::wstring_view GetRelativeKey() const
    {
        const std::wstring_view key = Current().key;
        return key.substr(std::min(key.size(), m_target.prefix.size()));
    }
    void SetEntryName(std::wstring_view name) { m_name = name; }
    const ScanResult& GetResult() const noexcept override { return m_result; }
    void UseFlatListing(bool flat) noexcept { m_flat = flat; }

    static bool PrepareRefresh(std::vector<CItem*>& items, std::unordered_set<const CItem*>& missing);
    static RemoteDeleteResult Delete(std::span<CItem* const> items, CProgressDlg* progress, bool emptyOnly = false);

private:
    struct Entry
    {
        std::wstring key, tag;
        ULONGLONG size = 0, index = 0;
        FILETIME modified{};
        bool directory = false;
    };
    struct Page
    {
        std::vector<Entry> entries;
        std::wstring nextToken, directoryTag;
        FILETIME directoryTime{};
    };
    const Entry& Current() const { return m_entries[m_position]; }
    void LoadPage(bool recursive = false);
    Page ReadS3Page(bool recursive, unsigned limit = 1000);
    Page ReadAzurePage(bool recursive, bool probe = false, unsigned limit = 1000);
    Page ReadWebDavPage(bool selfOnly = false);
    std::optional<FILETIME> ReadDirectoryInfo(bool knownToExist);

    std::shared_ptr<StorageSource> m_source;
    BlockingQueue<CItem*>* m_queue;
    CProgressDlg* m_progress = nullptr;
    RemoteTarget m_target;
    std::wstring m_name;
    ScanResult m_result;
    bool m_flat = false;
    bool m_published = false;
    std::vector<Entry> m_entries;
    size_t m_position = 0;
    std::wstring m_token;
    std::unordered_set<std::wstring> m_tokens;
    std::unordered_set<std::wstring> m_directories;
    bool m_more = true;
    FILETIME m_directoryTime{};
};
