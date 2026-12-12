// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "PacMan.h"

static constexpr ULONGLONG IdleDelayMs = 750;
static constexpr float AperturePerMs = 0.003f;
static constexpr float PixelsPerMs = 0.09f;

void CPacman::Reset()
{
    *this = CPacman{};
}

void CPacman::UpdatePosition()
{
    m_lastUpdate = GetTickCount64();
    if (m_lastDraw == 0) m_lastDraw = m_lastUpdate;
    m_moving = true;
    m_done = false;
}

void CPacman::Draw(CDC* pdc, const CRect& rect, const COLORREF backColor,
    const bool dots, const std::optional<bool> suspended)
{
    const ULONGLONG now = GetTickCount64();
    if (rect.IsEmpty())
    {
        m_lastDraw = now;
        return;
    }
    if (suspended.value_or(m_suspended))
    {
        // Freeze the idle timer and prevent a position jump when drawing resumes.
        m_lastUpdate = now;
        m_lastDraw = now;
    }

    if (now - m_lastUpdate > IdleDelayMs) m_moving = false;

    // Update position
    if (m_moving)
    {
        const float elapsedMs = static_cast<float>(now - m_lastDraw);
        UpdatePosition(m_position, m_toTheRight, PixelsPerMs * elapsedMs / static_cast<float>(rect.Width()));
        UpdatePosition(m_aperture, m_mouthOpening, AperturePerMs * elapsedMs);
    }

    m_lastDraw = now;

    if (backColor != ~COLORREF()) pdc->FillSolidRect(rect, backColor);
    if (m_done) return;

    // Fit an even-sized circle inside the padded row.
    CRect rc(rect);
    rc.Deflate(5, 1);
    const int size = std::min(rc.Width(), rc.Height()) / 2 * 2;
    if (size <= 0) return;
    rc.top += (rc.Height() - size) / 2;
    rc.bottom = rc.top + size;
    rc.left += static_cast<int>(m_position * (rc.Width() - size));
    rc.right = rc.left + size;
    const Gdiplus::Rect grect(rc.left, rc.top, size, size);

    // Leave a gap for the mouth and rotate the arc to face the direction of travel.
    const float slice = m_aperture * 90.0f;
    const Gdiplus::REAL sweepAngle = 360.0f - slice;
    Gdiplus::REAL startAngle = m_aperture * slice / 2.0f;
    if (!m_toTheRight) startAngle += 180.0f;

    // Create pens and brushes
    static const Gdiplus::Pen blackPen(Gdiplus::Color(0xFF, 0x00, 0x00, 0x00), 1);
    static const Gdiplus::SolidBrush yellowBrush(Gdiplus::Color(0xFF, 0xFC, 0xC9, 0x2F));

    // Leave dots only on the untraveled side of the row.
    Gdiplus::Graphics graphics(pdc->Handle());
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    if (dots)
    {
        const int spacing = std::max(8, size);
        const int diameter = std::max(2, size / 5);
        const int dotY = rc.top + (size - diameter) / 2;
        for (int x = rect.left + spacing; x < rect.right - spacing / 2; x += spacing)
        {
            if (m_toTheRight ? x <= rc.right : x >= rc.left) continue;
            graphics.FillEllipse(&yellowBrush, x - diameter / 2, dotY, diameter, diameter);
        }
    }
    graphics.FillPie(&yellowBrush, grect, startAngle, sweepAngle);
    graphics.DrawPie(&blackPen, grect, startAngle, sweepAngle);
    if (m_moving) return;

    // Draw sleepy graphic
    const COLORREF zColor = DarkMode::IsDarkModeActive() ? 0x888888 : 0x000000;
    static int cachedFontSizePercent = 0;
    static std::optional<Gdiplus::Font> font;
    const int fontSizePercent = GetFontSizePercent();
    if (!font || cachedFontSizePercent != fontSizePercent)
    {
        font.emplace(wds::strFontArial, 6.0f * fontSizePercent / 100.0f, Gdiplus::FontStyleBold);
        cachedFontSizePercent = fontSizePercent;
    }
    const Gdiplus::SolidBrush zBrush(Gdiplus::Color(0xFF, GetRValue(zColor), GetGValue(zColor), GetBValue(zColor)));
    for (const auto x : { 1.0f, 2.0f, 3.0f })
    {
        const auto deltaX = x * static_cast<float>(size) / 3.0f;
        const auto deltaY = (x + 1) * static_cast<float>(size) / 18.0f;
        graphics.DrawString(L"z", 1, &*font, { rc.left + deltaX, rc.top - deltaY }, &zBrush);
    }
}

void CPacman::UpdatePosition(float& position, bool& up, const float diff)
{
    assert(diff >= 0.0f);
    assert(position >= 0.0f && position <= 1.0f);

    // Unfold a round trip onto [0, 2), then reflect its second half.
    if (!up) position = 2.0f - position;
    position = std::fmod(position + diff, 2.0f);
    up = (position <= 1.0f);
    if (!up) position = 2.0f - position;
}
