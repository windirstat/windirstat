// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "pch.h"

// -----------------------------------------------------------------------------
// CPacman - Per-row scan activity animation
// -----------------------------------------------------------------------------
class CPacman final
{
public:
    static void SetGlobalSuspendState(const bool suspend = true) { m_suspended = suspend; }
    CPacman() = default;
    void Reset();
    void Start() { m_moving = true; }
    void Stop() { m_done = true; }
    void UpdatePosition();
    void Draw(CDC* pdc, const CRect& rect, COLORREF backColor = ~COLORREF(),
        bool dots = false, std::optional<bool> suspended = {});

private:
    static void UpdatePosition(float& position, bool& up, float diff);
    static inline bool m_suspended = false;

    ULONGLONG m_lastUpdate = 0; // Most recent scan activity
    ULONGLONG m_lastDraw = 0;   // Start of the next animation interval
    float m_position = 0.0f;    // Fraction of available horizontal travel
    float m_aperture = 0.0f;    // Fraction of a 90-degree opening
    bool m_done = false;
    bool m_moving = false;
    bool m_toTheRight = true;
    bool m_mouthOpening = true;
};
