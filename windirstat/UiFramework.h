// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#pragma once

#include "UiPanes.h"
#include "resource.h"

void RunTaskWithUiUpdates(const std::function<void()>& task);
bool WaitForHandleWithUiUpdates(HANDLE handle) noexcept;
