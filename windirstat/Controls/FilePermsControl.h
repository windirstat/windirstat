// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"
#include "TreeListControl.h"
#include "ItemPerm.h"

class CFilePermsControl final : public MessageTarget<CFilePermsControl, CTreeListControl>
{
public:
    CFilePermsControl();
    ~CFilePermsControl() override;

    static CFilePermsControl* Get() { return m_singleton; }

    bool StartScan();
    std::vector<const CItemPerm*> GetPermItems() const;

    using Rows = std::vector<std::unique_ptr<CItemPerm>>;

    // Headless parallel scan of the whole tree; used by the silent command-line export
    static Rows ScanTree(const CItem* docRoot);

protected:
    inline static CFilePermsControl* m_singleton = nullptr;

    // Collect filesystem items for the permissions scan
    static std::vector<const CItem*> BuildScanList(const CItem* docRoot);

    // Scan items in parallel, reporting completion via onItemDone and honoring cancelled
    static Rows ScanItems(const std::vector<const CItem*>& items,
        const std::function<bool()>& cancelled, const std::function<void()>& onItemDone);

    // Read one item's DACL and build a row per qualifying ACE; safe to call from worker threads
    static Rows ScanItem(const CItem* item, const std::optional<std::wregex>& excludeRegex);

public:
    static std::span<const RouteEntry> Routes();

protected:
    void OnDestroy();
};

inline std::span<const RouteEntry> CFilePermsControl::Routes()
{
    static constexpr std::array entries
    {
        Route::Window<&OnDestroy>(WM_DESTROY),
    };
    return entries;
}
