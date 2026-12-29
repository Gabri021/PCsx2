// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "SpeedRegulator.h"
#include "VMManager.h"

#include "common/MemorySettingsInterface.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

using PerformanceMetrics::Bottleneck;
using Event = SpeedRegulator::Event;
using ReadbackMode = SpeedRegulator::ReadbackMode;
using State = SpeedRegulator::State;

namespace
{
	/// Runs the regulator against a pretend game, whose performance depends on the settings.
	struct Simulation
	{
		using Game = std::function<SpeedRegulator::Sample(const State& state, float time)>;

		SpeedRegulator regulator;
		State state;
		float time = 0.0f;
		std::vector<Event> events;

		void Run(float seconds, const Game& game)
		{
			for (const float end = time + seconds; time < end; time += 0.5f)
			{
				SpeedRegulator::Sample sample = game(state, time);
				sample.seconds = 0.5f;
				const SpeedRegulator::Result result = regulator.Update(sample, state, 3, true);
				if (result.event == Event::None)
					continue;
				events.push_back(result.event);
				if (result.event == Event::Try || result.event == Event::Revert || result.event == Event::Relax ||
					result.event == Event::RelaxRevert)
					state = result.state;
			}
		}
	};
} // namespace

TEST(SpeedRegulator, LeavesFullSpeedAlone)
{
	Simulation sim;
	sim.Run(600.0f, [](const State&, float time) {
		// Including a half second dip every 20 seconds, e.g. while loading.
		return SpeedRegulator::Sample{std::fmod(time, 20.0f) < 0.4f ? 50.0f : 100.0f};
	});
	EXPECT_TRUE(sim.events.empty());
}

TEST(SpeedRegulator, ReachesFullSpeedInSeconds)
{
	// Taken from a real game: 73% speed, 79% with the mild boost.
	Simulation sim;
	const auto game = [](const State& state, float time) {
		return SpeedRegulator::Sample{time < 20.0f ? 100.0f : std::min(73.0f + 9.0f * state.boost_level, 100.0f)};
	};
	sim.Run(20.0f, game);
	EXPECT_TRUE(sim.events.empty());

	sim.Run(1.5f, game);
	EXPECT_EQ(sim.events, (std::vector<Event>{Event::Try}));
	EXPECT_EQ(sim.state.boost_level, 3u);
	sim.Run(3.0f, game);
	EXPECT_EQ(sim.events, (std::vector<Event>{Event::Try, Event::Keep}));
}

TEST(SpeedRegulator, SmallSlowdownsOnlyNeedASmallStep)
{
	Simulation sim;
	sim.Run(600.0f, [](const State& state, float) { return SpeedRegulator::Sample{state.boost_level ? 100.0f : 93.0f}; });
	EXPECT_EQ(sim.events, (std::vector<Event>{Event::Try, Event::Keep}));
	EXPECT_EQ(sim.state.boost_level, 1u);
}

TEST(SpeedRegulator, UsesEverythingWhenTheBoostIsNotEnough)
{
	Simulation sim;
	sim.Run(60.0f, [](const State& state, float) {
		return SpeedRegulator::Sample{70.0f + 5.0f * state.boost_level + (state.pin_threads ? 6.0f : 0.0f)};
	});
	EXPECT_EQ(sim.events, (std::vector<Event>{Event::Try, Event::Keep, Event::Try, Event::Keep, Event::Exhausted}));
	EXPECT_EQ(sim.state, (State{3, 1.0f, true}));
}

TEST(SpeedRegulator, UndoesWhatDoesNotHelpAndGivesUp)
{
	Simulation sim;
	sim.Run(1800.0f, [](const State&, float) { return SpeedRegulator::Sample{70.0f}; });
	ASSERT_EQ(sim.events.size(), 13u); // Three times two levers, and the message.
	EXPECT_EQ(sim.events.back(), Event::Exhausted);
	EXPECT_EQ(sim.state, State{});
}

TEST(SpeedRegulator, TriesLessWhenTheGameGetsChoppy)
{
	Simulation sim;
	sim.Run(12.0f, [](const State& state, float) {
		static constexpr float fps[] = {22.0f, 25.0f, 28.0f, 18.0f};
		return SpeedRegulator::Sample{std::min(73.0f + 14.0f * state.boost_level, 100.0f), fps[state.boost_level]};
	});
	EXPECT_EQ(sim.events, (std::vector<Event>{Event::Try, Event::Try, Event::Keep}));
	EXPECT_EQ(sim.state.boost_level, 2u);
}

TEST(SpeedRegulator, RelaxesWithHeadroom)
{
	// The heavy scene ends after a minute, and never comes back.
	Simulation sim;
	sim.Run(900.0f, [](const State& state, float time) {
		return SpeedRegulator::Sample{(time < 60.0f && state.boost_level < 3) ? 73.0f : 100.0f, 0.0f, 0.0f, 40.0f};
	});
	EXPECT_EQ(sim.state.boost_level, 0u);
}

TEST(SpeedRegulator, DoesNotGoBackAndForth)
{
	// Light most of the time, but the heavy scene returns every five minutes.
	Simulation sim;
	sim.Run(7200.0f, [](const State& state, float time) {
		return SpeedRegulator::Sample{
			(std::fmod(time, 300.0f) < 30.0f && state.boost_level < 3) ? 80.0f : 100.0f, 0.0f, 0.0f, 40.0f};
	});
	EXPECT_EQ(sim.state.boost_level, 3u);
	EXPECT_LE(sim.events.size(), 12u);
}

TEST(SpeedRegulator, GoesBackWhenTheBoostIsStillNeeded)
{
	Simulation sim;
	sim.Run(600.0f, [](const State& state, float) {
		return SpeedRegulator::Sample{state.boost_level < 3 ? 80.0f : 100.0f, 0.0f, 0.0f, 50.0f};
	});
	EXPECT_EQ(sim.events, (std::vector<Event>{Event::Try, Event::Keep, Event::Relax, Event::RelaxRevert}));
	EXPECT_EQ(sim.state.boost_level, 3u);
}

TEST(SpeedRegulator, LowersResolutionOnlyForTheGPU)
{
	Simulation gpu;
	gpu.state.upscale = 3.0f;
	gpu.Run(120.0f, [](const State& state, float) {
		return SpeedRegulator::Sample{std::min(150.0f / state.upscale, 100.0f), 0.0f, 0.0f, 90.0f, Bottleneck::GPU};
	});
	EXPECT_EQ(gpu.state, (State{0, 1.0f}));

	Simulation cpu;
	cpu.state.upscale = 3.0f;
	cpu.Run(120.0f, [](const State& state, float) { return SpeedRegulator::Sample{state.boost_level ? 100.0f : 80.0f}; });
	EXPECT_EQ(cpu.state, (State{3, 3.0f}));
}

/// Taken from a real game: 69% speed although nothing is busy, because the CPU and GPU wait for each other.
static SpeedRegulator::Sample WaitingGame(const State& state, float speed_normal, float speed_spin, float speed_skip)
{
	const float speeds[] = {speed_normal, speed_spin, speed_skip};
	SpeedRegulator::Sample sample{speeds[static_cast<u32>(state.readbacks)], 25.0f, 0.0f, 42.0f, Bottleneck::GPU};
	sample.readbacks = (state.readbacks == ReadbackMode::Skip) ? 0.0f : 3.0f;
	return sample;
}

TEST(SpeedRegulator, SkipsReadbacksWhenEverythingIsWaiting)
{
	Simulation sim;
	sim.Run(600.0f, [](const State& state, float) { return WaitingGame(state, 69.0f, 70.0f, 98.0f); });
	EXPECT_EQ(sim.events, (std::vector<Event>{Event::Try, Event::Revert, Event::Try, Event::Keep}));
	EXPECT_EQ(sim.state, (State{0, 1.0f, false, ReadbackMode::Skip}));
}

TEST(SpeedRegulator, KeepsAllEffectsWhenShorterWaitsAreEnough)
{
	Simulation sim;
	sim.Run(600.0f, [](const State& state, float) { return WaitingGame(state, 88.0f, 99.0f, 100.0f); });
	EXPECT_EQ(sim.events, (std::vector<Event>{Event::Try, Event::Keep}));
	EXPECT_EQ(sim.state, (State{0, 1.0f, false, ReadbackMode::Spin}));
}

TEST(SpeedRegulator, UndoesSkippedReadbacksWhenTheyDoNotHelp)
{
	Simulation sim;
	sim.Run(1800.0f, [](const State& state, float) { return WaitingGame(state, 69.0f, 69.0f, 69.0f); });
	EXPECT_EQ(sim.events.back(), Event::Exhausted);
	EXPECT_EQ(sim.state, State{});
}

TEST(SpeedRegulator, LeavesReadbacksAloneWhenTheProcessorIsTheLimit)
{
	Simulation sim;
	sim.Run(600.0f, [](const State& state, float) {
		EXPECT_EQ(state.readbacks, ReadbackMode::Normal);
		SpeedRegulator::Sample sample{70.0f + 5.0f * state.boost_level};
		sample.readbacks = 3.0f;
		return sample;
	});
	EXPECT_EQ(sim.state.boost_level, 3u);
}

TEST(SpeedRegulator, DoesNotBoostBlindlyWhenTheProcessorIsIdle)
{
	// The game's own frame rate is unknown here, so nobody would notice that it gets choppy.
	Simulation sim;
	sim.Run(600.0f, [](const State& state, float) {
		return SpeedRegulator::Sample{70.0f + 5.0f * state.boost_level, 0.0f, 0.0f, 42.0f, Bottleneck::GPU};
	});
	EXPECT_EQ(sim.state.boost_level, 0u);
	EXPECT_EQ(sim.events.back(), Event::Exhausted);
}

TEST(SpeedRegulator, ManualChangeAbandonsTheTry)
{
	const auto game = [](const State&, float) { return SpeedRegulator::Sample{70.0f}; };
	Simulation sim;
	while (sim.events.empty())
		sim.Run(0.5f, game);
	sim.state = {0, 4.0f};
	while (sim.events.size() < 2)
		sim.Run(0.5f, game);
	EXPECT_EQ(sim.events[1], Event::Abandon);
	EXPECT_EQ(sim.state, (State{0, 4.0f}));
}

TEST(SpeedRegulator, InterruptRestartsTheMeasurement)
{
	const auto game = [](const State&, float) { return SpeedRegulator::Sample{70.0f}; };
	Simulation sim;
	while (sim.events.empty())
		sim.Run(0.5f, game);
	for (int i = 0; i < 10; i++)
	{
		sim.Run(2.0f, game);
		sim.regulator.Interrupt();
	}
	EXPECT_EQ(sim.events.size(), 1u);
	sim.Run(3.0f, game);
	EXPECT_EQ(sim.events.size(), 2u);
}

TEST(SpeedRegulator, RejectedStepIsNotRepeated)
{
	const auto game = [](const State&, float) { return SpeedRegulator::Sample{70.0f}; };
	Simulation sim;
	while (sim.events.empty())
		sim.Run(0.5f, game);
	sim.state = {};
	sim.regulator.RejectTry();
	sim.Run(900.0f, game);
	EXPECT_EQ(std::count(sim.events.begin(), sim.events.end(), Event::Try), 4); // The others are for the threads.
	EXPECT_EQ(sim.events.back(), Event::Exhausted);
}

TEST(SpeedRegulator, LearnedSettings)
{
	MemorySettingsInterface game;
	game.SetFloatValue("EmuCore/GS", "upscale_multiplier", 3.0f);
	EXPECT_EQ(VMManager::ReadAutoSpeedBoostState(game, 3.0f), (State{0, 3.0f}));

	VMManager::WriteAutoSpeedBoostState(game, {2, 2.0f}, 3.0f);
	EXPECT_EQ(VMManager::ReadAutoSpeedBoostState(game, 3.0f), (State{2, 2.0f}));

	// A resolution which the user chose afterwards wins, and their settings are never touched.
	EXPECT_EQ(VMManager::ReadAutoSpeedBoostState(game, 4.0f), (State{2, 4.0f}));
	EXPECT_EQ(game.GetFloatValue("EmuCore/GS", "upscale_multiplier", 0.0f), 3.0f);

	EXPECT_EQ(VMManager::ReadAutoSpeedBoostState(game, 0.5f), (State{2, 0.5f}));

	VMManager::WriteAutoSpeedBoostState(game, {0, 3.0f, false, ReadbackMode::Skip}, 3.0f);
	EXPECT_EQ(VMManager::ReadAutoSpeedBoostState(game, 3.0f), (State{0, 3.0f, false, ReadbackMode::Skip}));

	// From a damaged file.
	game.SetUIntValue("EmuCore", "AutoSpeedBoostReadbacks", 99);
	EXPECT_EQ(VMManager::ReadAutoSpeedBoostState(game, 3.0f).readbacks, ReadbackMode::Skip);

	VMManager::WriteAutoSpeedBoostState(game, {}, 1.0f);
	EXPECT_FALSE(game.ContainsValue("EmuCore", "AutoSpeedBoostReadbacks"));
	EXPECT_EQ(VMManager::ReadAutoSpeedBoostState(game, 3.0f), (State{0, 3.0f}));
	EXPECT_FALSE(game.ContainsValue("EmuCore", "AutoSpeedBoostLevel"));
	EXPECT_FALSE(game.ContainsValue("EmuCore", "AutoSpeedBoostUpscale"));
}
