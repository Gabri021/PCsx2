// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "ImGui/Battery.h"

#include "common/FileSystem.h"
#include "common/Path.h"
#include "common/SmallString.h"
#include "common/StringUtil.h"
#include "common/Timer.h"

#include "ImGui/ImGuiFullscreen.h"

#include "IconsFontAwesome.h"
#include "imgui_internal.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <future>
#include <optional>
#include <string>

namespace
{
	struct BatteryState
	{
		u32 percent;
		bool plugged_in;
	};
} // namespace

static constexpr double UPDATE_SECONDS = 30.0;

static std::optional<BatteryState> s_state;
static std::future<std::optional<BatteryState>> s_reading;
static Common::Timer s_last_read;
static bool s_read_once = false;

static std::optional<BatteryState> ReadState()
{
#ifdef __linux__
	FileSystem::FindResultsArray devices;
	FileSystem::FindFiles("/sys/class/power_supply", "*", FILESYSTEM_FIND_FOLDERS | FILESYSTEM_FIND_HIDDEN_FILES, &devices);
	for (const FILESYSTEM_FIND_DATA& device : devices)
	{
		const auto read = [&device](const char* name) {
			// These files say that they have 4096 bytes, so FileSystem::ReadFileToString() fails with them.
			const auto fp = FileSystem::OpenManagedCFile(Path::Combine(device.FileName, name).c_str(), "rb");
			std::array<char, 64> text;
			const size_t length = fp ? std::fread(text.data(), 1, text.size(), fp.get()) : 0;
			return std::string(StringUtil::StripWhitespace(std::string_view(text.data(), length)));
		};

		// Controllers have a battery as well, they say that it only belongs to a device.
		if (read("type") != "Battery" || read("scope") == "Device")
			continue;
		const std::optional<u32> percent = StringUtil::FromChars<u32>(read("capacity"));
		if (!percent.has_value())
			continue;

		const std::string status = read("status");
		return BatteryState{std::min(percent.value(), 100u), status == "Charging" || status == "Full" || status == "Not charging"};
	}
#endif
	return std::nullopt;
}

/// Asking the battery can take a moment, so it's never done while a frame waits for it.
static void Update()
{
	if (s_reading.valid())
	{
		if (s_reading.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
			return;
		s_state = s_reading.get();
	}
	if (s_read_once && s_last_read.GetTimeSeconds() < UPDATE_SECONDS)
		return;

	s_read_once = true;
	s_last_read.Reset();
	s_reading = std::async(std::launch::async, ReadState);
}

namespace
{
	/// Everything is laid out on a sheet which is 24 high, and as wide as it needs to be.
	constexpr float SHEET_HEIGHT = 24.0f;
	constexpr float BOLT_SIZE = 0.8f; ///< of the number
	constexpr float BOLT_GAP = 2.5f;

	struct Measures
	{
		float number_size;
		float number; ///< width of the number
		float bolt; ///< width of the bolt, nothing when there's none next to the number
		float width;
	};
} // namespace

static bool IsNumberInside(OsdBatteryLook look)
{
	return look == OsdBatteryLook::Filled || look == OsdBatteryLook::LightFromBelow || look == OsdBatteryLook::Waves;
}

static float GetTextWidth(ImFont* font, float unit, float size, const char* text)
{
	return font->CalcTextSizeA(std::round(size * unit), FLT_MAX, 0.0f, text).x / unit;
}

/// What's there to see of the bolt, without the room around it.
static ImRect GetBoltRect(ImFont* font, float pixels)
{
	unsigned int letter;
	ImTextCharFromUtf8(&letter, ICON_FA_BOLT, nullptr);
	ImFontBaked* const baked = font->GetFontBaked(pixels);
	const ImFontGlyph* const glyph = baked->FindGlyph(static_cast<ImWchar>(letter));
	const float scale = pixels / baked->Size;
	return ImRect(glyph->X0 * scale, glyph->Y0 * scale, glyph->X1 * scale, glyph->Y1 * scale);
}

static Measures Measure(ImFont* font, OsdBatteryLook look, float unit, const char* number)
{
	const bool inside = IsNumberInside(look);
	Measures m = {};
	m.number_size = (inside || look == OsdBatteryLook::Outline) ? 17.0f : 18.0f;
	const auto measure = [&]() {
		m.number = GetTextWidth(font, unit, m.number_size, number);
		m.bolt = (s_state->plugged_in && look != OsdBatteryLook::Ring) ? (GetBoltRect(font, std::round(m.number_size * BOLT_SIZE * unit)).GetWidth() / unit) : 0.0f;
		return m.number + ((m.bolt > 0.0f) ? (m.bolt + BOLT_GAP) : 0.0f);
	};
	float next_to_number = measure();
	const float room = inside ? 36.0f : 44.0f;
	if ((inside || look == OsdBatteryLook::OneLine) && next_to_number > room)
	{
		m.number_size *= room / next_to_number;
		next_to_number = measure();
	}
	switch (look)
	{
		case OsdBatteryLook::Outline:
			m.width = 46.0f + ((m.bolt > 0.0f) ? (m.bolt + 5.0f) : 0.0f);
			break;
		case OsdBatteryLook::Ring:
			m.width = 30.0f + m.number;
			break;
		case OsdBatteryLook::Bars:
			m.width = 45.0f + next_to_number;
			break;
		case OsdBatteryLook::OneLine:
			m.width = 44.0f;
			break;
		case OsdBatteryLook::Towers:
			m.width = 39.0f + next_to_number;
			break;
		case OsdBatteryLook::Orb:
			m.width = 30.0f + next_to_number;
			break;
		default:
			m.width = 46.0f;
			break;
	}
	return m;
}

float Battery::Draw(
	ImDrawList* dl, ImFont* font, OsdBatteryLook look, float right, float middle, float height, ImU32 color, float shadow_offset, ImU32 chosen_color)
{
	Update();
	if (!s_state.has_value())
		return 0.0f;

	static constexpr u32 LOW = 20;
	static constexpr ImU32 LOW_COLOR = IM_COL32(255, 143, 107, 0), PLUGGED_IN_COLOR = IM_COL32(143, 240, 187, 0), WHITE = IM_COL32(255, 255, 255, 0);

	const float unit = height / SHEET_HEIGHT;
	const TinyString number = TinyString::from_format("{}", s_state->percent);
	const Measures m = Measure(font, look, unit, number.c_str());
	const float width = std::ceil(m.width * unit), full = static_cast<float>(s_state->percent) / 100.0f;
	const float alpha = static_cast<float>(color >> IM_COL32_A_SHIFT) / 255.0f, time = static_cast<float>(ImGui::GetTime());
	const bool inside = IsNumberInside(look);

	const ImU32 main_color = chosen_color              ? chosen_color :
	                         s_state->plugged_in       ? PLUGGED_IN_COLOR :
	                         (s_state->percent <= LOW) ? LOW_COLOR :
	                                                     color;
	const ImU32 number_color = (chosen_color && !inside) ? chosen_color : color;

	ImVec2 origin;
	bool shadow = false;
	const auto at = [&](float x, float y) { return ImVec2(origin.x + x * unit, origin.y + y * unit); };
	const auto ink = [&](ImU32 col, float strength) {
		return ((shadow ? 0u : col) & ~IM_COL32_A_MASK) | (static_cast<ImU32>(strength * alpha * (shadow ? 100.0f : 255.0f)) << IM_COL32_A_SHIFT);
	};
	const auto line = [&](float w) { return std::max(1.0f, w * unit); };

	// By what's there to see of the letters. Their lines have more room above than below.
	const auto text = [&](float size, float x, float y, ImU32 col, const char* str) {
		const float pixels = std::round(size * unit);
		ImFontBaked* const baked = font->GetFontBaked(pixels);
		const ImFontGlyph* const glyph = baked->FindGlyph(static_cast<ImWchar>(str[0]));
		const float center = (glyph->Y0 + glyph->Y1) * 0.5f * pixels / baked->Size;
		const ImVec2 pos = at(x, y);
		dl->AddText(font, pixels, ImVec2(std::round(pos.x), std::round(pos.y - center)), col, str);
	};
	const auto bolt = [&](float size, float x, float y) {
		const float pixels = std::round(size * unit);
		const ImRect rect = GetBoltRect(font, pixels);
		const ImVec2 pos = at(x, y);
		dl->AddText(font, pixels, ImVec2(std::round(pos.x - rect.Min.x), std::round(pos.y - rect.GetCenter().y)), ink(inside ? color : main_color, 1.0f), ICON_FA_BOLT);
	};
	const auto number_and_bolt = [&](float x, float y) {
		text(m.number_size, x, y, ink(number_color, 1.0f), number.c_str());
		if (m.bolt > 0.0f)
			bolt(m.number_size * BOLT_SIZE, x + m.number + BOLT_GAP, y);
	};
	const auto centered = [&](float center) { return center - (m.number + ((m.bolt > 0.0f) ? (m.bolt + BOLT_GAP) : 0.0f)) * 0.5f; };

	/// From one height to another, which are given for each place from left to right.
	const auto fill = [&](float x0, float x1, const auto& top, const auto& bottom, ImU32 top_color, ImU32 bottom_color) {
		static constexpr u32 COLUMNS = 24;
		dl->PrimReserve(COLUMNS * 12, (COLUMNS + 1) * 3);
		const u32 base = dl->_VtxCurrentIdx;
		const ImVec2 uv = dl->_Data->TexUvWhitePixel;
		for (u32 i = 0; i <= COLUMNS; i++)
		{
			const float x = x0 + (x1 - x0) * static_cast<float>(i) / static_cast<float>(COLUMNS), y1 = bottom(x), y0 = std::min(top(x), y1);
			const ImVec2 upper = at(x, y0);
			dl->PrimWriteVtx(ImVec2(upper.x, upper.y - 0.5f), uv, top_color & ~IM_COL32_A_MASK);
			dl->PrimWriteVtx(ImVec2(upper.x, upper.y + 0.5f), uv, top_color);
			dl->PrimWriteVtx(at(x, y1), uv, bottom_color);
		}
		for (u32 i = 0; i < COLUMNS; i++)
		{
			for (u32 row = 0; row < 2; row++)
			{
				const u32 a = base + i * 3 + row, b = a + 3;
				for (const u32 index : {a, b, a + 1, a + 1, b, b + 1})
					dl->PrimWriteIdx(static_cast<ImDrawIdx>(index));
			}
		}
	};
	const auto round_edge = [](float x, float x0, float x1, float radius) {
		const float corner = std::max(radius - std::min(x - x0, x1 - x), 0.0f);
		return radius - std::sqrt(std::max(radius * radius - corner * corner, 0.0f));
	};
	const auto shell = [&](float strength) {
		if (shadow)
			dl->AddRectFilled(at(0.0f, 0.0f), at(43.0f, 24.0f), ink(0, 0.8f), 7.0f * unit);
		dl->AddRect(at(0.7f, 0.7f), at(42.3f, 23.3f), ink(main_color, strength), 7.0f * unit, line(1.4f));
		dl->AddRectFilled(at(43.3f, 7.5f), at(45.9f, 16.5f), ink(main_color, strength), 1.3f * unit);
	};

	const auto draw = [&]() {
		switch (look)
		{
			case OsdBatteryLook::Filled:
			{
				static constexpr float X0 = 3.0f, X1 = 40.0f, Y0 = 3.0f, Y1 = 21.0f, RADIUS = 4.8f;
				shell(0.75f);
				const ImU32 col = ink(main_color, 0.42f);
				fill(
					X0, X0 + (X1 - X0) * full, [&](float x) { return Y0 + round_edge(x, X0, X1, RADIUS); },
					[&](float x) { return Y1 - round_edge(x, X0, X1, RADIUS); }, col, col);
				number_and_bolt(centered(21.5f), 12.0f);
			}
			break;

			case OsdBatteryLook::Waves:
			{
				static constexpr float X0 = 1.4f, X1 = 41.6f, RADIUS = 6.2f;
				const float level = 22.0f - 20.0f * full;
				for (int layer = 0; layer < 2; layer++)
				{
					const float phase = (layer == 0) ? (time * 0.9f) : (2.1f - time * 0.65f), swing = (layer == 0) ? 1.7f : 1.4f;
					const ImU32 col = ink(main_color, (layer == 0) ? 0.30f : 0.34f);
					fill(
						X0, X1, [&](float x) { return std::max(level + swing * std::sin(x / 6.2f + phase), 1.4f + round_edge(x, X0, X1, RADIUS)); },
						[&](float x) { return 22.6f - round_edge(x, X0, X1, RADIUS); }, col, col);
				}
				shell(0.7f);
				number_and_bolt(centered(21.5f), 12.0f);
			}
			break;

			case OsdBatteryLook::Ring:
			{
				static constexpr float TOP = -IM_PI * 0.5f, RADIUS = 10.6f;
				const ImVec2 center = at(12.0f, 12.0f);
				dl->AddCircle(center, RADIUS * unit, ink(WHITE, 0.16f), 40, line(2.6f));
				if (full >= 1.0f)
				{
					dl->AddCircle(center, RADIUS * unit, ink(main_color, 1.0f), 40, line(2.6f));
				}
				else if (full > 0.0f)
				{
					dl->PathArcTo(center, RADIUS * unit, TOP, TOP + IM_PI * 2.0f * full, 40);
					dl->PathStroke(ink(main_color, 1.0f), line(2.6f));
				}
				if (s_state->plugged_in)
				{
					bolt(13.0f, 12.0f - GetBoltRect(font, std::round(13.0f * unit)).GetWidth() / unit * 0.5f, 12.0f);
				}
				else
				{
					dl->AddRectFilled(at(8.6f, 8.0f), at(15.4f, 17.4f), ink(main_color, 1.0f), 1.6f * unit);
					dl->AddRectFilled(at(10.4f, 6.2f), at(13.6f, 8.0f), ink(main_color, 1.0f));
				}
				number_and_bolt(30.0f, 12.0f);
			}
			break;

			case OsdBatteryLook::Bars:
			{
				static constexpr int COUNT = 5;
				const int lit = std::max(static_cast<int>(std::round(full * COUNT)), 1);
				for (int i = 0; i < COUNT; i++)
				{
					const float x = 2.0f + static_cast<float>(i) * 7.4f;
					dl->AddQuadFilled(at(x, 4.0f), at(x + 5.2f, 4.0f), at(x + 3.2f, 20.0f), at(x - 2.0f, 20.0f), (i < lit) ? ink(main_color, 1.0f) : ink(WHITE, 0.16f));
				}
				number_and_bolt(45.0f, 12.0f);
			}
			break;

			case OsdBatteryLook::OneLine:
			{
				static constexpr float WIDTH = 44.0f, DOT = 2.6f;
				const float end = DOT + (WIDTH - 2.0f * DOT) * full;
				dl->AddRectFilled(at(0.0f, 20.4f), at(WIDTH, 22.8f), ink(WHITE, 0.18f), 1.2f * unit);
				dl->AddRectFilled(at(0.0f, 20.4f), at(end, 22.8f), ink(main_color, 1.0f), 1.2f * unit);
				dl->AddCircleFilled(at(end, 21.6f), 4.6f * unit, ink(main_color, 0.4f), 24);
				dl->AddCircleFilled(at(end, 21.6f), DOT * unit, ink(chosen_color ? chosen_color : WHITE, 1.0f), 20);
				number_and_bolt(centered(WIDTH * 0.5f), 8.6f);
			}
			break;

			case OsdBatteryLook::Towers:
			{
				static constexpr int COUNT = 6;
				const int lit = std::max(static_cast<int>(std::ceil(full * COUNT - 0.2f)), 1);
				for (int i = 0; i < COUNT; i++)
				{
					const float x = static_cast<float>(i) * 5.6f, y = 16.0f - static_cast<float>(i) * 3.0f;
					const float strength = 0.55f + 0.45f * static_cast<float>(i + 1) / COUNT;
					dl->AddRectFilled(at(x, y), at(x + 4.0f, 23.0f), (i < lit) ? ink(main_color, strength) : ink(WHITE, 0.15f), 0.8f * unit);
					if (i < lit)
						dl->AddRectFilled(at(x, y), at(x + 4.0f, y + 1.6f), ink(chosen_color ? chosen_color : WHITE, 1.0f), 0.8f * unit);
				}
				number_and_bolt(39.0f, 12.0f);
			}
			break;

			case OsdBatteryLook::Orb:
			{
				static constexpr float RADIUS = 10.0f, X0 = 12.0f - RADIUS, X1 = 12.0f + RADIUS;
				const float level = 22.0f - 20.0f * full;
				const auto light = [&](ImU32 col, float t) {
					return ImGui::ColorConvertFloat4ToU32(ImLerp(ImGui::ColorConvertU32ToFloat4(col), ImVec4(1.0f, 1.0f, 1.0f, 1.0f), t));
				};
				dl->AddCircleFilled(at(12.0f, 12.0f), 13.0f * unit, ink(main_color, 0.13f), 32);
				dl->AddCircleFilled(at(12.0f, 12.0f), RADIUS * unit, ink(WHITE, 0.08f), 32);
				fill(
					X0, X1, [&](float x) { return std::max(level + 0.9f * std::sin(x / 3.4f + time * 1.1f), 2.0f + round_edge(x, X0, X1, RADIUS)); },
					[&](float x) { return 22.0f - round_edge(x, X0, X1, RADIUS); }, ink(main_color, 0.55f), ink(light(main_color, 0.45f), 0.90f));
				dl->AddCircle(at(12.0f, 12.0f), 10.5f * unit, ink(main_color, 0.8f), 32, line(1.1f));
				dl->AddEllipseFilled(at(9.0f, 6.2f), ImVec2(3.8f * unit, 1.9f * unit), ink(WHITE, 0.35f), 0.0f, 16);
				number_and_bolt(30.0f, 12.0f);
			}
			break;

			case OsdBatteryLook::Outline:
			{
				const float x = m.width - 46.0f;
				dl->AddRect(at(x + 0.8f, 0.8f), at(x + 41.8f, 23.2f), ink(main_color, 1.0f), 6.0f * unit, line(1.6f));
				dl->AddRectFilled(at(x + 42.5f, 7.0f), at(x + 45.7f, 17.0f), ink(main_color, 1.0f), 1.4f * unit, ImDrawFlags_RoundTopRight | ImDrawFlags_RoundBottomRight);
				text(m.number_size, x + 21.3f - m.number * 0.5f, 12.0f, ink(number_color, 1.0f), number.c_str());
				if (m.bolt > 0.0f)
					bolt(m.number_size * BOLT_SIZE, 0.0f, 12.0f);
			}
			break;

			case OsdBatteryLook::LightFromBelow:
			default:
			{
				static constexpr float WIDTH = 46.0f, RADIUS = 7.0f;
				const ImVec2 min = at(0.0f, 0.0f), max = at(WIDTH, 24.0f);
				if (shadow)
				{
					dl->AddRectFilled(min, max, ink(0, 0.8f), RADIUS * unit);
				}
				else
				{
					dl->AddRectFilled(min, max, ink(WHITE, 0.055f), RADIUS * unit);
					const float reach = 0.75f * (6.0f + 18.0f * full);
					ImGuiFullscreen::DrawLightFromBelow(dl, min, max, at(WIDTH * 0.5f, 24.0f), ImVec2(0.75f * WIDTH * unit, reach * unit), ink(main_color, 1.0f),
						ink(main_color, 0.45f), 0.55f, RADIUS * unit);
					const float top = max.y - line(1.6f), center = (min.x + max.x) * 0.5f;
					const ImU32 bright = ink(main_color, 1.0f), clear = ink(main_color, 0.0f);
					dl->AddRectFilledMultiColor(ImVec2(min.x + RADIUS * 0.5f * unit, top), ImVec2(center, max.y), clear, bright, bright, clear);
					dl->AddRectFilledMultiColor(ImVec2(center, top), ImVec2(max.x - RADIUS * 0.5f * unit, max.y), bright, clear, clear, bright);
					dl->AddRect(min, max, ink(chosen_color ? chosen_color : WHITE, 0.20f), RADIUS * unit, line(1.0f));
				}
				number_and_bolt(centered(WIDTH * 0.5f), 11.7f);
			}
			break;
		}
	};

	const ImVec2 corner(std::floor(right) - width, std::round(middle - height * 0.5f));
	if (shadow_offset > 0.0f)
	{
		shadow = true;
		origin = ImVec2(corner.x + shadow_offset, corner.y + shadow_offset);
		draw();
		shadow = false;
	}
	origin = corner;
	draw();
	return width;
}

float Battery::GetWidth(ImFont* font, OsdBatteryLook look, float height)
{
	Update();
	if (!s_state.has_value())
		return 0.0f;

	const float unit = height / SHEET_HEIGHT;
	return std::ceil(Measure(font, look, unit, TinyString::from_format("{}", s_state->percent).c_str()).width * unit);
}
