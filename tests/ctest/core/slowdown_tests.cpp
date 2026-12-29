// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "PerformanceMetrics.h"
#include "VMManager.h"

#include "common/MemorySettingsInterface.h"

#include <gtest/gtest.h>

using namespace PerformanceMetrics;

TEST(Slowdown, IgnoresFullSpeedAndShortDips)
{
	SlowdownDetector detector;
	for (int i = 0; i < 100; i++)
		EXPECT_FALSE(detector.Update(99.0f, 0.5f));

	// Dips of 3 seconds which recover never add up to a report.
	for (int dip = 0; dip < 10; dip++)
	{
		for (int i = 0; i < 6; i++)
			EXPECT_FALSE(detector.Update(60.0f, 0.5f));
		EXPECT_FALSE(detector.Update(100.0f, 0.5f));
	}
}

TEST(Slowdown, ReportsSustainedSlowdown)
{
	SlowdownDetector detector;
	int reports = 0;
	float first = 0.0f;
	for (int i = 1; i <= 60; i++) // 30 seconds
	{
		if (detector.Update((i % 2) ? 70.0f : 80.0f, 0.5f) && reports++ == 0)
			first = static_cast<float>(i) * 0.5f;
	}
	EXPECT_FLOAT_EQ(first, 4.0f);
	EXPECT_EQ(reports, 3); // After 4, 14 and 24 seconds.
	EXPECT_NEAR(detector.GetAverageSpeed(), 75.0f, 0.01f);
}

TEST(Slowdown, Bottleneck)
{
	EXPECT_EQ(ClassifyBottleneck(98.0, 60.0, 40.0), Bottleneck::EE);
	EXPECT_EQ(ClassifyBottleneck(70.0, 97.0, 40.0), Bottleneck::VU);
	EXPECT_EQ(ClassifyBottleneck(70.0, 60.0, 95.0), Bottleneck::GS);
	EXPECT_EQ(ClassifyBottleneck(50.0, 30.0, 40.0), Bottleneck::GPU);
}

TEST(Slowdown, SpeedBoostSettings)
{
	static constexpr const char* section = "EmuCore/Speedhacks";
	MemorySettingsInterface base, game;
	game.SetBoolValue(section, "vuThread", false);

	VMManager::WriteSpeedBoostLevel(game, base, 1);
	EXPECT_EQ(game.GetIntValue(section, "EECycleRate", 99), -1);
	VMManager::WriteSpeedBoostLevel(game, base, 2);
	EXPECT_EQ(game.GetIntValue(section, "EECycleRate", 99), -2);

	// Turning it off restores the original state, and leaves other settings alone.
	VMManager::WriteSpeedBoostLevel(game, base, 0);
	EXPECT_FALSE(game.ContainsValue(section, "EECycleRate"));
	EXPECT_FALSE(game.GetBoolValue(section, "vuThread", true));

	// It must also be possible to turn it off when it's enabled for all games.
	base.SetIntValue(section, "EECycleRate", -1);
	VMManager::WriteSpeedBoostLevel(game, base, 0);
	EXPECT_EQ(game.GetIntValue(section, "EECycleRate", 99), 0);
}
