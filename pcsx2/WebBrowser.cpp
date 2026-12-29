// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "WebBrowser.h"
#include "Config.h"
#include "CoverPictures.h"
#include "Host.h"

#include "common/FileSystem.h"
#include "common/Path.h"
#include "common/StringUtil.h"

#include "fmt/format.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <mutex>

#ifndef _WIN32
#include <unistd.h>
#endif

static std::mutex s_status_mutex;
static WebBrowser::Status s_status;
static std::atomic_bool s_in_front{false};

WebBrowser::Status WebBrowser::GetStatus()
{
	std::unique_lock lock(s_status_mutex);
	return s_status;
}

void WebBrowser::SetStatus(Status status)
{
	std::unique_lock lock(s_status_mutex);
	s_in_front.store(status.in_front, std::memory_order_release);
	s_status = std::move(status);
}

bool WebBrowser::IsInFront()
{
	return s_in_front.load(std::memory_order_acquire);
}

static std::string DescribeSize(s64 bytes)
{
	const double size = static_cast<double>(bytes);
	if (bytes >= 1000 * 1000 * 1000)
		return fmt::format("{:.1f} GB", size / 1e9);
	if (bytes >= 1000 * 1000)
		return fmt::format("{:.1f} MB", size / 1e6);
	return fmt::format("{:.0f} KB", size / 1e3);
}

std::string WebBrowser::DescribeDownloads(const Status& status)
{
	if (status.downloads == 0)
		return TRANSLATE_STR("WebBrowser", "Nothing is being downloaded.");

	// The end of long names is left out. Never in the middle of a letter.
	static constexpr size_t MAX_NAME = 32;
	std::string name = status.name;
	if (name.size() > MAX_NAME)
	{
		size_t length = MAX_NAME;
		while (length > 0 && (static_cast<u8>(name[length]) & 0xC0) == 0x80)
			length--;
		name = name.substr(0, length) + "...";
	}

	std::string text = (status.downloads > 1) ?
	                       fmt::format(fmt::runtime(TRANSLATE_SV("WebBrowser", "{} and {} more")), name, status.downloads - 1) :
	                       name;
	text += (status.total > 0) ? fmt::format(", {}%", std::min<s64>(status.received * 100 / status.total, 100)) :
	                             fmt::format(", {}", DescribeSize(status.received));
	if (!status.downloading)
		text += fmt::format(", {}", TRANSLATE_SV("WebBrowser", "paused"));
	else if (status.speed > 0)
		text += fmt::format(", {}/s", DescribeSize(status.speed));
	return text;
}

std::string WebBrowser::GetDownloadDirectory()
{
	return GetDownloadDirectory(Host::GetBaseStringSettingValue("Browser", "DownloadDirectory"));
}

std::string WebBrowser::GetDownloadDirectory(std::string setting)
{
	if (!setting.empty())
		return setting;

	// The first one is the folder for downloads, if there is one.
	for (std::string& folder : CoverPictures::GetFolders())
	{
		if (CanSaveIn(folder))
			return std::move(folder);
	}

#ifdef _WIN32
	const char* const home = std::getenv("USERPROFILE");
#else
	const char* const home = std::getenv("HOME");
#endif
	return (home && home[0]) ? std::string(home) : EmuFolders::DataRoot;
}

bool WebBrowser::CanSaveIn(const std::string& directory)
{
	if (directory.empty() || !FileSystem::DirectoryExists(directory.c_str()))
		return false;
#ifndef _WIN32
	return access(directory.c_str(), W_OK | X_OK) == 0;
#else
	return true;
#endif
}

void WebBrowser::SetDownloadDirectory(const std::string& directory)
{
	Host::SetBaseStringSettingValue("Browser", "DownloadDirectory", directory.c_str());
	Host::CommitBaseSettingChanges();
	Host::UpdateWebBrowserSettings();
}

bool WebBrowser::ArePausedWhilePlaying()
{
	return Host::GetBaseBoolSettingValue("Browser", "PauseWhilePlaying", false);
}
