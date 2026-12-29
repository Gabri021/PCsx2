// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "Config.h"

#include "imgui.h"

namespace Battery
{
	/// Draws the percentage of the battery, looking the way the user chose it. It's orange when it's almost empty, and green
	/// with a small bolt while it's plugged in, unless there's a chosen color.
	/// Returns how much room it took, nothing when there's no battery. Only use this on the GS thread.
	float Draw(ImDrawList* dl, ImFont* font, OsdBatteryLook look, float right, float middle, float height, ImU32 color, float shadow_offset = 0.0f, ImU32 chosen_color = 0);

	/// The same, without drawing it.
	float GetWidth(ImFont* font, OsdBatteryLook look, float height);
} // namespace Battery
