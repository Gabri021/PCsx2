// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "CoverPictures.h"
#include "Config.h"
#include "GameList.h"
#include "Host.h"

#include "common/FileSystem.h"
#include "common/HTTPDownloader.h"
#include "common/Path.h"
#include "common/StringUtil.h"

#include "fmt/format.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>

std::vector<std::string> CoverPictures::ParseUserFolders(std::string_view content, const std::string& home)
{
	std::vector<std::string> folders;
	for (const std::string_view key : {std::string_view("XDG_DOWNLOAD_DIR="), std::string_view("XDG_PICTURES_DIR=")})
	{
		for (const std::string_view line : StringUtil::SplitString(content, '\n', true))
		{
			std::string_view value = StringUtil::StripWhitespace(line);
			if (!value.starts_with(key))
				continue;

			value.remove_prefix(key.size());
			if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
				value = value.substr(1, value.size() - 2);

			std::string folder(value);
			if (folder.starts_with("$HOME"))
				folder.replace(0, 5, home);
			while (folder.size() > 1 && folder.back() == '/')
				folder.pop_back();
			if (!folder.empty() && folder != home) // that's how a missing one is written
				folders.push_back(std::move(folder));
		}
	}
	return folders;
}

std::vector<std::string> CoverPictures::GetFolders()
{
#ifdef _WIN32
	const char* const home_var = std::getenv("USERPROFILE");
#else
	const char* const home_var = std::getenv("HOME");
#endif
	if (!home_var || !home_var[0])
		return {};

	const std::string home(home_var);
	std::vector<std::string> folders;
#ifdef __linux__
	const char* const config = std::getenv("XDG_CONFIG_HOME");
	const std::string file = Path::Combine((config && config[0]) ? std::string(config) : Path::Combine(home, ".config"), "user-dirs.dirs");
	if (const std::optional<std::string> content = FileSystem::ReadFileToString(file.c_str()))
		folders = ParseUserFolders(content.value(), home);
#endif
	for (const char* name : {"Downloads", "Pictures"})
	{
		std::string folder = Path::Combine(home, name);
		if (std::find(folders.begin(), folders.end(), folder) == folders.end())
			folders.push_back(std::move(folder));
	}
	std::erase_if(folders, [](const std::string& folder) { return !FileSystem::DirectoryExists(folder.c_str()); });
	return folders;
}

std::vector<CoverPictures::Picture> CoverPictures::Find(const std::vector<std::string>& folders, size_t max_count)
{
	static constexpr std::array<std::string_view, 4> extensions = {"jpg", "jpeg", "png", "webp"};
	std::vector<Picture> pictures;
	for (const std::string& folder : folders)
	{
		FileSystem::FindResultsArray files;
		FileSystem::FindFiles(folder.c_str(), "*", FILESYSTEM_FIND_FILES, &files);
		for (FILESYSTEM_FIND_DATA& file : files)
		{
			const std::string extension = StringUtil::toLower(Path::GetExtension(file.FileName));
			if (file.Size > 0 && std::find(extensions.begin(), extensions.end(), extension) != extensions.end())
				pictures.push_back({std::move(file.FileName), file.ModificationTime});
		}
	}
	std::sort(pictures.begin(), pictures.end(), [](const Picture& a, const Picture& b) { return (a.time != b.time) ? (a.time > b.time) : (a.path < b.path); });
	if (pictures.size() > max_count)
		pictures.resize(max_count);
	return pictures;
}

const char* CoverPictures::GetFormat(std::span<const u8> data)
{
	const auto has = [data](size_t offset, std::string_view bytes) {
		return data.size() >= offset + bytes.size() && std::memcmp(data.data() + offset, bytes.data(), bytes.size()) == 0;
	};
	if (has(0, "\xff\xd8\xff"))
		return "jpg";
	if (has(0, "\x89PNG\r\n\x1a\n"))
		return "png";
	if (has(0, "RIFF") && has(8, "WEBP"))
		return "webp";
	return nullptr;
}

RGBA8Image CoverPictures::Shrink(RGBA8Image image, u32 max_size)
{
	const u32 width = image.GetWidth(), height = image.GetHeight(), longest = std::max(width, height);
	if (longest <= max_size)
		return image;

	const u32 new_width = std::max<u32>(1, static_cast<u32>(static_cast<u64>(width) * max_size / longest));
	const u32 new_height = std::max<u32>(1, static_cast<u32>(static_cast<u64>(height) * max_size / longest));
	RGBA8Image result(new_width, new_height);
	for (u32 y = 0; y < new_height; y++)
	{
		const u32 y0 = static_cast<u32>(static_cast<u64>(y) * height / new_height);
		const u32 y1 = std::max(static_cast<u32>(static_cast<u64>(y + 1) * height / new_height), y0 + 1);
		for (u32 x = 0; x < new_width; x++)
		{
			const u32 x0 = static_cast<u32>(static_cast<u64>(x) * width / new_width);
			const u32 x1 = std::max(static_cast<u32>(static_cast<u64>(x + 1) * width / new_width), x0 + 1);
			std::array<u64, 4> sum = {};
			for (u32 sy = y0; sy < y1; sy++)
			{
				const u32* const row = image.GetRowPixels(sy);
				for (u32 sx = x0; sx < x1; sx++)
				{
					for (u32 channel = 0; channel < 4; channel++)
						sum[channel] += (row[sx] >> (channel * 8)) & 0xff;
				}
			}
			const u64 count = static_cast<u64>(y1 - y0) * (x1 - x0);
			u32 pixel = 0;
			for (u32 channel = 0; channel < 4; channel++)
				pixel |= static_cast<u32>((sum[channel] + count / 2) / count) << (channel * 8);
			result.SetPixel(x, y, pixel);
		}
	}
	return result;
}

static std::optional<RGBA8Image> LoadFromData(std::span<const u8> data, u32 max_size)
{
	const char* const format = CoverPictures::GetFormat(data);
	RGBA8Image image;
	if (!format || !image.LoadFromBuffer(fmt::format("picture.{}", format).c_str(), data.data(), data.size()) || !image.IsValid())
		return std::nullopt;
	return CoverPictures::Shrink(std::move(image), max_size);
}

std::optional<RGBA8Image> CoverPictures::Load(const char* path, u32 max_size)
{
	const std::optional<std::vector<u8>> data = FileSystem::ReadBinaryFile(path);
	return data.has_value() ? LoadFromData(data.value(), max_size) : std::nullopt;
}

/// Without a picture it only removes the cover.
static bool ReplaceCover(const std::string& game_path, std::span<const u8> data, const char* format)
{
	const auto lock = GameList::GetLock();
	const GameList::Entry* const entry = GameList::GetEntryForPath(game_path.c_str());
	if (!entry || !FileSystem::CreateDirectoryPath(EmuFolders::Covers.c_str(), false))
		return false;

	// The old one is only gone once the new one is there completely.
	const std::string temp_path = Path::Combine(EmuFolders::Covers, "new_cover.tmp");
	if (format && !FileSystem::WriteBinaryFile(temp_path.c_str(), data.data(), data.size()))
	{
		FileSystem::DeleteFilePath(temp_path.c_str());
		return false;
	}

	for (std::string old_path = GameList::GetCoverImagePathForEntry(entry); !old_path.empty(); old_path = GameList::GetCoverImagePathForEntry(entry))
	{
		if (!FileSystem::DeleteFilePath(old_path.c_str()))
		{
			if (format)
				FileSystem::DeleteFilePath(temp_path.c_str());
			return false;
		}
	}
	if (!format)
		return true;

	const std::string new_path = GameList::GetNewCoverImagePathForEntry(entry, fmt::format("cover.{}", format).c_str(), !entry->serial.empty());
	return !new_path.empty() && FileSystem::RenamePath(temp_path.c_str(), new_path.c_str());
}

bool CoverPictures::SetForGame(const std::string& game_path, std::span<const u8> data)
{
	const char* const format = GetFormat(data);
	RGBA8Image image;
	if (!format || !image.LoadFromBuffer(fmt::format("picture.{}", format).c_str(), data.data(), data.size()) || !image.IsValid())
		return false;

	if (std::max(image.GetWidth(), image.GetHeight()) <= MAX_COVER_SIZE)
		return ReplaceCover(game_path, data, format);

	image = Shrink(std::move(image), MAX_COVER_SIZE);
	const bool transparent =
		std::any_of(image.GetPixels(), image.GetPixels() + static_cast<size_t>(image.GetWidth()) * image.GetHeight(), [](u32 pixel) { return (pixel >> 24) != 0xff; });
	const char* const new_format = transparent ? "png" : "jpg";
	const std::optional<std::vector<u8>> new_data = image.SaveToBuffer(fmt::format("cover.{}", new_format).c_str(), 92);
	return new_data.has_value() && ReplaceCover(game_path, new_data.value(), new_format);
}

bool CoverPictures::SetForGame(const std::string& game_path, const char* picture_path)
{
	const std::optional<std::vector<u8>> data = FileSystem::ReadBinaryFile(picture_path);
	return data.has_value() && SetForGame(game_path, data.value());
}

bool CoverPictures::RemoveFromGame(const std::string& game_path)
{
	return ReplaceCover(game_path, {}, nullptr);
}

CoverPictures::DownloadResult CoverPictures::DownloadForGame(const std::string& game_path, const std::vector<std::string>& url_templates)
{
	std::vector<std::string> urls;
	{
		const auto lock = GameList::GetLock();
		const GameList::Entry* const entry = GameList::GetEntryForPath(game_path.c_str());
		if (!entry)
			return DownloadResult::NotFound;
		for (const std::string& url_template : url_templates)
			urls.push_back(GameList::GetCoverURLForEntry(entry, url_template));
	}

	const std::unique_ptr<HTTPDownloader> downloader(HTTPDownloader::Create(Host::GetHTTPUserAgent()));
	if (!downloader)
		return DownloadResult::NoConnection;
	downloader->SetTimeout(15.0f);

	DownloadResult result = DownloadResult::NoConnection;
	for (std::string& url : urls)
	{
		std::vector<u8> picture;
		downloader->CreateRequest(std::move(url), [&](s32 status_code, const std::string& content_type, HTTPDownloader::Request::Data data) {
			if (status_code == HTTPDownloader::HTTP_STATUS_OK && GetFormat(data))
				picture = std::move(data);
			else if (status_code > 0)
				result = DownloadResult::NotFound; // there was an answer
		});
		downloader->WaitForAllRequests();
		if (!picture.empty())
			return SetForGame(game_path, picture) ? DownloadResult::Okay : DownloadResult::CannotSave;
	}
	return result;
}
