// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "common/Pcsx2Defs.h"

/// Quiet sounds for the full screen menus. The files are in resources/sounds/menu.
/// Everything slow is done on a thread of its own.
namespace MenuSounds
{
	/// When several things happen at once, only the last one of this list is heard.
	enum class Sound : u8
	{
		Move,
		Back,
		Choose,
		Off,
		On,
		Page,
		Popup,
		Start,
		Pause,
		Saved,
		NotPossible,
		Count,
	};

	static constexpr int DEFAULT_VOLUME = 70;

	/// Can be called from any thread.
	void Play(Sound sound);
	/// The same, but it stays quiet when it's only happening because a button is held down.
	void PlayForNewPress(Sound sound);
	/// Has to be called once per frame, and not while the settings are locked.
	void Update();
	/// Has to be called before the program ends.
	void Stop();
} // namespace MenuSounds
