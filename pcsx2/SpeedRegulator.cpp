// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "SpeedRegulator.h"

#include <algorithm>
#include <cmath>

using PerformanceMetrics::Bottleneck;

void SpeedRegulator::Reset()
{
	m_levers = {};
	m_active_lever = LEVER_BOOST;
	m_previous_state = {};
	m_tried_state = {};
	m_speed_before = 0.0f;
	m_fps_before = 0.0f;
	m_exhausted = false;
	m_headroom_seconds = 0.0f;
	m_relax_slow_seconds = 0.0f;
	m_has_relaxed = false;
	m_relax_blocked = false;
	EnterPhase(Phase::Wait, START_DELAY_SECONDS);
}

void SpeedRegulator::EnterPhase(Phase phase, float duration)
{
	m_phase = phase;
	m_phase_duration = duration;
	m_phase_seconds = 0.0f;
	m_speed_sum = 0.0f;
	m_fps_sum = 0.0f;
	m_fps_valid = true;
	m_readbacks_sum = 0.0f;
	m_bottleneck_votes = {};
}

void SpeedRegulator::Interrupt()
{
	m_headroom_seconds = 0.0f;
	m_relax_slow_seconds = 0.0f;

	// A step which is being tried has to be measured from the beginning.
	if (m_phase == Phase::Settle || m_phase == Phase::Measure)
		EnterPhase(Phase::Settle, SETTLE_SECONDS);
	else
		EnterPhase(m_phase, m_phase_duration);
}

void SpeedRegulator::RejectTry()
{
	m_levers[m_active_lever].failures = MAX_FAILURES;
	EnterPhase(Phase::Wait, SETTLE_SECONDS);
}

SpeedRegulator::Result SpeedRegulator::Update(
	const Sample& sample, const State& current, u32 max_boost_level, bool hardware_renderer)
{
	for (LeverState& lever : m_levers)
		lever.cooldown = std::max(lever.cooldown - sample.seconds, 0.0f);

	// Being faster than full speed for a moment must not make up for slow parts.
	m_phase_seconds += sample.seconds;
	m_speed_sum += std::min(sample.speed, 100.0f) * sample.seconds;
	m_fps_sum += sample.internal_fps * sample.seconds;
	m_fps_valid &= (sample.internal_fps > 0.0f);
	m_readbacks_sum += sample.readbacks * sample.seconds;

	switch (m_phase)
	{
		case Phase::Wait:
		{
			if (m_phase_seconds >= m_phase_duration)
				EnterPhase(Phase::Watch);
			return {};
		}

		case Phase::Watch:
		{
			if (sample.speed >= FULL_SPEED)
			{
				EnterPhase(Phase::Watch);

				const bool headroom = (sample.ee_usage < RELAX_EE_USAGE && current.boost_level > 0 && !m_relax_blocked);
				m_headroom_seconds = headroom ? (m_headroom_seconds + sample.seconds) : 0.0f;
				if (m_headroom_seconds < RELAX_AFTER_SECONDS)
					return {};

				m_headroom_seconds = 0.0f;
				m_relax_slow_seconds = 0.0f;
				m_previous_state = current;
				m_tried_state = current;
				m_tried_state.boost_level--;
				EnterPhase(Phase::RelaxTest);
				return {Event::Relax, m_tried_state, sample.speed, sample.speed};
			}

			m_headroom_seconds = 0.0f;

			m_bottleneck_votes[static_cast<u32>(sample.bottleneck)]++;
			if (m_phase_seconds < SLOW_SECONDS)
				return {};

			return ChooseStep(current, max_boost_level, hardware_renderer);
		}

		case Phase::Settle:
		{
			if (m_phase_seconds >= m_phase_duration)
				EnterPhase(Phase::Measure);
			return {};
		}

		case Phase::RelaxTest:
		{
			if (current != m_tried_state)
			{
				EnterPhase(Phase::Wait, SETTLE_SECONDS);
				return {Event::Abandon, current};
			}

			if (m_phase_seconds <= SETTLE_SECONDS)
				return {};

			m_relax_slow_seconds = (sample.speed < FULL_SPEED) ? (m_relax_slow_seconds + sample.seconds) : 0.0f;
			if (m_relax_slow_seconds >= SLOW_SECONDS)
			{
				m_relax_blocked = true;
				EnterPhase(Phase::Wait, SETTLE_SECONDS);
				return {Event::RelaxRevert, m_previous_state, sample.speed, sample.speed};
			}

			if (m_phase_seconds < RELAX_TEST_SECONDS)
				return {};

			m_has_relaxed = true;
			EnterPhase(Phase::Watch);
			return {Event::RelaxKeep, m_tried_state, sample.speed, sample.speed};
		}

		case Phase::Measure:
		default:
		{
			// Someone else changed the settings, so the measurement is meaningless.
			if (current != m_tried_state)
			{
				EnterPhase(Phase::Wait, SETTLE_SECONDS);
				return {Event::Abandon, current};
			}

			if (m_phase_seconds < MEASURE_SECONDS)
				return {};

			const float average = m_speed_sum / m_phase_seconds;
			const bool faster = (average >= FULL_SPEED || average >= m_speed_before + MINIMUM_GAIN);
			const bool choppier = (m_fps_valid && m_fps_before > 0.0f &&
								   (m_fps_sum / m_phase_seconds) < m_fps_before * MINIMUM_SMOOTHNESS);
			if (faster && !choppier)
			{
				m_levers[m_active_lever] = {};
				EnterPhase(Phase::Watch);
				return {Event::Keep, m_tried_state, m_speed_before, average};
			}

			// It was too much of a good thing, so try less.
			if (choppier && m_active_lever == LEVER_BOOST && m_tried_state.boost_level > m_previous_state.boost_level + 1)
			{
				m_tried_state.boost_level--;
				EnterPhase(Phase::Settle, SETTLE_SECONDS);
				return {Event::Try, m_tried_state, m_speed_before, average};
			}

			LeverState& lever = m_levers[m_active_lever];
			lever.failures++;
			lever.cooldown = RETRY_SECONDS * static_cast<float>(lever.failures);
			EnterPhase(Phase::Wait, SETTLE_SECONDS);
			return {Event::Revert, m_previous_state, m_speed_before, average};
		}
	}
}

SpeedRegulator::Result SpeedRegulator::ChooseStep(const State& current, u32 max_boost_level, bool hardware_renderer)
{
	const float average = m_speed_sum / m_phase_seconds;
	const float average_fps = m_fps_valid ? (m_fps_sum / m_phase_seconds) : 0.0f;
	const float average_readbacks = m_readbacks_sum / m_phase_seconds;
	const auto votes = std::max_element(m_bottleneck_votes.begin(), m_bottleneck_votes.end());
	const Bottleneck bottleneck = static_cast<Bottleneck>(votes - m_bottleneck_votes.begin());
	EnterPhase(Phase::Watch);

	// A busy EE thread isn't waiting for anything.
	const bool waits_for_readbacks =
		(hardware_renderer && bottleneck != Bottleneck::EE && average_readbacks >= MINIMUM_READBACKS);
	const bool spin_possible = (waits_for_readbacks && current.readbacks < ReadbackMode::Spin);
	const bool skip_possible = (waits_for_readbacks && current.readbacks < ReadbackMode::Skip);
	const bool resolution_possible = (hardware_renderer && current.upscale > 1.0f && bottleneck == Bottleneck::GPU);
	const bool pin_possible = !current.pin_threads;

	// When the EE isn't the limit, this mostly helps by making the game draw fewer frames, which has to be noticed.
	const bool boost_possible =
		(current.boost_level < max_boost_level && (bottleneck == Bottleneck::EE || average_fps > 0.0f));
	const auto usable = [this](Lever lever) {
		return m_levers[lever].failures < MAX_FAILURES && m_levers[lever].cooldown <= 0.0f;
	};

	State next = current;
	if (spin_possible && usable(LEVER_SPIN_READBACKS))
	{
		// First, because it can't change the picture. It also makes sure that the slowdown isn't only a short dip.
		next.readbacks = ReadbackMode::Spin;
		m_active_lever = LEVER_SPIN_READBACKS;
	}
	else if (skip_possible && usable(LEVER_SKIP_READBACKS))
	{
		next.readbacks = ReadbackMode::Skip;
		m_active_lever = LEVER_SKIP_READBACKS;
	}
	else if (resolution_possible && usable(LEVER_RESOLUTION))
	{
		// The work grows with the area. At least one step, e.g. 2.5x -> 2x.
		const float estimate = std::floor(current.upscale * std::sqrt(average / 100.0f));
		next.upscale = std::max(std::min(estimate, std::ceil(current.upscale) - 1.0f), 1.0f);
		m_active_lever = LEVER_RESOLUTION;
	}
	else if (boost_possible && usable(LEVER_BOOST))
	{
		const u32 levels = (average < THREE_LEVELS_SPEED) ? 3 : ((average < TWO_LEVELS_SPEED) ? 2 : 1);
		next.boost_level = std::min(current.boost_level + levels, max_boost_level);
		m_active_lever = LEVER_BOOST;

		// The headroom was only temporary, don't go back and forth.
		m_relax_blocked |= m_has_relaxed;
	}
	else if (pin_possible && usable(LEVER_PIN_THREADS))
	{
		next.pin_threads = true;
		m_active_lever = LEVER_PIN_THREADS;
	}
	else
	{
		// Don't give up when a retry is still coming.
		const bool retry_later = (spin_possible && m_levers[LEVER_SPIN_READBACKS].failures < MAX_FAILURES) ||
		                         (skip_possible && m_levers[LEVER_SKIP_READBACKS].failures < MAX_FAILURES) ||
		                         (resolution_possible && m_levers[LEVER_RESOLUTION].failures < MAX_FAILURES) ||
		                         (boost_possible && m_levers[LEVER_BOOST].failures < MAX_FAILURES) ||
		                         (pin_possible && m_levers[LEVER_PIN_THREADS].failures < MAX_FAILURES);
		if (retry_later || m_exhausted)
			return {};

		m_exhausted = true;
		return {Event::Exhausted, current, average, average, bottleneck};
	}

	m_previous_state = current;
	m_tried_state = next;
	m_speed_before = average;
	m_fps_before = average_fps;
	EnterPhase(Phase::Settle, SETTLE_SECONDS);
	return {Event::Try, next, average, average, bottleneck};
}
