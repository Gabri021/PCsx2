// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "pcsx2/CoverPictures.h"

#include "common/FileSystem.h"
#include "common/Path.h"

#include <gtest/gtest.h>

#include <cstring>
#include <filesystem>

static std::span<const u8> Bytes(std::string_view text)
{
	return {reinterpret_cast<const u8*>(text.data()), text.size()};
}

TEST(CoverPictures, KnowsTheRealFormat)
{
	EXPECT_STREQ(CoverPictures::GetFormat(Bytes("\xff\xd8\xff\xe0 and more")), "jpg");
	EXPECT_STREQ(CoverPictures::GetFormat(Bytes("\x89PNG\r\n\x1a\n and more")), "png");
	EXPECT_STREQ(CoverPictures::GetFormat(Bytes("RIFF1234WEBPVP8 ")), "webp");
	EXPECT_EQ(CoverPictures::GetFormat(Bytes("RIFF1234WAVE")), nullptr);
	EXPECT_EQ(CoverPictures::GetFormat(Bytes("<html>404</html>")), nullptr);
	EXPECT_EQ(CoverPictures::GetFormat(Bytes("RIFF")), nullptr);
	EXPECT_EQ(CoverPictures::GetFormat({}), nullptr);
}

TEST(CoverPictures, ReadsTheFoldersOfTheUser)
{
	const std::vector<std::string> folders = CoverPictures::ParseUserFolders(
		"# comment\nXDG_DESKTOP_DIR=\"$HOME/Schreibtisch\"\nXDG_PICTURES_DIR=\"$HOME/Bilder/\"\n  XDG_DOWNLOAD_DIR=\"/run/media/card\"\r\n", "/home/deck");
	ASSERT_EQ(folders.size(), 2u);
	EXPECT_EQ(folders[0], "/run/media/card");
	EXPECT_EQ(folders[1], "/home/deck/Bilder");

	// This is how a folder which doesn't exist is written.
	EXPECT_TRUE(CoverPictures::ParseUserFolders("XDG_PICTURES_DIR=\"$HOME/\"\nXDG_DOWNLOAD_DIR=\"\"\n", "/home/deck").empty());
	EXPECT_TRUE(CoverPictures::ParseUserFolders("", "/home/deck").empty());
}

TEST(CoverPictures, ShrinksOnlyBigOnes)
{
	RGBA8Image image(4, 2);
	for (u32 y = 0; y < 2; y++)
	{
		for (u32 x = 0; x < 4; x++)
			image.SetPixel(x, y, (x < 2) ? 0xff0000ffu : ((y == 0) ? 0xff00ff00u : 0x0000ff00u));
	}

	const RGBA8Image same = CoverPictures::Shrink(image, 4);
	EXPECT_EQ(same.GetWidth(), 4u);
	EXPECT_EQ(same.GetHeight(), 2u);

	const RGBA8Image small = CoverPictures::Shrink(image, 2);
	ASSERT_EQ(small.GetWidth(), 2u);
	ASSERT_EQ(small.GetHeight(), 1u);
	EXPECT_EQ(small.GetPixel(0, 0), 0xff0000ffu);
	EXPECT_EQ(small.GetPixel(1, 0), 0x8000ff00u);

	const RGBA8Image narrow = CoverPictures::Shrink(RGBA8Image(1000, 1), 10);
	EXPECT_EQ(narrow.GetWidth(), 10u);
	EXPECT_EQ(narrow.GetHeight(), 1u);
}

TEST(CoverPictures, FindsTheNewestFirst)
{
	const std::filesystem::path folder = std::filesystem::path(testing::TempDir()) / "pcsx2_cover_pictures_test";
	std::filesystem::create_directories(folder);
	const auto now = std::filesystem::file_time_type::clock::now();
	int age = 0;
	for (const char* name : {"new.JPG", "middle.webp", "notes.txt", "old.png"})
	{
		const std::string path = (folder / name).string();
		ASSERT_TRUE(FileSystem::WriteBinaryFile(path.c_str(), "x", 1));
		std::filesystem::last_write_time(folder / name, now - std::chrono::hours(age++));
	}

	std::vector<CoverPictures::Picture> pictures = CoverPictures::Find({folder.string(), (folder / "missing").string()}, 10);
	ASSERT_EQ(pictures.size(), 3u);
	EXPECT_EQ(Path::GetFileName(pictures[0].path), "new.JPG");
	EXPECT_EQ(Path::GetFileName(pictures[1].path), "middle.webp");
	EXPECT_EQ(Path::GetFileName(pictures[2].path), "old.png");
	EXPECT_EQ(CoverPictures::Find({folder.string()}, 1).size(), 1u);

	std::filesystem::remove_all(folder);
}
