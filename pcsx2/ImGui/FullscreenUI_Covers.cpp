// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

// Covers without typing anything: found by the serial of the game, or chosen from the pictures of the user.

#include "Achievements.h"
#include "CoverPictures.h"
#include "GS/Renderers/Common/GSDevice.h"
#include "GS/Renderers/Common/GSTexture.h"
#include "GameDatabase.h"
#include "GameList.h"
#include "Host.h"
#include "INISettingsInterface.h"
#include "ImGui/FullscreenUI.h"
#include "ImGui/FullscreenUI_Internal.h"
#include "ImGui/ImGuiFullscreen.h"
#include "ImGui/ImGuiManager.h"
#include "ImGui/MenuSounds.h"
#include "MTGS.h"
#include "VMManager.h"

#include "common/Path.h"

#include "IconsFontAwesome.h"
#include "IconsPromptFont.h"
#include "imgui_internal.h"

#include <algorithm>
#include <atomic>
#include <future>
#include <thread>

using namespace ImGuiFullscreen;

namespace FullscreenUI
{
	static constexpr const char* COVER_PROGRESS = "find_covers";
	static constexpr size_t MAX_PICTURES = 200;
	static constexpr u32 PREVIEW_SIZE = 320;
	static constexpr int PICTURES_PER_ROW = 5;

	/// Runs one thing at a time on a thread of its own. Returns false when there's still another one.
	static bool StartCoverWork(std::function<void()> work);
	/// Shows the new cover and a message. Can be called from any thread.
	static void FinishCoverWork(std::string message, bool okay);

	static void FindCoverForGame(std::string game_path);
	static void ChooseCoverForGame(std::string game_path);
	static void ChooseCoverFromFolder();
	static void SetCoverForGame(std::string game_path, std::string picture_path);
	static std::string GetGameTitleForPath(const std::string& game_path);
	static void CloseCoverChooser();
	/// Returns nothing while it's loading, and an empty one if it's broken.
	static const std::shared_ptr<GSTexture>* GetPreview(const std::string& path);

	static std::thread s_cover_work;
	static std::atomic_bool s_cover_work_running{false};
	static std::atomic_bool s_cover_work_cancelled{false};

	static bool s_cover_chooser_open = false;
	static std::string s_cover_chooser_game;
	static std::vector<CoverPictures::Picture> s_cover_chooser_pictures;
	static int s_cover_chooser_selected = 0;
	static std::unordered_map<std::string, std::shared_ptr<GSTexture>> s_cover_previews;
	static std::vector<std::shared_ptr<GSTexture>> s_cover_old_previews;
	static std::future<std::pair<std::string, std::optional<RGBA8Image>>> s_cover_preview_loading;
} // namespace FullscreenUI

bool FullscreenUI::IsCoverChooserOpen()
{
	return s_cover_chooser_open;
}

std::vector<std::string> FullscreenUI::GetCoverURLs()
{
	const auto lock = Host::GetSettingsLock();
	std::vector<std::string> urls = Host::Internal::GetBaseSettingsLayer()->GetStringList("UI", "CoverURLs");
	if (urls.empty())
		urls.emplace_back(CoverPictures::DEFAULT_URL);
	return urls;
}

std::string FullscreenUI::GetGameTitleForPath(const std::string& game_path)
{
	const auto lock = GameList::GetLock();
	const GameList::Entry* const entry = GameList::GetEntryForPath(game_path.c_str());
	return entry ? entry->GetTitle(s_prefer_english_titles) : std::string();
}

bool FullscreenUI::StartCoverWork(std::function<void()> work)
{
	if (s_cover_work_running.load(std::memory_order_acquire))
	{
		ShowToast(std::string(), FSUI_STR("Still looking for the other covers."), 4.0f);
		return false;
	}

	if (s_cover_work.joinable())
		s_cover_work.join();
	s_cover_work_cancelled.store(false, std::memory_order_release);
	s_cover_work_running.store(true, std::memory_order_release);
	s_cover_work = std::thread([work = std::move(work)]() {
		work();
		s_cover_work_running.store(false, std::memory_order_release);
	});
	return true;
}

void FullscreenUI::StopCoverWork()
{
	s_cover_work_cancelled.store(true, std::memory_order_release);
	if (s_cover_work.joinable())
		s_cover_work.join();
	CloseCoverChooser();
}

void FullscreenUI::FinishCoverWork(std::string message, bool okay)
{
	const auto finish = [message = std::move(message), okay]() mutable {
		if (!IsInitialized())
			return;

		// A new cover can have the name of the old one.
		for (const auto& [game_path, cover_path] : s_cover_image_map)
		{
			if (!cover_path.empty())
				ImGuiFullscreen::InvalidateCachedTexture(cover_path);
		}
		s_cover_image_map.clear();
		ClearCoverPictures();

		MenuSounds::Play(okay ? MenuSounds::Sound::Saved : MenuSounds::Sound::NotPossible);
		ShowToast(std::string(), std::move(message), 5.0f);
	};
	// Only this thread may give work to the other one.
	Host::RunOnCPUThread([finish]() { MTGS::RunOnGSThread(finish); });
}

void FullscreenUI::OpenCoverDialog(std::string game_path)
{
	bool has_cover = false;
	{
		const auto lock = GameList::GetLock();
		const GameList::Entry* const entry = GameList::GetEntryForPath(game_path.c_str());
		has_cover = entry && !GameList::GetCoverImagePathForEntry(entry).empty();
	}

	ImGuiFullscreen::ChoiceDialogOptions options = {
		{FSUI_ICONSTR(ICON_FA_DOWNLOAD, "Find It For Me"), false},
		{FSUI_ICONSTR(ICON_FA_IMAGES, "Choose A Picture"), false},
	};
	if (has_cover)
		options.emplace_back(FSUI_ICONSTR(ICON_FA_TRASH, "Remove Cover"), false);
	options.emplace_back(FSUI_ICONSTR(ICON_FA_SQUARE_XMARK, "Close Menu"), false);

	OpenChoiceDialog(FSUI_ICONSTR(ICON_FA_IMAGE, "Cover"), false, std::move(options),
		[game_path = std::move(game_path), has_cover](s32 index, const std::string& title, bool checked) {
			if (index == 0)
			{
				FindCoverForGame(game_path);
			}
			else if (index == 1)
			{
				ChooseCoverForGame(game_path);
			}
			else if (index == 2 && has_cover)
			{
				OpenConfirmMessageDialog(FSUI_ICONSTR(ICON_FA_TRASH, "Remove Cover"), fmt::format(FSUI_FSTR("Do you want to remove the cover of {}?"), GetGameTitleForPath(game_path)), [game_path](bool result) {
						if (!result)
							return;
						StartCoverWork([game_path]() {
							const bool okay = CoverPictures::RemoveFromGame(game_path);
							FinishCoverWork(okay ? FSUI_STR("The cover was removed.") : FSUI_STR("The cover could not be removed."), okay);
						}); }, false);
			}
			CloseChoiceDialog();
		});
}

void FullscreenUI::FindCoverForGame(std::string game_path)
{
	if (!StartCoverWork([game_path, title = GetGameTitleForPath(game_path), urls = GetCoverURLs()]() {
			switch (CoverPictures::DownloadForGame(game_path, urls))
			{
				case CoverPictures::DownloadResult::Okay:
					FinishCoverWork(fmt::format(FSUI_FSTR("Found the cover of {}."), title), true);
					break;
				case CoverPictures::DownloadResult::NotFound:
					FinishCoverWork(fmt::format(FSUI_FSTR("There's no cover for {}. You can choose a picture instead."), title), false);
					break;
				case CoverPictures::DownloadResult::NoConnection:
					FinishCoverWork(FSUI_STR("Can't reach the covers. Are you online?"), false);
					break;
				default:
					FinishCoverWork(FSUI_STR("The cover could not be saved."), false);
					break;
			}
		}))
	{
		return;
	}
	ShowToast(std::string(), FSUI_STR("Looking for the cover..."), 3.0f);
}

void FullscreenUI::FindMissingCovers()
{
	std::vector<std::pair<std::string, std::string>> games;
	{
		const auto lock = GameList::GetLock();
		for (u32 i = 0; i < GameList::GetEntryCount(); i++)
		{
			const GameList::Entry* const entry = GameList::GetEntryByIndex(i);
			if (GameList::GetCoverImagePathForEntry(entry).empty())
				games.emplace_back(entry->path, entry->GetTitle(s_prefer_english_titles));
		}
	}
	if (games.empty())
	{
		ShowToast(std::string(), FSUI_STR("All your games already have a cover."), 4.0f);
		return;
	}

	StartCoverWork([games = std::move(games), urls = GetCoverURLs()]() {
		const s32 count = static_cast<s32>(games.size());
		s32 done = 0, found = 0;
		bool online = true;
		ImGuiFullscreen::OpenProgressDialog(COVER_PROGRESS, FSUI_STR("Looking for covers..."), 0, count, 0);
		for (const auto& [path, title] : games)
		{
			if (s_cover_work_cancelled.load(std::memory_order_acquire))
				break;
			ImGuiFullscreen::UpdateProgressDialog(COVER_PROGRESS, title, 0, count, done++);
			const CoverPictures::DownloadResult result = CoverPictures::DownloadForGame(path, urls);
			if (result == CoverPictures::DownloadResult::Okay)
				found++;
			online = (result != CoverPictures::DownloadResult::NoConnection);
			if (!online)
				break; // the others would only take long
		}
		ImGuiFullscreen::CloseProgressDialog(COVER_PROGRESS);
		if (online)
			FinishCoverWork(fmt::format(FSUI_FSTR("Found {} of {} missing covers."), found, count), found > 0);
		else
			FinishCoverWork(FSUI_STR("Can't reach the covers. Are you online?"), false);
	});
}

void FullscreenUI::OpenFindCoversDialog()
{
	ImGuiFullscreen::ChoiceDialogOptions options = {
		{FSUI_ICONSTR(ICON_FA_DOWNLOAD, "Find All Missing Covers"), false},
		{FSUI_ICONSTR(ICON_FA_WRENCH, "Use Another Website (Advanced)"), false},
		{FSUI_ICONSTR(ICON_FA_SQUARE_XMARK, "Close Menu"), false},
	};
	OpenChoiceDialog(FSUI_ICONSTR(ICON_FA_IMAGE, "Download Covers"), false, std::move(options), [](s32 index, const std::string& title, bool checked) {
		CloseChoiceDialog();
		if (index == 0)
			FindMissingCovers();
		else if (index == 1)
			OpenCoverDownloaderWindow();
	});
}

void FullscreenUI::SetCoverForGame(std::string game_path, std::string picture_path)
{
	StartCoverWork([title = GetGameTitleForPath(game_path), game_path, picture_path]() {
		const bool okay = CoverPictures::SetForGame(game_path, picture_path.c_str());
		FinishCoverWork(okay ? fmt::format(FSUI_FSTR("{} has a new cover."), title) : FSUI_STR("This picture can't be used."), okay);
	});
}

void FullscreenUI::ChooseCoverForGame(std::string game_path)
{
	s_cover_chooser_pictures = CoverPictures::Find(CoverPictures::GetFolders(), MAX_PICTURES);
	s_cover_chooser_game = std::move(game_path);
	s_cover_chooser_selected = 0;
	s_cover_chooser_open = true;
}

void FullscreenUI::ChooseCoverFromFolder()
{
	const std::vector<std::string> folders = CoverPictures::GetFolders();
	OpenFileSelector(FSUI_ICONSTR(ICON_FA_IMAGES, "Choose A Picture"), false, [game_path = s_cover_chooser_game](const std::string& path) {
			if (!path.empty())
				SetCoverForGame(game_path, path);
			CloseFileSelector(); }, {"*.jpg", "*.jpeg", "*.png", "*.webp"}, folders.empty() ? std::string() : folders.front());
}

void FullscreenUI::CloseCoverChooser()
{
	s_cover_chooser_open = false;
	s_cover_chooser_pictures = {};
	if (s_cover_preview_loading.valid())
		s_cover_preview_loading.get();
	for (auto& [path, texture] : s_cover_previews)
	{
		// It's still on the screen in this frame.
		if (texture)
			s_cover_old_previews.push_back(std::move(texture));
	}
	s_cover_previews.clear();
}

const std::shared_ptr<GSTexture>* FullscreenUI::GetPreview(const std::string& path)
{
	if (const auto it = s_cover_previews.find(path); it != s_cover_previews.end())
		return &it->second;

	if (s_cover_preview_loading.valid())
	{
		if (s_cover_preview_loading.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
			return nullptr;
		auto [loaded_path, image] = s_cover_preview_loading.get();
		s_cover_previews[loaded_path] = image.has_value() ? ImGuiFullscreen::UploadTexture(loaded_path.c_str(), image.value()) : nullptr;
		if (loaded_path == path)
			return &s_cover_previews[path];
	}

	s_cover_preview_loading = std::async(std::launch::async, [path]() { return std::make_pair(path, CoverPictures::Load(path.c_str(), PREVIEW_SIZE)); });
	return nullptr;
}

void FullscreenUI::DrawCoverChooser()
{
	s_cover_old_previews.clear();
	if (!s_cover_chooser_open)
		return;

	const std::string title = FSUI_ICONSTR(ICON_FA_IMAGES, "Choose A Picture");
	const ImVec2 display = ImGui::GetIO().DisplaySize;
	ImGui::OpenPopup(title.c_str());
	ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
	ImGui::SetNextWindowSize(ImVec2(display.x, display.y - LayoutScale(LAYOUT_FOOTER_HEIGHT)));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, LayoutScale(30.0f, 20.0f));
	ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(UIPopupBackgroundColor.x, UIPopupBackgroundColor.y, UIPopupBackgroundColor.z, 1.0f));
	ImGui::PushStyleColor(ImGuiCol_Text, UIBackgroundTextColor);

	bool close = false, other_folder = false;
	int chosen = -1;
	if (ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings))
	{
		const int count = static_cast<int>(s_cover_chooser_pictures.size());
		const bool input = !ImGui::IsWindowAppearing(); // the button which opened it is still pressed before
		const auto pressed = [&](ImGuiKey a, ImGuiKey b, bool repeat) { return input && (ImGui::IsKeyPressed(a, repeat) || ImGui::IsKeyPressed(b, repeat)); };

		ImGui::PushFont(g_large_font.first, g_large_font.second);
		ImGui::TextUnformatted(title.c_str());
		ImGui::PopFont();
		ImGui::PushFont(g_medium_font.first, g_medium_font.second);
		ImGui::TextUnformatted((count > 0) ? FSUI_CSTR("These are the newest pictures in your folders for downloads and pictures.") :
											 FSUI_CSTR("There are no pictures in your folders for downloads and pictures. Save one there first, or look in another folder."));
		ImGui::PopFont();
		ImGui::SetCursorPosY(ImGui::GetCursorPosY() + LayoutScale(12.0f));

		const int before = s_cover_chooser_selected;
		int& selected = s_cover_chooser_selected;
		if (pressed(ImGuiKey_GamepadDpadLeft, ImGuiKey_LeftArrow, true) || (input && ImGui::IsKeyPressed(ImGuiKey_GamepadLStickLeft, true)))
			selected--;
		if (pressed(ImGuiKey_GamepadDpadRight, ImGuiKey_RightArrow, true) || (input && ImGui::IsKeyPressed(ImGuiKey_GamepadLStickRight, true)))
			selected++;
		if ((pressed(ImGuiKey_GamepadDpadUp, ImGuiKey_UpArrow, true) || (input && ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp, true))) &&
			selected >= PICTURES_PER_ROW)
			selected -= PICTURES_PER_ROW;
		if (pressed(ImGuiKey_GamepadDpadDown, ImGuiKey_DownArrow, true) || (input && ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown, true)))
			selected += PICTURES_PER_ROW;
		selected = std::clamp(selected, 0, std::max(count - 1, 0));
		if (selected != before)
			MenuSounds::PlayForNewPress(MenuSounds::Sound::Move);

		if (ImGui::BeginChild("pictures", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoNav))
		{
			const float gap = LayoutScale(14.0f);
			const float width = std::floor((ImGui::GetContentRegionAvail().x - gap * static_cast<float>(PICTURES_PER_ROW + 1)) / static_cast<float>(PICTURES_PER_ROW));
			const float height = std::floor(width * 1.05f), row_height = height + gap;
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			ImDrawList* const dl = ImGui::GetWindowDrawList();
			if (selected != before)
			{
				const float top = static_cast<float>(selected / PICTURES_PER_ROW) * row_height;
				ImGui::SetScrollY(std::clamp(ImGui::GetScrollY(), top + row_height + gap - ImGui::GetWindowHeight(), top));
			}

			for (int i = 0; i < count; i++)
			{
				const ImVec2 min(origin.x + gap + static_cast<float>(i % PICTURES_PER_ROW) * (width + gap),
					origin.y + gap + static_cast<float>(i / PICTURES_PER_ROW) * row_height);
				const ImRect bb(min, ImVec2(min.x + width, min.y + height));
				if (!ImGui::IsRectVisible(bb.Min, bb.Max))
					continue;

				ImGui::SetCursorScreenPos(bb.Min);
				ImGui::PushID(i);
				if (ImGui::InvisibleButton("picture", bb.GetSize()) && input)
					chosen = i;
				ImGui::PopID();

				const std::string& path = s_cover_chooser_pictures[i].path;
				const float line = g_medium_font.second + LayoutScale(10.0f), inset = LayoutScale(8.0f);
				const ImRect picture_bb(bb.Min.x + inset, bb.Min.y + inset, bb.Max.x - inset, bb.Max.y - line);
				dl->AddRectFilled(bb.Min, bb.Max, ImGui::GetColorU32((i == selected) ? UIPrimaryLightColor : MulAlpha(UIBackgroundTextColor, 0.06f)), LayoutScale(8.0f));
				const std::shared_ptr<GSTexture>* const preview = GetPreview(path);
				if (preview && *preview)
				{
					const ImRect rect = CenterImage(picture_bb, ImVec2(static_cast<float>((*preview)->GetWidth()), static_cast<float>((*preview)->GetHeight())));
					dl->AddImage(reinterpret_cast<ImTextureID>((*preview)->GetNativeHandle()), rect.Min, rect.Max);
				}
				else
				{
					ImGui::PushFont(g_large_font.first, g_large_font.second);
					RenderTextClippedWithShadow(picture_bb.Min, picture_bb.Max, preview ? ICON_FA_TRIANGLE_EXCLAMATION : ICON_FA_HOURGLASS, nullptr, nullptr, ImVec2(0.5f, 0.5f));
					ImGui::PopFont();
				}
				ImGui::PushFont(g_medium_font.first, g_medium_font.second);
				const std::string_view name = TrimString(g_medium_font, Path::GetFileName(path), picture_bb.GetWidth() - LayoutScale(12.0f));
				const std::string shown = (name.size() < Path::GetFileName(path).size()) ? fmt::format("{}{}", name, g_ellipsis) : std::string(name);
				RenderTextClippedWithShadow(ImVec2(picture_bb.Min.x, picture_bb.Max.y), ImVec2(picture_bb.Max.x, bb.Max.y), shown.c_str(), nullptr, nullptr, ImVec2(0.5f, 0.5f));
				ImGui::PopFont();
			}
			ImGui::SetCursorScreenPos(origin);
			ImGui::Dummy(ImVec2(1.0f, static_cast<float>((count + PICTURES_PER_ROW - 1) / PICTURES_PER_ROW) * row_height + gap));
		}
		ImGui::EndChild();

		const ImGuiContext& g = *ImGui::GetCurrentContext(); // for the names of the buttons
		if (count > 0 && pressed(ImGuiKey_NavGamepadActivate, ImGuiKey_Enter, false))
			chosen = selected;
		other_folder = pressed(ImGuiKey_NavGamepadContextMenu, ImGuiKey_F1, false);
		close = input && WantsToCloseMenu();
		if (chosen >= 0 || other_folder || close)
			ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}
	ImGui::PopStyleColor(2);
	ImGui::PopStyleVar(3);

	const bool swapped = ImGui::GetIO().ConfigNavSwapGamepadButtons;
	const auto glyphs = GetGamepadGlyphs();
	const bool gamepad = IsGamepadInputSource();
	SetFullscreenFooterText(std::array{
		std::make_pair(gamepad ? glyphs.dpad : ICON_PF_ARROW_UP ICON_PF_ARROW_DOWN ICON_PF_ARROW_LEFT ICON_PF_ARROW_RIGHT, FSUI_VSTR("Change Selection")),
		std::make_pair(gamepad ? (ImGuiManager::IsGamepadNorthWestSwapped() ? glyphs.west : glyphs.north) : ICON_PF_F1, FSUI_VSTR("Another Folder")),
		std::make_pair(gamepad ? glyphs.confirm(swapped) : ICON_PF_ENTER, FSUI_VSTR("Use As Cover")),
		std::make_pair(gamepad ? glyphs.cancel(swapped) : ICON_PF_ESC, FSUI_VSTR("Back")),
	});

	if (chosen >= 0)
	{
		MenuSounds::Play(MenuSounds::Sound::Choose);
		SetCoverForGame(s_cover_chooser_game, s_cover_chooser_pictures[chosen].path);
	}
	else if (other_folder)
	{
		ChooseCoverFromFolder();
	}
	if (chosen >= 0 || other_folder || close)
		CloseCoverChooser();
}
