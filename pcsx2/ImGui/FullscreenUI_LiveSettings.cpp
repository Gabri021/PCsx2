// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

// Settings which are changed on a small panel, while the page they are on is gone completely. What they change stays
// visible, and follows every step.

#include "Achievements.h"
#include "Config.h"
#include "GS/GS.h"
#include "GS/Renderers/Common/GSDevice.h"
#include "GS/Renderers/Common/GSTexture.h"
#include "GameDatabase.h"
#include "GameList.h"
#include "Host.h"
#include "INISettingsInterface.h"
#include "ImGui/FullscreenUI.h"
#include "ImGui/FullscreenUI_Internal.h"
#include "ImGui/ImGuiFullscreen.h"
#include "ImGui/ImGuiOverlays.h"
#include "ImGui/MenuSounds.h"
#include "VMManager.h"

#include "IconsFontAwesome.h"
#include "IconsPromptFont.h"
#include "imgui_internal.h"

#include <algorithm>

using namespace ImGuiFullscreen;

namespace FullscreenUI
{
	static std::string GetLiveSettingText(const LiveSetting& setting, int value);
	static int StepLiveSetting(const LiveSetting& setting, int value, int direction);
	/// Returns -1 or 1 for one step, and changes value itself for touch and mouse.
	static int DrawLiveSettingControl(const LiveSetting& setting, int* value);

	/// The settings of what is shown while playing, the way they are on the page right now.
	static Pcsx2Config::GSOptions GetOverlaySettings(SettingsInterface* bsi);

	static Pcsx2Config::GSOptions s_live_overlay;
	static LivePreview s_live_preview = LivePreview::None;
	static int s_live_value = 0;
	static std::optional<int> s_live_value_before; ///< Nothing when the game had no own value.
} // namespace FullscreenUI

FullscreenUI::LivePreview FullscreenUI::GetLivePreview()
{
	return s_live_preview;
}

std::string FullscreenUI::GetLiveSettingText(const LiveSetting& setting, int value)
{
	if (setting.options.empty())
		return fmt::format("{}%", value);

	const auto it = std::find_if(setting.options.begin(), setting.options.end(), [value](const LiveOption& o) { return o.value == value; });
	return (it != setting.options.end()) ? FSUI_STR(it->name) : FSUI_STR("Unknown");
}

int FullscreenUI::StepLiveSetting(const LiveSetting& setting, int value, int direction)
{
	if (!setting.options.empty())
	{
		const int count = static_cast<int>(setting.options.size());
		const auto it = std::find_if(setting.options.begin(), setting.options.end(), [value](const LiveOption& o) { return o.value == value; });
		const int index = (it != setting.options.end()) ? static_cast<int>(it - setting.options.begin()) : 0;
		return setting.options[(index + direction + count) % count].value;
	}

	// To the next full step, no matter where touch left it.
	const int steps = (direction > 0) ? (value / setting.step + 1) : ((value + setting.step - 1) / setting.step - 1);
	return std::clamp(steps * setting.step, setting.min, setting.max);
}

int FullscreenUI::DrawLiveSettingControl(const LiveSetting& setting, int* value)
{
	const float width = ImGui::GetContentRegionAvail().x, height = LayoutScale(44.0f);
	const ImVec2 min = ImGui::GetCursorScreenPos(), max(min.x + width, min.y + height);
	const bool clicked = ImGui::InvisibleButton("control", ImVec2(width, height));
	const bool held = ImGui::IsItemActive();
	const float mouse_x = ImGui::GetIO().MousePos.x;
	ImDrawList* const dl = ImGui::GetWindowDrawList();
	int direction = 0;

	const std::string text = GetLiveSettingText(setting, *value);
	ImGui::PushFont(g_large_font.first, g_large_font.second);
	if (!setting.options.empty())
	{
		dl->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_Text, 0.08f), LayoutScale(8.0f));
		const ImVec2 inner_min(min.x + LayoutScale(14.0f), min.y), inner_max(max.x - LayoutScale(14.0f), max.y);
		RenderTextClippedWithShadow(inner_min, inner_max, ICON_FA_CHEVRON_LEFT, nullptr, nullptr, ImVec2(0.0f, 0.5f));
		RenderTextClippedWithShadow(inner_min, inner_max, text.c_str(), nullptr, nullptr, ImVec2(0.5f, 0.5f));
		RenderTextClippedWithShadow(inner_min, inner_max, ICON_FA_CHEVRON_RIGHT, nullptr, nullptr, ImVec2(1.0f, 0.5f));
		if (clicked)
			direction = (mouse_x < (min.x + max.x) * 0.5f) ? -1 : 1;
	}
	else
	{
		const float left = min.x + LayoutScale(14.0f), right = max.x - LayoutScale(92.0f), middle = std::round((min.y + max.y) * 0.5f);
		const float range = static_cast<float>(setting.max - setting.min), half = LayoutScale(4.0f);
		if (held && ImGui::GetCurrentContext()->ActiveIdSource == ImGuiInputSource_Mouse)
			*value = setting.min + static_cast<int>(std::round(std::clamp((mouse_x - left) / (right - left), 0.0f, 1.0f) * range));

		const float at = left + (right - left) * static_cast<float>(*value - setting.min) / range;
		dl->AddRectFilled(ImVec2(left, middle - half), ImVec2(right, middle + half), ImGui::GetColorU32(ImGuiCol_Text, 0.22f), half);
		dl->AddRectFilled(ImVec2(left, middle - half), ImVec2(at, middle + half), ImGui::GetColorU32(ImVec4(0.45f, 0.65f, 0.95f, 1.0f)), half);
		dl->AddCircleFilled(ImVec2(at, middle), LayoutScale(11.0f), ImGui::GetColorU32(ImGuiCol_Text), 32);
		RenderTextClippedWithShadow(ImVec2(right, min.y), max, GetLiveSettingText(setting, *value).c_str(), nullptr, nullptr, ImVec2(1.0f, 0.5f));
	}
	ImGui::PopFont();

	const auto pressed = [](std::initializer_list<ImGuiKey> keys) {
		return std::any_of(keys.begin(), keys.end(), [](ImGuiKey key) { return ImGui::IsKeyPressed(key, true); });
	};
	if (pressed({ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft, ImGuiKey_LeftArrow}))
		direction = -1;
	else if (pressed({ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight, ImGuiKey_RightArrow}))
		direction = 1;
	return direction;
}

Pcsx2Config::GSOptions FullscreenUI::GetOverlaySettings(SettingsInterface* bsi)
{
	using Options = Pcsx2Config::GSOptions;
	const auto get = [bsi]<typename T>(const char* key, T* value, T default_value) {
		*value = static_cast<T>(GetEffectiveIntSetting(bsi, "EmuCore/GS", key, static_cast<int>(default_value)));
	};
	Options config = GSConfig;
	config.OsdShowBattery = GetEffectiveBoolSetting(bsi, "EmuCore/GS", "OsdShowBattery", true);
	get("OsdMessagesPos", &config.OsdMessagesPos, Options::DEFAULT_OSD_MESSAGE_POS);
	get("OsdPerformancePos", &config.OsdPerformancePos, Options::DEFAULT_OSD_PERFORMANCE_POS);
	get("OsdBatteryPos", &config.OsdBatteryPos, Options::DEFAULT_OSD_BATTERY_POS);
	get("OsdMessagesSize", &config.OsdMessagesSize, Options::DEFAULT_OSD_SIZE);
	get("OsdPerformanceSize", &config.OsdPerformanceSize, Options::DEFAULT_OSD_SIZE);
	get("OsdBatterySize", &config.OsdBatterySize, Options::DEFAULT_OSD_SIZE);
	get("OsdMessagesOpacity", &config.OsdMessagesOpacity, Options::DEFAULT_OSD_OPACITY);
	get("OsdPerformanceOpacity", &config.OsdPerformanceOpacity, Options::DEFAULT_OSD_OPACITY);
	get("OsdBatteryOpacity", &config.OsdBatteryOpacity, Options::DEFAULT_OSD_BATTERY_OPACITY);
	get("OsdMessagesColor", &config.OsdMessagesColor, OsdColor::White);
	get("OsdPerformanceColor", &config.OsdPerformanceColor, OsdColor::White);
	get("OsdBatteryColor", &config.OsdBatteryColor, OsdColor::White);
	get("OsdBatteryLook", &config.OsdBatteryLook, Options::DEFAULT_OSD_BATTERY_LOOK);
	return config;
}

void FullscreenUI::DrawLiveSetting(SettingsInterface* bsi, const char* title, const char* summary, const LiveSetting& setting, bool enabled)
{
	const bool game_settings = IsEditingGameSettings(bsi);
	const std::optional<int> own_value = bsi->GetOptionalIntValue(setting.section, setting.key, std::nullopt);
	const int value = GetEffectiveIntSetting(bsi, setting.section, setting.key, setting.default_value);
	const std::string value_text = (game_settings && !own_value.has_value()) ? FSUI_STR("Use Global Setting") : GetLiveSettingText(setting, value);

	if (MenuButtonWithValue(title, summary, value_text.c_str(), enabled))
	{
		s_live_value = setting.options.empty() ? std::clamp(value, setting.min, setting.max) : value;
		s_live_value_before = own_value;
		MenuSounds::Play(MenuSounds::Sound::Popup);
		ImGui::OpenPopup(title);
	}
	if (!ImGui::IsPopupOpen(title))
		return;

	// Not in the corners and not at the edges, that's where the things to look at are.
	const ImVec2 display = ImGui::GetIO().DisplaySize;
	const float height = (setting.preview == LivePreview::Library) ? 0.80f : 0.72f;
	ImGui::SetNextWindowSize(LayoutScale(560.0f, 0.0f));
	ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * height), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, LayoutScale(ImGuiFullscreen::LAYOUT_WINDOW_ROUNDING));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, LayoutScale(20.0f, 14.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(UIPopupBackgroundColor.x, UIPopupBackgroundColor.y, UIPopupBackgroundColor.z, 1.0f));
	ImGui::PushStyleColor(ImGuiCol_Text, UIBackgroundTextColor);
	ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
	bool close = false;
	if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings))
	{
		// Nothing of this can be seen while a game runs.
		if (setting.preview != LivePreview::Library || !VMManager::HasValidVM())
			s_live_preview = setting.preview;

		const auto set = [&](std::optional<int> new_value) {
			// A game without an own value follows when the one for all games is changed.
			const int for_all_games = Host::Internal::GetBaseSettingsLayer()->GetIntValue(setting.section, setting.key, setting.default_value);
			if (!new_value.has_value() || (game_settings && new_value == for_all_games))
				bsi->DeleteValue(setting.section, setting.key);
			else
				bsi->SetIntValue(setting.section, setting.key, new_value.value());
			SetSettingsChanged(bsi);
		};

		ImGui::PushFont(g_large_font.first, g_large_font.second);
		ImGui::TextUnformatted(title);
		ImGui::PopFont();

		int new_value = s_live_value;
		const int direction = DrawLiveSettingControl(setting, &new_value);
		if (direction != 0)
			new_value = StepLiveSetting(setting, new_value, direction);

		// The button which opened it is still pressed in the first frame.
		if (!ImGui::IsWindowAppearing())
		{
			if (new_value != s_live_value)
			{
				s_live_value = new_value;
				set(new_value);
				MenuSounds::PlayForNewPress(MenuSounds::Sound::Move);
			}

			const bool gamepad = IsGamepadInputSource();
			const bool swapped = ImGui::GetIO().ConfigNavSwapGamepadButtons;
			const auto glyphs = GetGamepadGlyphs();
			ImGui::SetCursorPosY(ImGui::GetCursorPosY() + LayoutScale(8.0f));
			const float button_width = (ImGui::GetContentRegionAvail().x - LayoutScale(10.0f)) * 0.5f;
			ImGui::PushFont(g_large_font.first, LayoutScale(17.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, LayoutScale(8.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
			ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetColorU32(ImGuiCol_Text, 0.08f));
			const std::string keep_text = fmt::format("{}  {}###keep", gamepad ? glyphs.confirm(swapped) : ICON_PF_ENTER, FSUI_VSTR("Keep It"));
			const std::string back_text = fmt::format("{}  {}###back", gamepad ? glyphs.cancel(swapped) : ICON_PF_ESC, FSUI_VSTR("As It Was"));
			bool keep = ImGui::Button(keep_text.c_str(), ImVec2(button_width, LayoutScale(38.0f)));
			ImGui::SameLine(0.0f, LayoutScale(10.0f));
			const bool back = ImGui::Button(back_text.c_str(), ImVec2(button_width, LayoutScale(38.0f))) || WantsToCloseMenu();
			ImGui::PopStyleColor();
			ImGui::PopStyleVar(2);
			ImGui::PopFont();

			const ImGuiContext& g = *ImGui::GetCurrentContext(); // for the names of the buttons
			keep |= ImGui::IsKeyPressed(ImGuiKey_NavGamepadActivate, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
			        ImGui::IsKeyPressed(ImGuiKey_Space, false);
			if (back)
				set(s_live_value_before);
			else if (keep)
				MenuSounds::Play(MenuSounds::Sound::Choose);
			close = (back || keep);
			if (close)
				ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
	ImGui::PopStyleColor(3);
	ImGui::PopStyleVar(3);
	if (s_live_preview == LivePreview::Overlay)
		s_live_overlay = GetOverlaySettings(bsi);

	// The panel doesn't take part in the navigation, so it doesn't come back to the setting on its own.
	if (close)
	{
		s_live_preview = LivePreview::None; // the games would react to the same button
		ImGui::SetFocusID(ImGui::GetID(title), ImGui::GetCurrentWindow());
		ForceKeyNavEnabled();
	}
}

void FullscreenUI::BeginLivePreview()
{
	s_live_preview = LivePreview::None;
}

void FullscreenUI::EndLivePreview()
{
	if (s_live_preview == LivePreview::None)
		return;

	// The page keeps running, so it's still at the same place afterwards. It only isn't shown.
	for (ImGuiWindow* window : ImGui::GetCurrentContext()->Windows)
	{
		if (window->Active && window->RootWindow == window && !(window->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip)))
			window->Hidden = true;
	}

	if (s_live_preview == LivePreview::Library && s_game_list_view == GameListView::Cases)
		DrawGameListWindow();
	else if (s_live_preview == LivePreview::Overlay)
		ImGuiManager::DrawOverlayPreview(s_live_overlay);

	// The panel shows what the buttons do, and the bottom of the screen has to be free.
	SetFullscreenFooterText(std::string_view());
}
