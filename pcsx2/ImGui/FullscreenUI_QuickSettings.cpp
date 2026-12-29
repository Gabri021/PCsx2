// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

// A small page in the pause menu for what gets changed most often. It only changes the running game, and the game
// stays visible next to it. The values are kept in the game's settings, so they're also found under Game Properties.

#include "Achievements.h"
#include "Config.h"
#include "GS/Renderers/Common/GSDevice.h"
#include "GS/Renderers/Common/GSTexture.h"
#include "GameDatabase.h"
#include "GameList.h"
#include "Host.h"
#include "INISettingsInterface.h"
#include "ImGui/FullscreenUI.h"
#include "ImGui/FullscreenUI_Internal.h"
#include "ImGui/ImGuiFullscreen.h"
#include "ImGui/MenuSounds.h"
#include "VMManager.h"

#include "common/FileSystem.h"

#include "IconsFontAwesome.h"
#include "imgui_internal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

using namespace ImGuiFullscreen;

namespace FullscreenUI
{
	namespace
	{
		struct QuickValues
		{
			int volume = 100;
			int brightness = NORMAL_BRIGHTNESS;
			int shape = static_cast<int>(AspectRatioType::RAuto4_3_3_2);
			int sharpness = 0;

			static constexpr int NORMAL_BRIGHTNESS = 50;
			static constexpr int MIN_BRIGHTNESS = 25;
			static constexpr int MAX_BRIGHTNESS = 75;
			static constexpr int MAX_VOLUME = 200;
		};

		enum QuickChange : u32
		{
			CHANGED_VOLUME = 1 << 0,
			CHANGED_BRIGHTNESS = 1 << 1,
			CHANGED_SHAPE = 1 << 2,
			CHANGED_SHARPNESS = 1 << 3,
			CHANGED_ALL = 0xF,
		};
	} // namespace

	static QuickValues ReadQuickValues(const SettingsInterface& si);
	static void WriteQuickValues(SettingsInterface& game_si, const SettingsInterface& base_si, const QuickValues& values, u32 changed);
	static int DrawQuickRow(const char* title, const char* value, float fraction);

	static QuickValues s_quick_values;
	static u32 s_quick_changed = 0;
	static std::atomic_bool s_quick_busy{false};

	static const char* GetGameProfileName(GameProfile::Type type);

	static GameProfile::Type s_quick_profile = GameProfile::Type::Own;
	static std::atomic_bool s_quick_profile_known{false};
	static bool s_quick_return_to_profile = false; ///< The question was opened from the page.
} // namespace FullscreenUI

FullscreenUI::QuickValues FullscreenUI::ReadQuickValues(const SettingsInterface& si)
{
	QuickValues values;
	values.volume = si.GetIntValue("SPU2/Output", "StandardVolume", values.volume);
	if (si.GetBoolValue("EmuCore/GS", "ShadeBoost", false))
		values.brightness = si.GetIntValue("EmuCore/GS", "ShadeBoost_Brightness", values.brightness);
	const std::string shape = si.GetStringValue("EmuCore/GS", "AspectRatio", "Auto 4:3/3:2");
	for (int i = 0; Pcsx2Config::GSOptions::AspectRatioNames[i]; i++)
	{
		if (shape == Pcsx2Config::GSOptions::AspectRatioNames[i])
			values.shape = i;
	}
	if (si.GetIntValue("EmuCore/GS", "CASMode", 0) != 0)
		values.sharpness = si.GetIntValue("EmuCore/GS", "CASSharpness", 50);
	return values;
}

void FullscreenUI::WriteQuickValues(SettingsInterface& game_si, const SettingsInterface& base_si, const QuickValues& values, u32 changed)
{
	// What's the same for all games isn't written, then the game follows when that is changed.
	const QuickValues base = ReadQuickValues(base_si);
	if (changed & CHANGED_VOLUME)
	{
		if (values.volume == base.volume)
			game_si.DeleteValue("SPU2/Output", "StandardVolume");
		else
			game_si.SetIntValue("SPU2/Output", "StandardVolume", values.volume);
	}

	if (changed & CHANGED_BRIGHTNESS)
	{
		// The other colors only work together with this one.
		const bool other_colors = game_si.ContainsValue("EmuCore/GS", "ShadeBoost_Contrast") ||
		                          game_si.ContainsValue("EmuCore/GS", "ShadeBoost_Saturation") ||
		                          game_si.ContainsValue("EmuCore/GS", "ShadeBoost_Gamma");
		if (values.brightness == base.brightness && !other_colors)
		{
			game_si.DeleteValue("EmuCore/GS", "ShadeBoost");
			game_si.DeleteValue("EmuCore/GS", "ShadeBoost_Brightness");
		}
		else
		{
			game_si.SetBoolValue("EmuCore/GS", "ShadeBoost", true);
			game_si.SetIntValue("EmuCore/GS", "ShadeBoost_Brightness", values.brightness);
		}
	}

	if (changed & CHANGED_SHAPE)
	{
		if (values.shape == base.shape)
			game_si.DeleteValue("EmuCore/GS", "AspectRatio");
		else
			game_si.SetStringValue("EmuCore/GS", "AspectRatio", Pcsx2Config::GSOptions::AspectRatioNames[values.shape]);
	}

	if (changed & CHANGED_SHARPNESS)
	{
		game_si.DeleteValue("EmuCore/GS", "CASSharpness");
		if (values.sharpness == base.sharpness)
		{
			game_si.DeleteValue("EmuCore/GS", "CASMode");
		}
		else
		{
			const GSCASMode mode = (values.sharpness > 0) ? GSCASMode::SharpenOnly : GSCASMode::Disabled;
			game_si.SetIntValue("EmuCore/GS", "CASMode", static_cast<int>(mode));
			if (values.sharpness > 0)
				game_si.SetIntValue("EmuCore/GS", "CASSharpness", values.sharpness);
		}
	}
}

void FullscreenUI::OpenQuickSettings()
{
	{
		const auto lock = Host::GetSettingsLock();
		s_quick_values = ReadQuickValues(*Host::GetSettingsInterface());
	}
	s_quick_changed = 0;
	s_quick_return_to_profile = false;
	s_quick_profile_known.store(false, std::memory_order_release);
	OpenPauseSubMenu(PauseSubMenu::Quick);
}

void FullscreenUI::UpdateQuickSettings()
{
	if (s_quick_changed == 0 || s_quick_busy.exchange(true, std::memory_order_acq_rel))
		return;

	Host::RunOnCPUThread([values = s_quick_values, changed = std::exchange(s_quick_changed, 0)]() {
		VMManager::ModifyGameSettings([&](SettingsInterface& game_si, const SettingsInterface& base_si) {
			WriteQuickValues(game_si, base_si, values, changed);
		});
		s_quick_busy.store(false, std::memory_order_release);
	});
}

/// Returns -1 or 1 when the value should become smaller or bigger, and 2 when it was only chosen.
int FullscreenUI::DrawQuickRow(const char* title, const char* value, float fraction)
{
	ImRect bb;
	bool visible, hovered;
	const bool pressed =
		MenuButtonFrame(title, true, LAYOUT_MENU_BUTTON_HEIGHT_NO_SUMMARY, &visible, &hovered, &bb.Min, &bb.Max);
	if (!visible)
		return 0;

	const float arrow_width = LayoutScale(26.0f);
	const ImRect value_bb(ImVec2(bb.Max.x - LayoutScale(210.0f), bb.Min.y), bb.Max);
	ImGui::PushFont(g_large_font.first, g_large_font.second);
	RenderTextClippedWithShadow(bb.Min, ImVec2(value_bb.Min.x, bb.Max.y), title, nullptr, nullptr, ImVec2(0.0f, 0.5f), &bb);
	RenderTextClippedWithShadow(value_bb.Min, value_bb.Max, value, nullptr, nullptr, ImVec2(0.5f, 0.5f), &value_bb);
	ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (hovered ? 1.0f : 0.35f));
	RenderTextClippedWithShadow(value_bb.Min, value_bb.Max, ICON_FA_CHEVRON_LEFT, nullptr, nullptr, ImVec2(0.0f, 0.5f), &value_bb);
	RenderTextClippedWithShadow(value_bb.Min, value_bb.Max, ICON_FA_CHEVRON_RIGHT, nullptr, nullptr, ImVec2(1.0f, 0.5f), &value_bb);
	ImGui::PopStyleVar();
	ImGui::PopFont();

	if (fraction >= 0.0f)
	{
		ImDrawList* dl = ImGui::GetWindowDrawList();
		const float thickness = LayoutScale(3.0f), y = bb.Max.y + LayoutScale(3.0f);
		const float left = value_bb.Min.x + arrow_width, right = value_bb.Max.x - arrow_width;
		dl->AddRectFilled(ImVec2(left, y), ImVec2(right, y + thickness), ImGui::GetColorU32(ImGuiCol_Text, 0.25f), thickness);
		dl->AddRectFilled(ImVec2(left, y), ImVec2(left + (right - left) * std::min(fraction, 1.0f), y + thickness),
			ImGui::GetColorU32(ImGuiCol_Text, 0.9f), thickness);
	}

	if (hovered)
	{
		const auto held = [](std::initializer_list<ImGuiKey> keys) {
			return std::any_of(keys.begin(), keys.end(), [](ImGuiKey key) { return ImGui::IsKeyPressed(key, true); });
		};
		if (held({ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft, ImGuiKey_LeftArrow}))
			return -1;
		if (held({ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight, ImGuiKey_RightArrow}))
			return 1;
	}

	if (!pressed)
		return 0;

	// Touch and mouse use the arrows.
	if (ImGui::GetCurrentContext()->ActiveIdSource == ImGuiInputSource_Mouse && ImGui::GetIO().MousePos.x >= value_bb.Min.x)
		return (ImGui::GetIO().MousePos.x < value_bb.GetCenter().x) ? -1 : 1;

	return 2;
}

void FullscreenUI::DrawQuickSettings(bool just_focused)
{
	if (just_focused)
	{
		ImGui::SetFocusID(ImGui::GetID(std::exchange(s_quick_return_to_profile, false) ?
										   FSUI_ICONSTR(ICON_FA_GAUGE_HIGH, "Speed Or Picture") :
										   FSUI_ICONSTR(ICON_FA_VOLUME_HIGH, "Volume")),
			ImGui::GetCurrentWindow());
	}

	QuickValues& values = s_quick_values;
	const auto change = [](int* value, int new_value, QuickChange what) {
		if (*value == new_value)
			return;
		*value = new_value;
		s_quick_changed |= what;
		MenuSounds::Play(MenuSounds::Sound::Move);
	};
	// Goes to the next full step, no matter where the value is now.
	const auto step = [](int value, int direction, int size, int min, int max) {
		if (direction == 0 || direction == 2)
			return value;
		const int steps = (direction > 0) ? (value / size + 1) : ((value + size - 1) / size - 1);
		return std::clamp(steps * size, std::min(min, value), std::max(max, value));
	};

	{
		const SmallString text = SmallString::from_format("{}%", values.volume);
		const int direction = DrawQuickRow(FSUI_ICONSTR(ICON_FA_VOLUME_HIGH, "Volume"), text.c_str(),
			static_cast<float>(values.volume) / static_cast<float>(QuickValues::MAX_VOLUME));
		change(&values.volume, step(values.volume, direction, 10, 0, QuickValues::MAX_VOLUME), CHANGED_VOLUME);
	}

	{
		const SmallString text = SmallString::from_format("{}%", values.brightness * 100 / QuickValues::NORMAL_BRIGHTNESS);
		const int direction = DrawQuickRow(FSUI_ICONSTR(ICON_FA_SUN, "Brightness"), text.c_str(),
			static_cast<float>(values.brightness - QuickValues::MIN_BRIGHTNESS) /
				static_cast<float>(QuickValues::MAX_BRIGHTNESS - QuickValues::MIN_BRIGHTNESS));
		change(&values.brightness, step(values.brightness, direction, 5, QuickValues::MIN_BRIGHTNESS, QuickValues::MAX_BRIGHTNESS),
			CHANGED_BRIGHTNESS);
	}

	{
		static constexpr std::array<const char*, static_cast<size_t>(AspectRatioType::MaxCount)> names = {
			FSUI_NSTR("Fill The Screen"),
			FSUI_NSTR("Automatic"),
			FSUI_NSTR("Standard (4:3)"),
			FSUI_NSTR("Wide (16:9)"),
			FSUI_NSTR("Narrow (10:7)"),
		};
		// From narrow to wide.
		static constexpr std::array<int, names.size()> order = {1, 2, 4, 3, 0};
		const int index = static_cast<int>(std::find(order.begin(), order.end(), values.shape) - order.begin());
		const int direction = DrawQuickRow(FSUI_ICONSTR(ICON_FA_EXPAND, "Picture Shape"), FSUI_CSTR(names[values.shape]), -1.0f);
		const int count = static_cast<int>(order.size());
		if (direction != 0)
			change(&values.shape, order[(index + (direction < 0 ? -1 : 1) + count) % count], CHANGED_SHAPE);
	}

	{
		static constexpr std::array names = {FSUI_NSTR("Off"), FSUI_NSTR("Light"), FSUI_NSTR("Medium"), FSUI_NSTR("Strong")};
		static constexpr std::array levels = {0, 25, 50, 100};
		const int count = static_cast<int>(levels.size());
		int index = count - 1;
		while (index > 0 && values.sharpness < levels[index])
			index--;
		if (index == 0 && values.sharpness > 0)
			index = 1;
		const int direction = DrawQuickRow(FSUI_ICONSTR(ICON_FA_WAND_MAGIC_SPARKLES, "Sharpness"), FSUI_CSTR(names[index]), -1.0f);
		if (direction != 0)
			change(&values.sharpness, levels[(index + (direction < 0 ? -1 : 1) + count) % count], CHANGED_SHARPNESS);
	}

	if (ActiveButton(FSUI_ICONSTR(ICON_FA_ARROW_ROTATE_LEFT, "Reset To Normal"), false))
	{
		const auto lock = Host::GetSettingsLock();
		values = ReadQuickValues(*Host::Internal::GetBaseSettingsLayer());
		s_quick_changed = CHANGED_ALL;
	}

	// Files are only read when something could have changed.
	if (!s_quick_profile_known.exchange(true, std::memory_order_acq_rel))
		s_quick_profile = VMManager::GetGameProfile(VMManager::GetSerialForGameSettings(), s_current_disc_crc);
	if (ActiveButtonWithRightText(FSUI_ICONSTR(ICON_FA_GAUGE_HIGH, "Speed Or Picture"), GetGameProfileName(s_quick_profile), false))
	{
		s_quick_return_to_profile = true;
		OpenGameProfileDialog(VMManager::GetSerialForGameSettings(), s_current_disc_crc, s_current_disc_path);
	}
}

const char* FullscreenUI::GetGameProfileName(GameProfile::Type type)
{
	switch (type)
	{
		case GameProfile::Type::BestSpeed:
			return FSUI_CSTR("Best Speed");
		case GameProfile::Type::Balanced:
			return FSUI_CSTR("Balanced");
		case GameProfile::Type::BestPicture:
			return FSUI_CSTR("Best Picture");
		default:
			return FSUI_CSTR("My Own Settings");
	}
}

void FullscreenUI::OpenGameProfileDialog(std::string serial, u32 crc, std::string path)
{
	static constexpr std::array types = {
		GameProfile::Type::Own, GameProfile::Type::BestSpeed, GameProfile::Type::Balanced, GameProfile::Type::BestPicture};
	const GameProfile::Type current = VMManager::GetGameProfile(serial, crc);
	ImGuiFullscreen::ChoiceDialogOptions options = {
		{FSUI_STR("My Own Settings"), current == types[0]},
		{FSUI_STR("Best Speed (Some Effects Can Be Missing)"), current == types[1]},
		{FSUI_STR("Balanced"), current == types[2]},
		{FSUI_STR("Best Picture (Can Be Slower)"), current == types[3]},
	};

	OpenChoiceDialog(FSUI_ICONSTR(ICON_FA_GAUGE_HIGH, "Speed Or Picture For This Game"), true, std::move(options),
		[serial = std::move(serial), path = std::move(path), crc](s32 index, const std::string& title, bool checked) {
			if (index >= 0)
			{
				Host::RunOnCPUThread([serial, path, crc, type = types[index]]() {
					if (VMManager::SetGameProfile(serial, crc, type))
					{
						GameList::SetCustomSettingsForPath(path, FileSystem::FileExists(VMManager::GetGameSettingsPath(serial, crc).c_str()));
						Host::AddIconOSDMessage("GameProfile", ICON_FA_GAUGE_HIGH,
							fmt::format(TRANSLATE_FS("FullscreenUI", "{} is on for this game."), GetGameProfileName(type)),
							Host::OSD_QUICK_DURATION);
					}
					else
					{
						Host::AddIconOSDMessage("GameProfile", ICON_FA_TRIANGLE_EXCLAMATION,
							TRANSLATE_STR("FullscreenUI", "This could not be changed for this game."), Host::OSD_WARNING_DURATION);
					}
					s_quick_profile_known.store(false, std::memory_order_release);
				});
			}
			CloseChoiceDialog();
		});
}
