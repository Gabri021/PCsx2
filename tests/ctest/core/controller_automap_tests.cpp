// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "Host.h"
#include "Input/InputManager.h"
#include "SIO/Pad/Pad.h"
#include "VMManager.h"

#include "common/MemorySettingsInterface.h"

#include <SDL3/SDL.h>
#include <gtest/gtest.h>

#include <algorithm>

static const InputManager::GenericInputBindingMapping s_gamepad = {
	{GenericInputBinding::Cross, "SDL-0/FaceSouth"},
	{GenericInputBinding::LeftStickUp, "SDL-0/-LeftY"},
	{GenericInputBinding::L2, "SDL-0/+LeftTrigger"},
	{GenericInputBinding::LargeMotor, "SDL-0/LargeMotor"},
};

// Counted in StubHost.cpp.
extern u32 g_stub_set_fullscreen_calls;

using Binds = std::vector<std::string>;

TEST(ControllerAutoMap, ReplacesDefaultKeyboard)
{
	MemorySettingsInterface si;
	Pad::SetDefaultControllerConfig(si);
	ASSERT_EQ(si.GetStringValue("Pad1", "Cross"), "Keyboard/K");

	EXPECT_TRUE(Pad::AutoMapUnconfiguredController(si, 0, s_gamepad));
	EXPECT_EQ(si.GetStringList("Pad1", "Cross"), Binds{"SDL-0/FaceSouth"});
	EXPECT_EQ(si.GetStringList("Pad1", "LUp"), Binds{"SDL-0/-LeftY"});
	EXPECT_EQ(si.GetStringList("Pad1", "L2"), Binds{"SDL-0/+LeftTrigger"});
	EXPECT_EQ(si.GetStringList("Pad1", "LargeMotor"), Binds{"SDL-0/LargeMotor"});
}

TEST(ControllerAutoMap, MapsWhenNothingIsBound)
{
	MemorySettingsInterface si;
	Pad::SetDefaultControllerConfig(si);
	Pad::ClearPortBindings(si, 0);
	EXPECT_TRUE(Pad::AutoMapUnconfiguredController(si, 0, s_gamepad));
	EXPECT_EQ(si.GetStringValue("Pad1", "Cross"), "SDL-0/FaceSouth");
}

TEST(ControllerAutoMap, KeepsUserChanges)
{
	// A single rebound key is enough to count as configured.
	MemorySettingsInterface si;
	Pad::SetDefaultControllerConfig(si);
	si.SetStringValue("Pad1", "Cross", "Keyboard/Z");
	EXPECT_FALSE(Pad::AutoMapUnconfiguredController(si, 0, s_gamepad));
	EXPECT_EQ(si.GetStringValue("Pad1", "Cross"), "Keyboard/Z");
	EXPECT_EQ(si.GetStringValue("Pad1", "Circle"), "Keyboard/L");

	// So is an additional binding next to the default one.
	Pad::SetDefaultControllerConfig(si);
	si.SetStringList("Pad1", "Cross", {"Keyboard/K", "SDL-1/FaceSouth"});
	EXPECT_FALSE(Pad::AutoMapUnconfiguredController(si, 0, s_gamepad));
}

TEST(ControllerAutoMap, KeepsOtherControllerTypes)
{
	MemorySettingsInterface si;
	Pad::SetDefaultControllerConfig(si);
	si.SetStringValue("Pad1", "Type", "None");
	EXPECT_FALSE(Pad::AutoMapUnconfiguredController(si, 0, s_gamepad));
}

TEST(ControllerAutoMap, UnmappableDeviceKeepsKeyboard)
{
	MemorySettingsInterface si;
	Pad::SetDefaultControllerConfig(si);
	EXPECT_FALSE(Pad::AutoMapUnconfiguredController(si, 0, {}));
	EXPECT_EQ(si.GetStringValue("Pad1", "Cross"), "Keyboard/K");
}

TEST(ControllerAutoMap, PauseMenuChord)
{
	const InputManager::GenericInputBindingMapping pad = {
		{GenericInputBinding::Select, "SDL-0/Back"},
		{GenericInputBinding::Start, "SDL-0/Start"},
	};
	const Binds expected = {"Keyboard/Escape", "SDL-0/Back & SDL-0/Start"};

	// The memory interface doesn't preserve the order of lists.
	MemorySettingsInterface si;
	const auto sorted_hotkey = [&si]() {
		Binds binds = si.GetStringList("Hotkeys", "OpenPauseMenu");
		std::sort(binds.begin(), binds.end());
		return binds;
	};
	Pad::SetDefaultControllerConfig(si);
	Pad::SetDefaultHotkeyConfig(si);

	// Not mapped to the port.
	EXPECT_FALSE(Pad::AddPauseMenuChord(si, 0, pad));
	EXPECT_FALSE(Pad::AddPauseMenuChord(si, 0, {}));

	ASSERT_TRUE(Pad::MapController(si, 0, pad));
	EXPECT_TRUE(Pad::AddPauseMenuChord(si, 0, pad));
	EXPECT_EQ(sorted_hotkey(), expected);

	// Only added once, and never on top of a user's choice.
	EXPECT_FALSE(Pad::AddPauseMenuChord(si, 0, pad));
	EXPECT_EQ(sorted_hotkey(), expected);
	si.SetStringValue("Hotkeys", "OpenPauseMenu", "Keyboard/F12");
	EXPECT_FALSE(Pad::AddPauseMenuChord(si, 0, pad));
}

// Connects virtual gamepads and goes through the same path as real ones.
TEST(ControllerAutoMap, ConnectingGamepads)
{
	const auto attach = [](SDL_JoystickType type) {
		SDL_VirtualJoystickDesc desc;
		SDL_INIT_INTERFACE(&desc);
		desc.type = type;
		desc.naxes = (type == SDL_JOYSTICK_TYPE_GAMEPAD) ? SDL_GAMEPAD_AXIS_COUNT : 2;
		desc.nbuttons = (type == SDL_JOYSTICK_TYPE_GAMEPAD) ? SDL_GAMEPAD_BUTTON_COUNT : 4;
		desc.name = "Virtual Test Device";
		return SDL_AttachVirtualJoystick(&desc);
	};

	// The base layer can only be set once per process, so it has to outlive the test.
	static MemorySettingsInterface si;
	Pad::SetDefaultControllerConfig(si);
	Pad::SetDefaultHotkeyConfig(si);
	Host::Internal::SetBaseSettingsLayer(&si);
	Pad::LoadConfig(si);
	{
		auto lock = Host::GetSettingsLock();
		InputManager::ReloadSources(si, lock);
	}

	// Only meaningful when no real controllers are attached.
	InputManager::PollSources();
	if (InputManager::EnumerateDevices().size() > 2)
	{
		InputManager::CloseSources();
		GTEST_SKIP() << "Controllers are connected";
	}

	// A joystick without a gamepad mapping must leave the keyboard alone.
	const SDL_JoystickID joystick = attach(SDL_JOYSTICK_TYPE_THROTTLE);
	ASSERT_NE(joystick, 0u);
	InputManager::PollSources();
	EXPECT_EQ(si.GetStringValue("Pad1", "Cross"), "Keyboard/K");
	SDL_DetachVirtualJoystick(joystick);
	InputManager::PollSources();

	const SDL_JoystickID first = attach(SDL_JOYSTICK_TYPE_GAMEPAD);
	ASSERT_NE(first, 0u);
	InputManager::PollSources();
	const std::string cross = si.GetStringValue("Pad1", "Cross");
	EXPECT_TRUE(cross.starts_with("SDL-")) << cross;
	EXPECT_TRUE(cross.ends_with("/FaceSouth")) << cross;
	for (const char* bind : {"Up", "Down", "Left", "Right", "Triangle", "Circle", "Square", "Select", "Start", "L1",
			 "L2", "L3", "R1", "R2", "R3", "LUp", "LDown", "LLeft", "LRight", "RUp", "RDown", "RLeft", "RRight",
			 "LargeMotor", "SmallMotor"})
	{
		EXPECT_TRUE(si.GetStringValue("Pad1", bind).starts_with("SDL-")) << bind;
	}

	// A second one must not take over.
	const SDL_JoystickID second = attach(SDL_JOYSTICK_TYPE_GAMEPAD);
	ASSERT_NE(second, 0u);
	InputManager::PollSources();
	EXPECT_EQ(si.GetStringValue("Pad1", "Cross"), cross);

	// Press the real buttons. The pause menu needs a running VM, so put the same binding on a hotkey which doesn't.
	Binds hotkey = si.GetStringList("Hotkeys", "OpenPauseMenu");
	ASSERT_EQ(hotkey.size(), 2u);
	std::erase(hotkey, "Keyboard/Escape");
	ASSERT_EQ(hotkey.size(), 1u);
	si.SetStringValue("Hotkeys", "ToggleFullscreen", hotkey.front().c_str());
	VMManager::ReloadInputBindings(true);

	SDL_Joystick* js = SDL_OpenJoystick(first);
	const auto set_button = [js](int button, bool down) {
		SDL_SetJoystickVirtualButton(js, button, down);
		SDL_UpdateJoysticks();
		InputManager::PollSources();
	};
	const u32 before = g_stub_set_fullscreen_calls;
	set_button(SDL_GAMEPAD_BUTTON_START, true);
	set_button(SDL_GAMEPAD_BUTTON_START, false);
	set_button(SDL_GAMEPAD_BUTTON_BACK, true);
	set_button(SDL_GAMEPAD_BUTTON_BACK, false);
	EXPECT_EQ(g_stub_set_fullscreen_calls, before) << "A single button must not trigger it";
	set_button(SDL_GAMEPAD_BUTTON_BACK, true);
	set_button(SDL_GAMEPAD_BUTTON_START, true);
	set_button(SDL_GAMEPAD_BUTTON_START, false);
	set_button(SDL_GAMEPAD_BUTTON_BACK, false);
	EXPECT_EQ(g_stub_set_fullscreen_calls, before + 1);
	SDL_CloseJoystick(js);

	SDL_DetachVirtualJoystick(second);
	SDL_DetachVirtualJoystick(first);
	InputManager::PollSources();
	InputManager::CloseSources();
}
