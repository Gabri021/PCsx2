// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "pcsx2/GameProfile.h"

#include "common/MemorySettingsInterface.h"

#include <gtest/gtest.h>

using GameProfile::Type;

TEST(GameProfile, SetsAllValues)
{
	MemorySettingsInterface game;
	EXPECT_EQ(GameProfile::Get(game), Type::Own);

	GameProfile::Set(game, Type::BestSpeed);
	EXPECT_EQ(GameProfile::Get(game), Type::BestSpeed);
	EXPECT_EQ(game.GetIntValue("EmuCore/GS", "HWDownloadMode", 0), 2);
}

TEST(GameProfile, BringsTheOwnSettingsBack)
{
	MemorySettingsInterface game;
	game.SetFloatValue("EmuCore/GS", "upscale_multiplier", 1.5f);
	game.SetIntValue("EmuCore/Speedhacks", "EECycleRate", -1);
	game.SetIntValue("SPU2/Output", "StandardVolume", 130);

	// The settings of the first profile must not be taken for the own ones.
	GameProfile::Set(game, Type::BestSpeed);
	GameProfile::Set(game, Type::BestPicture);
	EXPECT_EQ(game.GetFloatValue("EmuCore/GS", "upscale_multiplier", 0.0f), 3.0f);
	EXPECT_EQ(game.GetIntValue("EmuCore/Speedhacks", "EECycleRate", 5), 0);
	EXPECT_EQ(game.GetIntValue("SPU2/Output", "StandardVolume", 0), 130);

	GameProfile::Set(game, Type::Own);
	EXPECT_EQ(GameProfile::Get(game), Type::Own);
	EXPECT_EQ(game.GetFloatValue("EmuCore/GS", "upscale_multiplier", 0.0f), 1.5f);
	EXPECT_EQ(game.GetIntValue("EmuCore/Speedhacks", "EECycleRate", 5), -1);
	EXPECT_EQ(game.GetIntValue("SPU2/Output", "StandardVolume", 0), 130);
	EXPECT_FALSE(game.ContainsValue("EmuCore/GS", "HWDownloadMode"));
	EXPECT_FALSE(game.ContainsValue("EmuCore", "AutoSpeedBoost"));
}

TEST(GameProfile, LeavesNothingBehind)
{
	MemorySettingsInterface game;
	GameProfile::Set(game, Type::Balanced);
	GameProfile::Set(game, Type::Own);
	game.RemoveEmptySections();
	EXPECT_TRUE(game.IsEmpty());
}
