// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "DrawTextCache.h"

void DrawTextCache::DrawTextCached(CDC* pDC, const std::wstring& text, CRect& rect,
    const bool leftAlign, const bool calcRect, const bool cacheBitmap)
{
    // If no DC or empty text, collapse rect and return
    if (!pDC || text.empty())
    {
        rect.right = rect.left;
        rect.bottom = rect.top;
        return;
    }

    const UINT format = DT_SINGLELINE | DT_VCENTER | DT_WORD_ELLIPSIS | DT_NOPREFIX |
        (leftAlign ? DT_LEFT : DT_RIGHT) | (calcRect ? DT_CALCRECT : 0);
    const size_t bitmapBytes = !calcRect && !rect.IsEmpty()
        ? static_cast<size_t>(rect.Width()) * rect.Height() * sizeof(COLORREF) : 0;

    // Selected cells retain their partially highlighted background.
    const int backgroundMode = cacheBitmap ? GetBkMode(pDC->m_hDC) : TRANSPARENT;
    ScopedBkMode background(pDC, backgroundMode);
    if (!COptions::UseDrawTextCache || (!calcRect && (backgroundMode == TRANSPARENT ||
        bitmapBytes == 0 || bitmapBytes > MAX_BITMAP_BYTES || GetLayout(pDC->m_hDC) != 0)))
    {
        pDC->DrawText(text, &rect, format);
        return;
    }

    // Capture the exact device state used to measure or render this cell.
    CacheKey key{
        .text = text, .textColor = pDC->GetTextColor(),
        .backgroundColor = pDC->GetBkColor(), .format = format,
        .width = rect.Width(), .height = rect.Height(),
        .dpi = static_cast<USHORT>(pDC->GetDeviceCaps(LOGPIXELSX)),
        .font = pDC->GetCurrentFont()
    };
    if (const auto it = m_cache.find(key); it != m_cache.end())
    {
        // Promote a cache hit without invalidating the list iterator.
        const auto& [cached, position] = it->second;
        m_leastRecentList.splice(m_leastRecentList.begin(), m_leastRecentList, position);
        const auto& entry = *cached;
        if (calcRect)
            rect.SetBounds(rect.left, rect.top, rect.left + entry.bmpSize.cx, rect.top + entry.bmpSize.cy);
        else PaintCachedEntry(pDC, rect, entry);
        return;
    }

    // Measurements only need dimensions. Render pixels only for actual drawing requests.
    std::unique_ptr<CacheEntry> entry;
    if (calcRect)
    {
        pDC->DrawText(text, &rect, format);
        entry = std::make_unique<CacheEntry>();
        entry->bmpSize = rect.Size();
    }
    else
    {
        entry = CreateCachedBitmap(pDC, key);
        if (!entry)
        {
            pDC->DrawText(text, &rect, format);
            return;
        }
        PaintCachedEntry(pDC, rect, *entry);
    }

    while (m_cache.size() >= MAX_CACHE_SIZE || m_bitmapBytes + bitmapBytes > MAX_BITMAP_BYTES)
    {
        // Evict from the back until both the entry count and pixel budget fit.
        const auto it = m_cache.find(m_leastRecentList.back());
        m_bitmapBytes -= it->second.first->bitmapBytes;
        m_cache.erase(it);
        m_leastRecentList.pop_back();
    }

    // Add to LRU list and cache
    entry->bitmapBytes = bitmapBytes;
    m_bitmapBytes += bitmapBytes;
    m_leastRecentList.push_front(key);
    m_cache.try_emplace(std::move(key), std::move(entry), m_leastRecentList.begin());
}

std::unique_ptr<DrawTextCache::CacheEntry> DrawTextCache::CreateCachedBitmap(CDC* pDC, const CacheKey& key)
{
    CDC memDC(pDC);
    if (!memDC.m_hDC) return nullptr;
    auto entry = std::make_unique<CacheEntry>();
    entry->bmpSize = { key.width, key.height };
    if (!entry->bmp.CreateCompatible(pDC, key.width, key.height)) return nullptr;
    GdiObjectSelection sofont(&memDC, key.font);
    GdiObjectSelection sobmp(&memDC, &entry->bmp);

    // Native layout within the entire cell preserves fallback glyphs and overhangs.
    CRect drawRect(0, 0, key.width, key.height);
    memDC.SetBkColor(key.backgroundColor);
    memDC.SetTextColor(key.textColor);
    memDC.FillSolidRect(drawRect, key.backgroundColor);
    memDC.DrawText(key.text, &drawRect, key.format);
    return entry;
}

void DrawTextCache::ClearCache()
{
    m_cache.clear();
    m_leastRecentList.clear();
    m_bitmapBytes = 0;
}

void DrawTextCache::PaintCachedEntry(CDC* pDC, const CRect& rect, const CacheEntry& entry) noexcept
{
    // Create memory DC
    CDC memDC(pDC);
    GdiObjectSelection sobmp(&memDC, &entry.bmp);
    pDC->BitBlt(rect.left, rect.top, entry.bmpSize.cx, entry.bmpSize.cy, &memDC, 0, 0, SRCCOPY);
}
