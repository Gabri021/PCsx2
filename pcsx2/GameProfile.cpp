// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "GameProfile.h"

#include "Config.h"

#include "common/SettingsInterface.h"
#include "common/SmallString.h"

#include <array>

namespace GameProfile
{
	static constexpr const char* SECTION = "GameProfile";

	struct Value
	{
		const char* section;
		const char* key;
		std::array<const char*, static_cast<size_t>(Type::Count) - 1> profiles; // best speed, balanced, best picture
	};

	static constexpr std::array<const char*, static_cast<size_t>(Type::Count)> s_names = {"Own", "BestSpeed", "Balanced", "BestPicture"};

	static_assert(static_cast<int>(AccBlendLevel::Basic) == 1 && static_cast<int>(AccBlendLevel::Medium) == 2);
	static_assert(static_cast<int>(GSHardwareDownloadMode::Enabled) == 0 && static_cast<int>(GSHardwareDownloadMode::NoReadbacks) == 2);

	// Games which copy the picture back to the console's memory, for example for light effects, make the processor wait for
	// the graphics chip. That was the biggest slowdown on the Deck, but leaving it out can remove those effects.
	// Balanced has about as many lines as the screen of the Deck. The automatic speed boost only does something when a
	// game is slow, so it's part of every profile. Needs proper testing with more games.
	static constexpr std::array s_values = {
		Value{"EmuCore/GS", "upscale_multiplier", {"1", "2", "3"}},
		Value{"EmuCore/GS", "accurate_blending_unit", {"1", "1", "2"}},
		Value{"EmuCore/GS", "HWDownloadMode", {"2", "0", "0"}},
		Value{"EmuCore/GS", "MaxAnisotropy", {"0", "0", "8"}},
		Value{"EmuCore/Speedhacks", "vuThread", {"true", "true", "true"}},
		Value{"EmuCore/Speedhacks", "EECycleRate", {"0", "0", "0"}},
		Value{"EmuCore", "AutoSpeedBoost", {"true", "true", "true"}},
	};
} // namespace GameProfile

GameProfile::Type GameProfile::Get(const SettingsInterface& game_si)
{
	const std::string name = game_si.GetStringValue(SECTION, "Name");
	for (size_t i = 0; i < s_names.size(); i++)
	{
		if (name == s_names[i])
			return static_cast<Type>(i);
	}

	return Type::Own;
}

void GameProfile::Set(SettingsInterface& game_si, Type type)
{
	const bool has_profile = (Get(game_si) != Type::Own);
	if (type == Type::Own && !has_profile)
		return;

	for (const Value& value : s_values)
	{
		const TinyString own_key = TinyString::from_format("Own_{}", value.key);
		std::string own_value;
		if (type != Type::Own)
		{
			if (!has_profile && game_si.GetStringValue(value.section, value.key, &own_value))
				game_si.SetStringValue(SECTION, own_key.c_str(), own_value.c_str());
			game_si.SetStringValue(value.section, value.key, value.profiles[static_cast<size_t>(type) - 1]);
		}
		else if (game_si.GetStringValue(SECTION, own_key.c_str(), &own_value))
		{
			game_si.SetStringValue(value.section, value.key, own_value.c_str());
		}
		else
		{
			game_si.DeleteValue(value.section, value.key);
		}
	}

	if (type == Type::Own)
		game_si.ClearSection(SECTION);
	else
		game_si.SetStringValue(SECTION, "Name", s_names[static_cast<size_t>(type)]);
}
