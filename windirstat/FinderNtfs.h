// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include "Finder.h"

class FinderNtfsContext final
{
    friend class FinderNtfs;

public:

    using FileRecordBase = struct FileRecordBase
    {
        ULONGLONG LogicalSize = 0;
        ULONGLONG PhysicalSize = 0;
        FILETIME LastModifiedTime = {};
        ULONG Attributes = 0;
        DWORD ReparsePointTag = 0;
        bool HasIgnoredStream = false;
        bool HasWofData = false;
        bool HasData = false;
        bool HasStandardInfo = false;
        bool IsPresent = false;
    };

    using FileRecordName = struct FileRecordName
    {
        ULONGLONG FileReference = 0;
        ULONG NameOffset = 0;
        USHORT NameLength = 0;
        USHORT NameArena = 0;

        constexpr FileRecordName(const ULONGLONG fileReference, const ULONG nameOffset,
            const USHORT nameLength, const USHORT nameArena) noexcept :
            FileReference(fileReference), NameOffset(nameOffset),
            NameLength(nameLength), NameArena(nameArena) {}
    };

    static constexpr size_t RecordsPerPage = 256;
    static constexpr ULONGLONG NtfsRecordMask = (1ull << 48) - 1;
    static constexpr ULONGLONG NtfsNodeRoot = 5;
    static constexpr ULONGLONG NtfsReservedMax = 16;

    struct Volume final
    {
        using RecordPage = std::array<FileRecordBase, RecordsPerPage>;
        std::vector<std::unique_ptr<RecordPage>> recordPages;
        std::vector<std::vector<wchar_t>> nameArenas;
        std::unordered_map<ULONGLONG, std::vector<FileRecordName>> parentToChildMap;
        ULONGLONG rootReference = 0;

        FileRecordBase& EnsureRecord(const size_t index)
        {
            auto& page = recordPages[index / RecordsPerPage];
            if (!page) page = std::make_unique<RecordPage>();
            return (*page)[index % RecordsPerPage];
        }

        const FileRecordBase* GetRecord(const ULONGLONG recordIndex) const noexcept
        {
            const auto page = recordIndex / RecordsPerPage;
            if (page >= recordPages.size()) return nullptr;
            const auto* records = recordPages[static_cast<size_t>(page)].get();
            if (!records) return nullptr;
            const auto& record = (*records)[recordIndex % RecordsPerPage];
            return record.IsPresent ? &record : nullptr;
        }

        std::span<const FileRecordName> GetChildren(const ULONGLONG parentRecordIndex) const noexcept
        {
            const auto it = parentToChildMap.find(parentRecordIndex);
            if (it == parentToChildMap.end()) return {};
            return it->second;
        }

        bool HasChildren(const ULONGLONG parentRecordIndex) const noexcept
        {
            const auto it = parentToChildMap.find(parentRecordIndex);
            return it != parentToChildMap.end() && !it->second.empty();
        }

        std::wstring_view GetName(const FileRecordName& rec) const noexcept
        {
            return { nameArenas[rec.NameArena].data() + rec.NameOffset, rec.NameLength };
        }
    };

private:

    struct VolumeSlot
    {
        enum class State : std::uint8_t { Loading, Loaded, Failed };
        State state = State::Loading;
        std::unique_ptr<Volume> volume;
    };

    std::mutex m_volumeMutex;
    std::condition_variable m_volumeCv;
    std::unordered_map<std::wstring, std::shared_ptr<VolumeSlot>> m_volumes;

    mutable std::shared_mutex m_rootLock;
    std::unordered_map<const CItem*, const Volume*> m_rootVolumes;
    std::atomic<bool> m_hasLoadedVolumes = false;

    static std::unique_ptr<Volume> LoadVolume(const std::wstring& volumePath,
        CItem* progressItem, BlockingQueue<CItem*>* queue);
    const Volume* LoadOrGetVolume(const std::wstring& volumeKey, const std::wstring& volumePath,
        CItem* progressItem, BlockingQueue<CItem*>* queue);
    void RegisterRootVolume(const CItem* rootItem, const Volume* volume);

public:

    FinderNtfsContext() = default;
    FinderNtfsContext(const FinderNtfsContext&) = delete;
    FinderNtfsContext& operator=(const FinderNtfsContext&) = delete;

    const Volume* FindVolume(const CItem* item) const;
    bool LoadRoot(CItem* driveitem, BlockingQueue<CItem*>* queue);
    void Reset();
    bool IsLoaded() const noexcept { return m_hasLoadedVolumes.load(std::memory_order_acquire); }
};

class FinderNtfs final : public Finder
{
    FinderNtfsContext* m_master = nullptr;
    const FinderNtfsContext::Volume* m_volume = nullptr;
    const FinderNtfsContext::FileRecordBase* m_currentRecord = nullptr;
    const FinderNtfsContext::FileRecordName* m_currentRecordName = nullptr;

    std::span<const FinderNtfsContext::FileRecordName>::iterator m_recordIteratorEnd{};
    std::span<const FinderNtfsContext::FileRecordName>::iterator m_recordIterator{};

    std::wstring m_base;
    ULONGLONG m_index = 0;
    ScanResult m_result{ ScanOutcome::Complete, {} };

public:

    explicit FinderNtfs(FinderNtfsContext* master) : m_master(master) {}

    bool FindNext() override;
    bool FindFile(const CItem* item) override;
    DWORD GetAttributes() const override { return m_currentRecord->Attributes; }
    ULONGLONG GetIndex() const override { return m_currentRecordName->FileReference; }
    DWORD GetReparseTag() const override { return m_currentRecord->ReparsePointTag; }
    std::wstring_view GetFileName() const override { return m_volume->GetName(*m_currentRecordName); }
    ULONGLONG GetFileSizePhysical() const override { return m_currentRecord->PhysicalSize; }
    ULONGLONG GetFileSizeLogical() const override { return m_currentRecord->LogicalSize; }
    FILETIME GetLastWriteTime() const override { return m_currentRecord->LastModifiedTime; }
    std::wstring GetFilePath() const override;
    bool IsReserved() const override { return m_index < FinderNtfsContext::NtfsReservedMax; }
    bool HasIgnoredStream() const override { return m_currentRecord->HasIgnoredStream; }
    const ScanResult& GetResult() const noexcept override { return m_result; }
};
