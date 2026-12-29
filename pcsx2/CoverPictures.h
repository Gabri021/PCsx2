// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "common/Image.h"

#include <ctime>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/// Finds, reads and prepares pictures which become the cover of a game. Nothing here needs a window.
namespace CoverPictures
{
	/// A collection made by fans, sorted by the serials of the games. Another one can be entered in the cover downloader.
	static constexpr const char* DEFAULT_URL = "https://raw.githubusercontent.com/xlenore/ps2-covers/main/covers/default/${serial}.jpg";

	/// Bigger ones only need more memory, a cover is never shown bigger than the screen of a Steam Deck.
	static constexpr u32 MAX_COVER_SIZE = 1200;

	struct Picture
	{
		std::string path;
		std::time_t time;
	};

	/// Folders of the user for downloads and pictures, whatever they are called in their language.
	std::vector<std::string> GetFolders();
	/// The same for the content of a user-dirs.dirs file, only what's in it.
	std::vector<std::string> ParseUserFolders(std::string_view content, const std::string& home);

	/// Pictures directly in these folders, the newest ones first.
	std::vector<Picture> Find(const std::vector<std::string>& folders, size_t max_count);

	/// Extension of the format it really is, which isn't always the one in its name. Nothing when it's not a picture.
	const char* GetFormat(std::span<const u8> data);

	/// Shrinks it until no side is longer than that. Smaller ones stay the way they are.
	RGBA8Image Shrink(RGBA8Image image, u32 max_size);
	std::optional<RGBA8Image> Load(const char* path, u32 max_size);

	/// Makes it the cover of a game and removes the one it had. The picture itself isn't changed.
	bool SetForGame(const std::string& game_path, const char* picture_path);
	bool SetForGame(const std::string& game_path, std::span<const u8> data);
	bool RemoveFromGame(const std::string& game_path);

	enum class DownloadResult
	{
		Okay,
		NotFound,
		NoConnection,
		CannotSave,
	};
	/// Tries one after the other until there's a cover. Blocks until it's done.
	DownloadResult DownloadForGame(const std::string& game_path, const std::vector<std::string>& url_templates);
} // namespace CoverPictures
