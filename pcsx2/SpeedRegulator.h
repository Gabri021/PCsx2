// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "PerformanceMetrics.h"

#include "common/Pcsx2Defs.h"

#include <array>

/// Decides how to get a slow game back to full speed, one step at a time.
/// A step is tried, measured, and only kept if it helped. It starts with the step which is most likely to be enough,
/// because every change causes a hitch. When there is a lot of headroom later, it carefully goes back once.
class SpeedRegulator
{
public:
	static constexpr float FULL_SPEED = PerformanceMetrics::SlowdownDetector::SPEED_THRESHOLD;
	static constexpr float START_DELAY_SECONDS = 5.0f; // The game is still booting.
	static constexpr float SLOW_SECONDS = 1.0f; // How long it has to be slow before trying something.
	static constexpr float SETTLE_SECONDS = 1.0f; // Ignored after a change, because of the hitch.
	static constexpr float MEASURE_SECONDS = 1.5f;
	static constexpr float MINIMUM_GAIN = 3.0f; // In percent of full speed.
	static constexpr float RETRY_SECONDS = 30.0f; // Multiplied with the number of failures.
	static constexpr u32 MAX_FAILURES = 3;

	// Below these speeds, two or three boost levels are taken at once.
	static constexpr float TWO_LEVELS_SPEED = 92.0f;
	static constexpr float THREE_LEVELS_SPEED = 85.0f;

	/// Readbacks per frame. With fewer than this, waiting for them can't cost much.
	static constexpr float MINIMUM_READBACKS = 0.25f;

	static constexpr float RELAX_AFTER_SECONDS = 60.0f;
	static constexpr float RELAX_TEST_SECONDS = 30.0f;
	static constexpr float RELAX_EE_USAGE = 55.0f;

	/// Underclocking can reach full speed by making the game itself skip frames, which looks worse than before.
	/// Therefore the number of frames the game really draws must not drop below this part of the old one.
	static constexpr float MINIMUM_SMOOTHNESS = 0.95f;

	/// What to do when the game wants the CPU to read what the GPU has drawn, which makes them wait for each other.
	enum class ReadbackMode : u32
	{
		Normal,
		Spin, /// Keep the CPU awake while waiting. Always looks the same, but needs more power.
		Skip, /// Don't wait at all. Much faster, but some effects can be missing.
		Count,
	};

	struct Sample
	{
		float speed = 0.0f; // In percent of the target.
		float internal_fps = 0.0f; // Frames drawn by the game per second, 0 if unknown.
		float seconds = 0.0f;
		float ee_usage = 100.0f; // In percent of one core.
		PerformanceMetrics::Bottleneck bottleneck = PerformanceMetrics::Bottleneck::EE;
		float readbacks = 0.0f; // Per frame.
	};

	struct State
	{
		u32 boost_level = 0;
		float upscale = 1.0f;
		bool pin_threads = false;
		ReadbackMode readbacks = ReadbackMode::Normal;

		bool operator==(const State&) const = default;
	};

	enum class Event
	{
		None,
		Try, /// Apply the state temporarily.
		Keep, /// The tried state helped, save it.
		Revert, /// The tried state didn't help, go back to the given one.
		Relax, /// There is headroom, apply a lower boost temporarily.
		RelaxKeep, /// Still at full speed, save it.
		RelaxRevert, /// Go back to the given state, it was needed.
		Abandon, /// Someone else changed the settings while trying, forget the tried state.
		Exhausted, /// Still slow, but there is nothing left to try. Only sent once.
	};

	struct Result
	{
		Event event = Event::None;
		State state = {};
		float speed_before = 0.0f;
		float speed_after = 0.0f;
		PerformanceMetrics::Bottleneck bottleneck = PerformanceMetrics::Bottleneck::EE;
	};

	SpeedRegulator() { Reset(); }

	/// Current is what's really in use.
	Result Update(const Sample& sample, const State& current, u32 max_boost_level, bool hardware_renderer);

	/// Call when the state to try can't be used, e.g. because the game database forces a value.
	void RejectTry();

	/// Call when the measurement was interrupted, e.g. by pausing.
	void Interrupt();

	/// Forgets everything, for a new game.
	void Reset();

private:
	enum class Phase
	{
		Wait,
		Watch,
		Settle,
		Measure,
		RelaxTest,
	};

	enum Lever : u32
	{
		LEVER_BOOST,
		LEVER_RESOLUTION,
		LEVER_PIN_THREADS,
		LEVER_SPIN_READBACKS,
		LEVER_SKIP_READBACKS,
		NUM_LEVERS,
	};

	struct LeverState
	{
		u32 failures = 0;
		float cooldown = 0.0f;
	};

	void EnterPhase(Phase phase, float duration = 0.0f);
	Result ChooseStep(const State& current, u32 max_boost_level, bool hardware_renderer);

	Phase m_phase;
	float m_phase_seconds;
	float m_phase_duration;
	float m_speed_sum;
	float m_fps_sum;
	bool m_fps_valid;
	float m_readbacks_sum;
	std::array<u32, 4> m_bottleneck_votes;

	std::array<LeverState, NUM_LEVERS> m_levers;
	Lever m_active_lever;
	State m_previous_state;
	State m_tried_state;
	float m_speed_before;
	float m_fps_before; // 0 if unknown.
	bool m_exhausted;

	float m_headroom_seconds;
	float m_relax_slow_seconds;
	bool m_has_relaxed;
	bool m_relax_blocked;
};
