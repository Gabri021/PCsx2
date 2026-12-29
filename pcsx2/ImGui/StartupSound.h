// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <optional>
#include <string>
#include <vector>

/// A short sound chosen by the user, which the startup animation moves to.
/// PCSX2 doesn't come with one. Everything slow is done on a thread of its own.
namespace StartupSound
{
	/// What the animation needs to know. The times are in seconds after the start of the sound.
	struct Shape
	{
		static constexpr float STEP = 0.02f;

		float onset = 0.0f; ///< first audible moment
		float loudest = 0.0f; ///< end of the first swell
		std::vector<float> loudness; ///< 0 to 1, one value per step

		float LoudnessAt(float time) const;
	};

	/// Reads the start of a file, to find out whether it can be played.
	bool CanPlay(const std::string& path);

	/// Gets the sound ready. It starts right away, or when Play() is called.
	void Load(std::string path, bool play_now);
	bool IsLoading();
	/// Returns nullptr when there's no sound, or when it couldn't be opened.
	const Shape* GetShape();

	void Play();
	/// How much of the sound has been heard, or nothing before it starts.
	std::optional<float> GetTime();
	void FadeOut();
	/// Has to be called before the program ends.
	void Stop();
} // namespace StartupSound
