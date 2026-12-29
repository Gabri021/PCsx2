// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "common/Pcsx2Defs.h"

class SettingsInterface;

/// Sets everything that decides between speed and picture of one game at once.
/// What the game had before is kept in its settings file, so choosing the own settings always brings it back.
namespace GameProfile
{
	enum class Type : u8
	{
		Own,
		BestSpeed,
		Balanced,
		BestPicture,
		Count
	};

	/// The profile that was chosen last.
	Type Get(const SettingsInterface& game_si);

	void Set(SettingsInterface& game_si, Type type);
} // namespace GameProfile
