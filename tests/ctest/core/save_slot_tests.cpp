// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "pcsx2/Config.h"
#include "pcsx2/VMManager.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <unistd.h>

namespace
{
	constexpr const char* SERIAL = "TEST-00001";
	constexpr u32 CRC = 0x12345678;

	class SaveSlots : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			m_old_folder = EmuFolders::Savestates;
			m_folder = std::filesystem::temp_directory_path() / ("pcsx2_save_slots_" + std::to_string(::getpid()));
			std::filesystem::create_directory(m_folder);
			EmuFolders::Savestates = m_folder.string();
		}

		void TearDown() override
		{
			EmuFolders::Savestates = m_old_folder;
			std::filesystem::remove_all(m_folder);
		}

		static void Save(s32 slot, int minutes_ago)
		{
			const std::filesystem::path path(VMManager::GetSaveStateFileName(SERIAL, CRC, slot));
			std::ofstream(path) << slot;
			std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now() - std::chrono::minutes(minutes_ago));
		}

		static s32 Next() { return VMManager::GetNextAutoSaveStateSlot(SERIAL, CRC); }

		std::filesystem::path m_folder;
		std::string m_old_folder;
	};
} // namespace

TEST_F(SaveSlots, EmptyOnesAreUsedFirst)
{
	EXPECT_EQ(Next(), 101);
	Save(101, 5);
	Save(103, 500);
	EXPECT_EQ(Next(), 102);
	Save(102, 0);
	EXPECT_EQ(Next(), 104);
}

TEST_F(SaveSlots, OldestOneIsReplacedAgainAndAgain)
{
	int minutes_ago = 1000;
	for (s32 slot : {103, 101, 105, 102, 104})
		Save(slot, minutes_ago--);
	for (int round = 0; round < 3; round++)
	{
		for (s32 slot : {103, 101, 105, 102, 104})
		{
			EXPECT_EQ(Next(), slot);
			Save(slot, minutes_ago--);
		}
	}
}

TEST_F(SaveSlots, ManualOnesAreNeverReplaced)
{
	for (s32 slot = 1; slot <= VMManager::NUM_SAVE_STATE_SLOTS; slot++)
		Save(slot, 9999);
	for (int i = 0; i < 20; i++)
	{
		const s32 slot = Next();
		EXPECT_TRUE(VMManager::IsAutoSaveStateSlot(slot));
		Save(slot, 100 - i);
	}
	EXPECT_EQ(std::distance(std::filesystem::directory_iterator(m_folder), {}), 15);
}

TEST_F(SaveSlots, NewestOneOfAllKinds)
{
	EXPECT_FALSE(VMManager::GetNewestSaveStateSlot(SERIAL, CRC).has_value());
	Save(VMManager::RESUME_SAVE_STATE_SLOT, 50);
	EXPECT_EQ(VMManager::GetNewestSaveStateSlot(SERIAL, CRC), VMManager::RESUME_SAVE_STATE_SLOT);
	Save(104, 40);
	EXPECT_EQ(VMManager::GetNewestSaveStateSlot(SERIAL, CRC), 104);
	Save(7, 30);
	EXPECT_EQ(VMManager::GetNewestSaveStateSlot(SERIAL, CRC), 7);
	EXPECT_EQ(VMManager::GetNewestSaveStateSlot(SERIAL, CRC, true), 104);
	EXPECT_FALSE(VMManager::GetNewestSaveStateSlot("TEST-00002", CRC).has_value());
}
