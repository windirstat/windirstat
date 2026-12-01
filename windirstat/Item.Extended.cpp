// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "Item.h"
#include "FinderBasic.h"
#include "FinderWsl.h"

static constexpr wchar_t AsciiLower(const wchar_t value) noexcept
{
    return value >= L'A' && value <= L'Z' ? value + (L'a' - L'A') : value;
}

static constexpr bool StartsWithNoCase(const std::wstring_view value, const std::wstring_view prefix) noexcept
{
    if (value.size() < prefix.size()) return false;
    for (const auto [v, p] : std::views::zip(value, prefix))
    {
        if (AsciiLower(v) != AsciiLower(p)) return false;
    }
    return true;
}

static constexpr bool IsDriveAdministrativeSharePath(std::wstring_view path) noexcept
{
    while (path.ends_with(L'\\')) path.remove_suffix(1);

    constexpr std::wstring_view longUncPrefix = LR"(\\?\UNC\)";
    if (StartsWithNoCase(path, longUncPrefix)) path.remove_prefix(longUncPrefix.size());
    else if (path.starts_with(L"\\\\")) path.remove_prefix(2);
    else return false;

    const size_t separator = path.find(L'\\');
    if (separator == 0 || separator == std::wstring_view::npos || path.size() != separator + 3) return false;

    const wchar_t drive = path[separator + 1];
    return (drive >= L'A' && drive <= L'Z' || drive >= L'a' && drive <= L'z') && path.back() == L'$';
}

static void CloseBCryptAlgHandle(const BCRYPT_ALG_HANDLE h) noexcept { BCryptCloseAlgorithmProvider(h, 0); }
static void FreeXxHashState(XXH3_state_t* state) noexcept { XXH3_freeState(state); }

#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "bcrypt.lib")

// --- CTreeListItem Interface ---

bool CItem::DrawSubItem(const int subitem, CDC* pdc, CRect rc, const UINT state, int* width, int* focusLeft)
{
    if (subitem == COL_NAME)
    {
        return CTreeListItem::DrawSubItem(subitem, pdc, rc, state, width, focusLeft);
    }

    if (subitem != COL_SIZE_PROPORTION)
    {
        return false;
    }

    const bool showReadJobs = MustShowReadJobs();

    if (showReadJobs && !COptions::PacmanAnimation)
    {
        return false;
    }

    if (showReadJobs && IsDone())
    {
        return false;
    }

    if (width != nullptr)
    {
        *width = GetSizeProportionWidth();
        return true;
    }

    DrawSelection(CFileTreeControl::Get(), pdc, rc, state);

    if (showReadJobs)
    {
        constexpr SIZE sizeDeflatePacman = { 1, 2 };
        rc.Deflate(sizeDeflatePacman);
        DrawPacman(pdc, rc);
    }
    else
    {
        rc.Deflate(2, 4);
        rc.left += GetIndent() * ScaleForDpi(COptions::SizeProportionIndent);
        if (rc.Width() <= 0 || rc.Height() <= 0) return true;

        // Linearly interpolate each channel between two colors
        const auto blendColor = [](const COLORREF from, const COLORREF to, double amount) {
            const auto ch = [amount](const BYTE a, const BYTE b) {
                return static_cast<BYTE>(std::lround(a + (b - a) * std::clamp(amount, 0.0, 1.0)));
            };
            return RGB(ch(GetRValue(from), GetRValue(to)), ch(GetGValue(from), GetGValue(to)), ch(GetBValue(from), GetBValue(to)));
        };
        // Blend toward white in dark mode, toward black in light mode
        const auto blendDark = [&](const COLORREF c, const double d, const double l) {
            return DarkMode::IsDarkModeActive() ? blendColor(c, RGB(255, 255, 255), d) : blendColor(c, RGB(0, 0, 0), l);
        };

        // Derive palette for track, subtree bar, and absolute bar
        const COLORREF neutralBack  = DarkMode::IsDarkModeActive() ? RGB(40, 40, 40) : RGB(225, 225, 225);
        const double subtreeFraction = GetFraction();
        const double absoluteFraction = GetAbsoluteFraction();
        const COLORREF color         = GetPercentageColor();
        const COLORREF trackFill     = blendDark(neutralBack,  0.10, 0.06);
        const COLORREF trackBorder   = blendDark(trackFill,   0.18, 0.18);
        const COLORREF subtreeFill   = DarkMode::IsDarkModeActive()
            ? blendColor(trackFill, color, 0.68) : blendColor(trackFill, color, 0.48);
        const COLORREF subtreeGlow   = blendColor(subtreeFill,  RGB(255, 255, 255),
            DarkMode::IsDarkModeActive() ? 0.18 : 0.30);
        const COLORREF absoluteFill  = blendDark(color,        0.12, 0.10);
        const COLORREF absoluteGlow  = blendColor(absoluteFill, RGB(255, 255, 255),
            DarkMode::IsDarkModeActive() ? 0.16 : 0.26);
        const COLORREF absoluteEdge  = blendColor(absoluteFill, RGB(0, 0, 0),
            DarkMode::IsDarkModeActive() ? 0.18 : 0.12);

        const auto drawRoundRect = [&](CRect r, const COLORREF fill, const COLORREF border) {
            pdc->SetDCBrushColor(fill);
            pdc->SetDCPenColor(border);
            StockObjectSelection sb(pdc, DC_BRUSH);
            StockObjectSelection sp(pdc, DC_PEN);
            pdc->RoundRect(r, CPoint(3, 3));
        };

        // Draw the track background and border
        drawRoundRect(rc, trackFill, trackBorder);
        rc.Deflate(1, 1);
        if (rc.Width() <= 0 || rc.Height() <= 0) return true;

        // Maps a [0,1] fraction to an x-coordinate within rc
        const auto fractionX = [&rc](const double f) {
            return rc.left + static_cast<int>(std::lround(rc.Width() * std::clamp(f, 0.0, 1.0)));
        };

        // Draw the subtree bar with a top highlight and right-edge divider
        const int subtreeRight = fractionX(subtreeFraction);
        if (subtreeRight > rc.left)
        {
            CRect rcSubtree = rc;
            rcSubtree.right = subtreeRight;
            drawRoundRect(rcSubtree, subtreeFill, subtreeFill);
            if (rcSubtree.Height() >= 3 && rcSubtree.Width() >= 2)
                pdc->FillSolidRect(rcSubtree.left + 1, rcSubtree.top, rcSubtree.Width() - 2, 1, subtreeGlow);
            if (subtreeRight < rc.right)
                pdc->FillSolidRect(subtreeRight, rc.top, 1, rc.Height(), trackBorder);
        }

        // Draw the absolute bar inset vertically within the subtree bar
        CRect rcAbsolute = rc;
        rcAbsolute.right = fractionX(std::min(subtreeFraction, absoluteFraction));
        rcAbsolute.Deflate(0, 2);
        if (rcAbsolute.right > rcAbsolute.left && rcAbsolute.Height() > 0)
        {
            drawRoundRect(rcAbsolute, absoluteFill, absoluteFill);
            if (rcAbsolute.Height() >= 3 && rcAbsolute.Width() >= 2)
                pdc->FillSolidRect(rcAbsolute.left + 1, rcAbsolute.top, rcAbsolute.Width() - 2, 1, absoluteGlow);
            if (rcAbsolute.Height() >= 2)
                pdc->FillSolidRect(rcAbsolute.right - 1, rcAbsolute.top + 1, 1, rcAbsolute.Height() - 2, absoluteEdge);
        }
    }
    return true;
}

std::wstring CItem::GetText(const int subitem) const
{
    switch (subitem)
    {
    case COL_SIZE_PHYSICAL:
        if (!HasSizePhysical()) return {};
        if (IsTypeOrFlag(ITF_HARDLINK))
        {
            return L"⧉ " + FormatBytes(GetSizePhysicalRaw());
        }
        if (IsTypeOrFlag(IT_HLINKS_FILE))
        {
            return L"⫘ " + FormatBytes(GetSizePhysical());
        }
        return FormatBytes(GetSizePhysical());

    case COL_SIZE_LOGICAL:
    {
        return FormatBytes(GetSizeLogical());
    }

    case COL_NAME:
        if (IsTypeOrFlag(ITF_SCANERROR))
            return GetName(true) + L" (" + Localization::Lookup(IDS_SCAN_INCOMPLETE) + L")";
        if (IsTypeOrFlag(ITF_REMOTE) && GetNameView().empty())
            return Localization::Lookup(IsTypeOrFlag(IT_FILE) ? IDS_S3_FOLDER_OBJECT : IDS_S3_EMPTY_PREFIX);
        return IsTypeOrFlag(IT_HLINKS_FILE) ? GetLinkedItem()->GetPath() : GetName(true);

    case COL_OWNER:
        if (IsTypeOrFlag(IT_FILE, IT_DIRECTORY))
        {
            return GetOwner();
        }
        break;

    case COL_SIZE_PROPORTION:
        if (!IsDone())
        {
            if (GetReadJobs() == 1)
            {
                return Localization::Lookup(IDS_ONEREADJOB);
            }

            return Localization::Format(IDS_sREADJOBS, FormatCount(GetReadJobs()));
        }
        break;

    case COL_PERCENTAGE:
        if ((COptions::ShowTimeSpent && MustShowReadJobs()) ||
            (!COptions::UseAbsolutePercentages && IsRootItem()))
        {
            return L"[" + FormatMilliseconds(GetTicksWorked() * 1000) + L"]";
        }
        return FormatDouble((COptions::UseAbsolutePercentages ? GetAbsoluteFraction() : GetFraction()) * 100) + L"%";

    case COL_ITEMS:
        if (!IsTypeOrFlag(IT_FILE, IT_FREESPACE, IT_UNKNOWN, IT_HLINKS, IT_HLINKS_SET, IT_HLINKS_IDX))
        {
            return FormatCount(GetItemsCount());
        }
        break;

    case COL_FILES:
        if (!IsTypeOrFlag(IT_FILE, IT_FREESPACE, IT_UNKNOWN, IT_HLINKS, IT_HLINKS_SET, IT_HLINKS_IDX))
        {
            return FormatCount(GetFilesCount());
        }
        break;

    case COL_FOLDERS:
        if (!IsTypeOrFlag(IT_FILE, IT_FREESPACE, IT_UNKNOWN, IT_HLINKS, IT_HLINKS_SET, IT_HLINKS_IDX))
        {
            return FormatCount(GetFoldersCount());
        }
        break;

    case COL_LAST_CHANGE:
        if (!IsTypeOrFlag(IT_FREESPACE, IT_UNKNOWN, IT_HLINKS, IT_HLINKS_SET, IT_HLINKS_IDX))
        {
            return FormatFileTime(GetLastChange());
        }
        break;

    case COL_ATTRIBUTES:
        if (!IsTypeOrFlag(IT_FREESPACE, IT_UNKNOWN, IT_MYCOMPUTER, IT_HLINKS, IT_HLINKS_SET, IT_HLINKS_IDX,
            IT_HLINKS_FILE, IT_FILES_NODE))
        {
            return FormatAttributes(GetAttributes());
        }
        break;

    default: assert(false);
    }

    return {};
}

COLORREF CItem::GetItemTextColor() const
{
    const DWORD attr = GetAttributes();

    // This happens e.g. on a Unicode-capable FS when using ANSI APIs
    // to list files with ("real") Unicode names
    if (attr == INVALID_FILE_ATTRIBUTES)
    {
        return CTreeListItem::GetItemTextColor();
    }

    // Check for compressed flag
    if (attr & FILE_ATTRIBUTE_COMPRESSED)
    {
        return CDirStatApp::Get()->AltColor();
    }

    if (attr & FILE_ATTRIBUTE_ENCRYPTED)
    {
        return CDirStatApp::Get()->AltEncryptionColor();
    }

    // The rest is not colored
    return CTreeListItem::GetItemTextColor();
}

int CItem::Compare(const CWdsListItem* baseOther, const int subitem) const
{
    // Rows of one folder are siblings, except that grouping lists its files under a <Files> node
    const auto* other = static_cast<const CItem*>(baseOther);
    if (GetParent() != other->GetParent() || (CTreeListControl::s_regroupedRows &&
        IsTypeOrFlag(IT_FILE) != other->IsTypeOrFlag(IT_FILE))) return CTreeListItem::Compare(baseOther, subitem);
    return other == this ? 0 : CompareSibling(other, subitem);
}

int CItem::CompareSibling(const CTreeListItem* tlib, const int subitem) const
{
    const CItem* other = reinterpret_cast<const CItem*>(tlib);

    switch (subitem)
    {
    case COL_NAME:
    {
        if (GetItemType() != other->GetItemType())
        {
            return usignum(GetItemType(), other->GetItemType());
        }
        if (IsTypeOrFlag(IT_HLINKS_FILE))
        {
            const std::wstring path = GetLinkedItem()->GetPath();
            const std::wstring otherPath = other->GetLinkedItem()->GetPath();
            return signum(_wcsicmp(path.c_str(), otherPath.c_str()));
        }
        if (IsTypeOrFlag(ITF_REMOTE) && other->IsTypeOrFlag(ITF_REMOTE))
            return signum(GetNameView().compare(other->GetNameView()));
        return signum(_wcsicmp(GetNameBuffer(), other->GetNameBuffer()));
    }

    case COL_SIZE_PROPORTION:
    {
        if (MustShowReadJobs() && !COptions::PacmanAnimation)
        {
            return usignum(GetReadJobs(), other->GetReadJobs());
        }

        // Pacman hides the read-job count, so keep the column's normal size ordering.
        return usignum(TmiGetSize(), other->TmiGetSize());
    }

    case COL_PERCENTAGE:
    {
        // Siblings have the same parent and root, so both percentage modes sort as their sizes do.
        return usignum(TmiGetSize(), other->TmiGetSize());
    }

    case COL_SIZE_PHYSICAL:
    {
        return usignum(GetSizePhysical(), other->GetSizePhysical());
    }

    case COL_SIZE_LOGICAL:
    {
        return usignum(GetSizeLogical(), other->GetSizeLogical());
    }

    case COL_ITEMS:
    {
        return usignum(GetItemsCount(), other->GetItemsCount());
    }

    case COL_FILES:
    {
        return usignum(GetFilesCount(), other->GetFilesCount());
    }

    case COL_FOLDERS:
    {
        return usignum(GetFoldersCount(), other->GetFoldersCount());
    }

    case COL_LAST_CHANGE:
    {
        if (GetLastChange() < other->GetLastChange())
        {
            return -1;
        }
        if (GetLastChange() == other->GetLastChange())
        {
            return 0;
        }

        return 1;
    }

    case COL_ATTRIBUTES:
    {
        return signum(GetSortAttributes() - other->GetSortAttributes());
    }

    case COL_OWNER:
    {
        return signum(_wcsicmp(GetOwner().c_str(), other->GetOwner().c_str()));
    }

    default:
    {
        return 0;
    }
    }
}

HICON CItem::GetIcon()
{
    auto* viewState = GetViewState();
    assert(viewState != nullptr);
    if (viewState == nullptr) return nullptr;

    // Keep scan state separate from the cached icon so refreshes can restore it.
    if (IsTypeOrFlag(ITF_SCANERROR)) return GetIconHandler()->GetScanErrorImage();

    // Return cached icon if available
    if (viewState->icon != nullptr) return viewState->icon;

    if (IsTypeOrFlag(IT_MYCOMPUTER))
    {
        viewState->icon = GetIconHandler()->GetMyComputerImage();
        return viewState->icon;
    }
    if (IsTypeOrFlag(IT_FILES_NODE))
    {
        viewState->icon = GetIconHandler()->GetFilesImage();
        return viewState->icon;
    }
    if (IsTypeOrFlag(IT_FREESPACE))    {
        viewState->icon = GetIconHandler()->GetFreeSpaceImage();
        return viewState->icon;
    }
    if (IsTypeOrFlag(IT_UNKNOWN))    {
        viewState->icon = GetIconHandler()->GetUnknownImage();
        return viewState->icon;
    }
    // Hardlink snapshot rows must not enqueue callbacks that can outlive the snapshot.
    if (IsTypeOrFlag(IT_HLINKS, IT_HLINKS_SET, IT_HLINKS_IDX, IT_HLINKS_FILE))    {
        viewState->icon = GetIconHandler()->GetHardlinksImage();
        return viewState->icon;
    }
    if (IsTypeOrFlag(ITRP_MOUNT))    {
        viewState->icon = GetIconHandler()->GetMountPointImage();
        return viewState->icon;
    }
    if (IsTypeOrFlag(ITRP_SYMLINK))    {
        viewState->icon = GetIconHandler()->GetSymbolicLinkImage();
        return viewState->icon;
    }
    if (IsTypeOrFlag(ITRP_JUNCTION))    {
        constexpr DWORD mask = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
        const bool osFile = (GetAttributes() & mask) == mask;
        viewState->icon = osFile ? GetIconHandler()->GetJunctionProtectedImage() : GetIconHandler()->GetJunctionImage();
        return viewState->icon;
    }

    // Supply synthetic filesystem paths for remote file-type icons.
    const CItem* refItem = GetLinkedItem();
    const bool remote = !refItem->SupportsFilesystemApis();
    const std::wstring iconPath = refItem->GetIconPath();
    const DWORD attributes = remote ?
        (refItem->IsTypeOrFlag(IT_DIRECTORY) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL) :
        refItem->GetAttributes();
    CDirStatApp::Get()->GetIconHandler()->DoAsyncShellInfoLookup(std::make_tuple(this,
        viewState->control, iconPath, attributes, &viewState->icon, nullptr));

    return viewState->icon;
}

void CItem::DrawAdditionalState(CDC* pdc, const CRect& rcLabel) const
{
    if (!IsRootItem() && this == CWinDirStatModel::Get()->GetZoomItem())
    {
        CRect rc = rcLabel;
        rc.Inflate(1, 0);
        rc.bottom++;

        StockObjectSelection sobrush(pdc, NULL_BRUSH);
        const CPen pen(PS_SOLID, 2, CWinDirStatModel::Get()->GetZoomColor());
        GdiObjectSelection sopen(pdc, &pen);

        pdc->Rectangle(rc);
    }
}

CItem* CItem::GetLinkedItem() noexcept
{
    // A <Files> node has no item of its own; selecting it selects the files it lists
    if (IsTypeOrFlag(IT_FILES_NODE)) return nullptr;
    return const_cast<CItem*>(std::as_const(*this).GetLinkedItem());
}

const CItem* CItem::GetLinkedItem() const noexcept
{
    return IsTypeOrFlag(IT_HLINKS_FILE) ?
        reinterpret_cast<const CItem*>(static_cast<std::uintptr_t>(m_index)) : this;
}

CTreeListItem* CItem::GetRegroupedParent() const noexcept
{
    // The file tree lists files under their folder's <Files> node
    if (const auto* tree = IsTypeOrFlag(IT_FILE) ? CFileTreeControl::Get() : nullptr; tree != nullptr)
        if (CItem* node = tree->GetFilesNode(GetParent()); node != nullptr) return node;
    return CTreeListItem::GetParent();
}

// Totals a <Files> node's files, where the totals already include the first counted files
void CItem::UpdateNodeTotals(const size_t counted) noexcept
{
    ULONGLONG physical = 0, logical = 0;
    FILETIME lastChange{};
    if (counted > 0) { physical = m_sizePhysical; logical = m_sizeLogical; lastChange = GetLastChange(); }
    for (const CItem* file : std::span(GetChildren()).subspan(counted))
    {
        physical += file->GetSizePhysical();
        logical += file->GetSizeLogical();
        lastChange = std::max(lastChange, file->GetLastChange());
    }
    m_sizePhysical = physical;
    m_sizeLogical = logical;
    SetLastChange(lastChange);
    GetFolderInfo()->m_files = static_cast<ULONG>(GetChildren().size());
}

// --- CTreeMap Interface ---

int CItem::TmiGetChildCount() const noexcept
{
    if (IsLeaf() || IsTypeOrFlag(IT_HLINKS_IDX)) return 0;
    return static_cast<int>(GetFolderInfo()->m_children.size());
}

ULONGLONG CItem::TmiGetSize() const noexcept
{
    return COptions::TreeMapUseLogical ? GetSizeLogical() : GetSizePhysical();
}

// --- Drive / Volume Specific ---

bool CItem::SupportsSpaceItems() const noexcept
{
    return IsTypeOrFlag(IT_DRIVE) ||
        (IsScanRoot() && IsTypeOrFlag(IT_DIRECTORY) && IsDriveAdministrativeSharePath(GetNameView()));
}

std::vector<CItem*> CItem::GetDriveItems() const
{
    // Gets all items of type IT_DRIVE
    std::vector<CItem*> drives;

    // Walk up to find the root item
    const CItem* root = this;
    while (root->GetParent() != nullptr)
    {
        root = root->GetParent();
    }

    if (root == nullptr)
    {
        return drives;
    }

    if (root->IsTypeOrFlag(IT_MYCOMPUTER))
    {
        // Ignore non-drive roots such as MTP devices
        for (const auto& child : root->GetChildren())
        {
            if (child->IsTypeOrFlag(IT_DRIVE)) drives.push_back(child);
        }
    }
    else if (root->IsTypeOrFlag(IT_DRIVE))
    {
        drives.push_back(const_cast<CItem*>(root));
    }

    return drives;
}

std::vector<CItem*> CItem::GetSpaceItems() const
{
    std::vector<CItem*> items;
    const CItem* root = this;
    while (root->GetParent() != nullptr) root = root->GetParent();

    if (root->IsTypeOrFlag(IT_MYCOMPUTER))
    {
        for (const auto child : root->GetChildren())
            if (child->SupportsSpaceItems()) items.push_back(child);
    }
    else if (root->SupportsSpaceItems()) items.push_back(const_cast<CItem*>(root));
    return items;
}

ULONGLONG CItem::GetProgressRange() const
{
    if (IsTypeOrFlag(IT_MYCOMPUTER))
    {
        return GetProgressRangeMyComputer();
    }
    if (IsTypeOrFlag(IT_DRIVE))
    {
        return GetProgressRangeDrive();
    }
    if (IsTypeOrFlag(IT_FILE, IT_DIRECTORY))
    {
        return 0;
    }

    assert(false);
    return 0;
}

ULONGLONG CItem::GetProgressPos() const
{
    if (IsTypeOrFlag(IT_MYCOMPUTER))
    {
        ULONGLONG pos = 0;
        for (const auto& child : GetChildren())
        {
            pos += child->GetProgressPos();
        }
        return pos;
    }
    if (IsTypeOrFlag(IT_DRIVE))
    {
        ULONGLONG pos = GetSizePhysical();
        const CItem* fs = FindChildByType(IT_FREESPACE);
        pos -= (fs != nullptr) ? fs->GetSizePhysical() : 0;
        return pos;
    }

    return 0;
}

CItem* CItem::FindRecyclerItem() const
{
    constexpr std::wstring_view names[] = { L"$RECYCLE.BIN", L"RECYCLER", L"RECYCLED" };
    const auto same = [](const std::wstring_view name, const std::wstring_view bin)
    {
        return name.size() == bin.size() && StartsWithNoCase(name, bin);
    };
    CItem* root = GetEnumRoot();

    // A folder scan can start inside the volume's Recycle Bin.
    if (!root->IsTypeOrFlag(IT_DRIVE))
    {
        auto path = root->GetNameView();
        if (!root->SupportsFilesystemApis() || path.size() < 3 || path.substr(1, 2) != L":\\") return nullptr;
        path.remove_prefix(3);
        const auto folder = path.substr(0, path.find(L'\\'));
        return std::ranges::any_of(names, [&](const auto bin) { return same(folder, bin); }) ? root : nullptr;
    }

    // There is no cross-platform way to consistently identify the recycle bin
    // so attempt to find an item with the most probable values
    for (const auto possible : names)
    {
        for (const auto& child : root->GetChildren())
        {
            if (child->IsTypeOrFlag(IT_DIRECTORY) && same(child->GetNameView(), possible)) return child;
        }
    }

    return nullptr;
}

void CItem::CreateSpaceItem(const ITEMTYPE type)
{
    assert(SupportsSpaceItems() && (type == IT_FREESPACE || type == IT_UNKNOWN));
    UpwardSetUndone();
    const auto label = type == IT_FREESPACE ? IDS_FREESPACE_ITEM : IDS_UNKNOWN_ITEM;
    const auto size = type == IT_FREESPACE ? std::get<1>(CDirStatApp::GetFreeDiskSpace(GetPath())) : 0;
    const auto child = CItem::Create(type, Localization::Lookup(label));
    child->SetSizePhysical(size);
    child->SetDone();
    AddChild(child);
}

CItem* CItem::FindChildByType(const ITEMTYPE type) const
{
    const auto& children = GetChildren();
    const auto it = std::ranges::find_if(children, [type](const CItem* child) { return child->IsTypeOrFlag(type); });
    return it != children.end() ? *it : nullptr;
}

void CItem::UpdateFreeSpaceItem()
{
    if (IsTypeOrFlag(IT_MYCOMPUTER))
    {
        for (const auto& child : GetChildren())
        {
            if (child->SupportsSpaceItems()) child->UpdateFreeSpaceItem();
        }
    }
    else if (SupportsSpaceItems())
    {
        auto [total, free] = CDirStatApp::GetFreeDiskSpace(GetPath());

        // Recreate name based on updated free space and percentage
        if (IsTypeOrFlag(IT_DRIVE))
        {
            SetName(std::format(L"{:.2}|{} - {} ({}%)", GetNameView(),
                FormatVolumeNameOfRootPath(GetPath()), Localization::Format(
                    IDS_DRIVE_ITEM_FREEsTOTALs, FormatBytes(free), FormatBytes(total)),
                FormatDouble(total == 0 ? 0.0 : 100.0 * free / total)));
        }

        // Update freespace item if it exists
        if (CItem* freeSpaceItem = FindChildByType(IT_FREESPACE); freeSpaceItem != nullptr)
        {
            freeSpaceItem->UpwardSubtractSizePhysical(freeSpaceItem->GetSizePhysical());
            freeSpaceItem->UpwardAddSizePhysical(free);
        }
    }
    else assert(false);
}

void CItem::RemoveSpaceItem(CItem* child)
{
    assert(SupportsSpaceItems() && child->GetParent() == this && child->IsTypeOrFlag(IT_FREESPACE, IT_UNKNOWN));
    UpwardSetUndone();
    UpwardSubtractSizePhysical(child->GetSizePhysical());
    RemoveChild(child);
}

void CItem::UpdateUnknownItem() const
{
    assert(SupportsSpaceItems());

    CItem* unknown = FindChildByType(IT_UNKNOWN);
    if (unknown == nullptr)
    {
        return;
    }

    // Rebaseline as if unknown size was not shown
    unknown->UpwardSubtractSizePhysical(unknown->GetSizePhysical());

    // Get the tallied size, account for whether the freespace item is part of it
    const CItem* freeSpaceItem = FindChildByType(IT_FREESPACE);
    const ULONGLONG tallied = GetSizePhysical() - (freeSpaceItem ? freeSpaceItem->GetSizePhysical() : 0);

    auto [total, free] = CDirStatApp::GetFreeDiskSpace(GetPath());
    unknown->UpwardAddSizePhysical((tallied > total - free) ? 0 : total - free - tallied);
}

void CItem::AdjustWslHardlinks(const bool restore, const std::vector<CItem*>& refreshed)
{
    assert(IsWslRoot());

    // Record the largest allocation that any link of each inode below a branch shows
    const auto gather = [](CItem* branch, std::unordered_map<ULONGLONG, ULONGLONG>& sizes, std::vector<CItem*>* files)
    {
        for (std::vector stack{ branch }; !stack.empty();)
        {
            CItem* item = stack.back();
            stack.pop_back();
            if (!item->IsLeaf()) stack.append_range(item->GetChildren());
            else if (item->IsTypeOrFlag(IT_FILE) && item->GetIndex() != 0)
            {
                if (files != nullptr) files->push_back(item);
                auto& size = sizes[item->GetIndex()];
                size = std::max(size, item->GetSizePhysical());
            }
        }
    };

    // Preserve every link's allocation before removing a branch that may hold the counted link.
    std::unordered_map<ULONGLONG, ULONGLONG> sizes;
    std::vector<CItem*> files;
    gather(this, sizes, &files);

    // Fresh metadata wins over surviving links, including when a refreshed file shrinks or becomes sparse.
    std::unordered_map<ULONGLONG, ULONGLONG> freshSizes;
    if (!restore) for (CItem* branch : refreshed)
        if (branch != this && branch->IsTypeOrFlag(ITF_WSL) && branch->GetEnumRoot() == this)
            gather(branch, freshSizes, nullptr);
    for (const auto& [index, size] : freshSizes) sizes[index] = size;

    // Count only links retained by filtering, once across the whole WSL tree.
    for (CItem* file : files)
    {
        const ULONGLONG size = restore ? sizes[file->GetIndex()] : std::exchange(sizes[file->GetIndex()], 0);
        const ULONGLONG current = file->GetSizePhysical();
        if (size == current) continue;
        if (size > current) file->UpwardAddSizePhysical(size - current);
        else file->UpwardSubtractSizePhysical(current - size);
        file->GetParent()->UpwardSetUndone();
    }
}

void CItem::UpdateWslDiskItems(const std::vector<CItem*>& items, std::unordered_set<CItem*> roots,
    const bool disksShown)
{
    // A scanned folder inside a WSL tree changes its tree's tally; other scanned folders hold the disks shown
    for (std::vector stack(items); !stack.empty();)
    {
        CItem* item = stack.back();
        stack.pop_back();
        if (item->IsTypeOrFlag(ITF_WSL)) roots.insert(item->GetEnumRoot());
        else if (disksShown && !item->IsLeaf()) stack.append_range(item->GetChildren());
    }

    for (CItem* root : roots)
    {
        root->AdjustWslHardlinks(false, items);
        if (root->IsScanRoot()) continue;

        // The virtual disk keeps blocks the distribution has freed until it is compacted; a disk that cannot be
        // read here, such as one from a report saved elsewhere, keeps the size already shown
        const auto distro = FinderWsl::FindDistroByName(FinderWsl::GetDistroName(root->GetNameView()));
        const auto separator = distro.has_value() ? distro->vhdPath.find_last_of(L'\\') : std::wstring::npos;
        FinderBasic finder(true);
        if (separator == std::wstring::npos ||
            !finder.FindFile(distro->vhdPath.substr(0, separator + 1), distro->vhdPath.substr(separator + 1)))
            continue;

        // Rebaseline the existing item as if the unused space was not shown; the ancestors' sort order and
        // unknown space are settled again once the scan finishes
        root->UpwardSetUndone();
        CItem* unused = root->FindChildByType(IT_UNKNOWN);
        if (unused == nullptr)
        {
            unused = Create(IT_UNKNOWN, Localization::Lookup(IDS_WSL_UNUSED_ITEM));
            unused->SetDone();
            root->AddChild(unused);
        }
        unused->UpwardSubtractSizePhysical(unused->GetSizePhysical());

        const ULONGLONG disk = finder.GetFileSizePhysical();
        const ULONGLONG tallied = root->GetSizePhysical();
        unused->UpwardAddSizePhysical(disk > tallied ? disk - tallied : 0);
    }
}

void CItem::UpwardDrivePacman() const
{
    if (!COptions::PacmanAnimation)
    {
        return;
    }

    for (auto p = this; p != nullptr; p = p->GetParent())
    {
        if (p->IsTypeOrFlag(IT_FILE) || !p->IsVisible()) continue;
        if (p->GetReadJobs() == 0) p->StopPacman();
        else p->DrivePacman();
    }
}

// --- Hardlinks & Hashing ---

void CItem::CreateHardlinksItem()
{
    assert(IsTypeOrFlag(IT_DRIVE));

    const auto hardlinks = CItem::Create(IT_HLINKS, Localization::Lookup(IDS_HARDLINKS_ITEM));

    // Create 20 Index Set subfolders (Index Set 1 through Index 20)
    // On file systems with many hardlinks, this helps reduce the items
    // to expand in the interface when viewing hardlink structures
    constexpr char INDEX_SET_COUNT = 20;
    for (const int i : std::views::iota(1, INDEX_SET_COUNT + 1))
    {
        const auto indexSet = CItem::Create(IT_HLINKS_SET,
            std::format(L"{} ≡ 0x{:02X}", Localization::Lookup(IDS_COL_INDEX), i));
        indexSet->SetDone();
        hardlinks->AddChild(indexSet);
    }

    AddChild(hardlinks);
}

CItem* CItem::FindHardlinksItem() const
{
    // Folder roots have no parent drive and therefore no hardlinks container.
    const auto drive = GetParentDrive();
    return drive ? drive->FindChildByType(IT_HLINKS) : nullptr;
}

CItem* CItem::FindHardlinksIndexItem() const
{
    // Only applicable for files with ITF_HARDLINK flag
    if (!IsTypeOrFlag(ITF_HARDLINK) || GetIndex() == 0)
    {
        return nullptr;
    }

    // Find the <Hardlinks> container
    const CItem* hardlinksItem = FindHardlinksItem();
    if (hardlinksItem == nullptr)
    {
        return nullptr;
    }

    // Search through Index Sets to find the IT_HLINKS_IDX with matching index
    for (const auto* indexSet : hardlinksItem->GetChildren())
    {
        if (!indexSet->IsTypeOrFlag(IT_HLINKS_SET)) continue;
        for (auto* indexFolder : indexSet->GetChildren())
        {
            if (indexFolder->IsTypeOrFlag(IT_HLINKS_IDX) && indexFolder->GetIndex() == GetIndex())
            {
                return indexFolder;
            }
        }
    }

    return nullptr;
}

void CItem::RemoveHardlinksItem()
{
    assert(IsTypeOrFlag(IT_DRIVE));

    if (const auto hardlinks = FindHardlinksItem(); hardlinks != nullptr)
    {
        std::unordered_map<CItem*, ULONGLONG> parentSizes;
        for (const auto* indexSet : hardlinks->GetChildren())
            for (const auto* indexFolder : indexSet->GetChildren())
                for (auto* fileRef : indexFolder->GetChildren())
                {
                    CItem* item = fileRef->GetLinkedItem();
                    if (!item->IsTypeOrFlag(ITF_HARDLINK)) continue;
                    item->SetFlag(ITF_HARDLINK, true);
                    parentSizes[item->GetParent()] += item->GetSizePhysicalRaw();
                }
        for (const auto& [parent, size] : parentSizes)
        {
            parent->UpwardAddSizePhysical(size);
            parent->UpwardSetUndone();
        }

        UpwardSetUndone();
        UpwardSubtractSizePhysical(hardlinks->GetSizePhysical());
        RemoveChild(hardlinks);
    }
}

void CItem::DoHardlinkAdjustment()
{
    if (!IsTypeOrFlag(IT_DRIVE)) return;

    // Create map for duplicate index detection
    std::unordered_map<ULONGLONG, CItem*> indexMapInitial;
    std::unordered_map<ULONGLONG, std::vector<CItem*>> indexDupes;
    indexMapInitial.reserve(GetFilesCount());

    // Look for all indexed items in the tree
    for (std::vector queue({ this }); !queue.empty();)
    {
        // Grab item from queue
        const CItem* qitem = queue.back();
        queue.pop_back();

        // Descend into child items
        if (qitem->IsLeaf()) continue;
        for (const auto& child : qitem->GetChildren())
        {
            // Add for duplicate index detection
            if (const auto index = child->GetIndex(); child->IsTypeOrFlag(IT_FILE) && index > 0)
            {
                if (const auto [it, inserted] = indexMapInitial.try_emplace(index, child); !inserted)
                {
                    auto& existing = indexDupes[index];
                    if (existing.empty()) existing = { it->second, child };
                    else existing.emplace_back(child);
                }
            }
            // Do not descend into reparse points or WSL trees since indexes may be from other volumes
            else if (!child->IsLeaf() && (child->GetAttributes() & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
                !child->IsTypeOrFlag(ITF_WSL))
            {
                queue.push_back(child);
            }
        }
    }
    decltype(indexMapInitial){}.swap(indexMapInitial);

    // Get the hardlinks container and its Index Set children
    const auto hardlinksItem = FindHardlinksItem();
    if (hardlinksItem == nullptr) return;

    const auto& indexSets = hardlinksItem->GetChildren();
    std::unordered_map<CItem*, ULONGLONG> parentSizes;
    const std::wstring indexLabel = Localization::Lookup(IDS_COL_INDEX);
    auto hardlinksSize = 0ull;

    // Process hardlinks - create hierarchical structure
    for (const auto& [index, list] : indexDupes)
    {
        auto itemSize = 0ull;
        auto itemSizeMin = std::numeric_limits<ULONGLONG>::max();

        // Determine which Index Set this belongs to (modulus 20, 0-based index)
        constexpr auto INDEX_SET_COUNT = 20u;
        const size_t setIndex = index % INDEX_SET_COUNT;  // 0-19
        CItem* indexSetItem = setIndex < indexSets.size() ? indexSets[setIndex] : nullptr;

        if (indexSetItem == nullptr) continue;

        // Create "Index N" folder under the appropriate Index Set
        const auto indexFolder = CItem::Create(IT_HLINKS_IDX, std::format(L"{} 0x{:016X}", indexLabel, index));
        indexFolder->SetIndex(index);
        indexFolder->GetFolderInfo()->m_children.reserve(list.size());

        // Add file reference entries under the Index folder
        for (auto* item : list)
        {
            const ULONGLONG size = item->GetSizePhysicalRaw();
            itemSize = std::max(itemSize, size);
            itemSizeMin = std::min(itemSizeMin, size);

            // Subtract physical size from the file's original parent hierarchy
            parentSizes[item->GetParent()] += size;
            item->SetFlag(ITF_HARDLINK);

            // Store only a direct reference; the snapshot is discarded before tree mutations.
            const auto fileRef = CItem::Create(item);

            // Add to index folder without propagating size upward (addOnly=true)
            indexFolder->AddChild(fileRef, true);
        }

        // Set the physical size on the Index folder - this is what tallies upward
        indexFolder->SetSizePhysical(itemSize);
        if (itemSizeMin != itemSize) indexFolder->SortItemsBySize(false);
        indexFolder->SetFlag(ITF_DONE);

        // Mark index set as undone so it will be re-sorted
        indexSetItem->SetFlag(ITF_DONE, true);

        indexSetItem->SetSizePhysical(indexSetItem->GetSizePhysical() + itemSize);
        hardlinksSize += itemSize;
        indexSetItem->AddChild(indexFolder, true);
    }
    hardlinksItem->UpwardAddSizePhysical(hardlinksSize);
    for (const auto& [parent, size] : parentSizes)
    {
        parent->UpwardSubtractSizePhysical(size);
        parent->UpwardSetUndone();
    }

    // Now sort all the Index Sets and mark done
    for (auto* indexSet : hardlinksItem->GetChildren())
    {
        if (!indexSet->IsTypeOrFlag(IT_HLINKS_SET)) continue;

        // Sort Index folders within this Index Set by size
        indexSet->SortItemsBySize(false);
        indexSet->SetFlag(ITF_DONE);
    }

    // Sort Index Sets within Hardlinks by size and mark done
    hardlinksItem->SortItemsBySize(false);
    hardlinksItem->UpwardSetUndone();
}

std::vector<BYTE> CItem::GetFileHash(const ULONGLONG hashSizeLimit, BlockingQueue<CItem*>* queue, const bool sampled)
{
    if (IsTypeOrFlag(ITF_REMOTE)) return {};
    const HashAlgorithm hashAlgorithm = static_cast<HashAlgorithm>(COptions::FileHashAlgorithm.Obj());
    const auto& hashAlgorithmInfo = HashAlgorithms[hashAlgorithm];
    const bool useXxHash = hashAlgorithm == HASH_XXHASH;

    thread_local std::vector<BYTE> fileBuffer(wds::Mi);
    thread_local std::vector<BYTE> hashBuffer;
    thread_local HashAlgorithm initializedHashAlgorithm = static_cast<HashAlgorithm>(-1);
    thread_local SmartPointer hashAlgHandle(CloseBCryptAlgHandle, BCRYPT_ALG_HANDLE{});
    thread_local SmartPointer hashHandle(BCryptDestroyHash, BCRYPT_HASH_HANDLE{});
    thread_local SmartPointer<XXH3_state_t*> xxHasher(FreeXxHashState, nullptr);

    if (useXxHash)
    {
        if (!xxHasher.IsValid())
        {
            xxHasher = XXH3_createState();
            if (!xxHasher.IsValid()) return {};
        }
        XXH3_64bits_reset(xxHasher);
    }
    else
    {
        // Keep the algorithm provider open across files, including on systems with single-use hashes.
        static const DWORD hashFlags = IsWindows8OrGreater() ? BCRYPT_HASH_REUSABLE_FLAG : 0;
        if (initializedHashAlgorithm != hashAlgorithm)
        {
            hashHandle.Release();
            hashAlgHandle.Release();
            initializedHashAlgorithm = static_cast<HashAlgorithm>(-1);

            DWORD length = 0, returned = 0;
            if (BCryptOpenAlgorithmProvider(&hashAlgHandle, hashAlgorithmInfo.id, MS_PRIMITIVE_PROVIDER, 0) != 0 ||
                BCryptGetProperty(hashAlgHandle, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&length),
                    sizeof(length), &returned, 0) != 0) return {};
            hashBuffer.resize(length);
            initializedHashAlgorithm = hashAlgorithm;
        }

        // Create a fresh hash object for each digest when the provider uses single-use handles.
        if (hashFlags == 0) hashHandle.Release();
        if (!hashHandle.IsValid() && BCryptCreateHash(hashAlgHandle, &hashHandle, nullptr, 0,
            nullptr, 0, hashFlags) != 0) return {};
    }

    // Open content for reading - avoid filesystem files that are actively being written to
    SmartPointer hFile(CloseHandle, HANDLE{});
    CComPtr<IStream> fileStream;
    if (IsTypeOrFlag(ITF_MTP))
    {
        if (FAILED(OpenMtpStream(this, fileStream))) return {};
    }
    else if ((hFile = CreateFile(GetPathLong().c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | (sampled ? FILE_FLAG_RANDOM_ACCESS : FILE_FLAG_SEQUENTIAL_SCAN),
        nullptr)) == INVALID_HANDLE_VALUE) return {};

    // Hash data one read at a time
    HRESULT iReadResult = E_FAIL;
    DWORD iHashResult = 0;
    DWORD iReadBytes = 0;
    ULONGLONG totalBytesHashed = 0;
    const ULONGLONG bytesToHash = sampled ? 4ull * wds::Mi : hashSizeLimit;

    while (totalBytesHashed < bytesToHash)
    {
        std::optional<ULONGLONG> offset;
        auto bytesToRead = std::min<ULONGLONG>(bytesToHash - totalBytesHashed, fileBuffer.size());
        if (sampled)
        {
            // Include the entire prefix and three evenly spaced blocks, ending at EOF.
            const auto span = GetSizeLogical() - wds::Mi;
            const auto block = totalBytesHashed / wds::Mi;
            const auto withinBlock = totalBytesHashed % wds::Mi;
            offset = span / 3 * block + span % 3 * block / 3 + withinBlock;
            bytesToRead = std::min<ULONGLONG>(bytesToRead, wds::Mi - withinBlock);
        }
        if (FAILED(iReadResult = ReadFileContent(hFile, fileStream, fileBuffer.data(),
            static_cast<DWORD>(bytesToRead), &iReadBytes, offset)) || iReadBytes == 0) break;

        UpwardDrivePacman();

        // Hash the data
        if (useXxHash) XXH3_64bits_update(xxHasher, fileBuffer.data(), iReadBytes);
        else
        {
            iHashResult = BCryptHashData(hashHandle, fileBuffer.data(), iReadBytes, 0);
            if (iHashResult != 0) break;
        }

        // Stop if we've reached the hash size limit
        totalBytesHashed += iReadBytes;
        if (totalBytesHashed >= bytesToHash || iReadResult == S_FALSE) break;

        queue->WaitIfSuspended();
    }

    if (sampled && totalBytesHashed != bytesToHash) iReadResult = HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);

    // Complete the hashing process and check on errors.
    if (useXxHash)
    {
        if (FAILED(iReadResult)) return {};
        XXH64_canonical_t canonical;
        XXH64_canonicalFromHash(&canonical, XXH3_64bits_digest(xxHasher));
        return { canonical.digest, canonical.digest + sizeof(canonical.digest) };
    }

    // BCryptFinishHash must run even after a read failure
    // so the reusable hash handle is reset for the next call.
    if (const NTSTATUS iFinishResult = BCryptFinishHash(hashHandle,
        hashBuffer.data(), static_cast<ULONG>(hashBuffer.size()), 0);
        iFinishResult != 0 || FAILED(iReadResult) || iHashResult != 0)
    {
        return {};
    }

    // We reduce the size of the stored hash since the level of uniqueness required
    // is unnecessary for simple dupe checking. This is preferred to just using a simpler
    // hash alg since SHA512 is FIPS compliant on Windows and more performant than SHA256.
    const auto ReducedHashInBytes = std::min<size_t>(16, hashBuffer.size());
    return { hashBuffer.begin(), hashBuffer.begin() + ReducedHashInBytes };
}

// --- Private Helpers ---

ULONGLONG CItem::GetProgressRangeMyComputer() const
{
    assert(IsTypeOrFlag(IT_MYCOMPUTER));

    // Sum each root's storage-specific scan range
    ULONGLONG range = 0;
    for (const auto& child : GetChildren())
    {
        range += child->GetProgressRange();
    }
    return range;
}

ULONGLONG CItem::GetProgressRangeDrive() const
{
    auto [total, free] = CDirStatApp::GetFreeDiskSpace(GetPath());

    total -= free;

    return total;
}

COLORREF CItem::GetGraphColor() const
{
    if (IsTypeOrFlag(IT_UNKNOWN))
    {
        return RGB(255, 255, 0) | CTreeMap::COLORFLAG_LIGHTER;
    }

    if (IsTypeOrFlag(ITF_PREVIEW))
    {
        return static_cast<COLORREF>(GetIndex());
    }

    if (IsTypeOrFlag(IT_FREESPACE))
    {
        return RGB(100, 100, 100) | CTreeMap::COLORFLAG_DARKER;
    }

    if (IsTypeOrFlag(IT_HLINKS, IT_HLINKS_SET, IT_HLINKS_IDX, IT_HLINKS_FILE))
    {
        return RGB(200, 150, 100) | CTreeMap::COLORFLAG_LIGHTER;
    }

    if (IsTypeOrFlag(IT_FILE))
    {
        return CWinDirStatModel::Get()->GetCushionColor(GetExtension());
    }

    return RGB(0, 0, 0);
}

bool CItem::MustShowReadJobs() const noexcept
{
    if (GetParent() != nullptr)
    {
        return !GetParent()->IsDone();
    }

    return !IsDone();
}

COLORREF CItem::GetPercentageColor() const noexcept
{
    const int i = GetIndent() % COptions::FileTreeColorCount;
    return COptions::FileTreeColors[i];
}
