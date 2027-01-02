// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "Item.h"
#include "Filtering.h"
#include "FinderBasic.h"
#include "FinderMtp.h"
#include "FinderRemote.h"
#include "FinderNtfs.h"
#include "FinderWsl.h"

class CItem::ScanBatch final
{
    static constexpr size_t BatchSize = 128;
    CItem* m_parent;
    BlockingQueue<CItem*>* m_queue;
    std::vector<CItem*> m_children;
    std::vector<CItem*> m_duplicates;
    std::unordered_map<std::wstring, std::pair<ULONGLONG, ULONGLONG>> m_extensions;
    ULONGLONG m_physical = 0, m_logical = 0, m_lastFlush = GetTickCount64();
    FILETIME m_lastChange{};
    ULONG m_files = 0, m_folders = 0;
    const bool m_updateViews = !CDirStatApp::Get()->GetReportCommand().IsExport();

public:
    ScanBatch(CItem* parent, BlockingQueue<CItem*>* queue) : m_parent(parent), m_queue(queue)
    {
        m_children.reserve(BatchSize);
        if (COptions::ScanForDuplicates && !parent->IsTypeOrFlag(ITF_REMOTE)) m_duplicates.reserve(BatchSize);
    }
    ~ScanBatch() { Flush(); }

    CItem* GetParent() const { return m_parent; }

    void Add(CItem* child)
    {
        if (m_parent->IsTypeOrFlag(ITF_MTP, ITF_REMOTE, ITF_WSL))
            child->SetFlag(m_parent->GetRawType() & (ITF_MTP | ITF_REMOTE | ITF_WSL));
        child->SetParent(m_parent);
        m_children.push_back(child);
        m_physical += child->GetSizePhysical();
        m_logical += child->GetSizeLogical();
        m_lastChange = std::max(m_lastChange, child->GetLastChange());
        if (!child->IsTypeOrFlag(IT_FILE)) { ++m_folders; return; }

        if (COptions::ScanForDuplicates && !child->IsTypeOrFlag(ITF_REMOTE)) m_duplicates.push_back(child);
        ++m_files;

        // Quiet reports need the file totals and duplicate candidates, but no extension statistics.
        if (!m_updateViews) return;
        auto& [files, bytes] = m_extensions[child->GetExtension()];
        ++files;
        bytes += child->GetSizeLogical();
        child->SetFlag(ITF_EXTDATA);
    }

    void FlushIfNeeded(const bool force = false)
    {
        if (!force && m_children.size() < BatchSize && GetTickCount64() - m_lastFlush < 100) return;

        // Publish the batch before hashing; cancellation cleanup only publishes remaining children.
        Flush();
        if (m_duplicates.empty()) return;
        for (CItem* child : m_duplicates) CFileDupeControl::Get()->ProcessDuplicate(child, m_queue);
        m_duplicates.clear();

        // Time the next batch from the end of hashing so slow hashes do not force single-item batches.
        m_lastFlush = GetTickCount64();
    }

    void Flush()
    {
        if (m_children.empty()) return;
        m_parent->UpwardAddSizePhysical(std::exchange(m_physical, 0));
        m_parent->UpwardAddSizeLogical(std::exchange(m_logical, 0));
        m_parent->UpwardAddCounts(std::exchange(m_files, 0), std::exchange(m_folders, 0));
        m_parent->UpwardUpdateLastChange(std::exchange(m_lastChange, FILETIME{}));
        for (const auto& [extension, totals] : m_extensions)
        {
            auto* record = CWinDirStatModel::Get()->GetExtensionDataRecord(extension);
            record->files.fetch_add(totals.first, std::memory_order_relaxed);
            record->bytes.fetch_add(totals.second, std::memory_order_relaxed);
        }
        m_extensions.clear();

        const auto append = [this] { m_parent->GetFolderInfo()->m_children.append_range(m_children); };
        if (!m_parent->MutateHiddenChildren(append)) CMainFrame::Get()->InvokeInMessageThread([&]
        {
            append();
            if (!m_updateViews || !m_parent->IsExpanded()) return;
            const std::vector<CTreeListItem*> rows(m_children.begin(), m_children.end());
            CFileTreeControl::Get()->OnChildrenAdded(m_parent, rows);
        });
        for (CItem* child : m_children)
        {
            if (child->IsTypeOrFlag(IT_FILE))
            {
                if (m_updateViews) CFileTopControl::Get()->ProcessTop(child);
            }
            else if (child->GetReadJobs() > 0) m_queue->Push(child);
        }
        m_children.clear();
        m_lastFlush = GetTickCount64();
        m_parent->UpwardDrivePacman();
    }
};

// -----------------------------------------------------------------------------
// Construction / Destruction
// -----------------------------------------------------------------------------

void* CItem::operator new(const size_t size, const ITEMTYPE type, const std::wstring_view name)
{
    const size_t extraBytes = ((type & IT_CONTAINER) != IT_NONE ? sizeof(CHILDINFO) : 0) +
        (name.size() + 1) * sizeof(wchar_t);
    if (name.size() > std::numeric_limits<USHORT>::max() ||
        size > std::numeric_limits<size_t>::max() - extraBytes)
        throw std::bad_array_new_length();
    return ::operator new(size + extraBytes);
}

CItem* CItem::Create(const ITEMTYPE type, const std::wstring_view name)
{
    return new (type, type & IT_DRIVE ? std::wstring_view{} : name) CItem(type, name);
}

CItem* CItem::Create(CItem* linkedItem)
{
    return new (IT_HLINKS_FILE, std::wstring_view{}) CItem(linkedItem);
}

CItem* CItem::Create(const ITEMTYPE type, const std::wstring_view name, const FILETIME lastChange,
    const ULONGLONG sizePhysical, const ULONGLONG sizeLogical, const ULONGLONG index,
    const DWORD attributes, const ULONG files, const ULONG subdirs)
{
    return new (type, type & IT_DRIVE ? std::wstring_view{} : name)
        CItem(type, name, lastChange, sizePhysical, sizeLogical, index, attributes, files, subdirs);
}

CItem::CItem(const ITEMTYPE type, const std::wstring_view name) : m_type(type)
{
    if (!IsLeaf())
    {
        std::construct_at(GetFolderInfo());

        // My computer node will never have these attributes set externally
        if (IsTypeOrFlag(IT_MYCOMPUTER))
        {
            m_attributes = 0;
        }
    }

    if (IsTypeOrFlag(IT_DRIVE))
    {
        // Store drive paths with a backslash
        std::wstring nameTmp(name);
        if (nameTmp.ends_with(L':')) nameTmp.append(L"\\");

        // Drive names pair the path and display label separated by a pipe (e.g., C:\|Local Disk (C:)).
        SetName(std::format(L"{:.2}|{}", nameTmp, FormatVolumeNameOfRootPath(nameTmp)));
        m_attributes = LOWORD(GetFileAttributes(GetPathLong().c_str()));
    }
    else
    {
        SetName(name);
    }
    if (IsTypeOrFlag(ITF_REMOTE)) m_attributes = FILE_ATTRIBUTE_DIRECTORY;
}

CItem::CItem(CItem* linkedItem) : m_type(IT_HLINKS_FILE)
{
    assert(linkedItem != nullptr);
    SetName({});
    m_sizePhysical = linkedItem->GetSizePhysicalRaw();
    m_sizeLogical = linkedItem->GetSizeLogical();
    m_index = reinterpret_cast<std::uintptr_t>(linkedItem);
    SetLastChange(linkedItem->GetLastChange());
}

CItem::CItem(const ITEMTYPE type, const std::wstring_view name, const FILETIME lastChange,
    const ULONGLONG sizePhysical, const ULONGLONG sizeLogical, const ULONGLONG index,
    const DWORD attributes, const ULONG files, const ULONG subdirs)
{
    m_type = type;
    if (!IsLeaf())
    {
        const auto folderInfo = std::construct_at(GetFolderInfo());
        folderInfo->m_subdirs = subdirs;
        folderInfo->m_files = files;
    }

    if (IsTypeOrFlag(IT_DRIVE))
    {
        SetName(std::format(L"{:.2}|{}", name, FormatVolumeNameOfRootPath(std::wstring(name))));
    }
    else
    {
        SetName(name);
    }
    SetLastChange(lastChange);
    m_sizePhysical = sizePhysical;
    m_sizeLogical = sizeLogical;
    m_index = index;
    m_attributes = LOWORD(attributes);
}

// Only failed enumerations carry text, kept apart from the per-directory state.
static std::mutex scanErrorsMutex;
static std::unordered_map<const CItem*, std::wstring> scanErrors;

static bool HasScanError(const ScanOutcome outcome) noexcept
{
    return outcome != ScanOutcome::NotStarted && outcome != ScanOutcome::Complete &&
        outcome != ScanOutcome::Cancelled;
}

CItem::~CItem()
{
    if (!IsLeaf())
    {
        if (HasScanError(GetFolderInfo()->m_scanOutcome)) SetScanResult({});
        if (IsTypeOrFlag(IT_FILES_NODE)) GetFolderInfo()->m_children.clear(); // Its folder owns the files
        std::vector<CItem*> queue = std::move(GetFolderInfo()->m_children);
        while (!queue.empty())
        {
            const CItem* current = queue.back();
            queue.pop_back();

            if (!current->IsLeaf())
            {
                if (auto& children = current->GetFolderInfo()->m_children; !children.empty())
                {
                    queue.append_range(children);
                    children.clear();
                }
            }
            delete current;
        }
        std::destroy_at(GetFolderInfo());
    }

    // Release any MTP shell metadata registered to this item
    if (IsTypeOrFlag(ITF_MTP)) FinderMtp::UnregisterPath(m_index);
}

// -----------------------------------------------------------------------------
// Hierarchy
// -----------------------------------------------------------------------------

const std::vector<CItem*>& CItem::GetChildren() const noexcept
{
    assert(!IsLeaf());
    return GetFolderInfo()->m_children;
}

CItem* CItem::GetEnumRoot() const noexcept
{
    // Resolve the selected folder, drive, or MTP branch without crossing a multi-root container.
    // A WSL tree inside a drive scan is its own branch: its paths and inodes are not the drive's.
    auto* item = const_cast<CItem*>(this);
    while (!item->IsTypeOrFlag(ITF_ROOTITEM) && item->GetParent() != nullptr &&
        !item->GetParent()->IsTypeOrFlag(IT_MYCOMPUTER) && !item->IsWslRoot()) item = item->GetParent();
    return item;
}

CItem* CItem::GetParentDrive() const noexcept
{
    CItem* enumRoot = GetEnumRoot();
    return enumRoot->IsTypeOrFlag(IT_DRIVE) ? enumRoot : nullptr;
}

CItem* CItem::GetVolumeRoot() const noexcept
{
    // Prefer a nearer mounted volume before falling back to the enumeration root.
    auto* item = const_cast<CItem*>(this);
    while (!item->IsTypeOrFlag(IT_DRIVE, ITRP_MOUNT) && !item->IsScanRoot() && !item->IsWslRoot())
        item = item->GetParent();
    return item;
}

void CItem::PruneNested(std::vector<CItem*>& items)
{
    if (items.size() < 2) return;

    // Keep one copy of each outermost item, whose operation covers all listed descendants.
    std::unordered_set<const CItem*> listed;
    std::erase_if(items, [&](const CItem* item) { return !listed.insert(item).second; });
    std::erase_if(items, [&](const CItem* item)
    {
        for (const CItem* parent = item->GetParent(); parent != nullptr; parent = parent->GetParent())
            if (listed.contains(parent)) return true;
        return false;
    });
}

bool CItem::IsScanRoot() const noexcept
{
    // True for the tree root and for every selection placed directly under a multi-root container
    if (IsRootItem()) return true;
    const auto* parent = GetParent();
    return !parent || parent->IsTypeOrFlag(IT_MYCOMPUTER);
}

bool CItem::IsMtpRoot() const noexcept
{
    return IsTypeOrFlag(ITF_MTP) && IsScanRoot();
}

bool CItem::HasShellIdentity() const noexcept
{
    if (IsTypeOrFlag(ITF_REMOTE)) return false;
    return !IsTypeOrFlag(ITF_MTP) || FinderMtp::HasShellIdentity(m_index);
}

bool CItem::MutateHiddenChildren(const std::function<void()>& mutation) const
{
    // Progress reads drive children even when their rows are hidden.
    if (IsTypeOrFlag(IT_DRIVE, IT_MYCOMPUTER) && CMainFrame::Get() != nullptr) return false;
    std::shared_lock lock(CTreeListControl::s_viewStateMutex);
    if (CTreeListControl::s_viewStates.contains(this)) return false;
    mutation();
    return true;
}

void CItem::AddChild(CItem* child, const bool addOnly)
{
    assert(!child->IsTypeOrFlag(IT_FILE, IT_DIRECTORY, IT_DRIVE) || GetParentDrive() == nullptr ||
        GetParentDrive()->GetReadJobs() > 0 || FindHardlinksItem() == nullptr);

    if (IsTypeOrFlag(ITF_MTP, ITF_REMOTE, ITF_WSL)) child->SetFlag(GetRawType() & (ITF_MTP | ITF_REMOTE | ITF_WSL));

    if (!addOnly)
    {
        UpwardAddSizePhysical(child->GetSizePhysical());
        UpwardAddSizeLogical(child->GetSizeLogical());
        UpwardUpdateLastChange(child->GetLastChange());
        ExtensionDataAdd();
    }

    child->SetParent(this);
    const auto append = [this, child] { GetFolderInfo()->m_children.push_back(child); };
    if (!MutateHiddenChildren(append)) CMainFrame::Get()->InvokeInMessageThread([&]
    {
        // Publish visible children on the UI thread before notifying the expanded tree.
        append();
        if (IsExpanded()) CFileTreeControl::Get()->OnChildAdded(this, child);
    });
}

void CItem::RemoveChild(CItem* child) const
{
    assert(!child->IsTypeOrFlag(IT_FILE, IT_DIRECTORY, IT_DRIVE) || child->GetParentDrive() == nullptr ||
        child->FindHardlinksItem() == nullptr);

    const auto remove = [this, child]
    {
        if (IsVisible()) CFileTreeControl::Get()->OnChildRemoved(this, child);
        auto& children = GetFolderInfo()->m_children;
        if (const auto it = std::ranges::find(children, child); it != children.end()) children.erase(it);
        delete child;
    };
    if (CMainFrame::Get() != nullptr) CMainFrame::Get()->InvokeInMessageThread(remove);
    else remove();
}

void CItem::RemoveChildren(const std::unordered_set<CItem*>& children)
{
    if (children.empty()) return;

    const auto remove = [&children]
    {
        // Detach all shown rows in one pass and compact each parent once
        std::unordered_set<const CTreeListItem*> rows;
        std::unordered_set<CItem*> parents;
        for (CItem* child : children)
        {
            assert(!child->IsTypeOrFlag(IT_FILE, IT_DIRECTORY, IT_DRIVE) || child->GetParentDrive() == nullptr ||
                child->FindHardlinksItem() == nullptr);
            if (child->GetParent()->IsVisible()) rows.insert(child);
            parents.insert(child->GetParent());
        }
        if (auto* tree = CFileTreeControl::Get()) tree->OnItemsRemoved(rows);

        for (CItem* parent : parents)
            std::erase_if(parent->GetFolderInfo()->m_children, [&](CItem* child) { return children.contains(child); });
        for (const CItem* child : children) delete child;
    };
    if (CMainFrame::Get() != nullptr) CMainFrame::Get()->InvokeInMessageThread(remove);
    else remove();
}

void CItem::RemoveAllChildren() const
{
    assert(!IsTypeOrFlag(IT_FILE, IT_DIRECTORY, IT_DRIVE) || GetParentDrive() == nullptr ||
        FindHardlinksItem() == nullptr);

    if (IsRootItem())
    {
        CWinDirStatModel::Get()->GetExtensionData()->clear();
    }

    if (IsLeaf()) return;
    CMainFrame::Get()->InvokeInMessageThread([this]
    {
        CFileTreeControl::Get()->OnRemovingAllChildren(this);
    });

    auto& children = GetFolderInfo()->m_children;
    for (auto* child : children) delete child;
    children.clear();
}

static CItem* CreateScanChild(const CItem& parent, const Finder& finder, const ITEMTYPE type)
{
    // Escape remote names for storage and keep MTP shell identities in the path registry.
    const auto name = finder.GetFileName();
    auto* const child = parent.IsTypeOrFlag(ITF_REMOTE) ?
        CItem::Create(type, StorageSource::EscapeName(name)) : CItem::Create(type, name);
    child->SetIndex(parent.IsTypeOrFlag(ITF_MTP) ?
        FinderMtp::RegisterPath({}, finder.GetShellPath(), finder.GetShellPidl()) : finder.GetIndex());
    child->SetLastChange(finder.GetLastWriteTime());
    child->SetAttributes(finder.GetAttributes());
    child->SetReparseTag(finder.GetReparseTag());
    if (finder.IsReserved() || parent.IsTypeOrFlag(ITF_RESERVED)) child->SetFlag(ITF_RESERVED);
    return child;
}

CItem* CItem::AddDirectory(const Finder& finder, ScanBatch& batch)
{
    // Bypass filesystem reparse restrictions when traversing MTP directories.
    const bool follow = IsTypeOrFlag(ITF_MTP) || (!finder.IsProtectedReparsePoint() &&
        CDirStatApp::Get()->IsFollowingAllowed(finder.GetReparseTag()));
    auto* const child = CreateScanChild(*this, finder, IT_DIRECTORY);
    if ((finder.RequiresBasicEnumeration() || IsTypeOrFlag(ITF_BASIC)) && follow)
        child->SetFlag(ITF_BASIC);
    batch.Add(child);
    child->UpwardAddReadJobs(follow ? 1 : 0);
    if (!follow) child->SetScanResult({ ScanOutcome::Complete, {} });

    return child;
}

CItem* CItem::AddFile(const Finder& finder, ScanBatch& batch)
{
    auto* const child = CreateScanChild(*this, finder, IT_FILE);
    child->SetSizePhysical(finder.GetFileSizePhysical());
    child->SetSizeLogical(finder.GetFileSizeLogical());
    batch.Add(child);
    child->SetDone();
    return child;
}

ScanResult CItem::GetScanResult() const
{
    if (!IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY)) return { ScanOutcome::Complete, {} };
    ScanResult result{ GetFolderInfo()->m_scanOutcome, {} };
    if (!HasScanError(result.outcome)) return result;
    std::scoped_lock guard(scanErrorsMutex);
    if (const auto found = scanErrors.find(this); found != scanErrors.end()) result.error = found->second;
    return result;
}

void CItem::SetScanResult(ScanResult result)
{
    if (IsLeaf()) return;
    const bool failed = HasScanError(result.outcome);
    if (!HasScanError(GetFolderInfo()->m_scanOutcome.exchange(result.outcome)) && !failed) return;
    std::scoped_lock guard(scanErrorsMutex);
    if (failed && !result.error.empty()) scanErrors[this] = std::move(result.error);
    else scanErrors.erase(this);
}

std::vector<CItem*> CItem::CollectFolders(CItem* root)
{
    if (root == nullptr || root->IsLeaf()) return {};
    std::vector<CItem*> folders{ root };
    for (size_t i = 0; i < folders.size(); ++i)
        for (auto* child : folders[i]->GetChildren())
            if (!child->IsLeaf()) folders.push_back(child);
    return folders;
}

std::vector<CItem*> CItem::CollectParents(const std::span<CItem* const> items)
{
    // Append each new path from the highest unseen ancestor down, then process children first.
    std::unordered_set<CItem*> seen;
    std::vector<CItem*> parents;
    for (auto* item : items)
    {
        const auto start = parents.size();
        for (auto* p = item->GetParent(); p && seen.insert(p).second; p = p->GetParent())
            parents.push_back(p);
        std::ranges::reverse(std::span(parents).subspan(start));
    }
    std::ranges::reverse(parents);
    return parents;
}

void CItem::ReconcileScanResult(const bool cancelled)
{
    auto& outcome = GetFolderInfo()->m_scanOutcome;
    const bool enumerated = IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY);
    if (cancelled && enumerated && outcome == ScanOutcome::NotStarted) outcome = ScanOutcome::Cancelled;
    const bool incomplete = (enumerated && outcome != ScanOutcome::Complete) ||
        std::ranges::any_of(GetChildren(), [](const CItem* child) { return child->IsTypeOrFlag(ITF_SCANERROR); });
    SetFlag(ITF_SCANERROR, !incomplete);
}

// -----------------------------------------------------------------------------
// Size & Stats
// -----------------------------------------------------------------------------

ULONGLONG CItem::GetSizePhysical() const noexcept
{
    return (IsTypeOrFlag(ITF_HARDLINK) && COptions::ProcessHardlinks) ? 0 : m_sizePhysical.load();
}

bool CItem::HasSizePhysical() const noexcept
{
    // Remote storage reports no allocation size, which also leaves a mixed root's total unknown.
    if (IsTypeOrFlag(ITF_REMOTE)) return false;
    if (!IsTypeOrFlag(IT_MYCOMPUTER)) return true;
    return std::ranges::none_of(GetChildren(), [](const CItem* child) { return child->IsTypeOrFlag(ITF_REMOTE); });
}

void CItem::UpwardAddSizePhysical(const ULONGLONG bytes) noexcept
{
    if (bytes == 0) return;

    for (auto p = this; p != nullptr; p = p->GetParent())
    {
        p->m_sizePhysical += bytes;
        if (p->IsTypeOrFlag(ITF_HARDLINK)) break;
    }
}

void CItem::UpwardSubtractSizePhysical(const ULONGLONG bytes) noexcept
{
    if (bytes == 0) return;

    for (auto p = this; p != nullptr; p = p->GetParent())
    {
        assert(bytes <= p->m_sizePhysical);
        p->m_sizePhysical -= bytes;
        if (p->IsTypeOrFlag(ITF_HARDLINK)) break;
    }
}

void CItem::UpwardAddSizeLogical(const ULONGLONG bytes) noexcept
{
    if (bytes == 0) return;
    for (auto* p = this; p != nullptr; p = p->GetParent()) p->m_sizeLogical += bytes;
}

void CItem::UpwardSubtractSizeLogical(const ULONGLONG bytes) noexcept
{
    if (bytes == 0) return;
    for (auto p = this; p != nullptr; p = p->GetParent())
    {
        assert(bytes <= p->m_sizeLogical);
        p->m_sizeLogical -= bytes;
    }
}

void CItem::UpwardAddCounts(const ULONG files, const ULONG folders) const noexcept
{
    if (files == 0 && folders == 0) return;
    for (auto p = this; p != nullptr; p = p->GetParent())
    {
        const auto info = p->GetFolderInfo();
        if (info == nullptr) continue;
        if (files != 0) info->m_files += files;
        if (folders != 0) info->m_subdirs += folders;
    }
}

void CItem::UpwardSubtractCounts(const ULONG files, const ULONG folders) const noexcept
{
    if (files == 0 && folders == 0) return;
    for (auto p = this; p != nullptr; p = p->GetParent())
    {
        const auto info = p->GetFolderInfo();
        if (info == nullptr) continue;
        assert(info->m_files >= files && info->m_subdirs >= folders);
        if (files != 0) info->m_files -= files;
        if (folders != 0) info->m_subdirs -= folders;
    }
}

double CItem::GetFraction() const noexcept
{
    // Measure against the row shown as the parent, which can be a <Files> node
    const auto* parent = static_cast<const CItem*>(GetTreeListParent());
    const auto parentSize = parent ? parent->TmiGetSize() : 0;
    return parentSize == 0 ? 1.0 : static_cast<double>(TmiGetSize()) / static_cast<double>(parentSize);
}

double CItem::GetAbsoluteFraction() const noexcept
{
    const CItem* root = this;
    while (const auto* parent = root->GetParent()) root = parent;
    if (root == this) return 1.0;

    const auto rootSize = root->TmiGetSize();
    return rootSize == 0 ? 0.0 : static_cast<double>(TmiGetSize()) / static_cast<double>(rootSize);
}

ULONGLONG CItem::GetItemsCount() const noexcept
{
    const auto* info = GetFolderInfo();
    return info ? static_cast<ULONGLONG>(info->m_files) + static_cast<ULONGLONG>(info->m_subdirs) : 0;
}

void CItem::ExtensionDataAdd()
{
    if (!IsTypeOrFlag(IT_FILE) || IsTypeOrFlag(ITF_EXTDATA)) return;
    const auto record = CWinDirStatModel::Get()->GetExtensionDataRecord(GetExtension());
    record->AddFile(GetSizeLogical());
    SetFlag(ITF_EXTDATA);
}

void CItem::ExtensionDataRemove()
{
    if (!IsTypeOrFlag(IT_FILE) || !IsTypeOrFlag(ITF_EXTDATA)) return;
    const auto record = CWinDirStatModel::Get()->GetExtensionDataRecord(GetExtension());
    record->RemoveFile(GetSizeLogical());
    if (record->GetFiles() == 0) CWinDirStatModel::Get()->GetExtensionData()->erase(GetExtension());
    SetFlag(ITF_EXTDATA, true);
}

void CItem::ExtensionDataProcessChildren(const bool remove)
{
    std::vector childStack({ this });
    while (!childStack.empty()) [[msvc::forceinline_calls]]
    {
        CItem* const item = childStack.back();
        childStack.pop_back();

        if (item->IsTypeOrFlag(IT_MYCOMPUTER, IT_DIRECTORY, IT_DRIVE))
            childStack.append_range(item->GetChildren());
        else if (item->IsTypeOrFlag(IT_FILE))
            remove ? item->ExtensionDataRemove() : item->ExtensionDataAdd();
    }
}

// -----------------------------------------------------------------------------
// Attributes & Properties
// -----------------------------------------------------------------------------

DWORD CItem::GetAttributes() const noexcept
{
    return m_attributes == LOWORD(INVALID_FILE_ATTRIBUTES)
        ? INVALID_FILE_ATTRIBUTES : m_attributes;
}

USHORT CItem::GetSortAttributes() const noexcept
{
    if (GetAttributes() == INVALID_FILE_ATTRIBUTES) return 0;

    USHORT ret = 0;

    // Sort in RHSACEZ order, from read-only down to sparse.
    ret |= m_attributes & FILE_ATTRIBUTE_READONLY    ? 1 << 6 : 0; // R
    ret |= m_attributes & FILE_ATTRIBUTE_HIDDEN      ? 1 << 5 : 0; // H
    ret |= m_attributes & FILE_ATTRIBUTE_SYSTEM      ? 1 << 4 : 0; // S
    ret |= m_attributes & FILE_ATTRIBUTE_ARCHIVE     ? 1 << 3 : 0; // A
    ret |= m_attributes & FILE_ATTRIBUTE_COMPRESSED  ? 1 << 2 : 0; // C
    ret |= m_attributes & FILE_ATTRIBUTE_ENCRYPTED   ? 1 << 1 : 0; // E
    ret |= m_attributes & FILE_ATTRIBUTE_SPARSE_FILE ? 1 << 0 : 0; // Z

    return ret;
}

DWORD CItem::GetReparseTag() const noexcept
{
    if (IsTypeOrFlag(ITRP_SYMLINK)) return IO_REPARSE_TAG_SYMLINK;
    if (IsTypeOrFlag(ITRP_MOUNT)) return IO_REPARSE_TAG_MOUNT_POINT;
    if (IsTypeOrFlag(ITRP_JUNCTION)) return IO_REPARSE_TAG_JUNCTION_POINT;
    if (IsTypeOrFlag(ITRP_CLOUD)) return IO_REPARSE_TAG_CLOUD_MASK;
    return 0;
}

void CItem::SetReparseTag(const DWORD reparseType) noexcept
{
    if (reparseType == IO_REPARSE_TAG_SYMLINK) SetReparseType(ITRP_SYMLINK);
    else if (reparseType == IO_REPARSE_TAG_MOUNT_POINT) SetReparseType(ITRP_MOUNT);
    else if (reparseType == IO_REPARSE_TAG_JUNCTION_POINT) SetReparseType(ITRP_JUNCTION);
    else if ((reparseType & ~IO_REPARSE_TAG_CLOUD_MASK) == IO_REPARSE_TAG_CLOUD) SetReparseType(ITRP_CLOUD);
}

std::wstring CItem::GetOwner(const bool force) const
{
    // MTP and remote items have no Windows security descriptor.
    if (!SupportsFilesystemApis()) return {};
    auto* viewState = force ? nullptr : GetViewState();
    if (!force && viewState == nullptr) return {};

    // A forced lookup reads the descriptor even when no row is visible.
    if (viewState != nullptr && !viewState->owner.empty()) return viewState->owner;

    // Fetch owner information from drive
    SmartPointer ps(LocalFree, static_cast<PSECURITY_DESCRIPTOR>(nullptr));
    PSID sid = nullptr;
    GetNamedSecurityInfo(GetPathLong().c_str(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION,
        &sid, nullptr, nullptr, nullptr, &ps);
    auto owner = GetNameFromSid(sid);
    if (viewState != nullptr) viewState->owner = owner;
    return owner;
}

void CItem::UpwardUpdateLastChange(const FILETIME& t) noexcept
{
    const auto value = std::bit_cast<ULONGLONG>(t);
    for (auto p = this; p != nullptr; p = p->GetParent())
    {
        auto previous = p->m_lastChange.load(std::memory_order_relaxed);
        while (previous < value && !p->m_lastChange.compare_exchange_weak(previous, value,
            std::memory_order_relaxed)) {}
    }
}

void CItem::UpwardRecalcLastChange(std::unordered_map<const CItem*, FinderBasicContext>& folderContexts)
{
    // Recalculate this folder and its ancestors from their own time on disk and their remaining children,
    // read as a new scan does: a folder from the listing of its parent, a drive from its own handle.
    for (auto p = this; p != nullptr; p = p->GetParent())
    {
        FILETIME newMax{};
        if (p->SupportsFilesystemApis() && p->IsTypeOrFlag(IT_DIRECTORY))
        {
            const CItem* root = p->GetVolumeRoot();
            FinderBasic finder(true, &folderContexts.try_emplace(root, root).first->second);
            if (finder.FindFile(p->GetPath())) newMax = finder.GetLastWriteTime();
        }
        else if (p->SupportsFilesystemApis() && p->IsTypeOrFlag(IT_DRIVE))
        {
            if (const SmartPointer handle(CloseHandle, CreateFile(p->GetPathLong().c_str(), FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr)); handle != INVALID_HANDLE_VALUE)
            {
                if (FILETIME lastChange{}; GetFileTime(handle, nullptr, nullptr, &lastChange)) newMax = lastChange;
            }
        }
        for (const CItem* child : p->GetChildren()) newMax = (std::max)(newMax, child->GetLastChange());

        // keep the previous time when neither the disk nor any child provides one
        if (newMax == FILETIME{}) continue;
        if (p->GetLastChange() == newMax) break;
        p->SetLastChange(newMax);
    }
}

// -----------------------------------------------------------------------------
// Paths & Names
// -----------------------------------------------------------------------------

void CItem::SetName(const std::wstring_view name)
{
    if (name.size() > std::numeric_limits<USHORT>::max()) throw std::bad_array_new_length();
    auto nameLen = static_cast<USHORT>(name.size());
    while (nameLen > 0 && name[nameLen - 1] == L'\\') nameLen--;

    auto driveName = IsTypeOrFlag(IT_DRIVE) ? std::make_unique_for_overwrite<wchar_t[]>(nameLen + 1) : nullptr;
    wchar_t* buffer = driveName != nullptr ? driveName.get() : GetNameBuffer();
    if (nameLen) std::wmemcpy(buffer, name.data(), nameLen);
    buffer[nameLen] = L'\0';
    if (driveName != nullptr) GetFolderInfo()->m_driveName = std::move(driveName);
    m_nameLen = nameLen;
}

std::wstring CItem::GetName(const bool stripDrivePrefix) const noexcept
{
    if (IsTypeOrFlag(ITF_REMOTE) && !IsScanRoot()) return StorageSource::DisplayName(GetNameView());
    return std::wstring(GetNameView(stripDrivePrefix));
}

std::wstring_view CItem::GetNameView(const bool stripDrivePrefix) const noexcept
{
    if (IsTypeOrFlag(IT_HLINKS_FILE)) return GetLinkedItem()->GetNameView(stripDrivePrefix);
    const std::wstring_view name(GetNameBuffer(), m_nameLen);

    // Drive names store the two-character drive identifier and a pipe before the display label.
    return stripDrivePrefix && IsTypeOrFlag(IT_DRIVE) ? name.substr(std::wstring_view(L"?:|").size()) : name;
}

bool CItem::HasExtension(const std::wstring_view extension) const noexcept
{
    if (extension.empty() || !IsTypeOrFlag(IT_FILE)) return false;

    const auto name = GetNameView();
    if (extension.size() > name.size()) return false;

    const auto suffix = name.substr(name.size() - extension.size());
    return _wcsnicmp(suffix.data(), extension.data(), extension.size()) == 0;
}

std::wstring CItem::GetExtension() const
{
    if (!IsTypeOrFlag(IT_FILE)) return GetName();
    const auto name = GetNameView();

    // Detect extensions that need case conversion while looking for the final dot.
    bool lowercase = true;
    for (size_t i = name.size(); i > 0; --i)
    {
        const wchar_t c = name[i - 1];
        if (c == L'.')
        {
            std::wstring extension(name.substr(i - 1));
            if (!lowercase) _wcslwr_s(extension.data(), extension.size() + 1);
            return extension;
        }
        if (c >= 128 || AsciiLower(c) != c) lowercase = false;
    }
    return {};
}

std::wstring CItem::GetPath() const
{
    if (IsTypeOrFlag(ITF_REMOTE)) return StorageSource::ItemPath(this);
    if (IsTypeOrFlag(IT_HLINKS_FILE)) return GetLinkedItem()->GetPath();

    if (IsTypeOrFlag(IT_HLINKS_SET, IT_HLINKS_IDX)) return {};

    // Reconstruct MTP paths from the registered root and item ancestry
    if (IsTypeOrFlag(ITF_MTP))
    {
        thread_local std::vector<const CItem*> pathParts;
        pathParts.clear();
        const CItem* root = GetEnumRoot();
        for (const CItem* part = this; part != root; part = part->GetParent())
        {
            pathParts.push_back(part);
        }

        std::wstring path = root->IsTypeOrFlag(ITF_MTP) ? FinderMtp::GetPath(root->m_index) : std::wstring{};
        if (!path.empty())
        {
            for (const CItem* part : pathParts | std::views::reverse)
            {
                if (!path.ends_with(L'\\')) path += L'\\';
                path += part->GetNameView();
            }
            return path;
        }
    }

    std::wstring path = GetPathWithoutSlash();
    if (IsTypeOrFlag(IT_DRIVE)) path += L'\\';
    return path;
}

[[msvc::forceinline]] int CItem::CompareLocalName(const CItem* other) const
{
    // Skip identical code units before the locale-aware comparison.
    const auto* a = GetNameBuffer();
    const auto* b = other->GetNameBuffer();
    while (*a && *a == *b)
    {
        ++a;
        ++b;
    }
    if (*a < 128 && *b < 128) [[msvc::forceinline_calls]]
    {
        const int difference = AsciiLower(*a) - AsciiLower(*b);
        if (difference != 0) return signum(difference);
    }
    return signum(_wcsicmp(a, b));
}

int CItem::ComparePath(const CItem* other) const
{
    if (!other) return 1;

    // Synthetic grouping nodes are absent from filesystem paths.
    const auto getValid = [](const CItem* item)
    {
        while (item && item->IsTypeOrFlag(IT_MYCOMPUTER, IT_HLINKS_SET, IT_HLINKS_IDX))
            item = item->GetParent();
        return item;
    };

    const CItem* left = getValid(this);
    const CItem* right = getValid(other);
    if (left == right) return 0;
    if (!left || !right) return left ? 1 : -1;

    // Walk both paths together until we reach siblings or one path runs out.
    for (;;)
    {
        const auto* leftParent = left->GetParent();
        const auto* rightParent = right->GetParent();
        if (leftParent == rightParent) break;
        leftParent = getValid(leftParent);
        rightParent = getValid(rightParent);
        if (leftParent == rightParent) break;
        if (leftParent && rightParent)
        {
            left = leftParent;
            right = rightParent;
            continue;
        }

        // The remaining parents give the depth difference. Restart with the deeper path aligned.
        left = getValid(this);
        right = getValid(other);
        auto& deeper = leftParent ? left : right;
        for (auto* p = leftParent ? leftParent : rightParent; p; p = getValid(p->GetParent()))
            deeper = getValid(deeper->GetParent());
        if (left == right) return leftParent ? 1 : -1;
    }

    // Most path components can use the same comparison as sibling rows.
    if (((left->m_type | right->m_type) & (IT_DRIVE | IT_HLINKS_FILE | ITF_REMOTE)) == IT_NONE)
    {
        if (const int order = left->CompareLocalName(right)) return order;
        return usignum(left->m_nameLen, right->m_nameLen);
    }

    // A drive sorts by its letter and colon, independently of the volume label.
    const auto getSlice = [](const CItem* item)
    {
        const auto view = item->GetNameView();
        return item->IsTypeOrFlag(IT_DRIVE) ? view.substr(0, 2) : view;
    };

    const auto leftView = getSlice(left);
    const auto rightView = getSlice(right);

    // Remote keys are case-sensitive. Windows paths use a case-insensitive prefix comparison.
    if (left->IsTypeOrFlag(ITF_REMOTE) && right->IsTypeOrFlag(ITF_REMOTE))
        return signum(leftView.compare(rightView));

    const size_t length = std::min(leftView.size(), rightView.size());
    if (const int cmp = _wcsnicmp(leftView.data(), rightView.data(), length)) return signum(cmp);

    return (leftView.size() > rightView.size()) - (leftView.size() < rightView.size());
}

std::wstring CItem::GetPathLong() const
{
    if (!SupportsFilesystemApis()) return GetPath();
    return FinderBasic::MakeLongPathCompatible(GetPath());
}

std::wstring CItem::GetFolderPath() const
{
    if (!SupportsFilesystemApis())
        return IsTypeOrFlag(IT_FILE) && GetParent() != nullptr ? GetParent()->GetPath() : GetPath();

    std::wstring path = GetPath();
    if (IsTypeOrFlag(IT_FILE))
    {
        const auto i = path.find_last_of(wds::chrBackslash);
        assert(i != std::wstring::npos);
        path.resize(i + 1);
    }

    return path;
}

std::wstring CItem::GetIconPath() const
{
    // Items without a filesystem path resolve their icon by file type through a synthetic path.
    return SupportsFilesystemApis() || IsMtpRoot() ? GetPath() :
        L"C:\\~" + (IsTypeOrFlag(IT_FILE) ? GetExtension() : std::wstring{});
}

bool CItem::HasUncPath() const
{
    return SupportsFilesystemApis() && GetPath().starts_with(L"\\\\");
}

CItem* CItem::FindItemByPath(const std::wstring& path, const bool findAncestor,
    const ITEMTYPE kind, ChildNameIndex* childNames) const
{
    // Index each visited folder once during a batch, retaining exact names and remote marker kinds.
    const auto findChild = [&](CItem* parent, const std::wstring_view name,
        const std::optional<bool> leaf = std::nullopt) -> CItem*
    {
        if (parent->IsLeaf()) return nullptr;
        const auto matches = [&](const CItem* child)
        {
            return child->GetNameView() == name && (!leaf || child->IsLeaf() == *leaf);
        };

        // Scanning short sibling lists costs less than building a hash index for the batch.
        const auto& children = parent->GetChildren();
        if (childNames == nullptr || children.size() <= 32)
        {
            const auto found = std::ranges::find_if(children, matches);
            return found == children.end() ? nullptr : *found;
        }

        auto [folder, inserted] = childNames->try_emplace(parent);
        if (inserted)
        {
            folder->second.reserve(children.size());
            for (auto* child : children) folder->second.emplace(child->GetNameView(), child);
        }
        const auto [first, last] = folder->second.equal_range(name);
        for (auto it = first; it != last; ++it)
            if (!leaf || it->second->IsLeaf() == *leaf) return it->second;
        return nullptr;
    };

    CItem* root = GetEnumRoot();
    auto roots = root->IsTypeOrFlag(IT_MYCOMPUTER) ?
        std::span(root->GetChildren()) : std::span<CItem* const>(&root, 1);

    const std::wstring wslPath = FinderWsl::GetPathKey(path);
    const std::wstring& lookupPath = wslPath.empty() ? path : wslPath;

    // Virtual-disk trees have share paths outside their Windows parents; cache these roots once per lookup batch.
    std::vector<CItem*> wslRoots;
    if (!wslPath.empty() && !root->IsTypeOrFlag(ITF_WSL))
    {
        ChildNameIndex localNames;
        auto [entry, inserted] = (childNames != nullptr ? *childNames : localNames).try_emplace(nullptr);
        if (inserted) for (std::vector stack(roots.begin(), roots.end()); !stack.empty();)
        {
            CItem* item = stack.back();
            stack.pop_back();
            if (item->IsWslRoot()) entry->second.emplace(item->GetNameView(), item);
            else if (!item->IsLeaf() && item->SupportsFilesystemApis()) stack.append_range(item->GetChildren());
        }
        wslRoots.assign_range(entry->second | std::views::values);
        roots = wslRoots;
    }
    if (StorageSource::IsPath(path))
    {
        // Descend by exact names; a directory and its marker object share one URI and differ only in kind.
        const auto [address, options] = StorageSource::SplitOptions(path);
        for (CItem* item : roots)
        {
            if (!item->IsTypeOrFlag(ITF_REMOTE)) continue;
            const auto [rootAddress, rootOptions] = StorageSource::SplitOptions(item->GetNameView());
            if (rootOptions != options || !address.starts_with(rootAddress)) continue;
            auto names = address.substr(rootAddress.size());
            for (auto slash = names.find(L'/'); slash != names.npos; slash = names.find(L'/'))
            {
                CItem* directory = findChild(item, names.substr(0, slash), false);
                if (directory == nullptr) return findAncestor ? item : nullptr;
                item = directory;
                names.remove_prefix(slash + 1);
            }
            if (names.empty() && kind != IT_FILE) return item;
            CItem* file = kind == IT_DIRECTORY ? nullptr : findChild(item, names, true);
            return file != nullptr || !findAncestor ? file : item;
        }
        return nullptr;
    }

    // Find the most specific enumeration root containing the requested path.
    CItem* current = nullptr;
    size_t rootLength = 0;
    for (CItem* candidate : roots)
    {
        // Local root names already contain their path. Avoid rebuilding it for every lookup in a batch.
        std::wstring storage;
        std::wstring_view rootPath;
        if (wslPath.empty() && candidate->SupportsFilesystemApis() && candidate->IsTypeOrFlag(IT_DIRECTORY, IT_DRIVE) &&
            (!candidate->GetParent() || candidate->GetParent()->IsTypeOrFlag(IT_MYCOMPUTER)))
        {
            rootPath = candidate->GetNameView();
            if (candidate->IsTypeOrFlag(IT_DRIVE)) rootPath = rootPath.substr(0, 2);
        }
        else
        {
            storage = candidate->GetPath();
            if (!wslPath.empty()) storage = FinderWsl::GetPathKey(storage);
            rootPath = storage;
        }
        while (rootPath.ends_with(L'\\')) rootPath.remove_suffix(1);
        if (rootPath.size() <= rootLength || lookupPath.size() < rootPath.size() ||
            (wslPath.empty() ? _wcsnicmp(lookupPath.c_str(), rootPath.data(), rootPath.size()) != 0 :
                !lookupPath.starts_with(rootPath)) ||
            (lookupPath.size() > rootPath.size() && lookupPath[rootPath.size()] != L'\\')) continue;
        current = candidate;
        rootLength = rootPath.size();
    }
    if (current == nullptr) return nullptr;

    // Split the path into components, filtering out empty strings
    for (const auto part : std::views::split(std::wstring_view(lookupPath).substr(rootLength), wds::chrBackslash))
    {
        const std::wstring_view component(part);
        if (component.empty()) continue;
        CItem* child = findChild(current, component);
        if (child == nullptr) return findAncestor ? current : nullptr;
        current = child;
    }

    return current;
}

std::wstring CItem::GetPathWithoutSlash() const
{
    // Collect the components and their final lengths in one walk up the tree.
    struct Part
    {
        const CItem* item;
        size_t length;
        bool slash;
    };
    thread_local std::vector<Part> parts;
    parts.clear();
    size_t length = 0;
    for (auto p = this; p != nullptr; p = p->GetParent()) [[msvc::forceinline_calls]]
    {
        if (p->IsTypeOrFlag(IT_MYCOMPUTER)) continue;
        const bool drive = p->IsTypeOrFlag(IT_DRIVE);
        const auto& part = parts.emplace_back(p, drive ? 2u : p->m_nameLen, drive || p->IsTypeOrFlag(IT_DIRECTORY));
        length += part.length + part.slash;

        // A WSL root names its full \\wsl.localhost path, even inside a drive scan.
        if (p->IsWslRoot()) break;
    }

    // Write each component once into the returned string.
    std::wstring path;
    [[msvc::flatten]] path.resize_and_overwrite(length, [&](wchar_t* out, const size_t size) noexcept
    {
        for (const auto& part : parts | std::views::reverse)
        {
            out = std::copy_n(part.item->GetNameBuffer(), part.length, out);
            if (part.slash) *out++ = wds::chrBackslash;
        }
        return size;
    });

    // Remove trailing backslashes
    if (path.ends_with(wds::chrBackslash))
    {
        if (const auto pos = path.find_last_not_of(wds::chrBackslash); pos != path.npos) path.erase(pos + 1);
    }
    return path;
}

// -----------------------------------------------------------------------------
// Scanning & Done State
// -----------------------------------------------------------------------------

void CItem::SetDone()
{
    if (IsDone())
    {
        return;
    }

    if (SupportsSpaceItems())
    {
        UpdateSpaceItems(true);
    }

    // Sort and set finish time
    if (!IsLeaf())
    {
        SortItemsBySize(COptions::TreeMapUseLogical);
        GetFolderInfo()->m_tfinish = GetScanTickCount();
    }

    // Publish completion after sorting children and recording the finish time.
    SetFlag(ITF_DONE);
}

void CItem::UpwardSetUndone() noexcept
{
    for (auto p = this; p != nullptr; p = p->GetParent())
    {
        if (p->SupportsSpaceItems() && p->IsDone())
        {
            if (CItem* unknown = p->FindChildByType(IT_UNKNOWN); unknown != nullptr)
            {
                p->UpwardSubtractSizePhysical(unknown->GetSizePhysical());
                unknown->SetSizePhysical(0);
            }
        }

        p->SetFlag(ITF_DONE, true);
    }
}

void CItem::UpwardAddReadJobs(const ULONG count) const noexcept
{
    if (IsLeaf() || count == 0) return;
    auto* info = GetFolderInfo();
    if (info->m_jobs == 0) info->m_tstart = GetScanTickCount();
    for (auto p = this; p != nullptr; p = p->GetParent())
    {
        if (p->IsTypeOrFlag(IT_FILE)) continue;
        p->GetFolderInfo()->m_jobs += count;
    }
}

void CItem::UpwardSubtractReadJobs(const ULONG count) noexcept
{
    if (count == 0 || IsTypeOrFlag(IT_FILE)) return;
    for (auto p = this; p != nullptr; p = p->GetParent())
    {
        if (p->GetFolderInfo()->m_jobs.fetch_sub(count) == count)
        {
            p->SetDone();
        }
    }
}

ULONGLONG CItem::GetTicksWorked() const noexcept
{
    if (IsLeaf()) return 0;
    return GetFolderInfo()->m_tfinish > 0 ? (GetFolderInfo()->m_tfinish - GetFolderInfo()->m_tstart) :
        (GetFolderInfo()->m_tstart > 0) ? (GetScanTickCount() - GetFolderInfo()->m_tstart) : 0;
}

void CItem::ResetScanStartTime() const noexcept
{
    auto* info = GetFolderInfo();
    if (!info) return;
    info->m_tfinish = 0;
    info->m_tstart = GetScanTickCount();
}

ULONG CItem::GetScanTickCount() noexcept
{
    const ULONGLONG state = scanClockState.load(std::memory_order_relaxed);
    const ULONGLONG activeMilliseconds = (state & SCAN_CLOCK_SUSPENDED) != 0 ?
        state & ~SCAN_CLOCK_SUSPENDED : GetTickCount64() - state;
    return static_cast<ULONG>(activeMilliseconds / 1000ull);
}

void CItem::SuspendScanClock() noexcept
{
    const ULONGLONG state = scanClockState.load(std::memory_order_relaxed);
    if ((state & SCAN_CLOCK_SUSPENDED) != 0) return;

    const ULONGLONG activeMilliseconds = GetTickCount64() - state;
    assert((activeMilliseconds & SCAN_CLOCK_SUSPENDED) == 0);
    scanClockState.store(SCAN_CLOCK_SUSPENDED | activeMilliseconds, std::memory_order_relaxed);
}

void CItem::ResumeScanClock() noexcept
{
    const ULONGLONG state = scanClockState.load(std::memory_order_relaxed);
    if ((state & SCAN_CLOCK_SUSPENDED) == 0) return;

    const ULONGLONG activeMilliseconds = state & ~SCAN_CLOCK_SUSPENDED;
    scanClockState.store(GetTickCount64() - activeMilliseconds, std::memory_order_relaxed);
}

void CItem::SortItemsBySize(const bool logical) const
{
    if (IsLeaf()) return;

    // sort by size for proper treemap rendering
    const auto sort = [this, logical]
    {
        auto& children = GetFolderInfo()->m_children;
        children.shrink_to_fit();

        // Keep size comparisons inside the sort's inner loop.
        std::sort(children.begin(), children.end(), [logical] [[msvc::forceinline]] (const CItem* a, const CItem* b)
        {
            [[msvc::flatten]] return logical ? a->GetSizeLogical() > b->GetSizeLogical() :
                a->GetSizePhysical() > b->GetSizePhysical();
        });
    };
    if (!MutateHiddenChildren(sort)) CMainFrame::Get()->InvokeInMessageThread(sort);
}

void CItem::UpdateStatsFromDisk()
{
    assert(!IsTypeOrFlag(IT_FILE, IT_DIRECTORY, IT_DRIVE) || GetParentDrive() == nullptr ||
        FindHardlinksItem() == nullptr);

    // Remote metadata is supplied by its enumeration backend.
    if (!SupportsFilesystemApis()) return;

    if (IsTypeOrFlag(IT_DIRECTORY))
    {
        FinderBasic finder(true);
        if (finder.FindFile(GetPath()))
        {
            SetLastChange(finder.GetLastWriteTime());
            SetAttributes(finder.GetAttributes());
            SetReparseTag(finder.GetReparseTag());
            SetIndex(finder.GetIndex());
        }
        else if (GetAttributes() == INVALID_FILE_ATTRIBUTES)
        {
            // Correct potentially invalid attributes on root items
            if (const DWORD attr = GetFileAttributes(GetPathLong().c_str()); attr != INVALID_FILE_ATTRIBUTES)
            {
                SetAttributes(attr);
            }
        }
    }
    else if (IsTypeOrFlag(IT_DRIVE))
    {
        if (const SmartPointer handle(CloseHandle, CreateFile(GetPathLong().c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr)); handle != INVALID_HANDLE_VALUE)
        {
            FILETIME lastChange{};
            if (GetFileTime(handle, nullptr, nullptr, &lastChange)) SetLastChange(lastChange);
        }
    }
}

void CItem::ScanRemoteFlat(FinderRemote& finder, BlockingQueue<CItem*>* queue)
{
    // Build the hierarchy directly from flat pages without scheduling synthetic prefixes for network reads.
    std::unordered_map<std::wstring, CItem*, string_hash, std::equal_to<>> directories{ { L"", this } };
    std::optional<ScanBatch> batch;
    const auto addDirectory = [queue](CItem* parent, const std::wstring_view name)
    {
        auto* child = CItem::Create(IT_DIRECTORY, StorageSource::EscapeName(name));
        child->SetAttributes(FILE_ATTRIBUTE_DIRECTORY);
        ScanBatch directoryBatch(parent, queue);
        directoryBatch.Add(child);
        directoryBatch.Flush();
        return child;
    };
    finder.UseFlatListing(true);
    for (bool found = finder.FindFile(this); found; found = finder.FindNext())
    {
        queue->WaitIfSuspended();
        const auto relative = finder.GetRelativeKey();
        size_t start = 0;
        CItem* parent = this;
        for (size_t slash = relative.find(L'/'); slash != relative.npos; slash = relative.find(L'/', start))
        {
            const auto prefix = relative.substr(0, slash + 1);
            if (const auto foundDirectory = directories.find(prefix); foundDirectory != directories.end())
                parent = foundDirectory->second;
            else
            {
                parent = addDirectory(parent, relative.substr(start, slash - start));
                directories.emplace(prefix, parent);
            }
            start = slash + 1;
        }
        finder.SetEntryName(relative.substr(start));
        if (finder.IsDirectory())
        {
            if (start == relative.size()) parent->UpwardUpdateLastChange(finder.GetLastWriteTime());
            else
            {
                auto [entry, inserted] = directories.try_emplace(std::wstring(relative) + L"/", nullptr);
                if (inserted) entry->second = addDirectory(parent, finder.GetFileName());
                entry->second->UpwardUpdateLastChange(finder.GetLastWriteTime());
            }
            continue;
        }
        if (CFiltering::IsFilterActive() && CFiltering::IsFilteredOut(finder.GetFileName(), {},
            finder.GetFileSizeLogical(), finder.GetLastWriteTime())) continue;
        if (!batch || batch->GetParent() != parent) batch.emplace(parent, queue);
        parent->AddFile(finder, *batch);
        batch->FlushIfNeeded();
    }
    batch.reset();

    // On partial failure, retain listed children and attach the error message only to the root.
    const auto& result = finder.GetResult();
    for (auto* directory : directories | std::views::values)
    {
        directory->SetScanResult({ result.outcome, directory == this ? result.error : L"" });
        if (directory != this) directory->SetDone();
    }
}

void CItem::ScanNtfs(const FinderNtfsContext& contextNtfs, const ULONGLONG startRecordIndex,
    BlockingQueue<CItem*>* queue, const std::vector<WslDistro>* wslDisks)
{
    const auto* volumePtr = contextNtfs.FindVolume(this);
    if (volumePtr == nullptr) return;
    const auto& volume = *volumePtr;

    // Snapshot scan options once per subtree traversal to avoid repeated global loads in hot loops.
    const bool updateViews = !CDirStatApp::Get()->GetReportCommand().IsExport();
    const bool scanDuplicates = COptions::ScanForDuplicates;
    const bool sortLogical = COptions::TreeMapUseLogical;
    const bool filterActive = CFiltering::IsFilterActive();
    const bool filterDirectories = CFiltering::HasDirectoryFilters();
    const bool hasDirectoryIncludes = CFiltering::HasDirectoryIncludes();
    const bool excludeHiddenDir = COptions::ExcludeHiddenDirectory;
    const bool excludeProtectedDir = COptions::ExcludeProtectedDirectory;
    const bool excludeHiddenFile = COptions::ExcludeHiddenFile;
    const bool excludeProtectedFile = COptions::ExcludeProtectedFile;
    const bool excludeSymlinksFile = COptions::ExcludeSymbolicLinksFile;
    const bool excludeDropboxIgnored = COptions::ExcludeDropboxIgnored;
    const bool hasWslDisks = wslDisks != nullptr && !wslDisks->empty();

    static constexpr size_t DupeBatchSize = 128;
    static constexpr size_t MaxBatchSize = 512;
    static constexpr ULONGLONG UiFlushIntervalMs = 100;

    // Record MFT ancestors above this subtree root so stolen subtrees remain cycle-safe.
    std::vector<ULONGLONG> fixedAncestors;
    if (!IsScanRoot())
    {
        const CItem* enumRoot = GetEnumRoot();
        for (const CItem* p = GetParent(); p != nullptr; p = p->GetParent())
        {
            if (p == enumRoot)
            {
                fixedAncestors.push_back(FinderNtfsContext::NtfsNodeRoot);
                break;
            }
            if (!p->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY) || p->IsTypeOrFlag(ITF_BASIC)) break;
            fixedAncestors.push_back(p->GetIndex() & FinderNtfsContext::NtfsRecordMask);
        }
    }

    struct Frame
    {
        CItem* dir = nullptr;
        ULONGLONG recordIndex = 0;
        std::vector<std::pair<CItem*, ULONGLONG>> subDirs;
        std::vector<CItem*> externalDirs;
        size_t nextSubDir = 0;
        size_t pathPrefixLen = 0;
        ULONGLONG pendingPhysical = 0;
        ULONGLONG pendingLogical = 0;
        ULONG pendingFiles = 0;
        ULONG pendingFolders = 0;
        FILETIME pendingLastChange{};
        bool directoryIncluded = false;
        bool hasLocalReadJob = false;
        bool visitedChildren = false;
    };

    static constexpr auto compareTop = [](const CItem* lhs, const CItem* rhs) noexcept
    {
        const auto lhsSize = lhs->GetSizeLogical();
        const auto rhsSize = rhs->GetSizeLogical();
        return lhsSize != rhsSize ? lhsSize > rhsSize : std::less<const CItem*>{}(lhs, rhs);
    };

    // Keep worker-local caches and pending deltas in an RAII state so cancellation or filter errors unwind cleanly.
    struct WalkState
    {
        const bool updateViews;
        std::vector<Frame> frames;
        std::vector<CItem*> batchChildren;
        std::vector<CItem*> batchDuplicates;
        std::unordered_map<std::wstring, std::pair<ULONGLONG, ULONGLONG>, string_hash, std::equal_to<>> extensions;
        std::wstring extBuf;
        std::vector<CItem*> topCandidates;
        ULONGLONG topFloor = 0;
        size_t topLimit = 0;
        bool topHasFloor = false;
        ULONGLONG lastUiFlushTick = GetTickCount64();

        explicit WalkState(const bool updateViewsIn) : updateViews(updateViewsIn) {}

        static void ApplyLocalStats(CItem* target, const ULONGLONG physical, const ULONGLONG logical,
            const ULONG files, const ULONG folders, const FILETIME lastChange) noexcept
        {
            if (physical != 0) target->m_sizePhysical.fetch_add(physical, std::memory_order_relaxed);
            if (logical != 0) target->m_sizeLogical.fetch_add(logical, std::memory_order_relaxed);
            if (files != 0 || folders != 0)
            {
                auto* info = target->GetFolderInfo();
                if (files != 0) info->m_files.fetch_add(files, std::memory_order_relaxed);
                if (folders != 0) info->m_subdirs.fetch_add(folders, std::memory_order_relaxed);
            }
            if (const auto value = std::bit_cast<ULONGLONG>(lastChange); value != 0)
            {
                auto previous = target->m_lastChange.load(std::memory_order_relaxed);
                while (previous < value && !target->m_lastChange.compare_exchange_weak(previous, value,
                    std::memory_order_relaxed)) {}
            }
        }

        void FlushPendingStats() noexcept
        {
            if (frames.empty()) return;

            ULONGLONG carryPhysical = 0;
            ULONGLONG carryLogical = 0;
            ULONG carryFiles = 0;
            ULONG carryFolders = 0;
            FILETIME carryLastChange{};

            for (size_t i = frames.size(); i-- > 0;)
            {
                auto& frame = frames[i];
                carryPhysical += std::exchange(frame.pendingPhysical, 0);
                carryLogical += std::exchange(frame.pendingLogical, 0);
                carryFiles += std::exchange(frame.pendingFiles, 0);
                carryFolders += std::exchange(frame.pendingFolders, 0);
                carryLastChange = std::max(carryLastChange, std::exchange(frame.pendingLastChange, FILETIME{}));
                if (carryPhysical != 0 || carryLogical != 0 || carryFiles != 0 ||
                    carryFolders != 0 || std::bit_cast<ULONGLONG>(carryLastChange) != 0)
                {
                    ApplyLocalStats(frame.dir, carryPhysical, carryLogical, carryFiles, carryFolders, carryLastChange);
                }
            }

            if (CItem* parent = frames.front().dir->GetParent(); parent != nullptr &&
                (carryPhysical != 0 || carryLogical != 0 || carryFiles != 0 ||
                    carryFolders != 0 || std::bit_cast<ULONGLONG>(carryLastChange) != 0))
            {
                parent->UpwardAddSizePhysical(carryPhysical);
                parent->UpwardAddSizeLogical(carryLogical);
                parent->UpwardAddCounts(carryFiles, carryFolders);
                parent->UpwardUpdateLastChange(carryLastChange);
            }
        }

        void AttachBatchChildren(CItem* parent)
        {
            if (batchChildren.empty()) return;
            const auto append = [&]
            {
                auto& dest = parent->GetFolderInfo()->m_children;
                if (dest.empty()) dest.reserve(batchChildren.size());
                dest.append_range(batchChildren);
            };
            if (!parent->MutateHiddenChildren(append))
            {
                // Publish updated totals before notifying visible rows.
                FlushPendingStats();
                CMainFrame::Get()->InvokeInMessageThread([&]
                {
                    append();
                    if (!updateViews || !parent->IsExpanded()) return;
                    const std::vector<CTreeListItem*> rows(batchChildren.begin(), batchChildren.end());
                    CFileTreeControl::Get()->OnChildrenAdded(parent, rows);
                });
            }
            batchChildren.clear();
        }

        void FlushExtensions()
        {
            if (extensions.empty()) return;
            for (const auto& [extension, totals] : extensions)
            {
                auto* record = CWinDirStatModel::Get()->GetExtensionDataRecord(extension);
                record->files.fetch_add(totals.first, std::memory_order_relaxed);
                record->bytes.fetch_add(totals.second, std::memory_order_relaxed);
            }
            extensions.clear();
        }

        void FlushTop()
        {
            if (topCandidates.empty()) return;
            if (topLimit > 0 && topCandidates.size() >= topLimit)
            {
                topFloor = std::max(topFloor, topCandidates.front()->GetSizeLogical());
                topHasFloor = true;
            }
            for (CItem* file : topCandidates) CFileTopControl::Get()->ProcessTop(file);
            topCandidates.clear();
        }

        void FlushAll(const bool drivePacman)
        {
            FlushPendingStats();
            FlushExtensions();
            FlushTop();
            if (drivePacman && !frames.empty()) frames.back().dir->UpwardDrivePacman();
            lastUiFlushTick = GetTickCount64();
        }

        ~WalkState()
        {
            if (!batchChildren.empty())
            {
                if (!frames.empty())
                {
                    try { AttachBatchChildren(frames.back().dir); }
                    catch (...)
                    {
                        for (const CItem* child : batchChildren) delete child;
                        batchChildren.clear();
                        topCandidates.clear();
                    }
                }
                else
                {
                    for (const CItem* child : batchChildren) delete child;
                    batchChildren.clear();
                    topCandidates.clear();
                }
            }
            FlushPendingStats();
            try { FlushExtensions(); }
            catch (...) {}
            try { FlushTop(); }
            catch (...) {}
        }
    } state(updateViews);

    state.batchChildren.reserve(MaxBatchSize);
    if (scanDuplicates) state.batchDuplicates.reserve(DupeBatchSize);
    if (updateViews)
    {
        state.topLimit = 2 * static_cast<size_t>(std::max(0, COptions::LargeFileCount.Obj())) + 1;
        state.topCandidates.reserve(std::min<size_t>(state.topLimit, 256));
    }

    const auto addExtension = [&](const std::wstring_view name, const ULONGLONG logicalSize)
    {
        std::wstring_view ext;
        bool lowercase = true;
        for (size_t i = name.size(); i > 0; --i)
        {
            const wchar_t c = name[i - 1];
            if (c == L'.')
            {
                ext = name.substr(i - 1);
                if (!lowercase)
                {
                    state.extBuf.assign(ext);
                    _wcslwr_s(state.extBuf.data(), state.extBuf.size() + 1);
                    ext = state.extBuf;
                }
                break;
            }
            if (c >= 128 || AsciiLower(c) != c) lowercase = false;
        }
        auto it = state.extensions.find(ext);
        if (it == state.extensions.end())
            it = state.extensions.emplace(std::wstring(ext), std::pair<ULONGLONG, ULONGLONG>{}).first;
        ++it->second.first;
        it->second.second += logicalSize;
    };

    const auto addTopCandidate = [&](CItem* file, const ULONGLONG logicalSize)
    {
        if (state.topHasFloor && logicalSize < state.topFloor) return;
        if (state.topCandidates.size() < state.topLimit)
        {
            state.topCandidates.push_back(file);
            std::ranges::push_heap(state.topCandidates, compareTop);
        }
        else if (compareTop(file, state.topCandidates.front()))
        {
            std::ranges::pop_heap(state.topCandidates, compareTop);
            state.topCandidates.back() = file;
            std::ranges::push_heap(state.topCandidates, compareTop);
        }
    };

    const auto isAncestorRecord = [&](const ULONGLONG recordIndex) noexcept
    {
        for (const auto& frame : state.frames)
            if (frame.recordIndex == recordIndex) return true;
        for (const ULONGLONG ancestor : fixedAncestors)
            if (ancestor == recordIndex) return true;
        return false;
    };

    const auto buildChildDisplayPath = [](const CItem* parent, const std::wstring_view name)
    {
        std::wstring path = parent->GetPath();
        if (!path.ends_with(L'\\')) path += L'\\';
        path += name;
        return path;
    };

    const auto processBatchDuplicates = [&]
    {
        if (state.batchDuplicates.empty()) return;
        const auto duplicates = std::exchange(state.batchDuplicates, {});
        for (CItem* file : duplicates) CFileDupeControl::Get()->ProcessDuplicate(file, queue);
        state.lastUiFlushTick = GetTickCount64();
    };

    const auto ensureLocalReadJobs = [&](const size_t throughIndex)
    {
        for (size_t j = 1; j <= throughIndex; ++j)
        {
            if (!state.frames[j].hasLocalReadJob)
            {
                state.frames[j].dir->UpwardAddReadJobs(1);
                state.frames[j].hasLocalReadJob = true;
            }
        }
    };

    // Maintain a single reusable path string only when directory filters need full child paths.
    std::wstring currentPath;
    Frame rootFrame;
    rootFrame.dir = this;
    rootFrame.recordIndex = startRecordIndex;
    if (filterDirectories)
    {
        currentPath = GetPathWithoutSlash();
        currentPath += L'\\';
        rootFrame.pathPrefixLen = currentPath.size();
        rootFrame.directoryIncluded = CFiltering::CanReuseDirectoryMatch(currentPath);
    }
    state.frames.push_back(std::move(rootFrame));

    while (!state.frames.empty())
    {
        auto& frame = state.frames.back();

        if (!frame.visitedChildren)
        {
            frame.visitedChildren = true;
            const auto entries = volume.GetChildren(frame.recordIndex);
            if (entries.empty())
            {
                if (GetTickCount64() - state.lastUiFlushTick >= UiFlushIntervalMs ||
                    queue->IsPauseOrCancelRequested())
                {
                    state.FlushAll(true);
                    queue->WaitIfSuspended();
                }
                frame.dir->SetScanResult({ ScanOutcome::Complete, {} });
            }
            else
            {
                ScanResult dirResult{ ScanOutcome::Complete, {} };
                const bool parentReserved = frame.dir->IsTypeOrFlag(ITF_RESERVED);
                const bool checkFilePath = !frame.directoryIncluded && hasDirectoryIncludes;
                std::wstring wslDirPath;
                bool chunked = false;
                bool hasNonLeafSubdir = false;
                size_t inspected = 0;

                for (const auto& entry : entries)
                {
                    if ((++inspected & 0xFF) == 0 && queue->IsPauseOrCancelRequested())
                    {
                        chunked = true;
                        state.AttachBatchChildren(frame.dir);
                        state.FlushAll(true);
                        queue->WaitIfSuspended();
                        processBatchDuplicates();
                    }

                    const ULONGLONG recordIndex = entry.FileReference & FinderNtfsContext::NtfsRecordMask;
                    const auto* record = volume.GetRecord(recordIndex);
                    if (record == nullptr)
                    {
                        if (dirResult.error.empty())
                            dirResult = { ScanOutcome::Partial,
                                buildChildDisplayPath(frame.dir, volume.GetName(entry)) + L": " +
                                TranslateError(ERROR_INVALID_DATA) };
                        continue;
                    }

                    const DWORD attributes = record->Attributes;
                    const bool isDirectory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                    const std::wstring_view name = volume.GetName(entry);
                    const DWORD reparseTag = record->ReparsePointTag;
                    const bool isHidden = (attributes & FILE_ATTRIBUTE_HIDDEN) != 0;
                    const bool isHiddenSystem = (attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) ==
                        (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);

                    if (isDirectory)
                    {
                        if (excludeHiddenDir && isHidden ||
                            excludeProtectedDir && isHiddenSystem ||
                            excludeDropboxIgnored && record->HasIgnoredStream)
                        {
                            continue;
                        }
                        if (filterDirectories)
                        {
                            currentPath.resize(frame.pathPrefixLen);
                            currentPath += name;
                            if (CFiltering::IsFilteredOut(currentPath)) continue;
                        }

                        const bool isProtectedReparse =
                            (attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_REPARSE_POINT)) ==
                            (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_REPARSE_POINT);
                        const bool follow = !isProtectedReparse && CDirStatApp::Get()->IsFollowingAllowed(reparseTag);
                        const bool requiresBasic = reparseTag == IO_REPARSE_TAG_MOUNT_POINT ||
                            reparseTag == IO_REPARSE_TAG_SYMLINK || reparseTag == IO_REPARSE_TAG_JUNCTION_POINT;
                        const ITEMTYPE reservedFlag =
                            (recordIndex < FinderNtfsContext::NtfsReservedMax || parentReserved) ? ITF_RESERVED : ITF_NONE;
                        const ITEMTYPE basicFlag = (requiresBasic && follow) ? ITF_BASIC : ITF_NONE;

                        auto* const child = CItem::Create(IT_DIRECTORY | reservedFlag | basicFlag, name,
                            record->LastModifiedTime, 0, 0, entry.FileReference, attributes, 0, 0);
                        if (reparseTag != 0) child->SetReparseTag(reparseTag);
                        child->SetParent(frame.dir);
                        state.batchChildren.push_back(child);
                        ++frame.pendingFolders;
                        frame.pendingLastChange = std::max(frame.pendingLastChange, record->LastModifiedTime);

                        const auto markEmptyDirDone = [](CItem* dir, ScanResult result)
                        {
                            assert(!dir->SupportsSpaceItems() && !dir->IsDone());
                            const ULONG tick = GetScanTickCount();
                            auto* info = dir->GetFolderInfo();
                            info->m_tstart.store(tick, std::memory_order_relaxed);
                            info->m_tfinish.store(tick, std::memory_order_relaxed);
                            dir->SetScanResult(std::move(result));
                            dir->SetFlag(ITF_DONE);
                        };

                        if (!follow)
                        {
                            markEmptyDirDone(child, { ScanOutcome::Complete, {} });
                        }
                        else if (requiresBasic)
                        {
                            hasNonLeafSubdir = true;
                            frame.externalDirs.push_back(child);
                        }
                        else if (isAncestorRecord(recordIndex))
                        {
                            markEmptyDirDone(child, { ScanOutcome::Partial,
                                buildChildDisplayPath(frame.dir, name) + L": " + TranslateError(ERROR_INVALID_DATA) });
                        }
                        else if (!volume.HasChildren(recordIndex))
                        {
                            markEmptyDirDone(child, { ScanOutcome::Complete, {} });
                        }
                        else
                        {
                            hasNonLeafSubdir = true;
                            frame.subDirs.emplace_back(child, recordIndex);
                        }
                    }
                    else
                    {
                        if (excludeHiddenFile && isHidden ||
                            excludeProtectedFile && isHiddenSystem ||
                            excludeSymlinksFile && reparseTag == IO_REPARSE_TAG_SYMLINK ||
                            excludeDropboxIgnored && record->HasIgnoredStream)
                        {
                            continue;
                        }
                        if (filterActive)
                        {
                            std::wstring_view filePath;
                            if (checkFilePath)
                            {
                                currentPath.resize(frame.pathPrefixLen);
                                currentPath += name;
                                filePath = currentPath;
                            }
                            if (CFiltering::IsFilteredOut(name, filePath, record->LogicalSize,
                                record->LastModifiedTime, frame.directoryIncluded))
                            {
                                continue;
                            }
                        }

                        // Show a running distribution's virtual disk as the files it holds.
                        if (hasWslDisks && name.size() > 5 &&
                            _wcsnicmp(name.data() + name.size() - 5, L".vhdx", 5) == 0)
                        {
                            if (wslDirPath.empty()) wslDirPath = FinderWsl::ExpandShortNames(frame.dir->GetPathWithoutSlash());
                            std::wstring path = wslDirPath + L'\\';
                            path += name;
                            if (const auto distro = std::ranges::find_if(*wslDisks, [&](const WslDistro& disk)
                                { return _wcsicmp(disk.vhdPath.c_str(), path.c_str()) == 0; }); distro != wslDisks->end())
                            {
                                auto* const disk = CItem::Create(IT_DIRECTORY | ITF_WSL,
                                    FinderWsl::GetRootPath(distro->name), record->LastModifiedTime,
                                    0, 0, 0, FILE_ATTRIBUTE_DIRECTORY, 0, 0);
                                disk->SetParent(frame.dir);
                                state.batchChildren.push_back(disk);
                                ++frame.pendingFolders;
                                frame.pendingLastChange = std::max(frame.pendingLastChange, record->LastModifiedTime);
                                hasNonLeafSubdir = true;
                                frame.externalDirs.push_back(disk);
                                continue;
                            }
                        }

                        const ITEMTYPE reservedFlag =
                            (recordIndex < FinderNtfsContext::NtfsReservedMax || parentReserved) ? ITF_RESERVED : ITF_NONE;
                        const ITEMTYPE extFlag = updateViews ? ITF_EXTDATA : ITF_NONE;
                        auto* const child = CItem::Create(IT_FILE | ITF_DONE | reservedFlag | extFlag, name,
                            record->LastModifiedTime, record->PhysicalSize, record->LogicalSize,
                            entry.FileReference, attributes, 0, 0);
                        if (reparseTag != 0) child->SetReparseTag(reparseTag);
                        child->SetParent(frame.dir);
                        state.batchChildren.push_back(child);
                        frame.pendingPhysical += record->PhysicalSize;
                        frame.pendingLogical += record->LogicalSize;
                        ++frame.pendingFiles;
                        frame.pendingLastChange = std::max(frame.pendingLastChange, record->LastModifiedTime);

                        if (updateViews)
                        {
                            addExtension(name, record->LogicalSize);
                            addTopCandidate(child, record->LogicalSize);
                        }
                        if (scanDuplicates) state.batchDuplicates.push_back(child);
                    }

                    if ((scanDuplicates && state.batchDuplicates.size() >= DupeBatchSize) ||
                        state.batchChildren.size() >= MaxBatchSize)
                    {
                        chunked = true;
                        state.AttachBatchChildren(frame.dir);
                        if (!state.batchDuplicates.empty())
                        {
                            state.FlushAll(true);
                            queue->WaitIfSuspended();
                            processBatchDuplicates();
                        }
                        else if (GetTickCount64() - state.lastUiFlushTick >= UiFlushIntervalMs ||
                            queue->IsPauseOrCancelRequested())
                        {
                            state.FlushAll(true);
                            queue->WaitIfSuspended();
                        }
                    }
                }

                // Single-pass finalization for hidden leaf directories avoids a second view-state lock for sorting.
                if (!chunked && !hasNonLeafSubdir && state.frames.size() > 1 && state.batchDuplicates.empty())
                {
                    if (queue->IsPauseOrCancelRequested())
                    {
                        queue->WaitIfSuspended();
                    }

                    if (state.batchChildren.size() > 1)
                    {
                        std::sort(state.batchChildren.begin(), state.batchChildren.end(),
                            [sortLogical] [[msvc::forceinline]] (const CItem* a, const CItem* b)
                            {
                                [[msvc::flatten]] return sortLogical ? a->GetSizeLogical() > b->GetSizeLogical() :
                                    a->GetSizePhysical() > b->GetSizePhysical();
                            });
                    }

                    auto& parentFrame = state.frames[state.frames.size() - 2];
                    WalkState::ApplyLocalStats(frame.dir, frame.pendingPhysical, frame.pendingLogical,
                        frame.pendingFiles, frame.pendingFolders, frame.pendingLastChange);
                    parentFrame.pendingPhysical += std::exchange(frame.pendingPhysical, 0);
                    parentFrame.pendingLogical += std::exchange(frame.pendingLogical, 0);
                    parentFrame.pendingFiles += std::exchange(frame.pendingFiles, 0);
                    parentFrame.pendingFolders += std::exchange(frame.pendingFolders, 0);
                    parentFrame.pendingLastChange = std::max(parentFrame.pendingLastChange,
                        std::exchange(frame.pendingLastChange, FILETIME{}));
                    frame.dir->SetScanResult(dirResult);

                    const auto finalizeHidden = [&]
                    {
                        assert(!frame.dir->SupportsSpaceItems() && !frame.dir->IsDone());
                        auto& dest = frame.dir->GetFolderInfo()->m_children;
                        if (!state.batchChildren.empty())
                        {
                            dest.reserve(state.batchChildren.size());
                            dest.append_range(state.batchChildren);
                        }
                        frame.dir->GetFolderInfo()->m_tfinish = GetScanTickCount();
                        frame.dir->SetFlag(ITF_DONE);
                    };
                    if (frame.dir->MutateHiddenChildren(finalizeHidden))
                    {
                        state.batchChildren.clear();
                        state.frames.pop_back();
                        if (filterDirectories) currentPath.resize(state.frames.back().pathPrefixLen);
                    }
                    else
                    {
                        state.AttachBatchChildren(frame.dir);
                        CItem* const finishedDir = frame.dir;
                        state.frames.pop_back();
                        if (filterDirectories) currentPath.resize(state.frames.back().pathPrefixLen);
                        finishedDir->SetDone();
                    }

                    if (GetTickCount64() - state.lastUiFlushTick >= UiFlushIntervalMs ||
                        queue->IsPauseOrCancelRequested())
                    {
                        state.FlushAll(true);
                        queue->WaitIfSuspended();
                    }
                    continue;
                }

                state.AttachBatchChildren(frame.dir);

                if (!frame.externalDirs.empty())
                {
                    ensureLocalReadJobs(state.frames.size() - 1);
                    for (CItem* ext : frame.externalDirs)
                    {
                        ext->UpwardAddReadJobs(1);
                        queue->Push(ext);
                    }
                    frame.externalDirs.clear();
                }

                if (!state.batchDuplicates.empty())
                {
                    state.FlushAll(true);
                    queue->WaitIfSuspended();
                    processBatchDuplicates();
                    queue->WaitIfSuspended();
                }
                else if (GetTickCount64() - state.lastUiFlushTick >= UiFlushIntervalMs ||
                    queue->IsPauseOrCancelRequested())
                {
                    state.FlushAll(true);
                    queue->WaitIfSuspended();
                }

                frame.dir->SetScanResult(dirResult);
            }
        }

        // Hand off the shallowest unvisited subtree only when another scan worker is idle.
        while (queue->NeedsWork())
        {
            size_t donorIndex = state.frames.size();
            for (size_t i = 0; i < state.frames.size(); ++i)
            {
                const size_t remaining = state.frames[i].subDirs.size() - state.frames[i].nextSubDir;
                if (remaining > 1 || (remaining == 1 && i + 1 < state.frames.size()))
                {
                    donorIndex = i;
                    break;
                }
            }
            if (donorIndex == state.frames.size()) break;

            auto& donor = state.frames[donorIndex];
            CItem* const stolenDir = donor.subDirs.back().first;
            donor.subDirs.pop_back();

            ensureLocalReadJobs(donorIndex);
            stolenDir->UpwardAddReadJobs(1);
            queue->Push(stolenDir);
        }

        auto& current = state.frames.back();
        if (current.nextSubDir < current.subDirs.size())
        {
            const auto [nextDir, nextRecord] = current.subDirs[current.nextSubDir++];
            nextDir->ResetScanStartTime();
            Frame childFrame;
            childFrame.dir = nextDir;
            childFrame.recordIndex = nextRecord;
            if (filterDirectories)
            {
                currentPath.resize(current.pathPrefixLen);
                currentPath += nextDir->GetNameView();
                currentPath += L'\\';
                childFrame.pathPrefixLen = currentPath.size();
                childFrame.directoryIncluded = current.directoryIncluded ||
                    CFiltering::CanReuseDirectoryMatch(currentPath);
            }
            state.frames.push_back(std::move(childFrame));
            continue;
        }

        if (state.frames.size() > 1)
        {
            auto& parentFrame = state.frames[state.frames.size() - 2];
            WalkState::ApplyLocalStats(current.dir, current.pendingPhysical, current.pendingLogical,
                current.pendingFiles, current.pendingFolders, current.pendingLastChange);
            parentFrame.pendingPhysical += std::exchange(current.pendingPhysical, 0);
            parentFrame.pendingLogical += std::exchange(current.pendingLogical, 0);
            parentFrame.pendingFiles += std::exchange(current.pendingFiles, 0);
            parentFrame.pendingFolders += std::exchange(current.pendingFolders, 0);
            parentFrame.pendingLastChange = std::max(parentFrame.pendingLastChange,
                std::exchange(current.pendingLastChange, FILETIME{}));

            CItem* const finishedDir = current.dir;
            const bool hadLocalJob = current.hasLocalReadJob;
            state.frames.pop_back();
            if (filterDirectories) currentPath.resize(state.frames.back().pathPrefixLen);

            if (hadLocalJob) finishedDir->UpwardSubtractReadJobs(1);
            else finishedDir->SetDone();

            if (GetTickCount64() - state.lastUiFlushTick >= UiFlushIntervalMs ||
                queue->IsPauseOrCancelRequested())
            {
                state.FlushAll(true);
                queue->WaitIfSuspended();
            }
        }
        else
        {
            state.FlushAll(true);
            state.frames.pop_back();
        }
    }
}

void CItem::ScanItems(BlockingQueue<CItem*> * queue, FinderNtfsContext& contextNtfs, FinderBasicContext& contextBasic,
    FinderWslContext& contextWsl, std::unordered_map<const CItem*, FinderBasicContext>* folderContexts,
    const std::shared_ptr<StorageSource>& remoteSource, const std::vector<WslDistro>* wslDisks)
{
    // Reuse storage finders throughout this worker.
    FinderWsl finderWsl(&contextWsl);
    FinderMtp finderMtp;
    FinderRemote finderRemote(remoteSource, queue);
    const bool filterDirectories = CFiltering::HasDirectoryFilters();

    for (auto itemOpt = queue->Pop(); itemOpt.has_value(); itemOpt = queue->Pop())
    {
        // Fetch item from queue
        CItem* const item = itemOpt.value();

        // Mark the time we started evaluating this node
        item->ResetScanStartTime();

        if (filterDirectories && item->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY) &&
            CFiltering::IsFilteredOut(item->GetPath(), item->IsTypeOrFlag(ITF_REMOTE) && item->IsScanRoot()))
        {
            item->SetScanResult({ ScanOutcome::Complete, {} });
            item->UpwardSubtractReadJobs(1);
            item->UpwardDrivePacman();
            continue;
        }

        if (item->IsTypeOrFlag(IT_DRIVE, IT_DIRECTORY))
        {
            // Materialize elevated local NTFS drive scans and work-stolen subtrees directly from the MFT index.
            // Folder scan roots stay on FinderBasic so small elevated folder scans do not load the full volume MFT.
            if (COptions::UseFastScanEngine && item->SupportsFilesystemApis() &&
                !item->IsTypeOrFlag(ITF_BASIC, ITF_WSL))
            {
                std::optional<ULONGLONG> startRecordIndex;
                if (item->IsTypeOrFlag(IT_DRIVE))
                {
                    if (contextNtfs.LoadRoot(item, queue))
                        startRecordIndex = FinderNtfsContext::NtfsNodeRoot;
                }
                else if (!item->IsScanRoot() && contextNtfs.FindVolume(item) != nullptr)
                {
                    startRecordIndex = item->GetIndex() & FinderNtfsContext::NtfsRecordMask;
                }

                if (startRecordIndex.has_value())
                {
                    item->ScanNtfs(contextNtfs, *startRecordIndex, queue, wslDisks);
                    item->UpwardSubtractReadJobs(1);
                    item->UpwardDrivePacman();
                    continue;
                }
            }

            // Virtual-disk WSL trees have no share fallback because the share also lists other filesystems.
            const bool wslHelper = item->IsTypeOrFlag(ITF_WSL) && (COptions::UseFastScanEngine ||
                !item->GetEnumRoot()->IsScanRoot()) && finderWsl.Resolve(item, queue);

            auto* basicContext = &contextBasic;
            if (item->IsTypeOrFlag(ITF_WSL))
            {
                // Only a selected WSL tree is read through its share, whose details this queue's context holds
                if (!wslHelper) item->SetIndex(0);
            }
            else if (folderContexts != nullptr)
            {
                // Descendants keep the context of the root initially assigned to this queue.
                const CItem* root = item->GetVolumeRoot();
                auto context = folderContexts->find(root);
                while (context == folderContexts->end()) context = folderContexts->find(root = root->GetParent());
                basicContext = &context->second;
            }
            FinderBasic finderBasic(basicContext);

            // Select the enumeration backend for the queued item
            Finder* finder = item->IsTypeOrFlag(ITF_REMOTE) ? static_cast<Finder*>(&finderRemote) :
                item->IsTypeOrFlag(ITF_MTP) ? static_cast<Finder*>(&finderMtp) :
                wslHelper ? static_cast<Finder*>(&finderWsl) : static_cast<Finder*>(&finderBasic);

            const bool flat = item->IsTypeOrFlag(ITF_REMOTE) && remoteSource != nullptr &&
                remoteSource->capabilities.flatListing && !filterDirectories;
            if (flat)
            {
                item->ScanRemoteFlat(finderRemote, queue);
                item->UpwardSubtractReadJobs(1);
                item->UpwardDrivePacman();
                continue;
            }
            finderRemote.UseFlatListing(false);

            // Filter filesystem children by the same paths their items report.
            std::wstring filterPath = filterDirectories && item->SupportsFilesystemApis() ?
                item->GetPathWithoutSlash() + L'\\' : std::wstring{};
            const size_t prefixLength = filterPath.size();
            const bool directoryIncluded = CFiltering::CanReuseDirectoryMatch(filterPath);
            const bool checkFilePath = !directoryIncluded && CFiltering::HasDirectoryIncludes();
            const auto childPath = [&]() -> std::wstring_view
            {
                if (prefixLength == 0) filterPath = finder->GetFilePath();
                else
                {
                    filterPath.resize(prefixLength);
                    filterPath += finder->GetFileName();
                }
                return filterPath;
            };
            ScanBatch batch(item, queue);
            std::wstring itemPath;
            for (bool b = finder->FindFile(item); b; b = finder->FindNext()) [[msvc::forceinline_calls]]
            {
                if (queue->IsPauseOrCancelRequested())
                {
                    batch.FlushIfNeeded(true);
                    queue->WaitIfSuspended();
                }
                if (finder->IsDirectory())
                {
                    if (COptions::ExcludeHiddenDirectory && finder->IsHidden() ||
                        COptions::ExcludeProtectedDirectory && finder->IsHiddenSystem() ||
                        COptions::ExcludeDropboxIgnored && finder->HasIgnoredStream() ||
                        filterDirectories && CFiltering::IsFilteredOut(childPath()))
                    {
                        continue;
                    }

                    item->AddDirectory(*finder, batch);
                }
                else
                {
                    if (COptions::ExcludeHiddenFile && finder->IsHidden() ||
                        COptions::ExcludeProtectedFile && finder->IsHiddenSystem() ||
                        COptions::ExcludeSymbolicLinksFile && finder->GetReparseTag() == IO_REPARSE_TAG_SYMLINK ||
                        COptions::ExcludeDropboxIgnored && finder->HasIgnoredStream() ||
                        CFiltering::IsFilterActive() && CFiltering::IsFilteredOut(finder->GetFileName(),
                            checkFilePath ? childPath() : std::wstring_view{},
                            finder->GetFileSizeLogical(), finder->GetLastWriteTime(), directoryIncluded))
                    {
                        continue;
                    }

                    // Show a running distribution's virtual disk as the files it holds
                    if (wslDisks != nullptr && !wslDisks->empty() && !item->IsTypeOrFlag(ITF_WSL) &&
                        finder->GetFileName().size() > 5 && _wcsnicmp(finder->GetFileName().data() +
                            finder->GetFileName().size() - 5, L".vhdx", 5) == 0)
                    {
                        if (itemPath.empty()) itemPath = FinderWsl::ExpandShortNames(item->GetPathWithoutSlash());
                        std::wstring path = itemPath + L'\\';
                        path += finder->GetFileName();
                        if (const auto distro = std::ranges::find_if(*wslDisks, [&](const WslDistro& disk)
                            { return _wcsicmp(disk.vhdPath.c_str(), path.c_str()) == 0; }); distro != wslDisks->end())
                        {
                            // The folder takes the disk's place and lists the distribution through its share path
                            auto* const disk = Create(IT_DIRECTORY | ITF_WSL, FinderWsl::GetRootPath(distro->name));
                            disk->SetLastChange(finder->GetLastWriteTime());
                            disk->SetAttributes(FILE_ATTRIBUTE_DIRECTORY);
                            batch.Add(disk);
                            disk->UpwardAddReadJobs(1);
                            continue;
                        }
                    }

                    item->AddFile(*finder, batch);
                }

                // Publish pending children before pausing, even when the batch threshold has not been reached.
                batch.FlushIfNeeded(queue->IsPauseOrCancelRequested());
                queue->WaitIfSuspended();
            }
            batch.FlushIfNeeded(true);
            if (item->IsTypeOrFlag(ITF_REMOTE))
                item->UpwardUpdateLastChange(finderRemote.GetDirectoryTime());

            // A directory removed after its parent listed it has nothing left to enumerate.
            const auto& result = finder->GetResult();
            item->SetScanResult(result.outcome == ScanOutcome::Missing && !item->IsScanRoot() ?
                ScanResult{ ScanOutcome::Complete, {} } : result);
        }
        else if (item->IsTypeOrFlag(IT_FILE))
        {
            // Only used for refreshes
            CFileDupeControl::Get()->ProcessDuplicate(item, queue);
            CFileTopControl::Get()->ProcessTop(item);
            item->SetDone();
        }
        else if (item->IsTypeOrFlag(IT_MYCOMPUTER))
        {
            for (const auto & child : item->GetChildren())
            {
                child->UpwardAddReadJobs(1);
                queue->Push(child);
            }
        }
        item->UpwardSubtractReadJobs(1);
        item->UpwardDrivePacman();
    }
}

void CItem::ScanItemsFinalize(CItem* item)
{
    if (item == nullptr) return;
    std::vector queue({item});
    while (!queue.empty()) [[msvc::forceinline_calls]]
    {
        CItem* const qitem = queue.back();
        queue.pop_back();
        qitem->SetDone();
        if (qitem->IsLeaf()) continue;
        for (const auto& child : qitem->GetChildren())
        {
            if (!child->IsDone()) queue.push_back(child);
        }
    }
}
