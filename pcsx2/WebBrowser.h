// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "common/Pcsx2Defs.h"

#include <string>

/// The browser itself is another program (pcsx2-browser), it only runs while it's open or downloads something.
/// This is what the rest of PCSX2 needs to know about it.
namespace WebBrowser
{
	struct Status
	{
		/// There's a window.
		bool open = false;
		/// The window covers PCSX2.
		bool in_front = false;
		/// How many files are being downloaded or wait.
		u32 downloads = 0;
		/// At least one of them isn't waiting.
		bool downloading = false;
		/// Of the first one
		std::string name;
		s64 received = 0;
		/// Not every website says how much it is, then it's 0.
		s64 total = 0;
		/// Bytes per second, of all together
		s64 speed = 0;
	};

	Status GetStatus();
	void SetStatus(Status status);

	/// Menus don't take any input then, and they aren't drawn as often.
	bool IsInFront();

	/// One line for the menu, for example "game.zip, 43%, 2.1 MB/s".
	std::string DescribeDownloads(const Status& status);

	/// Where downloads are saved, never empty.
	std::string GetDownloadDirectory();
	/// The same for code that holds the settings lock already, gets the value of Browser/DownloadDirectory.
	std::string GetDownloadDirectory(std::string setting);
	bool CanSaveIn(const std::string& directory);
	void SetDownloadDirectory(const std::string& directory);
	bool ArePausedWhilePlaying();
} // namespace WebBrowser

namespace Host
{
	/// False if it wasn't built or isn't installed.
	bool IsWebBrowserAvailable();
	void OpenWebBrowser(bool show_downloads);
	/// Has to be called after a setting of it was changed.
	void UpdateWebBrowserSettings();
} // namespace Host
