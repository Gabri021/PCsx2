// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-FileCopyrightText: 2026 Folgue02 (silk ribbons and frosted glass, from typefever, see docs/permissions/typefever.md)
// SPDX-License-Identifier: GPL-3.0+

// The "Waves" look: moving silk behind the menu, and the games as a pile of cases. What's next to them can be chosen:
// an opened case above glass towers, the cover as a picture made of waves, or the disc floating in a ring of silk.
// Everything is drawn as vertex-coloured meshes in ImGui draw lists, so it needs no shaders of its own.
// It only runs while the menu is open without a game, and never costs a running game any time.
// Needs proper testing on real hardware.

#include "Achievements.h"
#include "GS/Renderers/Common/GSDevice.h"
#include "GS/Renderers/Common/GSTexture.h"
#include "GameList.h"
#include "Host.h"
#include "INISettingsInterface.h"
#include "ImGui/Battery.h"
#include "ImGui/FullscreenUI.h"
#include "ImGui/FullscreenUI_Internal.h"
#include "ImGui/ImGuiFullscreen.h"
#include "ImGui/ImGuiManager.h"
#include "ImGui/MenuSounds.h"
#include "ImGui/StartupSound.h"
#include "VMManager.h"
#include "WebBrowser.h"

#include "common/FileSystem.h"
#include "common/Image.h"
#include "common/Path.h"
#include "common/StringUtil.h"

#include "IconsFontAwesome.h"
#include "IconsPromptFont.h"
#include "imgui.h"
#include "imgui_internal.h"

#include "fmt/format.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <future>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace
{
	constexpr float TAU = 6.2831853f;
	constexpr u32 COVER_COLUMNS = 104;
	constexpr u32 COVER_ROWS = 138;

	struct Color
	{
		float r, g, b;

		static constexpr Color Hex(u32 v) { return {float((v >> 16) & 0xff), float((v >> 8) & 0xff), float(v & 0xff)}; }
		ImU32 Pack(float alpha) const
		{
			return IM_COL32(static_cast<int>(std::clamp(r, 0.0f, 255.0f)), static_cast<int>(std::clamp(g, 0.0f, 255.0f)),
				static_cast<int>(std::clamp(b, 0.0f, 255.0f)), static_cast<int>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f));
		}
		Color Mix(const Color& o, float t) const { return {r + (o.r - r) * t, g + (o.g - g) * t, b + (o.b - b) * t}; }
		Color Scale(float s) const { return {r * s, g * s, b * s}; }
		float Luma() const { return (r * 0.3f + g * 0.59f + b * 0.11f) / 255.0f; }
	};

	constexpr Color WHITE = {255.0f, 255.0f, 255.0f};
	constexpr Color NIGHT = Color::Hex(0x02040c);
	constexpr Color PANEL = Color::Hex(0x090f1c);
	constexpr Color TEXT = Color::Hex(0xf2f5fb);
	constexpr Color TEXT_DIM = Color::Hex(0xc4cee0);
	constexpr Color BLUE = Color::Hex(0x5f93ee);

	/// Screens are laid out on a 1280x800 sheet (the Steam Deck's), which is scaled and centered on anything else.
	struct Sheet
	{
		ImVec2 origin;
		float scale;

		Sheet()
		{
			const ImVec2 size = ImGui::GetIO().DisplaySize;
			scale = std::min(size.x / 1280.0f, size.y / 800.0f);
			origin = ImVec2((size.x - 1280.0f * scale) * 0.5f, (size.y - 800.0f * scale) * 0.5f);
		}
		ImVec2 operator()(float x, float y) const { return ImVec2(origin.x + x * scale, origin.y + y * scale); }
		float operator()(float v) const { return v * scale; }
	};

	struct Glass
	{
		ImRect rect;
		float radius;
	};

	/// A cover, shrunk to one thread per row, and the color which stands out the most in it.
	struct CoverPicture
	{
		u32 width = 0;
		u32 height = 0;
		float ratio = 0.7f;
		std::vector<u32> pixels;
		Color tint = BLUE;
	};

	enum class PlayState : u8
	{
		Lately,
		Before,
		New,
		Trouble,
		Count
	};

	struct PlayStateInfo
	{
		const char* name;
		Color color;
		Color soft;
	};

	/// Same order as in the settings.
	enum class WaveLook : s32
	{
		Towers,
		Picture,
		Lights,
	};

	constexpr float PAGE_SECONDS = 0.28f;
	constexpr float PAGE_MOVES = 26.0f;

	/// Where the disc is, on the sheet.
	struct DiscSpot
	{
		float x, y, radius;
	};
} // namespace

namespace FullscreenUI
{
	static constexpr std::array<PlayStateInfo, static_cast<size_t>(PlayState::Count)> s_play_states = {{
		{FSUI_NSTR("Played lately"), Color::Hex(0x4fd08a), Color::Hex(0xb8ffd8)},
		{FSUI_NSTR("Played before"), Color::Hex(0xe58cc4), Color::Hex(0xffd0ea)},
		{FSUI_NSTR("Not played yet"), Color::Hex(0x6f9bff), Color::Hex(0x9be7ff)},
		{FSUI_NSTR("May have problems"), Color::Hex(0xff5a4d), Color::Hex(0xffb37a)},
	}};
	static constexpr std::time_t LATELY_SECONDS = 14 * 24 * 60 * 60;

	static constexpr float CASE_PITCH = 52.0f;
	static constexpr float CASE_HEIGHT = 46.0f;
	static constexpr float CASE_WIDTH = 412.0f;
	static constexpr float CASE_GROWS = 0.15f; ///< how much bigger the selected one is
	static constexpr float CASE_LEANS_OUT = 34.0f;
	static constexpr float CASE_SECONDS = 0.3f; ///< for coming out, or going back
	static constexpr float CASES_TOP = 99.0f;
	static constexpr s32 CASES_VISIBLE = 8;
	static constexpr float BATTERY_HEIGHT = 21.0f;
	static constexpr float BATTERY_GAP = 12.0f; ///< to the clock
	static constexpr double LAUNCH_SECONDS = 0.75;

	static constexpr Color TOWERS_EDGE = Color::Hex(0x6ff0d0);

	static WaveLook GetWaveLook();
	static void OpenWaveMenu();
	static void OpenWaveLookMenu();
	static void ChooseStartupSound();
	static void SetStartupSound(const std::string& path);

	static std::unordered_map<std::string, std::shared_ptr<CoverPicture>> s_cover_pictures;
	static std::future<std::pair<std::string, std::shared_ptr<CoverPicture>>> s_cover_picture_loading;

	static std::vector<const GameList::Entry*> s_wave_games;
	static std::string s_wave_selected_path;
	static s32 s_wave_selected = 0;
	static s32 s_wave_filter = -1;
	static float s_wave_scroll = 0.0f;
	static float s_wave_drag = 0.0f;
	static double s_wave_selected_time = 0.0;
	static std::string s_wave_shown_path;
	static Color s_wave_tint = BLUE;
	static std::string s_wave_current_path; // the one the picture shows, empty when there's none
	/// How far something has come, from 0 to 1.
	struct CaseState
	{
		float out = 0.0f;
		float cover = 0.0f;
	};
	static std::unordered_map<std::string, CaseState> s_cases_out; // cases which aren't at rest

	/// The background is drawn before the menu is, when it's blurry.
	static std::unique_ptr<ImDrawList> s_background_list;
	static bool s_background_ready = false;
	static float s_background_blend = 1.0f; ///< how much of the blurry one is over the sharp one
	static bool s_backdrop_wanted = false; ///< what belongs to the selected game, e.g. the cubes
	static bool s_backdrop_drawn = false;
	static DiscSpot s_disc_spot = {};

	static std::string s_launch_path;
	static std::optional<s32> s_launch_state;
	static double s_launch_time = 0.0;
	static bool s_launch_started = false;

	enum class StartupState
	{
		Waiting,
		Playing,
		Done,
	};
	static bool ArePagesBusy();
	static void SwitchToPage(s32 page);
	static s32 s_page = -1; // the one shown in the last frame, or -1
	static bool s_pages_appeared = false;
	static float s_page_time = 1.0f; // since it was opened
	static float s_page_from = 0.0f; // which side it comes from

	static StartupState s_startup_state = StartupState::Waiting;
	static float s_startup_time = 0.0f;
	static float s_startup_waited = 0.0f;
	static float s_startup_delay = 0.0f;
	static bool s_startup_moving = false;
	static bool s_startup_skipped = false;
	static bool s_startup_blocks_input = false;
} // namespace FullscreenUI

//////////////////////////////////////////////////////////////////////////
// Drawing
//////////////////////////////////////////////////////////////////////////

static float Smooth(float x)
{
	x = std::clamp(x, 0.0f, 1.0f);
	return x * x * (3.0f - 2.0f * x);
}

/// Follows a target like a heavy thing on a soft spring, without going past it.
static float SmoothDamp(float value, float target, float* speed, float seconds, float step)
{
	const float omega = 2.0f / seconds, x = omega * step, decay = 1.0f / (1.0f + x + 0.48f * x * x + 0.235f * x * x * x);
	const float change = value - target, temp = (*speed + omega * change) * step;
	*speed = (*speed - omega * temp) * decay;
	return target + (change + temp) * decay;
}

/// Line with a color and a soft edge per point. Four vertices per point: clear, solid, solid, clear.
static void DrawThread(ImDrawList* dl, const ImVec2* points, const ImU32* colors, const float* feathers, int count, float core, float feather = 0.8f)
{
	if (count < 2)
		return;

	dl->PrimReserve((count - 1) * 18, count * 4);
	const ImVec2 uv = dl->_Data->TexUvWhitePixel;
	ImDrawVert* v = dl->_VtxWritePtr;
	ImDrawIdx* idx = dl->_IdxWritePtr;
	const u32 base = dl->_VtxCurrentIdx;
	for (int i = 0; i < count; i++)
	{
		const ImVec2& prev = points[std::max(i - 1, 0)];
		const ImVec2& next = points[std::min(i + 1, count - 1)];
		const float dx = next.x - prev.x, dy = next.y - prev.y;
		const float len = std::sqrt(dx * dx + dy * dy);
		const float inv = (len > 0.0f) ? (1.0f / len) : 0.0f;
		const ImVec2 normal(-dy * inv, dx * inv);
		const float outer = core + (feathers ? feathers[i] : feather);
		const ImU32 clear = colors[i] & ~IM_COL32_A_MASK;
		const ImVec2 p = points[i];
		*v++ = {ImVec2(p.x - normal.x * outer, p.y - normal.y * outer), uv, clear};
		*v++ = {ImVec2(p.x - normal.x * core, p.y - normal.y * core), uv, colors[i]};
		*v++ = {ImVec2(p.x + normal.x * core, p.y + normal.y * core), uv, colors[i]};
		*v++ = {ImVec2(p.x + normal.x * outer, p.y + normal.y * outer), uv, clear};
	}
	for (int i = 0; i < count - 1; i++)
	{
		const u32 a = base + static_cast<u32>(i) * 4;
		for (u32 k = a; k < a + 3; k++)
		{
			*idx++ = static_cast<ImDrawIdx>(k);
			*idx++ = static_cast<ImDrawIdx>(k + 4);
			*idx++ = static_cast<ImDrawIdx>(k + 5);
			*idx++ = static_cast<ImDrawIdx>(k);
			*idx++ = static_cast<ImDrawIdx>(k + 5);
			*idx++ = static_cast<ImDrawIdx>(k + 1);
		}
	}
	dl->_VtxWritePtr = v;
	dl->_IdxWritePtr = idx;
	dl->_VtxCurrentIdx += static_cast<u32>(count) * 4;
}

/// Soft round light. Rings approximate a gaussian.
static void DrawGlow(ImDrawList* dl, const ImVec2& center, float radius, const Color& color, float alpha)
{
	static constexpr int SEGMENTS = 48;
	static constexpr std::array<std::pair<float, float>, 4> RINGS = {{{0.25f, 0.78f}, {0.5f, 0.40f}, {0.75f, 0.12f}, {1.0f, 0.0f}}};

	dl->PrimReserve(SEGMENTS * 3 + SEGMENTS * 6 * (static_cast<int>(RINGS.size()) - 1), 1 + SEGMENTS * static_cast<int>(RINGS.size()));
	const ImVec2 uv = dl->_Data->TexUvWhitePixel;
	const u32 base = dl->_VtxCurrentIdx;
	dl->PrimWriteVtx(center, uv, color.Pack(alpha));
	for (const auto& [ring_radius, ring_alpha] : RINGS)
	{
		const ImU32 col = color.Pack(alpha * ring_alpha);
		for (int s = 0; s < SEGMENTS; s++)
		{
			const float a = static_cast<float>(s) / SEGMENTS * TAU;
			dl->PrimWriteVtx(ImVec2(center.x + std::cos(a) * radius * ring_radius, center.y + std::sin(a) * radius * ring_radius), uv, col);
		}
	}
	const auto index = [dl](u32 i) { dl->PrimWriteIdx(static_cast<ImDrawIdx>(i)); };
	for (u32 s = 0; s < SEGMENTS; s++)
	{
		const u32 n = (s + 1) % SEGMENTS;
		index(base), index(base + 1 + s), index(base + 1 + n);
		for (u32 r = 0; r < RINGS.size() - 1; r++)
		{
			const u32 a = base + 1 + r * SEGMENTS, b = a + SEGMENTS;
			index(a + s), index(b + s), index(b + n);
			index(a + s), index(b + n), index(a + n);
		}
	}
}

/// How frosted the background is at a point, and how far a line may spread there without leaking out of the glass.
static std::pair<float, float> BlurAt(const ImVec2& p, std::span<const Glass> glass, float max_blur)
{
	for (const Glass& g : glass)
	{
		if (p.x < g.rect.Min.x || p.y < g.rect.Min.y || p.x > g.rect.Max.x || p.y > g.rect.Max.y)
			continue;
		const ImVec2 c = g.rect.GetCenter();
		const float qx = std::abs(p.x - c.x) - (g.rect.GetWidth() * 0.5f - g.radius);
		const float qy = std::abs(p.y - c.y) - (g.rect.GetHeight() * 0.5f - g.radius);
		const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
		const float d = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - g.radius;
		return {Smooth(0.5f - d), std::clamp(-d, 0.0f, max_blur)};
	}
	return {0.0f, 0.0f};
}

/// One silk ribbon: threads between two wandering edges, with a slow twist, so that it folds over itself.
static void DrawRibbon(ImDrawList* dl, const ImVec2& size, float phase, int r, const std::array<Color, 3>& palette, float intensity,
	std::span<const Glass> glass, float wide = 1.0f)
{
	static constexpr int THREADS = 30;
	static constexpr int MAX_POINTS = 160;
	static constexpr std::array<float, 3> HEIGHTS = {0.32f, 0.62f, 0.86f};
	static constexpr std::array<float, 3> GAINS = {1.0f, 0.85f, 0.55f};

	const float t = phase * 0.5f;
	const float rf = static_cast<float>(r);
	const float unit = size.y / 800.0f;
	const float breathe = 0.55f + 0.45f * std::sin(0.23f * t + rf * 2.1f);
	const float line_width = (0.6f + 1.0f * breathe) * std::max(unit, 1.0f);
	const float gain = intensity * GAINS[r] * ((0.5f + 0.5f * std::sin(0.17f * t + rf * 1.3f)) * 0.6f + 0.4f);
	const int count = std::min(static_cast<int>(size.x * 1.2f / (11.0f * unit)) + 1, MAX_POINTS);

	// Everything which only depends on x is worked out once for all threads.
	struct Column
	{
		float x, center, spread, wave_sin, wave_cos, brightness;
		Color color;
	};
	std::array<Column, MAX_POINTS> columns;
	std::array<ImVec2, MAX_POINTS> points;
	std::array<ImU32, MAX_POINTS> colors;
	std::array<float, MAX_POINTS> feathers;
	for (int j = 0; j < count; j++)
	{
		const float x = -0.1f + 1.2f * static_cast<float>(j) / static_cast<float>(count - 1);
		const float center = HEIGHTS[r] + 0.11f * std::sin(2.1f * x + 0.31f * t + rf * 1.7f) + 0.05f * std::sin(4.7f * x - 0.23f * t + rf * 3.1f);
		const float width = wide * (0.08f + 0.16f * breathe) * (0.7f + 0.3f * std::sin(2.3f * x - 0.17f * t + rf));
		const float twist = std::cos(2.3f * x + 0.21f * t + rf * 1.9f);
		const float fade = Smooth((x + 0.05f) / 0.3f) * Smooth((1.05f - x) / 0.3f);
		const float band = 0.5f + 0.5f * std::sin(3.0f * x - 0.5f * t + rf * 2.0f);
		// Where the twist turns, the threads bunch up. Dim them by their spacing, so a fold doesn't burn out.
		const float gap = width * size.y * std::abs(twist) / static_cast<float>(THREADS - 1);

		float hue = (x * 0.55f + rf * 0.33f + 0.04f * t);
		hue = (hue - std::floor(hue)) * 3.0f;
		const int stop = static_cast<int>(hue) % 3;

		Column& c = columns[j];
		c.x = x * size.x;
		c.center = center;
		c.spread = width * twist;
		c.wave_sin = 0.006f * std::sin(7.0f * x + 0.4f * t);
		c.wave_cos = 0.006f * std::cos(7.0f * x + 0.4f * t);
		c.brightness = gain * fade * (0.35f + 0.65f * band) * 0.95f * std::clamp(gap / (3.0f * unit), 0.12f, 1.0f);
		c.color = palette[stop].Mix(palette[(stop + 1) % 3], Smooth(hue - std::floor(hue)));

		points[j] = ImVec2(c.x, center * size.y);
		colors[j] = c.color.Pack(gain * fade * 0.13f);
		feathers[j] = width * size.y * 0.9f + 30.0f * unit;
	}
	// Soft light underneath, so the ribbon has body.
	DrawThread(dl, points.data(), colors.data(), feathers.data(), count, 0.0f);

	const float core = std::max(line_width * 0.5f, 0.5f);
	const float dim = std::min(line_width, 1.0f);
	for (int i = 0; i < THREADS; i++)
	{
		const float s = static_cast<float>(i) / static_cast<float>(THREADS - 1);
		const float edge = std::abs(2.0f * s - 1.0f);
		const float edge_light = (0.35f + 0.65f * edge * edge * edge) * dim;
		const float thread_sin = std::sin(s * TAU), thread_cos = std::cos(s * TAU);
		for (int j = 0; j < count; j++)
		{
			const Column& c = columns[j];
			const float y = c.center + (s - 0.5f) * c.spread + c.wave_sin * thread_cos + c.wave_cos * thread_sin;
			points[j] = ImVec2(c.x, y * size.y);
			const auto [blur, room] = BlurAt(points[j], glass, 14.0f * unit);
			colors[j] = c.color.Pack(c.brightness * edge_light * (1.0f - 0.72f * blur));
			feathers[j] = 0.8f + blur * room;
		}
		DrawThread(dl, points.data(), colors.data(), feathers.data(), count, core);
	}
}

/// Silk wound around something. Drawn twice: the half behind it first, then the half in front.
static void DrawHoop(ImDrawList* dl, const ImVec2& center, float inner, float outer, float tilt, float roll, float lift, float t,
	const std::array<Color, 3>& colors, float alpha, bool front, int threads = 20)
{
	static constexpr int POINTS = 56;
	std::array<ImVec2, POINTS> points;
	std::array<ImU32, POINTS> cols;
	const float sin_tilt = std::sin(tilt), sin_roll = std::sin(roll), cos_roll = std::cos(roll);
	for (int j = 0; j < threads; j++)
	{
		const float u = static_cast<float>(j) / static_cast<float>(threads - 1);
		const float r = inner + (outer - inner) * u;
		const float a = alpha * (0.3f + 0.7f * std::abs(2.0f * u - 1.0f)) * (front ? 1.0f : 0.45f);
		for (int k = 0; k < POINTS; k++)
		{
			const float q = (front ? 0.0f : TAU * 0.5f) + TAU * 0.5f * static_cast<float>(k) / (POINTS - 1);
			const float x = r * std::cos(q);
			const float y = r * std::sin(q) * sin_tilt + lift * std::sin(2.0f * q + t * 0.4f + u * 1.6f) +
			                lift * 0.5f * std::sin(3.0f * q - t * 0.3f + u * 3.0f);
			points[k] = ImVec2(center.x + x * cos_roll - y * sin_roll, center.y + x * sin_roll + y * cos_roll);
			const float along = 0.5f + 0.5f * x / outer;
			const Color col = (along < 0.5f) ? colors[0].Mix(colors[1], along * 2.0f) : colors[1].Mix(colors[2], along * 2.0f - 1.0f);
			cols[k] = col.Pack(a);
		}
		DrawThread(dl, points.data(), cols.data(), nullptr, POINTS, 0.55f);
	}
}

/// A planet wound with flowing threads, with a ring of silk around it.
static void DrawPlanet(ImDrawList* dl, const ImVec2& center, float radius, float t, const Color& tint, float alpha)
{
	static constexpr int THREADS = 38;
	static constexpr int POINTS = 72;
	const Color light = tint.Mix(WHITE, 0.55f);
	const std::array<Color, 3> ring = {Color::Hex(0xffd0b0), light, tint};
	DrawHoop(dl, center, radius * 1.32f, radius * 1.85f, 0.36f, -0.30f, radius * 0.035f, t, ring, 0.55f * alpha, false, 26);

	dl->AddCircleFilled(center, radius, NIGHT.Mix(tint, 0.16f).Pack(alpha), 96);
	DrawGlow(dl, ImVec2(center.x - radius * 0.32f, center.y - radius * 0.34f), radius * 0.66f, tint, 0.42f * alpha);

	std::array<ImVec2, POINTS> points;
	std::array<ImU32, POINTS> cols;
	const float si = std::sin(0.42f), ci = std::cos(0.42f), sr = std::sin(-0.3f), cr = std::cos(-0.3f);
	for (int i = 1; i < THREADS; i++)
	{
		const float f0 = -TAU * 0.25f + TAU * 0.5f * static_cast<float>(i) / THREADS;
		const float shine = 0.5f + 0.5f * std::sin(static_cast<float>(i) * 0.55f + t * 0.3f);
		const Color col = (i % 7 < 2) ? WHITE : light;
		int count = 0;
		// Only the near side is drawn, in up to two pieces.
		for (int k = 0; k <= POINTS; k++)
		{
			const float l = static_cast<float>(k) / POINTS * TAU;
			const float f = f0 + 0.13f * std::cos(f0) * (std::sin(2.0f * l + t * 0.35f + f0 * 2.5f) + 0.5f * std::sin(3.0f * l - t * 0.22f + f0 * 5.0f));
			const float X = std::cos(f) * std::cos(l), Y = std::sin(f), Z = std::cos(f) * std::sin(l);
			const float y1 = Y * ci - Z * si, z1 = Y * si + Z * ci;
			const bool visible = (z1 >= 0.0f);
			if (visible && k < POINTS)
			{
				const float px = X * cr - y1 * sr, py = X * sr + y1 * cr;
				const float lit = std::clamp(0.5f - 0.5f * (px + py) / 1.4f, 0.0f, 1.0f);
				points[count] = ImVec2(center.x + radius * px, center.y + radius * py);
				cols[count] = tint.Mix(col, lit).Pack(alpha * (0.10f + (0.30f + 0.50f * shine) * lit) * Smooth(z1 * 6.0f + 0.25f));
				count++;
			}
			else
			{
				DrawThread(dl, points.data(), cols.data(), nullptr, count, 0.6f);
				count = 0;
			}
		}
	}
	dl->AddCircle(center, radius, light.Pack(0.28f * alpha), 96, 1.4f);
	DrawHoop(dl, center, radius * 1.32f, radius * 1.85f, 0.36f, -0.30f, radius * 0.035f, t, ring, 0.75f * alpha, true, 26);
}

/// A little block of glass.
static void DrawCube(ImDrawList* dl, const ImVec2& center, float size, float a, float b, const Color& color, float alpha)
{
	static constexpr int FACES[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
	std::array<ImVec2, 8> v;
	std::array<float, 8> depth;
	const float sa = std::sin(a), ca = std::cos(a), sb = std::sin(b), cb = std::cos(b);
	for (int i = 0; i < 8; i++)
	{
		const float X = (i & 1) ? 1.0f : -1.0f, Y = (i & 2) ? 1.0f : -1.0f, Z = (i & 4) ? 1.0f : -1.0f;
		const float x1 = X * ca + Z * sa, z1 = Z * ca - X * sa;
		const float y1 = Y * cb - z1 * sb, z2 = Y * sb + z1 * cb;
		const float k = 5.0f / (5.0f + z2);
		v[i] = ImVec2(center.x + size * x1 * k, center.y + size * y1 * k);
		depth[i] = z2;
	}
	for (const auto& f : FACES)
	{
		const float d = (depth[f[0]] + depth[f[1]] + depth[f[2]] + depth[f[3]]) * 0.25f;
		dl->AddQuadFilled(v[f[0]], v[f[1]], v[f[2]], v[f[3]], color.Pack(alpha * (0.10f + ((d < 0.0f) ? -d * 0.14f : 0.0f))));
		dl->AddQuad(v[f[0]], v[f[1]], v[f[2]], v[f[3]], color.Pack(alpha * ((d < 0.0f) ? 0.75f : 0.25f)), 1.0f);
	}
}

static void DrawCubes(ImDrawList* dl, const Sheet& S, float left, float t, const Color& tint, float alpha)
{
	for (int i = 1; i <= 16; i++)
	{
		const float fi = static_cast<float>(i);
		const float size = 3.0f + static_cast<float>((i * 7) % 9) + ((i % 5 == 0) ? 8.0f : 0.0f);
		const float x = left + std::fmod(fi * 137.5f, 620.0f) + 12.0f * std::sin(t * 0.17f + fi);
		const float rise = std::fmod(fi * 91.7f + t * (3.0f + static_cast<float>(i % 4) * 1.5f), 600.0f);
		const float fade = Smooth(rise / 90.0f) * Smooth((600.0f - rise) / 90.0f);
		DrawCube(dl, S(x, 650.0f - rise), S(size), t * 0.21f + fi, 0.5f + 0.4f * std::sin(t * 0.13f + fi), (i % 3) ? tint.Mix(WHITE, 0.6f) : WHITE,
			alpha * fade * 0.7f);
	}
}

/// Any cover, redrawn as threads: one per row, lifted by how bright the picture is.
static void DrawCoverThreads(ImDrawList* dl, const Sheet& S, const CoverPicture& pic, float t, float appear)
{
	static constexpr float LEFT = 48.0f, TOP = 78.0f, WIDTH = 630.0f, HEIGHT = 560.0f;
	const float ratio = std::clamp(pic.ratio, 0.4f, 1.8f);
	const float h = std::min(HEIGHT, WIDTH / ratio), w = h * ratio;
	const float x0 = LEFT + (WIDTH - w) * 0.5f, y0 = TOP + (HEIGHT - h) * 0.5f;
	const float dx = w / static_cast<float>(pic.width - 1), dy = h / static_cast<float>(pic.height - 1);

	std::array<ImVec2, COVER_COLUMNS> points;
	std::array<ImU32, COVER_COLUMNS> cols;
	std::array<float, COVER_COLUMNS> sines, cosines;
	for (u32 i = 0; i < pic.width; i++)
	{
		sines[i] = std::sin(static_cast<float>(i) * 0.09f + t * 1.1f);
		cosines[i] = std::cos(static_cast<float>(i) * 0.09f + t * 1.1f);
	}

	const float core = std::max(S(dy) * 0.24f, 0.5f), feather = std::max(S(dy) * 0.36f, 0.7f);
	const float settle = 1.0f - appear;
	for (u32 j = 0; j < pic.height; j++)
	{
		const float fj = static_cast<float>(j);
		const float edge = std::min({1.0f, (fj + 1.0f) / 7.0f, (static_cast<float>(pic.height) - fj) / 9.0f});
		const float row_sin = std::sin(fj * 0.16f), row_cos = std::cos(fj * 0.16f);
		// New pictures are pulled together from loose threads.
		const float loose = settle * 90.0f * std::sin(fj * 1.7f);
		const float swing = 3.2f + settle * 40.0f;
		for (u32 i = 0; i < pic.width; i++)
		{
			const u32 px = pic.pixels[j * pic.width + i];
			const Color c = {static_cast<float>(px & 0xff), static_cast<float>((px >> 8) & 0xff), static_cast<float>((px >> 16) & 0xff)};
			const float lum = c.Luma(), fi = static_cast<float>(i);
			const float side = std::min({1.0f, (fi + 1.0f) / 8.0f, (static_cast<float>(pic.width) - fi) / 8.0f});
			const float y = y0 + fj * dy - 6.0f * lum + swing * (sines[i] * row_cos + cosines[i] * row_sin);
			points[i] = S(x0 + fi * dx + loose, y);
			cols[i] = c.Mix(WHITE, 0.06f).Scale(1.08f).Pack(appear * edge * side * (0.22f + 0.78f * Smooth(lum / 0.32f)));
		}
		DrawThread(dl, points.data(), cols.data(), nullptr, static_cast<int>(pic.width), core, feather);
	}
}

/// The disc, printed with the cover.
static void DrawDisc(ImDrawList* dl, const ImVec2& center, float radius, float angle, GSTexture* cover, const Color& tint, float alpha)
{
	static constexpr int SEGMENTS = 96;
	dl->AddCircleFilled(center, radius, Color::Hex(0xc9d0da).Pack(alpha), SEGMENTS);
	const auto ring = [&](float inner, float outer, ImTextureID tex, float aspect, ImU32 col) {
		dl->PushTexture(ImTextureRef(tex));
		dl->PrimReserve(SEGMENTS * 6, SEGMENTS * 2);
		const u32 base = dl->_VtxCurrentIdx;
		for (int s = 0; s < SEGMENTS; s++)
		{
			const float a = static_cast<float>(s) / SEGMENTS * TAU;
			for (const float r : {inner, outer})
			{
				const ImVec2 uv(0.5f + std::cos(a) * r / radius * 0.5f, 0.5f + std::sin(a) * r / radius * 0.5f * aspect);
				dl->PrimWriteVtx(ImVec2(center.x + std::cos(a + angle) * r, center.y + std::sin(a + angle) * r), uv, col);
			}
		}
		for (u32 s = 0; s < SEGMENTS; s++)
		{
			const u32 a = base + s * 2, b = base + ((s + 1) % SEGMENTS) * 2;
			for (const u32 i : {a, a + 1, b + 1, a, b + 1, b})
				dl->PrimWriteIdx(static_cast<ImDrawIdx>(i));
		}
		dl->PopTexture();
	};
	if (cover && cover->GetHeight() > 0)
	{
		ring(radius * 0.2f, radius * 0.965f, reinterpret_cast<ImTextureID>(cover->GetNativeHandle()),
			std::min(1.0f, static_cast<float>(cover->GetWidth()) / static_cast<float>(cover->GetHeight())), WHITE.Pack(alpha));
	}
	else
	{
		dl->AddCircleFilled(center, radius * 0.965f, tint.Scale(0.6f).Pack(alpha), SEGMENTS);
		// Without a cover it's printed with waves.
		std::array<ImVec2, 65> points;
		std::array<ImU32, 65> cols;
		for (int k = 0; k < 13; k++)
		{
			const float fk = static_cast<float>(k);
			for (int s = 0; s < 65; s++)
			{
				const float a = static_cast<float>(s) / 64.0f * TAU;
				const float r = radius * (0.27f + 0.05f * fk + 0.028f * std::sin(3.0f * a + fk * 0.45f) + 0.014f * std::sin(5.0f * a - fk * 0.7f));
				points[s] = ImVec2(center.x + std::cos(a + angle) * r, center.y + std::sin(a + angle) * r);
				cols[s] = tint.Mix(WHITE, 0.6f).Pack(alpha * (0.30f + 0.28f * std::sin(a * 2.0f + fk * 0.3f)));
			}
			DrawThread(dl, points.data(), cols.data(), nullptr, 65, 0.6f);
		}
	}
	dl->AddCircle(center, radius * 0.965f, Color::Hex(0xc9d0da).Pack(alpha), SEGMENTS, 2.0f);
	// Light on the surface stays where it is while the disc turns.
	for (int k = 0; k < 2; k++)
	{
		for (int s = 0; s < 10; s++)
		{
			const float a = -0.95f + static_cast<float>(k) * TAU * 0.5f + static_cast<float>(s) * 0.05f;
			const float strength = 0.22f * std::sin(static_cast<float>(s) / 9.0f * TAU * 0.5f);
			dl->AddTriangleFilled(center, ImVec2(center.x + std::cos(a) * radius * 0.97f, center.y + std::sin(a) * radius * 0.97f),
				ImVec2(center.x + std::cos(a + 0.05f) * radius * 0.97f, center.y + std::sin(a + 0.05f) * radius * 0.97f), WHITE.Pack(alpha * strength));
		}
	}
	dl->AddCircle(center, radius, WHITE.Pack(alpha * 0.7f), SEGMENTS, 1.5f);
	dl->AddCircleFilled(center, radius * 0.2f, Color::Hex(0xaab4c4).Pack(alpha), 48);
	dl->AddCircle(center, radius * 0.2f, Color::Hex(0x5b6577).Pack(alpha), 48, 1.0f);
	dl->AddCircleFilled(center, radius * 0.085f, NIGHT.Pack(alpha), 32);
}

/// Draws something flat, then moves every corner of it to where it is in space.
template <typename Map, typename Draw>
static void DrawMapped(ImDrawList* dl, float alpha, const Map& map, const Draw& draw)
{
	const int first = dl->VtxBuffer.Size;
	draw();
	for (int i = first; i < dl->VtxBuffer.Size; i++)
	{
		ImDrawVert& v = dl->VtxBuffer[i];
		v.pos = map(v.pos);
		v.col = (v.col & ~IM_COL32_A_MASK) | (static_cast<u32>(static_cast<float>(v.col >> IM_COL32_A_SHIFT) * alpha) << IM_COL32_A_SHIFT);
	}
}

/// Glass towers seen from above, slowly breathing. Behind the frosted glass they're drawn several times, slightly moved.
static void DrawTowers(ImDrawList* dl, const Sheet& S, float t, const Glass& glass)
{
	static constexpr float PITCH = 118.0f, SIDE = 58.0f, FOCAL = 900.0f, CENTER_X = 720.0f, CENTER_Y = 330.0f;
	static constexpr int BLUR_STEPS = 9;
	const float sin_pitch = std::sin(0.66f), cos_pitch = std::cos(0.66f);
	const ImVec2 screen = ImGui::GetIO().DisplaySize;

	const auto project = [&](float x, float y, float z, float* depth) {
		const float Y = y - 560.0f, Z = z + 620.0f, d = Z * cos_pitch - Y * sin_pitch;
		if (depth)
			*depth = d;
		return S(CENTER_X + FOCAL * x / std::max(d, 1.0f), CENTER_Y - FOCAL * (Y * cos_pitch + Z * sin_pitch) / std::max(d, 1.0f));
	};
	const auto face = [&](std::array<ImVec2, 4> p, const ImVec2& move, ImU32 color) {
		float area = 0.0f;
		for (int i = 0; i < 4; i++)
			area += p[i].x * p[(i + 1) % 4].y - p[(i + 1) % 4].x * p[i].y;
		if (area < 0.0f)
			std::swap(p[1], p[3]);
		for (ImVec2& q : p)
			q = ImVec2(q.x + move.x, q.y + move.y);
		dl->AddConvexPolyFilled(p.data(), 4, color);
	};

	const auto city = [&](const ImVec2& move, float strength, bool sharp) {
		const float margin = sharp ? 0.0f : S(12.0f);
		const ImRect wanted = sharp ? ImRect(ImVec2(0.0f, 0.0f), screen) :
		                              ImRect(glass.rect.Min.x - margin, glass.rect.Min.y - margin, glass.rect.Max.x + margin, glass.rect.Max.y + margin);
		for (int gz = 9; gz > -3; gz--)
		{
			for (int k = 21; k >= 0; k--)
			{
				// From the outside to the middle, so that nearer ones cover the ones behind.
				const int gx = (k & 1) ? -((k + 1) / 2) : (k / 2);
				const float fx = static_cast<float>(gx), fz = static_cast<float>(gz);
				const float noise = std::abs(std::sin(fx * 12.9898f + fz * 78.233f) * 43758.5453f);
				const float random = noise - std::floor(noise);
				if (random < 0.4f)
					continue;

				const float x = fx * PITCH, z = fz * PITCH;
				const float height = (24.0f + 330.0f * std::pow(random - 0.4f, 1.6f) * ((gz > 1) ? 1.4f : 0.5f)) * (1.0f + 0.22f * std::sin(t * 0.6f + fx * 0.7f + fz * 0.9f));
				float depth;
				const ImVec2 A = project(x, height, z, &depth), B = project(x + SIDE, height, z, nullptr);
				const ImVec2 C = project(x + SIDE, height, z + SIDE, nullptr), D = project(x, height, z + SIDE, nullptr);
				const ImVec2 a = project(x, 0.0f, z, nullptr), b = project(x + SIDE, 0.0f, z, nullptr);
				if (depth < 130.0f || std::max({A.x, B.x, C.x, D.x}) < wanted.Min.x || std::min({A.x, B.x, C.x, D.x}) > wanted.Max.x ||
					std::min(D.y, A.y) > wanted.Max.y || std::max(a.y, b.y) < wanted.Min.y)
				{
					continue;
				}

				const float fog = std::clamp(1.35f - depth / 1500.0f, 0.08f, 1.0f) * strength;
				const float wave = 0.5f + 0.5f * std::sin(t * 0.8f - fx * 0.5f + fz * 0.6f);
				const bool left = (x + SIDE < 0.0f);
				const ImVec2 far_side = project(left ? (x + SIDE) : x, 0.0f, z + SIDE, nullptr);
				if (left)
					face({B, C, far_side, b}, move, Color::Hex(0x17388f).Pack(0.60f * fog));
				else if (x > 0.0f)
					face({A, D, far_side, a}, move, Color::Hex(0x17388f).Pack(0.60f * fog));
				face({A, B, b, a}, move, Color::Hex(0x2a5cc6).Pack(0.55f * fog));
				face({D, C, B, A}, move, Color::Hex(0x8fc4ff).Mix(Color::Hex(0xa8f0f0), Smooth((wave - 0.8f) * 5.0f)).Pack((0.45f + 0.40f * wave) * fog));
				if (!sharp)
					continue;

				// Threads around the towers, like on everything else
				static constexpr int POINTS = 7;
				std::array<ImVec2, POINTS> points;
				std::array<ImU32, POINTS> cols;
				for (float h = 10.0f; h < height - 5.0f; h += 11.0f)
				{
					const float shine = 0.5f + 0.5f * std::sin(h * 0.07f - t * 0.9f + fx + fz);
					for (int i = 0; i < POINTS; i++)
					{
						const float u = static_cast<float>(i) / (POINTS - 1);
						points[i] = project(x + SIDE * u, h + 3.2f * std::sin(u * 5.0f + h * 0.05f + t * 0.8f + fx), z, nullptr);
						cols[i] = Color::Hex(0x9fd4ff).Pack(fog * (0.10f + 0.30f * shine));
					}
					DrawThread(dl, points.data(), cols.data(), nullptr, POINTS, 0.4f);
				}
				const std::array<ImVec2, 4> top = {D, C, B, A};
				dl->AddPolyline(top.data(), 4, Color::Hex(0xcfeaff).Pack(0.35f * fog), 1.0f, ImDrawFlags_Closed);
			}
		}
	};
	// They sink into the dark towards the bottom.
	const float fade_top = S(0.0f, 330.0f).y, fade_bottom = S(0.0f, 610.0f).y;
	const auto sink = [&](int first) {
		for (int i = first; i < dl->VtxBuffer.Size; i++)
		{
			ImDrawVert& v = dl->VtxBuffer[i];
			const float a = 0.75f * (1.0f - std::clamp((v.pos.y - fade_top) / (fade_bottom - fade_top), 0.0f, 1.0f));
			v.col = (v.col & ~IM_COL32_A_MASK) | (static_cast<u32>(static_cast<float>(v.col >> IM_COL32_A_SHIFT) * a) << IM_COL32_A_SHIFT);
		}
	};

	int first = dl->VtxBuffer.Size;
	city(ImVec2(0.0f, 0.0f), 1.0f, true);
	sink(first);

	dl->AddRectFilled(glass.rect.Min, glass.rect.Max, NIGHT.Pack(1.0f), glass.radius);
	// Keeps clear of the round corners.
	dl->PushClipRect(ImVec2(glass.rect.Min.x + S(5.0f), glass.rect.Min.y + S(5.0f)), ImVec2(glass.rect.Max.x - S(5.0f), glass.rect.Max.y - S(5.0f)), true);
	first = dl->VtxBuffer.Size;
	for (int i = 0; i < BLUR_STEPS; i++)
	{
		const float a = static_cast<float>(i) * 2.399963f, r = S(11.0f) * std::sqrt((static_cast<float>(i) + 0.5f) / BLUR_STEPS);
		city(ImVec2(std::cos(a) * r, std::sin(a) * r), 1.3f / BLUR_STEPS, false);
	}
	sink(first);
	dl->PopClipRect();
}

/// A light which pulls a tail behind it. The path tells where it is at any time.
template <typename Path>
static void DrawTailLight(ImDrawList* dl, const Sheet& S, float t, const Path& path, const Color& color, float alpha)
{
	static constexpr int POINTS = 26;
	std::array<ImVec2, POINTS> points;
	std::array<ImU32, POINTS> cols;
	for (int i = 0; i < POINTS; i++)
	{
		const float u = static_cast<float>(i) / (POINTS - 1);
		points[i] = path(t - (1.0f - u) * 1.15f);
		cols[i] = color.Pack(alpha * 0.8f * u * u);
	}
	DrawThread(dl, points.data(), cols.data(), nullptr, POINTS, S(1.4f), S(1.2f));
	DrawGlow(dl, points[POINTS - 1], S(28.0f), color, 0.75f * alpha);
	dl->AddCircleFilled(points[POINTS - 1], S(3.0f), WHITE.Pack(alpha), 16);
}

//////////////////////////////////////////////////////////////////////////
// Covers
//////////////////////////////////////////////////////////////////////////

static std::shared_ptr<CoverPicture> LoadCoverPicture(const std::string& path)
{
	RGBA8Image image;
	if (!image.LoadFromFile(path.c_str()) || image.GetWidth() < 16 || image.GetHeight() < 16)
		return {};

	std::shared_ptr<CoverPicture> pic = std::make_shared<CoverPicture>();
	pic->width = std::min(COVER_COLUMNS, image.GetWidth());
	pic->height = std::min(COVER_ROWS, image.GetHeight());
	pic->ratio = static_cast<float>(image.GetWidth()) / static_cast<float>(image.GetHeight());
	pic->pixels.reserve(pic->width * pic->height);

	Color strong = {}, average = {};
	float strong_weight = 0.0f;
	for (u32 y = 0; y < pic->height; y++)
	{
		const u32 y0 = y * image.GetHeight() / pic->height, y1 = std::max((y + 1) * image.GetHeight() / pic->height, y0 + 1);
		for (u32 x = 0; x < pic->width; x++)
		{
			const u32 x0 = x * image.GetWidth() / pic->width, x1 = std::max((x + 1) * image.GetWidth() / pic->width, x0 + 1);
			u32 r = 0, g = 0, b = 0;
			for (u32 sy = y0; sy < y1; sy++)
			{
				const u32* row = image.GetRowPixels(sy);
				for (u32 sx = x0; sx < x1; sx++)
				{
					r += row[sx] & 0xff;
					g += (row[sx] >> 8) & 0xff;
					b += (row[sx] >> 16) & 0xff;
				}
			}
			const u32 n = (y1 - y0) * (x1 - x0);
			const Color c = {static_cast<float>(r / n), static_cast<float>(g / n), static_cast<float>(b / n)};
			pic->pixels.push_back(c.Pack(1.0f));

			const float high = std::max({c.r, c.g, c.b}), low = std::min({c.r, c.g, c.b});
			const float weight = (high - low) * (high - low);
			strong = {strong.r + c.r * weight, strong.g + c.g * weight, strong.b + c.b * weight};
			strong_weight += weight;
			average = {average.r + c.r, average.g + c.g, average.b + c.b};
		}
	}

	const float count = static_cast<float>(pic->pixels.size());

	// Threads on a dark background swallow dark covers, so these are brightened first.
	const float mean = std::max(average.Luma() / count, 0.02f);
	if (static constexpr float WANTED = 0.36f; mean < WANTED)
	{
		const float gamma = std::max(std::log(WANTED) / std::log(mean), 0.45f);
		for (u32& px : pic->pixels)
		{
			const Color c = {static_cast<float>(px & 0xff), static_cast<float>((px >> 8) & 0xff), static_cast<float>((px >> 16) & 0xff)};
			const float high = std::max({c.r, c.g, c.b, 1.0f}) / 255.0f;
			px = c.Scale(std::pow(high, gamma) / high).Pack(1.0f);
		}
	}

	Color tint = (strong_weight > count * 300.0f) ? strong.Scale(1.0f / strong_weight) : average.Scale(1.0f / count).Mix(BLUE, 0.35f);
	const float high = std::max({tint.r, tint.g, tint.b, 1.0f});
	pic->tint = tint.Scale(225.0f / high);
	return pic;
}

/// Returns the picture once it's there. Covers are shrunk one at a time on another thread, so the menu never stops for them.
static std::shared_ptr<CoverPicture> GetCoverPicture(const GameList::Entry* entry)
{
	using namespace FullscreenUI;

	const std::string& path = GetGameListCoverPath(entry);
	if (path.empty())
		return {};

	if (const auto it = s_cover_pictures.find(path); it != s_cover_pictures.end())
		return it->second;

	if (s_cover_picture_loading.valid())
	{
		if (s_cover_picture_loading.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
			return {};
		auto [loaded_path, picture] = s_cover_picture_loading.get();
		const bool found = (loaded_path == path);
		s_cover_pictures.insert_or_assign(std::move(loaded_path), picture);
		if (found)
			return picture;
	}

	s_cover_picture_loading = std::async(std::launch::async, [path]() { return std::make_pair(path, LoadCoverPicture(path)); });
	return {};
}

/// Color of the paper in the case: from the cover, or one which always stays the same for the game.
static Color GetCaseColor(const GameList::Entry* entry, const CoverPicture* picture)
{
	static constexpr std::array<Color, 8> COLORS = {Color::Hex(0x2a44a8), Color::Hex(0x8a2a6c), Color::Hex(0x14697a), Color::Hex(0xa8562a),
		Color::Hex(0x8a2222), Color::Hex(0x1f5f96), Color::Hex(0x5a40a8), Color::Hex(0x24704a)};
	if (picture)
		return picture->tint.Mix(Color{picture->tint.Luma() * 255.0f, picture->tint.Luma() * 255.0f, picture->tint.Luma() * 255.0f}, 0.15f).Scale(0.68f);

	u32 hash = 2166136261u;
	for (const char c : entry->title)
		hash = (hash ^ static_cast<u8>(c)) * 16777619u;
	return COLORS[(hash >> 8) % COLORS.size()];
}

static Color GetPlanetColor(const Color& color)
{
	return color.Scale(210.0f / std::max({color.r, color.g, color.b, 1.0f})).Mix(WHITE, 0.12f);
}

void FullscreenUI::ClearCoverPictures()
{
	if (s_cover_picture_loading.valid())
		s_cover_picture_loading.get();
	s_cover_pictures.clear();
}

//////////////////////////////////////////////////////////////////////////
// Background
//////////////////////////////////////////////////////////////////////////

bool FullscreenUI::AreWavesEnabled()
{
	return Host::GetBaseBoolSettingValue("UI", "FullscreenUIWaves", true);
}

WaveLook FullscreenUI::GetWaveLook()
{
	return static_cast<WaveLook>(std::clamp(Host::GetBaseIntSettingValue("UI", "FullscreenUIWaveLook", static_cast<s32>(WaveLook::Picture)), 0, 2));
}

/// The glass panel with the games
static ImRect GetPanelRect(const Sheet& S, WaveLook look)
{
	const float left = (look == WaveLook::Picture) ? 700.0f : 32.0f;
	return ImRect(S(left, 82.0f), S(left + 548.0f, (look == WaveLook::Towers) ? 540.0f : 642.0f));
}

/// Waves, and what else moves behind the menu.
static void DrawWaves(ImDrawList* dl)
{
	using namespace FullscreenUI;

	const bool cases = (s_current_main_window == MainWindowType::GameList && s_game_list_view == GameListView::Cases);
	const WaveLook look = GetWaveLook();
	const Sheet S;
	const ImVec2 size = ImGui::GetIO().DisplaySize;
	const float t = 40.0f + static_cast<float>(ImGui::GetTime());

	// Behind the games the waves take the color of the selected one, everywhere else they're blue.
	static Color s_tint = BLUE;
	static int s_tint_frame = -1; // it can be drawn twice in a frame
	if (std::exchange(s_tint_frame, ImGui::GetFrameCount()) != ImGui::GetFrameCount())
		s_tint = s_tint.Mix(cases ? s_wave_tint : BLUE, 1.0f - std::exp(-ImGui::GetIO().DeltaTime * 4.0f));
	const std::array<Color, 3> palette = (look == WaveLook::Towers) ?
	                                         std::array<Color, 3>{Color::Hex(0x2f6bff), Color::Hex(0x4fd8ff), Color::Hex(0x5ff0c8)} :
	                                         std::array<Color, 3>{s_tint, s_tint.Mix(Color::Hex(0xe6f3ff), 0.75f), s_tint.Mix(Color::Hex(0x6f9bff), 0.7f)};
	const std::array<Glass, 1> glass = {{{GetPanelRect(S, look), S(16.0f)}}};

	dl->AddRectFilled(ImVec2(0.0f, 0.0f), size, NIGHT.Pack(1.0f));
	if (look == WaveLook::Towers)
		DrawTowers(dl, S, t, cases ? glass[0] : Glass{ImRect(0.0f, 0.0f, 0.0f, 0.0f), 0.0f});
	const float reach = std::max(size.x, size.y);
	DrawGlow(dl, ImVec2(size.x * (0.27f + 0.05f * std::sin(0.055f * t)), size.y * (0.42f + 0.06f * std::cos(0.035f * t))), 0.50f * reach, palette[0], 0.26f);
	DrawGlow(dl, ImVec2(size.x * (0.80f + 0.06f * std::cos(0.045f * t)), size.y * (0.70f + 0.08f * std::sin(0.065f * t))), 0.52f * reach, palette[2], 0.15f);

	for (int r = 0; r < 3; r++)
		DrawRibbon(dl, size, t, r, palette, (look == WaveLook::Towers) ? 2.6f : 1.5f, cases ? std::span<const Glass>(glass) : std::span<const Glass>(),
			(look == WaveLook::Towers) ? 1.6f : 1.0f);

	// Calm edges at the top and bottom, where the text is.
	const ImU32 clear = NIGHT.Pack(0.0f), top = NIGHT.Pack(0.85f), bottom = NIGHT.Pack(0.92f);
	dl->AddRectFilledMultiColor(ImVec2(0.0f, 0.0f), ImVec2(size.x, size.y * 0.14f), top, top, clear, clear);
	dl->AddRectFilledMultiColor(ImVec2(0.0f, size.y * 0.72f), size, clear, clear, bottom, bottom);
}

bool FullscreenUI::UsesWaveColorsInGame()
{
	return VMManager::HasValidVM() && !(s_custom_background_enabled && s_custom_background_texture) && AreWavesEnabled();
}

void FullscreenUI::DrawWavePauseBackground(ImDrawList* dl, float header_height)
{
	const ImVec2 size = ImGui::GetIO().DisplaySize;
	const Color edge = (GetWaveLook() == WaveLook::Towers) ? TOWERS_EDGE : Color::Hex(0x7fb0ff);

	// Darker behind the list, clear where the game is.
	const Color shade = Color::Hex(0x0a1a48);
	const ImU32 dark = shade.Pack(0.80f), clear = shade.Pack(0.0f);
	dl->AddRectFilledMultiColor(ImVec2(0.0f, header_height), ImVec2(size.x * 0.6f, size.y), dark, clear, clear, dark);

	// Light along the header, brightest above the list.
	const ImU32 bright = edge.Pack(0.90f), faint = edge.Pack(0.12f);
	const float line = std::max(1.0f, ImGuiFullscreen::LayoutScale(2.0f));
	dl->AddRectFilledMultiColor(ImVec2(0.0f, header_height - line), ImVec2(size.x, header_height), bright, faint, faint, bright);
}

//////////////////////////////////////////////////////////////////////////
// Startup
//////////////////////////////////////////////////////////////////////////

namespace
{
	/// When things happen, in seconds. These are for when there's no sound.
	struct StartupTimes
	{
		float smoke = 0.20f; ///< silk in the shape of the letters shows up
		float name = 0.95f; ///< it has become the name
		float leave = 2.40f; ///< the name comes apart, and the menu shows up
		float end = 2.95f;
	};
	constexpr float STARTUP_WAIT = 1.0f; ///< longest time the sound may take to get ready

	constexpr int STROKE_POINTS = 72;
	constexpr float LETTER_HEIGHT = 128.0f;
	constexpr float LETTER_THICKNESS = 19.0f;

	/// Middle line of one stroke of a letter, on the sheet.
	struct Stroke
	{
		std::array<ImVec2, STROKE_POINTS> points;
		int letter;
	};
} // namespace

/// Rounds the corners of a line, and splits it into equally long pieces.
static Stroke MakeStroke(int letter, float left, std::span<const ImVec2> corners)
{
	static constexpr float ROUNDING = 0.24f;
	std::vector<ImVec2> line = {corners.front()};
	for (size_t i = 1; i + 1 < corners.size(); i++)
	{
		const ImVec2 to_prev = corners[i - 1] - corners[i], to_next = corners[i + 1] - corners[i];
		const float prev_length = std::sqrt(ImLengthSqr(to_prev)), next_length = std::sqrt(ImLengthSqr(to_next));
		const float r = std::min({ROUNDING, prev_length * 0.5f, next_length * 0.5f});
		const ImVec2 from = corners[i] + to_prev * (r / prev_length), to = corners[i] + to_next * (r / next_length);
		for (int k = 0; k <= 12; k++)
			line.push_back(ImBezierQuadraticCalc(from, corners[i], to, static_cast<float>(k) / 12.0f));
	}
	line.push_back(corners.back());

	float length = 0.0f;
	for (size_t i = 1; i < line.size(); i++)
		length += std::sqrt(ImLengthSqr(line[i] - line[i - 1]));

	Stroke stroke;
	stroke.letter = letter;
	size_t piece = 1;
	float before = 0.0f;
	for (int i = 0; i < STROKE_POINTS; i++)
	{
		const float at = length * static_cast<float>(i) / static_cast<float>(STROKE_POINTS - 1);
		float piece_length = std::sqrt(ImLengthSqr(line[piece] - line[piece - 1]));
		while (piece + 1 < line.size() && before + piece_length < at)
		{
			before += piece_length;
			piece++;
			piece_length = std::sqrt(ImLengthSqr(line[piece] - line[piece - 1]));
		}
		const ImVec2 p = ImLerp(line[piece - 1], line[piece], (piece_length > 0.0f) ? std::min((at - before) / piece_length, 1.0f) : 0.0f);
		stroke.points[i] = ImVec2(left + p.x * LETTER_HEIGHT, (p.y - 0.5f) * LETTER_HEIGHT);
	}
	return stroke;
}

/// PCSX2, around the middle of the screen
static const std::vector<Stroke>& GetNameStrokes()
{
	static const std::vector<Stroke> s_strokes = []() {
		static constexpr float W = 0.64f, GAP = 0.29f;
		// The X reaches out on both sides, so it gets more room.
		static constexpr std::array<float, 5> ROOM = {0.0f, 0.0f, 0.0f, 0.09f, 0.18f};
		const auto left = [](int letter) {
			return (static_cast<float>(letter) * (W + GAP) + ROOM[letter] - (5.0f * W + 4.0f * GAP + ROOM.back()) * 0.5f) * LETTER_HEIGHT;
		};
		std::vector<Stroke> strokes;
		const auto add = [&](int letter, std::initializer_list<ImVec2> corners) { strokes.push_back(MakeStroke(letter, left(letter), corners)); };
		add(0, {{0.0f, 1.07f}, {0.0f, 0.0f}, {W, 0.0f}, {W, 0.60f}, {0.17f, 0.60f}});
		add(1, {{W, 0.0f}, {0.0f, 0.0f}, {0.0f, 1.0f}, {W, 1.0f}});
		add(2, {{W, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.5f}, {W, 0.5f}, {W, 1.0f}, {0.0f, 1.0f}});
		add(3, {{-0.05f, -0.15f}, {W + 0.05f, 1.15f}});
		add(3, {{W + 0.05f, -0.15f}, {-0.05f, 1.15f}});
		add(4, {{0.0f, 0.0f}, {W, 0.0f}, {W, 0.5f}, {0.0f, 0.5f}, {0.0f, 1.0f}, {W + 0.04f, 1.0f}});
		return strokes;
	}();
	return s_strokes;
}

/// One stroke made of silk. Loose is 1 when it's blown apart, and 0 when the threads lie next to each other and fill the letter.
static void DrawSilkStroke(ImDrawList* dl, const Sheet& S, const Stroke& stroke, float t, float loose, float alpha)
{
	static constexpr int THREADS = 20;
	const float l = static_cast<float>(stroke.letter);

	std::array<ImVec2, STROKE_POINTS> middle, points;
	std::array<ImVec2, STROKE_POINTS> across;
	std::array<ImU32, STROKE_POINTS> colors;
	std::array<Color, STROKE_POINTS> tints;
	for (int i = 0; i < STROKE_POINTS; i++)
	{
		const float x = stroke.points[i].x / LETTER_HEIGHT, y = stroke.points[i].y / LETTER_HEIGHT;
		const float bend_x = 0.30f * std::sin(3.3f * y + 2.1f * l + 1.9f * t) + 0.10f * std::sin(7.0f * y - 3.0f * t + l);
		const float bend_y = 0.34f * std::sin(2.2f * x + 1.4f * l - 1.6f * t) + 0.12f * std::sin(6.0f * x + 2.6f * t);
		middle[i] = ImVec2(x * (1.0f + 0.30f * loose) + bend_x * loose, y * (1.0f + 0.75f * loose) + bend_y * loose) * LETTER_HEIGHT;
		// Violet at both ends of the name, pale blue in the middle
		tints[i] = Color::Hex(0xa9dcf2).Mix(Color::Hex(0x6d58ff), Smooth((std::abs(x) - 0.5f) / 1.3f)).Mix(WHITE, 1.0f - Smooth(loose * 2.5f));
	}
	for (int i = 0; i < STROKE_POINTS; i++)
	{
		const ImVec2 along = middle[std::min(i + 1, STROKE_POINTS - 1)] - middle[std::max(i - 1, 0)];
		const float inv = ImInvLength(along, 0.0f);
		across[i] = ImVec2(-along.y * inv, along.x * inv);
	}

	// Soft light underneath
	for (int i = 0; i < STROKE_POINTS; i++)
	{
		points[i] = S(640.0f + middle[i].x, 400.0f + middle[i].y);
		const float u = static_cast<float>(i) / static_cast<float>(STROKE_POINTS - 1);
		colors[i] = tints[i].Pack(alpha * 0.30f * Smooth(u * 8.0f) * Smooth((1.0f - u) * 8.0f));
	}
	DrawThread(dl, points.data(), colors.data(), nullptr, STROKE_POINTS, 0.0f, S(LETTER_THICKNESS * (0.9f + 1.5f * loose)));

	const float core = S(LETTER_THICKNESS * 0.5f / static_cast<float>(THREADS));
	for (int k = 0; k < THREADS; k++)
	{
		const float s = 2.0f * (static_cast<float>(k) + 0.5f) / static_cast<float>(THREADS) - 1.0f;
		const float edge_light = 0.40f + 0.60f * s * s;
		for (int i = 0; i < STROKE_POINTS; i++)
		{
			const float u = static_cast<float>(i) / static_cast<float>(STROKE_POINTS - 1);
			const float twist = std::cos(loose * (4.5f * u + 0.9f * l + 1.3f * t));
			const float spread = LETTER_THICKNESS * 0.5f * (1.0f + loose * (2.2f + 2.0f * std::sin(5.0f * u + 1.7f * l)));
			const ImVec2 p = middle[i] + across[i] * (s * spread * twist);
			points[i] = S(640.0f + p.x, 400.0f + p.y);
			const float ends = 1.0f - loose * (1.0f - Smooth(u * 6.0f) * Smooth((1.0f - u) * 6.0f));
			colors[i] = tints[i].Pack(alpha * ends * (edge_light + (1.0f - edge_light) * (1.0f - loose)));
		}
		DrawThread(dl, points.data(), colors.data(), nullptr, STROKE_POINTS, core * (0.7f + 0.3f * (1.0f - loose)), 0.8f);
	}
}

static StartupTimes s_startup_times;

bool FullscreenUI::IsStartupCovering()
{
	return s_startup_state == StartupState::Playing && s_startup_time < s_startup_times.leave;
}

/// Moves the animation on. With a sound, it follows what can be heard.
static void AdvanceStartup(float& time, float& waited, bool& moving, float& delay)
{
	const float delta = ImGui::GetIO().DeltaTime;
	if (!moving)
	{
		// Loading makes the first frames uneven, that would be noticed with a sound.
		waited += std::min(delta, 0.05f);
		if (waited < STARTUP_WAIT && (StartupSound::IsLoading() || (StartupSound::GetShape() && ImGui::GetFrameCount() < 8)))
			return;

		// Steam shows its own loading screen on top for a while.
		waited = STARTUP_WAIT;
		delay -= delta;
		if (delay > 0.0f)
			return;

		if (const StartupSound::Shape* shape = StartupSound::GetShape())
		{
			// The silk swells with the sound, and has become the name shortly after the loudest moment.
			s_startup_times.smoke = shape->onset;
			s_startup_times.name = std::max(shape->loudest + 0.14f, shape->onset + 0.35f);
			s_startup_times.leave = s_startup_times.name + 1.45f;
			s_startup_times.end = s_startup_times.leave + 0.55f;
			StartupSound::Play();
		}
		moving = true;
		waited = 0.0f;
	}

	if (!StartupSound::GetShape())
	{
		// Slow frames shouldn't use up the animation.
		time += std::min(delta, 0.05f);
		return;
	}

	const std::optional<float> heard = StartupSound::GetTime();
	if (!heard.has_value() && time == 0.0f && (waited += std::min(delta, 0.05f)) < STARTUP_WAIT)
		return;

	time += delta;
	if (heard.has_value())
	{
		const float late = heard.value() - time;
		time += (std::abs(late) > 0.08f) ? std::max(late, 0.0f) : std::max(late * 0.25f, -0.5f * delta);
	}
}

std::string FullscreenUI::GetStartupSoundPath()
{
	std::string path = Host::GetBaseStringSettingValue("UI", "FullscreenUIStartupSound");
	if (!path.empty() && !Path::IsAbsolute(path))
		path = Path::Combine(EmuFolders::DataRoot, path);
	return path;
}

void FullscreenUI::UpdateStartup()
{
	const bool in_menu = VMManager::GetState() == VMState::Shutdown;
	if (s_startup_state == StartupState::Waiting && s_current_main_window != MainWindowType::None)
	{
		// Only for the menu, someone who starts a game directly wants to see that.
		const bool play = in_menu && Host::GetBaseBoolSettingValue("UI", "FullscreenUIStartup", true);
		s_startup_state = play ? StartupState::Playing : StartupState::Done;
		s_startup_delay = Host::GetBaseFloatSettingValue("UI", "FullscreenUIStartupDelay", STARTUP_DELAY);
		if (std::string sound = GetStartupSoundPath(); play && !sound.empty())
			StartupSound::Load(std::move(sound), false);
	}
	else if (s_startup_state == StartupState::Playing)
	{
		// Not the sticks, a worn out one would always skip it.
		bool skip = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
		for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_GamepadLStickLeft && !skip; key++)
			skip = ImGui::IsKeyPressed(static_cast<ImGuiKey>(key), false);

		const bool was_covering = IsStartupCovering();
		if (skip && was_covering)
		{
			StartupSound::FadeOut();
			s_startup_skipped = true;
			s_startup_time = s_startup_times.leave;
		}
		else if (s_startup_skipped)
		{
			s_startup_time += std::min(ImGui::GetIO().DeltaTime, 0.05f);
		}
		else
		{
			AdvanceStartup(s_startup_time, s_startup_waited, s_startup_moving, s_startup_delay);
		}
		if (was_covering && !IsStartupCovering())
			s_wave_shown_path.clear(); // shows the selected game coming in

		// Messages are more important, and so is a game.
		const bool interrupted = !in_menu || AreAnyDialogsOpen() || ImGuiFullscreen::IsMessageBoxDialogOpen() || ImGuiFullscreen::IsInputDialogOpen();
		if (interrupted)
			StartupSound::FadeOut();
		if (interrupted || s_startup_time >= s_startup_times.end)
			s_startup_state = StartupState::Done;
	}

	// The press which skipped it shouldn't do anything in the menu. A touch only counts there when it ends.
	const bool touching = ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseReleased(ImGuiMouseButton_Left);
	s_startup_blocks_input = s_startup_state == StartupState::Playing || (s_startup_blocks_input && touching);
}

void FullscreenUI::DrawStartup()
{
	if (s_startup_state != StartupState::Playing)
		return;

	const float t = s_startup_time;
	const auto& [smoke, named, leaves, end] = s_startup_times;
	const float forming = named - smoke;
	const Sheet S;
	const ImVec2 size = ImGui::GetIO().DisplaySize;
	ImDrawList* dl = ImGui::GetForegroundDrawList();

	const float leave = Smooth((t - leaves) / (end - leaves));
	dl->AddRectFilled(ImVec2(0.0f, 0.0f), size, IM_COL32(0, 0, 0, static_cast<int>(255.0f * (1.0f - leave))));

	const float name = Smooth((t - named + 0.16f) / 0.20f) * (1.0f - Smooth((t - leaves) / 0.14f));
	const float gather = std::clamp((t - smoke) / forming, 0.0f, 1.0f);
	const float loose = (t < leaves) ? 1.0f - gather * gather * (1.6f - 0.6f * gather) : 0.55f * leave;
	const float silk = (t < leaves) ? Smooth((t - smoke) / (0.53f * forming)) * (1.0f - Smooth((t - named) / 0.12f)) : 1.0f - leave;

	const float flash = Smooth((t - named + 0.25f) / 0.25f) * (1.0f - Smooth((t - named) / 0.9f));
	const StartupSound::Shape* sound = s_startup_skipped ? nullptr : StartupSound::GetShape();
	const float glow = sound ? sound->LoudnessAt(t) : flash;
	DrawGlow(dl, S(640.0f, 400.0f), S(430.0f), Color::Hex(0x5a5cff), (sound ? 0.26f : 0.20f) * glow + 0.05f * silk);

	// The slanted ends of the X are cut off straight. Loose silk goes past that.
	const float reach = (LETTER_HEIGHT + LETTER_THICKNESS) * 0.5f;
	const auto clip = [&](float extra) {
		dl->PushClipRect(ImVec2(0.0f, std::floor(S(0.0f, 400.0f - reach - extra).y)), ImVec2(size.x, std::ceil(S(0.0f, 400.0f + reach + extra).y)));
	};
	const std::vector<Stroke>& strokes = GetNameStrokes();
	if (silk > 0.0f && (gather < 1.0f || leave > 0.0f || t < named + 0.12f))
	{
		clip(loose * 800.0f);
		for (const Stroke& stroke : strokes)
			DrawSilkStroke(dl, S, stroke, t, loose, silk * 0.75f);
		dl->PopClipRect();
	}
	if (name > 0.0f)
	{
		const float blur = S(12.0f) * (1.0f - Smooth((t - named + 0.10f) / 0.16f)) + 0.8f;
		std::array<ImVec2, STROKE_POINTS> points;
		std::array<ImU32, STROKE_POINTS> colors;
		colors.fill(WHITE.Pack(name));
		clip(0.0f);
		for (const Stroke& stroke : strokes)
		{
			for (int i = 0; i < STROKE_POINTS; i++)
				points[i] = S(640.0f + stroke.points[i].x, 400.0f + stroke.points[i].y);
			DrawThread(dl, points.data(), colors.data(), nullptr, STROKE_POINTS, S(LETTER_THICKNESS * 0.5f) - 0.4f, blur);
		}
		dl->PopClipRect();
	}
}

//////////////////////////////////////////////////////////////////////////
// Startup sound
//////////////////////////////////////////////////////////////////////////

static void FullscreenUI::ChooseStartupSound()
{
	const char* const home = std::getenv("HOME");
	OpenFileSelector(
		FSUI_ICONSTR(ICON_FA_MUSIC, "Choose A Sound"), false,
		[](const std::string& path) {
			if (!path.empty())
				SetStartupSound(path);
			CloseFileSelector(); // last, the path is gone after this
		},
		{"*.mp3", "*.MP3", "*.wav", "*.WAV"}, home ? Path::Combine(home, "Downloads") : std::string());
}

void FullscreenUI::DrawStartupSoundSetting(SettingsInterface* bsi)
{
	const std::string title = FSUI_ICONSTR(ICON_FA_MUSIC, "Startup Sound");
	const std::string current = bsi->GetStringValue("UI", "FullscreenUIStartupSound", "");
	const std::string shown = current.empty() ? std::string(FSUI_STR("None")) : std::string(Path::GetFileName(current));
	if (!MenuButtonWithValue(title.c_str(), FSUI_CSTR("Plays a sound of yours (MP3 or WAV) with the startup animation, which moves to it."),
			shown.c_str(), bsi->GetBoolValue("UI", "FullscreenUIStartup", true)))
	{
		return;
	}
	if (current.empty())
	{
		ChooseStartupSound();
		return;
	}

	ImGuiFullscreen::ChoiceDialogOptions options;
	options.emplace_back(FSUI_ICONSTR(ICON_FA_VOLUME_HIGH, "Listen To It"), false);
	options.emplace_back(FSUI_ICONSTR(ICON_FA_FILE, "Choose Another Sound"), false);
	options.emplace_back(FSUI_ICONSTR(ICON_FA_XMARK, "No Sound"), false);
	OpenChoiceDialog(title, false, std::move(options), [](s32 index, const std::string&, bool) {
		CloseChoiceDialog();
		if (index == 0)
		{
			StartupSound::Load(GetStartupSoundPath(), true);
		}
		else if (index == 1)
		{
			ChooseStartupSound();
		}
		else if (index == 2)
		{
			StartupSound::Stop();
			auto lock = Host::GetSettingsLock();
			SettingsInterface* bsi = GetEditingSettingsInterface(false);
			bsi->DeleteValue("UI", "FullscreenUIStartupSound");
			SetSettingsChanged(bsi);
		}
	});
}

/// Keeps a copy, so that it still works when the downloads are cleaned up.
static void FullscreenUI::SetStartupSound(const std::string& path)
{
	if (!StartupSound::CanPlay(path))
	{
		ShowToast(std::string(), fmt::format(FSUI_FSTR("{} can't be played."), Path::GetFileName(path)));
		return;
	}

	const std::string folder = Path::Combine(EmuFolders::UserResources, "startup");
	std::string chosen = Path::Combine(folder, Path::GetFileName(path));
	if (chosen != path && (!FileSystem::EnsureDirectoryExists(folder.c_str(), false) || !FileSystem::CopyFilePath(path.c_str(), chosen.c_str(), true)))
		chosen = path;

	{
		auto lock = Host::GetSettingsLock();
		SettingsInterface* bsi = GetEditingSettingsInterface(false);
		bsi->SetStringValue("UI", "FullscreenUIStartupSound", Path::MakeRelative(chosen, EmuFolders::DataRoot).c_str());
		SetSettingsChanged(bsi);
	}
	StartupSound::Load(std::move(chosen), true);
}

//////////////////////////////////////////////////////////////////////////
// Games as a pile of cases
//////////////////////////////////////////////////////////////////////////

static PlayState GetPlayState(const GameList::Entry* entry)
{
	if (entry->compatibility_rating >= GameList::CompatibilityRating::Nothing && entry->compatibility_rating <= GameList::CompatibilityRating::InGame)
		return PlayState::Trouble;
	if (entry->last_played_time == 0)
		return PlayState::New;
	return (std::time(nullptr) - entry->last_played_time <= FullscreenUI::LATELY_SECONDS) ? PlayState::Lately : PlayState::Before;
}

/// Label at the end of the case, and whether it's blue like the discs of the first PlayStation.
static const char* GetDiscLabel(const GameList::Entry* entry)
{
	if (entry->type == GameList::EntryType::ELF)
		return "APP";
	return (entry->type == GameList::EntryType::PS1Disc) ? "PS1" : "PS2";
}

static ImVec2 TextSize(float size, std::string_view text)
{
	return g_large_font.first->CalcTextSizeA(size, FLT_MAX, 0.0f, text.data(), text.data() + text.size());
}

/// Text which is centered on a line, whatever its size.
static void TextOnLine(ImDrawList* dl, float size, float x, float middle, ImU32 color, std::string_view text)
{
	dl->AddText(g_large_font.first, size, ImVec2(std::floor(x), std::floor(middle - TextSize(size, text).y * 0.5f)), color, text.data(),
		text.data() + text.size());
}

static std::string FitText(float size, std::string_view text, float width)
{
	const std::string_view trimmed = FullscreenUI::TrimString(std::make_pair(g_large_font.first, size), text, width);
	return (trimmed.size() == text.size()) ? std::string(text) : fmt::format("{}{}", trimmed, FullscreenUI::g_ellipsis);
}

static std::string GetClockText()
{
	const std::time_t clock = std::time(nullptr);
	std::tm local = {};
#ifdef _MSC_VER
	localtime_s(&local, &clock);
#else
	localtime_r(&clock, &local);
#endif
	return fmt::format("{:02}:{:02}", local.tm_hour, local.tm_min);
}

/// Makes what's drawn see-through, depending on where it is.
template <typename Alpha, typename Draw>
static void DrawFading(ImDrawList* dl, const Alpha& alpha_at, const Draw& draw)
{
	const int first = dl->VtxBuffer.Size;
	draw();
	for (int i = first; i < dl->VtxBuffer.Size; i++)
	{
		ImDrawVert& v = dl->VtxBuffer[i];
		const float alpha = std::clamp(alpha_at(v.pos), 0.0f, 1.0f);
		v.col = (v.col & ~IM_COL32_A_MASK) | (static_cast<u32>(static_cast<float>(v.col >> IM_COL32_A_SHIFT) * alpha) << IM_COL32_A_SHIFT);
	}
}

/// Dark glass, lit from below in the color of the game. The selected one has more light, a frame and the cover behind it, all of them as strong as the given value.
static void DrawCase(ImDrawList* dl, const Sheet& S, float x, float y, const GameList::Entry* entry, float light, bool lights)
{
	using namespace FullscreenUI;

	static constexpr float RADIUS = 8.0f, MIDDLE = CASE_HEIGHT * 0.5f, COVER_ALPHA = 0.38f;
	const std::shared_ptr<CoverPicture> picture = GetCoverPicture(entry);
	const Color paper = GetCaseColor(entry, picture.get());
	const Color glow = paper.Scale(184.0f / std::max({paper.r, paper.g, paper.b, 1.0f})), bright = GetPlanetColor(paper).Mix(WHITE, 0.35f);
	const Color state = lights ? s_play_states[static_cast<size_t>(GetPlayState(entry))].color : TOWERS_EDGE;

	const ImVec2 min = S(x, y), max = S(x + CASE_WIDTH, y + CASE_HEIGHT);
	const float width = max.x - min.x, height = max.y - min.y, center = (min.x + max.x) * 0.5f;
	if (light > 0.0f)
	{
		for (int i = 6; i >= 1; i--)
		{
			const float grow = S(static_cast<float>(i) * 3.2f);
			dl->AddRect(ImVec2(min.x - grow * 0.5f, min.y - grow * 0.5f), ImVec2(max.x + grow * 0.5f, max.y + grow * 0.5f), state.Pack(0.055f * light), S(RADIUS) + grow * 0.5f, grow);
		}
	}

	dl->AddRectFilled(min, max, Color::Hex(0x090d18).Pack(0.60f), S(RADIUS));
	const auto state_it = s_cases_out.find(entry->path);
	const float cover_alpha = light * ((state_it != s_cases_out.end()) ? state_it->second.cover : 0.0f);
	if (GSTexture* const cover = (cover_alpha > 0.0f) ? GetGameListCover(entry) : nullptr)
	{
		// As wide as the case, from a bit above the middle.
		const float share = std::min((height / width) * static_cast<float>(cover->GetWidth()) / static_cast<float>(cover->GetHeight()), 1.0f);
		const float top = (1.0f - share) * 0.36f;
		dl->AddImageRounded(reinterpret_cast<ImTextureID>(cover->GetNativeHandle()), min, max, ImVec2(0.0f, top), ImVec2(1.0f, top + share), WHITE.Pack(COVER_ALPHA * cover_alpha), S(RADIUS));
	}
	if (light > 0.0f)
	{
		DrawFading(dl, [&](const ImVec2& p) { return light * (0.80f - 0.67f * (p.x - min.x) / width); }, [&]() { dl->AddRectFilled(min, max, Color::Hex(0x070a14).Pack(1.0f), S(RADIUS)); });
	}
	DrawFading(dl, [&](const ImVec2& p) { return 1.0f - (p.y - min.y) / height; }, [&]() { dl->AddRectFilled(min, max, WHITE.Pack(0.075f), S(RADIUS)); });
	dl->AddRect(min, max, WHITE.Pack(0.09f), S(RADIUS), std::max(1.0f, S(1.0f)));

	// The light
	ImGuiFullscreen::DrawLightFromBelow(dl, ImVec2(min.x + S(1.0f), min.y), ImVec2(max.x - S(1.0f), max.y - S(0.5f)), ImVec2(center, min.y + height * (1.12f + 0.02f * light)),
		ImVec2(S(230.0f + 50.0f * light), S(34.0f + 16.0f * light)), bright.Pack(1.0f), glow.Pack(0.70f + 0.15f * light), 0.45f, S(RADIUS));
	const float line_top = max.y - std::max(1.0f, S(1.5f));
	const std::array<float, 4> line_x = {min.x + S(RADIUS), min.x + width * 0.3f, min.x + width * 0.7f, max.x - S(RADIUS)};
	for (size_t i = 0; i < 3; i++)
	{
		const ImU32 from = bright.Pack((i == 0) ? 0.0f : 1.0f), to = bright.Pack((i == 2) ? 0.0f : 1.0f);
		dl->AddRectFilledMultiColor(ImVec2(line_x[i], line_top), ImVec2(line_x[i + 1], max.y), from, to, to, from);
	}

	const float middle = S(0.0f, y + MIDDLE).y;
	const auto text = [&](float size, float left, const Color& color, std::string_view str) {
		for (const float offset : {S(2.0f), S(1.0f)})
			TextOnLine(dl, size, left, middle + offset, IM_COL32(0, 0, 0, 90), str);
		TextOnLine(dl, size, left, middle, color.Pack(1.0f), str);
	};

	const char* const label = GetDiscLabel(entry);
	text(S(15.0f), S(x + 38.0f, 0.0f).x - TextSize(S(15.0f), label).x * 0.5f, bright, label);

	// Small signs at the other end, then the light which says how far the game is
	float end = x + CASE_WIDTH - 15.0f;
	if (lights)
	{
		end = x + CASE_WIDTH - 25.0f;
		DrawGlow(dl, S(end, y + MIDDLE), S(13.0f), state, 0.8f);
		dl->AddCircleFilled(S(end, y + MIDDLE), S(4.8f), state.Mix(WHITE, 0.55f).Pack(1.0f), 24);
		end -= 14.0f;
	}
	const auto sign = [&](const char* icon) {
		end -= 22.0f;
		text(S(17.0f), S(end, 0.0f).x, WHITE, icon);
	};
	if (s_show_favorite_icons && entry->is_favorite)
		sign(ICON_PF_STAR);
	if (s_show_custom_settings_icons && entry->has_custom_settings)
		sign(ICON_FA_GEAR);

	const float title_x = x + 83.0f;
	const std::string& title = entry->GetTitle(s_prefer_english_titles);
	const float room = S(end - title_x - 8.0f);
	float title_size = S(21.0f);
	if (const float title_width = TextSize(title_size, title).x; title_width > room)
		title_size = std::max(title_size * room / title_width * 0.985f, S(16.0f));
	text(title_size, S(title_x, 0.0f).x, WHITE, FitText(title_size, title, room));

	if (light > 0.0f)
		dl->AddRect(S(x - 1.0f, y - 1.0f), S(x + CASE_WIDTH + 1.0f, y + CASE_HEIGHT + 1.0f), state.Pack(light), S(RADIUS + 1.0f), S(1.6f));
}

/// A case which grows and shrinks. The text is always drawn at one of two sizes, each new one would have to be made first.
static void DrawGrownCase(ImDrawList* dl, const Sheet& S, float x, float y, float size, const GameList::Entry* entry, float light, bool lights)
{
	using namespace FullscreenUI;

	if (size <= 1.0f)
	{
		DrawCase(dl, S, x, y, entry, light, lights);
		return;
	}

	// As big as it gets, then smaller again until it's there.
	const ImVec2 corner = S(x, y);
	Sheet big = S;
	big.scale = S.scale * (1.0f + CASE_GROWS);
	big.origin = ImVec2(corner.x - x * big.scale, corner.y - y * big.scale);
	const float shrink = size / (1.0f + CASE_GROWS);
	DrawMapped(dl, 1.0f, [&](const ImVec2& p) { return ImVec2(corner.x + (p.x - corner.x) * shrink, corner.y + (p.y - corner.y) * shrink); }, [&]() { DrawCase(dl, big, x, y, entry, light, lights); });
}

/// Button with the glyph of the controller in front, in the color it has here. Returns its left edge.
static bool DrawPill(ImDrawList* dl, const Sheet& S, float* right, float middle, float height, float text_size, const char* glyph, const Color& glyph_color,
	const char* text, const Color& edge, float edge_alpha, const Color& fill, float fill_alpha, bool clickable)
{
	const float glyph_size = S(text_size * 1.25f);
	const float width = S(18.0f) + TextSize(glyph_size, glyph).x + S(10.0f) + TextSize(S(text_size), text).x + S(20.0f);
	const ImVec2 max(S(*right, 0.0f).x, S(0.0f, middle + height * 0.5f).y);
	const ImVec2 min(max.x - width, S(0.0f, middle - height * 0.5f).y);
	const float line = S(0.0f, middle).y;
	dl->AddRectFilled(min, max, PANEL.Pack(0.72f), S(12.0f));
	dl->AddRectFilled(min, max, fill.Pack(fill_alpha), S(12.0f));
	dl->AddRect(min, max, edge.Pack(edge_alpha), S(12.0f), S(edge_alpha > 0.5f ? 2.0f : 1.0f));
	TextOnLine(dl, glyph_size, min.x + S(16.0f), line, glyph_color.Pack(1.0f), glyph);
	TextOnLine(dl, S(text_size), min.x + S(18.0f) + TextSize(glyph_size, glyph).x + S(10.0f), line, WHITE.Pack(1.0f), text);
	*right -= (width / S.scale) + 12.0f;
	return clickable && ImGui::IsMouseHoveringRect(min, max, false) && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
}

/// One half of an opened case: black plastic with a lit edge.
static void DrawCaseHalf(ImDrawList* dl, const Sheet& S, float x, float y, float w, float h)
{
	dl->AddRectFilled(S(x, y), S(x + w, y + h), Color::Hex(0x0a0b0f).Pack(1.0f), S(10.0f));
	dl->AddRectFilled(S(x + 7.0f, y + 7.0f), S(x + w - 7.0f, y + h - 7.0f), Color::Hex(0x1a1d25).Pack(1.0f), S(4.0f));
	dl->AddRect(S(x + 8.0f, y + 8.0f), S(x + w - 8.0f, y + h - 8.0f), Color::Hex(0x343a48).Pack(1.0f), S(4.0f), S(2.0f));
	dl->AddRect(S(x + 0.5f, y + 0.5f), S(x + w - 0.5f, y + h - 0.5f), Color::Hex(0x4a5060).Pack(1.0f), S(10.0f), S(1.2f));
}

static void DrawCaseSpine(ImDrawList* dl, const Sheet& S, float x, float y, float h)
{
	dl->AddRectFilled(S(x, y), S(x + 16.0f, y + h), Color::Hex(0x0a0b0f).Pack(1.0f));
	dl->AddRectFilled(S(x, y), S(x + 2.0f, y + h), Color::Hex(0x343a48).Pack(1.0f));
	dl->AddRectFilled(S(x + 14.0f, y), S(x + 16.0f, y + h), Color::Hex(0x343a48).Pack(1.0f));
}

/// The printed sheet in the case. It's cut into small pieces, because it's going to be tilted.
static void DrawSheet(ImDrawList* dl, const Sheet& S, float x, float y, float w, float h, const GameList::Entry* entry, GSTexture* cover, const Color& paper,
	bool has_cover, float t)
{
	if (cover && cover->GetHeight() > 0)
	{
		static constexpr u32 PIECES = 14;
		const float ratio = (static_cast<float>(cover->GetWidth()) / static_cast<float>(cover->GetHeight())) / (w / h);
		const ImVec2 use(std::min(1.0f, 1.0f / ratio), std::min(1.0f, ratio));
		dl->PushTexture(ImTextureRef(reinterpret_cast<ImTextureID>(cover->GetNativeHandle())));
		dl->PrimReserve(PIECES * PIECES * 6, (PIECES + 1) * (PIECES + 1));
		const u32 base = dl->_VtxCurrentIdx;
		for (u32 j = 0; j <= PIECES; j++)
		{
			for (u32 i = 0; i <= PIECES; i++)
			{
				const float u = static_cast<float>(i) / PIECES, v = static_cast<float>(j) / PIECES;
				dl->PrimWriteVtx(S(x + w * u, y + h * v), ImVec2(0.5f + (u - 0.5f) * use.x, 0.5f + (v - 0.5f) * use.y), IM_COL32_WHITE);
			}
		}
		for (u32 j = 0; j < PIECES; j++)
		{
			for (u32 i = 0; i < PIECES; i++)
			{
				const u32 a = base + j * (PIECES + 1) + i, b = a + PIECES + 1;
				for (const u32 index : {a, a + 1, b + 1, a, b + 1, b})
					dl->PrimWriteIdx(static_cast<ImDrawIdx>(index));
			}
		}
		dl->PopTexture();
	}
	else
	{
		dl->AddRectFilledMultiColor(S(x, y), S(x + w, y + h), paper.Scale(1.15f).Pack(1.0f), paper.Pack(1.0f), paper.Scale(0.55f).Pack(1.0f), paper.Scale(0.75f).Pack(1.0f));
		if (!has_cover)
		{
			// Waves instead of a picture, and the title
			static constexpr int POINTS = 24;
			std::array<ImVec2, POINTS> points;
			std::array<ImU32, POINTS> cols;
			for (int k = 0; k < 20; k++)
			{
				const float s = static_cast<float>(k) / 19.0f;
				for (int i = 0; i < POINTS; i++)
				{
					const float u = static_cast<float>(i) / (POINTS - 1);
					const float twist = std::cos(u * 3.4f + t * 0.25f);
					points[i] = S(x + w * u, y + h * (0.34f + 0.10f * std::sin(u * 4.0f + t * 0.35f) + (s - 0.5f) * 0.44f * twist));
					cols[i] = paper.Mix(WHITE, 0.75f).Pack(0.16f + 0.55f * std::abs(2.0f * s - 1.0f) * std::abs(2.0f * s - 1.0f));
				}
				DrawThread(dl, points.data(), cols.data(), nullptr, POINTS, 0.6f);
			}
			const std::string& title = entry->GetTitle(FullscreenUI::s_prefer_english_titles);
			const float size = S(w * 0.095f), room = S(w - 28.0f);
			const ImVec2 taken = g_large_font.first->CalcTextSizeA(size, FLT_MAX, room, title.c_str());
			const ImVec2 at(S(x + 14.0f, 0.0f).x, S(0.0f, y + h - 14.0f).y - taken.y);
			dl->AddText(g_large_font.first, size, at, WHITE.Pack(1.0f), title.c_str(), nullptr, room);
		}
	}
	dl->AddRect(S(x, y), S(x + w, y + h), Color::Hex(0x0a0b0f).Pack(1.0f), 0.0f, 2.0f);
	// Clear plastic over it
	dl->AddRectFilledMultiColor(S(x, y), S(x + w, y + h * 0.5f), WHITE.Pack(0.16f), WHITE.Pack(0.02f), WHITE.Pack(0.0f), WHITE.Pack(0.05f));
}

/// Towers: the opened case, standing.
static DiscSpot DrawOpenCase(ImDrawList* dl, const Sheet& S, const GameList::Entry* entry, GSTexture* cover, const Color& paper, const Color& tint, bool has_cover,
	float t, float appear, float alpha, bool with_disc)
{
	static constexpr float MIDDLE_X = 926.0f, MIDDLE_Y = 317.0f, EYE = 1500.0f, WIDTH = 300.0f, HEIGHT = 418.0f, TOP = 108.0f;
	static constexpr float LEFT_HINGE = 918.0f, RIGHT_HINGE = 934.0f;
	const float hover = 6.0f * std::sin(t * 0.63f);
	const auto turned = [&](float hinge, float angle) {
		return [&S, hinge, hover, s = std::sin(angle), c = std::cos(angle)](const ImVec2& p) {
			const float x = (p.x - S.origin.x) / S.scale - hinge, y = (p.y - S.origin.y) / S.scale;
			const float k = EYE / (EYE + x * s);
			return S(MIDDLE_X + (hinge + x * c - MIDDLE_X) * k, MIDDLE_Y + (y - MIDDLE_Y) * k + hover);
		};
	};
	// It opens when another game is selected.
	const float left_angle = 0.45f + 0.05f * std::sin(t * 0.4f) + (1.0f - appear) * 0.55f;
	const float right_angle = -0.24f - 0.03f * std::sin(t * 0.4f + 1.0f);
	const auto left = turned(LEFT_HINGE, left_angle), right = turned(RIGHT_HINGE, right_angle);

	DrawGlow(dl, S(MIDDLE_X, MIDDLE_Y + hover), S(430.0f), Color::Hex(0x50a0ff).Mix(tint, 0.35f), 0.34f * alpha);
	DrawMapped(dl, alpha, right, [&]() {
		DrawCaseHalf(dl, S, RIGHT_HINGE, TOP, WIDTH, HEIGHT);
		const ImVec2 center = S(RIGHT_HINGE + WIDTH * 0.5f, MIDDLE_Y);
		dl->AddCircleFilled(center, S(139.0f), Color::Hex(0x0f1117).Pack(1.0f), 64);
		dl->AddCircle(center, S(139.0f), Color::Hex(0x343a48).Pack(1.0f), 64, S(2.0f));
		dl->AddCircleFilled(center, S(20.0f), Color::Hex(0x343a48).Pack(1.0f), 32);
	});
	if (entry && with_disc)
	{
		DrawMapped(dl, alpha * appear, right, [&]() {
			DrawDisc(dl, S(RIGHT_HINGE + WIDTH * 0.5f, MIDDLE_Y), S(132.0f), 0.10f * std::sin(t * 0.5f), cover, tint, 1.0f);
		});
	}
	DrawMapped(dl, alpha, turned(MIDDLE_X, 0.0f), [&]() { DrawCaseSpine(dl, S, LEFT_HINGE, TOP, HEIGHT); });
	DrawMapped(dl, alpha, left, [&]() {
		const float x = LEFT_HINGE - WIDTH;
		DrawCaseHalf(dl, S, x, TOP, WIDTH, HEIGHT);
		if (entry)
			DrawMapped(dl, appear, [](const ImVec2& p) { return p; }, [&]() { DrawSheet(dl, S, x + 22.0f, TOP + 22.0f, 252.0f, 374.0f, entry, cover, paper, has_cover, t); });
		for (const float y : {TOP + 90.0f, TOP + HEIGHT - 134.0f})
			dl->AddRectFilled(S(LEFT_HINGE - 20.0f, y), S(LEFT_HINGE - 2.0f, y + 44.0f), Color::Hex(0x333947).Pack(1.0f), S(14.0f), ImDrawFlags_RoundLeft);
	});

	const ImVec2 disc = right(S(RIGHT_HINGE + WIDTH * 0.5f, MIDDLE_Y));
	return {(disc.x - S.origin.x) / S.scale, (disc.y - S.origin.y) / S.scale, 132.0f};
}

/// Lights: the opened case, lying down, and the disc floating above it in a ring of silk.
static DiscSpot DrawFloatingDisc(ImDrawList* dl, const Sheet& S, const GameList::Entry* entry, GSTexture* cover, const Color& paper, const Color& tint, bool has_cover,
	const Color& light, const Color& soft, float t, float appear, float alpha, bool with_disc)
{
	static constexpr float MIDDLE_X = 900.0f, CASE_Y = 517.0f, EYE_Y = 522.0f, EYE = 1000.0f, TOP = 352.0f, HEIGHT = 330.0f, WIDTH = 236.0f;
	static constexpr float DISC_Y = 262.0f, TRAY_X = 1026.0f, LYING = 1.082f;
	const auto lying = [&](const ImVec2& p) {
		const float x = (p.x - S.origin.x) / S.scale, y = (p.y - S.origin.y) / S.scale - CASE_Y;
		const float k = EYE / (EYE - y * std::sin(LYING));
		return S(MIDDLE_X + (x - MIDDLE_X) * k, EYE_Y + (CASE_Y + y * std::cos(LYING) - EYE_Y) * k);
	};

	DrawGlow(dl, S(MIDDLE_X, 280.0f), S(460.0f), light, 0.34f);
	DrawMapped(dl, 1.0f, lying, [&]() {
		dl->AddRectFilled(S(640.0f, TOP - 14.0f), S(1160.0f, TOP + HEIGHT + 14.0f), light.Pack(0.10f), S(24.0f));
		DrawCaseHalf(dl, S, 656.0f, TOP, WIDTH, HEIGHT);
		DrawCaseSpine(dl, S, 892.0f, TOP, HEIGHT);
		DrawCaseHalf(dl, S, 908.0f, TOP, WIDTH, HEIGHT);
		dl->AddCircleFilled(S(TRAY_X, CASE_Y), S(104.0f), Color::Hex(0x0f1117).Pack(1.0f), 64);
		dl->AddCircle(S(TRAY_X, CASE_Y), S(104.0f), light.Mix(WHITE, 0.2f).Pack(0.8f), 64, S(3.0f));
		dl->AddCircleFilled(S(TRAY_X, CASE_Y), S(20.0f), Color::Hex(0x343a48).Pack(1.0f), 32);
	});
	if (entry)
		DrawMapped(dl, alpha, lying, [&]() { DrawSheet(dl, S, 676.0f, TOP + 20.0f, 196.0f, 290.0f, entry, cover, paper, has_cover, t); });

	// Threads between the tray and the disc
	{
		static constexpr int THREADS = 34, POINTS = 16;
		std::array<ImVec2, POINTS> points;
		std::array<ImU32, POINTS> cols;
		for (int i = 0; i < THREADS; i++)
		{
			const float q = static_cast<float>(i) / THREADS * TAU;
			for (int k = 0; k < POINTS; k++)
			{
				const float u = static_cast<float>(k) / (POINTS - 1);
				points[k] = S(TRAY_X - 126.0f * u * u + std::cos(q) * (84.0f + 34.0f * u) + 5.0f * std::sin(u * 6.0f + q * 3.0f + t * 1.4f),
					CASE_Y + 3.0f + std::sin(q) * 40.0f * (1.0f - u) - 178.0f * u);
				cols[k] = soft.Mix(light, u).Pack(0.50f - 0.46f * u);
			}
			DrawThread(dl, points.data(), cols.data(), nullptr, POINTS, 0.5f);
		}
	}

	const ImVec2 middle = S(MIDDLE_X, DISC_Y);
	const std::array<Color, 3> silk = {light, soft, light};
	const float roll = -0.2f + 0.05f * std::sin(t * 0.2f);
	const auto lights = [&](bool front) {
		for (int i = 0; i < 7; i++)
		{
			const float offset = static_cast<float>(i) * TAU / 7.0f;
			if ((std::sin(t * 0.5f + offset) > 0.0f) != front)
				continue;
			DrawTailLight(dl, S, t, [&](float at) {
				const float q = at * 0.5f + offset;
				const float x = 262.0f * std::cos(q), y = 262.0f * std::sin(q) * 0.36f + 12.0f * std::sin(2.0f * q + static_cast<float>(i));
				return S(MIDDLE_X + x * 0.98f + y * 0.2f, DISC_Y - x * 0.2f + y); }, (i % 2) ? soft : light, front ? 1.0f : 0.7f);
		}
	};

	lights(false);
	DrawHoop(dl, middle, S(168.0f), S(236.0f), 0.17f, roll, S(10.0f), t, silk, 0.95f, false, 22);
	// The disc rises out of the tray when another game is selected.
	const float rise = Smooth(appear), tilt = LYING * (1.0f - rise);
	const DiscSpot spot = {TRAY_X + (MIDDLE_X - TRAY_X) * rise, CASE_Y + (DISC_Y - CASE_Y) * rise + 5.0f * std::sin(t * 0.8f) * rise, 100.0f + 30.0f * rise};
	if (entry && with_disc)
	{
		const ImVec2 center = S(spot.x, spot.y);
		DrawGlow(dl, center, S(spot.radius * 1.9f), light, 0.35f * alpha);
		DrawMapped(dl, std::min(alpha * 2.0f, 1.0f), [&](const ImVec2& p) {
			const float y = p.y - center.y, k = S(EYE) / (S(EYE) - y * std::sin(tilt));
			return ImVec2(center.x + (p.x - center.x) * k, center.y + y * std::cos(tilt) * k); }, [&]() { DrawDisc(dl, center, S(spot.radius), 0.12f * std::sin(t * 0.45f), cover, tint, 1.0f); });
	}
	DrawHoop(dl, middle, S(168.0f), S(236.0f), 0.17f, roll, S(10.0f), t, silk, 0.95f, true, 22);
	lights(true);
	return spot;
}

/// How much of a new page has come in.
static float GetPageProgress()
{
	return (FullscreenUI::s_page_time >= PAGE_SECONDS) ? 1.0f : 1.0f - std::pow(1.0f - FullscreenUI::s_page_time / PAGE_SECONDS, 3.0f);
}

static float GetLaunchProgress()
{
	using namespace FullscreenUI;
	return s_launch_path.empty() ? 0.0f : Smooth(static_cast<float>(ImGui::GetTime() - s_launch_time) / static_cast<float>(LAUNCH_SECONDS));
}

/// What moves behind the picture of the selected game. Unlike the picture, it belongs to the background and gets blurry with it.
static void DrawGameBackdrop(ImDrawList* dl, const Sheet& S, WaveLook look, const GameList::Entry* current)
{
	using namespace FullscreenUI;

	const float t = 40.0f + static_cast<float>(ImGui::GetTime());
	if (look == WaveLook::Picture)
	{
		const std::shared_ptr<CoverPicture> picture = current ? GetCoverPicture(current) : nullptr;
		const Color tint = !current ? BLUE : picture ? picture->tint :
		                                               GetPlanetColor(GetCaseColor(current, nullptr));
		DrawGlow(dl, S(363.0f, 350.0f), S(470.0f), tint, 0.24f);
		DrawCubes(dl, S, 40.0f, t, tint, 1.0f);
	}
	else if (look == WaveLook::Lights)
	{
		DrawCubes(dl, S, 610.0f, t, s_play_states[static_cast<size_t>(current ? GetPlayState(current) : PlayState::New)].color, 1.0f);
	}
}

/// Everything behind the menu, the way it looks without blur.
static void DrawBackground(ImDrawList* dl)
{
	using namespace FullscreenUI;

	DrawWaves(dl);
	if (!s_backdrop_wanted)
		return;

	// It comes in together with the rest of the page.
	const Sheet S;
	const float shown = GetPageProgress(), move = S(PAGE_MOVES) * s_page_from * (1.0f - shown);
	const auto lock = GameList::GetLock();
	const GameList::Entry* const entry = s_wave_current_path.empty() ? nullptr : GameList::GetEntryForPath(s_wave_current_path.c_str());
	DrawMapped(dl, shown, [move](const ImVec2& p) { return ImVec2(p.x + move, p.y); }, [&]() { DrawGameBackdrop(dl, S, GetWaveLook(), entry); });
}

/// What there is to see of the selected game, next to the list. Returns where its disc is.
static DiscSpot DrawGamePicture(ImDrawList* dl, const Sheet& S, WaveLook look, const GameList::Entry* current)
{
	using namespace FullscreenUI;

	const std::string cover_path = current ? GetGameListCoverPath(current) : std::string();
	const std::shared_ptr<CoverPicture> picture = current ? GetCoverPicture(current) : nullptr;
	const bool has_cover = !cover_path.empty();
	const Color tint = !current ? BLUE : picture ? picture->tint :
	                                               GetPlanetColor(GetCaseColor(current, nullptr));
	const PlayStateInfo& state = s_play_states[static_cast<size_t>(current ? GetPlayState(current) : PlayState::New)];

	const double now = ImGui::GetTime();
	const float t = 40.0f + static_cast<float>(now);
	const float appear = Smooth(static_cast<float>(now - s_wave_selected_time) / 0.4f);
	const float launch = GetLaunchProgress();
	const float shown_alpha = appear * (1.0f - launch);
	const bool launching = !s_launch_path.empty();

	if (look == WaveLook::Picture)
	{
		if (shown_alpha > 0.0f)
		{
			if (picture)
				DrawCoverThreads(dl, S, *picture, t, shown_alpha);
			else if (!has_cover || s_cover_pictures.contains(cover_path)) // otherwise it's still loading
				DrawPlanet(dl, S(363.0f, 352.0f), S(190.0f), t, tint, shown_alpha);
		}
		return {};
	}

	GSTexture* const cover = has_cover ? GetGameListCover(current) : nullptr;
	const Color paper = current ? GetCaseColor(current, picture.get()) : BLUE;
	if (look == WaveLook::Towers)
		return DrawOpenCase(dl, S, current, cover, paper, tint, has_cover, t, appear, 1.0f - launch, !launching);

	return DrawFloatingDisc(dl, S, current, cover, paper, tint, has_cover, state.color, state.soft, t, appear, shown_alpha, !launching);
}

void FullscreenUI::DrawWaveBackground()
{
	ImDrawList* const dl = ImGui::GetBackgroundDrawList();
	GSTexture* const texture = s_background_ready ? g_gs_device->GetBlurTexture() : nullptr;
	if (!texture || s_background_blend < 1.0f)
		DrawBackground(dl);
	if (texture)
	{
		dl->AddImage(reinterpret_cast<ImTextureID>(texture->GetNativeHandle()), ImVec2(0.0f, 0.0f), ImGui::GetIO().DisplaySize, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
			WHITE.Pack(s_background_blend));
	}
	s_backdrop_drawn = s_backdrop_wanted;
}

int FullscreenUI::GetBackgroundBlur(const SettingsInterface& si)
{
	// It used to be one of four steps, each twice as strong as the one before.
	return std::clamp(si.GetIntValue("UI", "FullscreenUIBlurPercent", si.GetIntValue("UI", "FullscreenUIBlur", 1) * 25), 0, 100);
}

void FullscreenUI::PrepareBackground()
{
	const bool was_ready = std::exchange(s_background_ready, false);
	s_backdrop_drawn = false;
	s_backdrop_wanted = (s_current_main_window == MainWindowType::GameList || GetLivePreview() == LivePreview::Library) && s_game_list_view == GameListView::Cases;
	int blur;
	{
		const auto lock = Host::GetSettingsLock();
		blur = GetBackgroundBlur(*Host::Internal::GetBaseSettingsLayer());
	}
	if (!s_initialized || blur == 0 || s_current_main_window == MainWindowType::None || VMManager::HasValidVM() || !AreWavesEnabled() ||
		(s_custom_background_enabled && s_custom_background_texture))
	{
		return;
	}

	if (!s_background_list)
		s_background_list = std::make_unique<ImDrawList>(ImGui::GetDrawListSharedData());
	ImDrawList* const dl = s_background_list.get();
	dl->_ResetForNewFrame();
	dl->PushTexture(ImGui::GetIO().Fonts->TexRef);
	dl->PushClipRect(ImVec2(0.0f, 0.0f), ImGui::GetIO().DisplaySize);

	DrawBackground(dl);

	// As big as the screen of the Steam Deck, the blur hides that it isn't sharper on bigger ones.
	const float scale = std::min(1.0f, 1.0f / Sheet().scale);
	const GSVector2i size(std::max(1, static_cast<int>(ImGui::GetIO().DisplaySize.x * scale)), std::max(1, static_cast<int>(ImGui::GetIO().DisplaySize.y * scale)));
	// Starts from nothing and grows evenly. The weakest blur there is would already be a big step, so below it only a part of it is shown.
	const float strength = 16.0f * std::pow(static_cast<float>(blur) / 100.0f, 1.5f);
	s_background_blend = std::min(strength * strength, 1.0f);
	// Now and then it's not possible for a single frame. The last one is better than a sharp one then.
	s_background_ready = g_gs_device->BlurImGui(dl, size, std::max(strength, 1.0f)) || (was_ready && g_gs_device->GetBlurTexture());
}

void FullscreenUI::ReleaseBackground()
{
	s_background_ready = false;
	s_background_list.reset();
}

void FullscreenUI::DrawGameCases()
{
	const Sheet S;
	const WaveLook look = GetWaveLook();
	const ImRect panel = GetPanelRect(S, look);
	const float left = (panel.Min.x - S.origin.x) / S.scale;
	const bool with_lights = (look != WaveLook::Towers); // the towers have no room for them
	const bool pages = ArePagesShown();
	const ImGuiIO& io = ImGui::GetIO();
	const double now = ImGui::GetTime();
	const float t = 40.0f + static_cast<float>(now);

	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	const bool visible = BeginFullscreenWindow(ImVec2(0.0f, 0.0f), io.DisplaySize, "game_cases", ImVec4(0.0f, 0.0f, 0.0f, AreWavesEnabled() ? 0.0f : 1.0f), 0.0f,
		ImVec2(), ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
	ImGui::PopStyleVar();
	if (!visible)
	{
		EndFullscreenWindow();
		return;
	}
	ImDrawList* dl = ImGui::GetWindowDrawList();

	const bool dialog = AreAnyDialogsOpen() || ImGuiFullscreen::IsMessageBoxDialogOpen() || ImGuiFullscreen::IsInputDialogOpen() ||
	                    ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
	if (!dialog)
		ResetFocusHere();

	if (!with_lights)
		s_wave_filter = -1;
	s_wave_games.clear();
	for (const GameList::Entry* entry : s_game_list_sorted_entries)
	{
		if (s_wave_filter < 0 || GetPlayState(entry) == static_cast<PlayState>(s_wave_filter))
			s_wave_games.push_back(entry);
	}
	const s32 count = static_cast<s32>(s_wave_games.size());

	// Nothing was chosen yet, so it's still the last played game, even when the list has changed since then.
	static bool s_moved = false;
	if (!s_moved && !s_continue_path.empty())
		s_wave_selected_path = s_continue_path;

	// The selected game stays selected when the list is sorted or scanned again.
	if (s_wave_selected >= count || s_wave_selected < 0 || s_wave_games[s_wave_selected]->path != s_wave_selected_path)
	{
		const auto it = std::find_if(s_wave_games.begin(), s_wave_games.end(), [](const GameList::Entry* e) { return e->path == s_wave_selected_path; });
		s_wave_selected = (it != s_wave_games.end()) ? static_cast<s32>(it - s_wave_games.begin()) : std::clamp(s_wave_selected, 0, std::max(count - 1, 0));
	}

	if (!s_launch_path.empty() && s_launch_started && VMManager::GetState() == VMState::Shutdown && now - s_launch_time > 6.0)
		s_launch_path.clear(); // it didn't start
	if (dialog && s_launch_started)
		s_launch_path.clear(); // something went wrong, and there's a message about it
	const bool launching = !s_launch_path.empty();
	const bool input = !dialog && !launching && !s_startup_blocks_input && VMManager::GetState() == VMState::Shutdown;
	const ImGuiContext& g = *ImGui::GetCurrentContext();

	bool activate = false, options = false, menu = false, ask = false;
	const auto select = [&](s32 index) { s_wave_selected = std::clamp(index, 0, std::max(count - 1, 0)); };
	if (input)
	{
		const s32 selected_before = s_wave_selected, filter_before = s_wave_filter;
		const auto pressed = [](ImGuiKey a, ImGuiKey b, bool repeat) { return ImGui::IsKeyPressed(a, repeat) || ImGui::IsKeyPressed(b, repeat); };
		if (pressed(ImGuiKey_GamepadDpadUp, ImGuiKey_UpArrow, true))
			select(s_wave_selected - 1);
		if (pressed(ImGuiKey_GamepadDpadDown, ImGuiKey_DownArrow, true))
			select(s_wave_selected + 1);
		if (pressed(ImGuiKey_GamepadDpadLeft, ImGuiKey_LeftArrow, true) || ImGui::IsKeyPressed(ImGuiKey_PageUp))
			select(s_wave_selected - CASES_VISIBLE);
		if (pressed(ImGuiKey_GamepadDpadRight, ImGuiKey_RightArrow, true) || ImGui::IsKeyPressed(ImGuiKey_PageDown))
			select(s_wave_selected + CASES_VISIBLE);
		if (with_lights && pressed(pages ? ImGuiKey_GamepadR2 : ImGuiKey_GamepadR1, ImGuiKey_F4, false))
			s_wave_filter = (s_wave_filter + 2) % (static_cast<s32>(PlayState::Count) + 1) - 1;
		if (with_lights && ImGui::IsKeyPressed(pages ? ImGuiKey_GamepadL2 : ImGuiKey_GamepadL1, false))
			s_wave_filter = (s_wave_filter < 0) ? static_cast<s32>(PlayState::Count) - 1 : s_wave_filter - 1;
		if (s_wave_selected != selected_before || s_wave_filter != filter_before)
			MenuSounds::PlayForNewPress(MenuSounds::Sound::Move);
		activate = pressed(ImGuiKey_NavGamepadActivate, ImGuiKey_Enter, false);
		options = pressed(ImGuiKey_NavGamepadMenu, ImGuiKey_F3, false);
		ask = pressed(ImGuiKey_NavGamepadContextMenu, ImGuiKey_F5, false);
		menu = pressed(ImGuiKey_GamepadStart, ImGuiKey_F2, false);

		// ImGui doesn't count these as keyboard or gamepad use, then the menu they open would have nothing marked.
		if (options || menu)
			ImGui::GetCurrentContext()->NavInputSource = IsGamepadInputSource() ? ImGuiInputSource_Gamepad : ImGuiInputSource_Keyboard;
	}

	const GameList::Entry* current = (count > 0 && s_wave_selected < count) ? s_wave_games[s_wave_selected] : nullptr;
	if (current && current->path != s_wave_selected_path)
	{
		s_wave_selected_path = current->path;
		s_moved = true;
	}

	// One button is enough to go on with the last played game. Looking for its saves takes too long for every frame.
	static std::optional<s32> s_continue_state;
	static std::string s_continue_checked;
	static double s_continue_check_time = 0.0;
	const bool on_last_played = (current && current->path == s_continue_path);
	if (on_last_played && (s_continue_checked != s_continue_path || now - s_continue_check_time >= 1.0) && !launching)
	{
		s_continue_state = VMManager::GetNewestSaveStateSlot(current->serial.c_str(), current->crc);
		s_continue_checked = s_continue_path;
		s_continue_check_time = now;
	}
	const bool can_continue = (on_last_played && s_continue_state.has_value());

	// Picture. It changes a moment after the selection does, so holding a direction stays quick.
	std::shared_ptr<CoverPicture> picture = current ? GetCoverPicture(current) : nullptr;
	const bool has_cover = current && !GetGameListCoverPath(current).empty();
	const bool cover_missing = has_cover && !picture && s_cover_pictures.contains(GetGameListCoverPath(current));
	const bool show_planet = !current || !has_cover || cover_missing;
	const Color tint = !current ? BLUE : picture ? picture->tint :
	                                               GetPlanetColor(GetCaseColor(current, nullptr));
	if (picture || show_planet)
	{
		const std::string shown = current ? current->path : std::string();
		if (s_wave_shown_path != shown)
		{
			s_wave_shown_path = shown;
			s_wave_selected_time = now;
		}
		s_wave_tint = (look != WaveLook::Lights) ? tint : (current ? s_play_states[static_cast<size_t>(GetPlayState(current))].color : BLUE);
	}
	const float launch = GetLaunchProgress();

	s_wave_current_path = current ? current->path : std::string();
	if (!s_backdrop_drawn)
		DrawGameBackdrop(dl, S, look, current); // without waves
	s_disc_spot = DrawGamePicture(dl, S, look, current);
	const DiscSpot disc_from = (look == WaveLook::Picture) ?
	                               DiscSpot{760.0f, CASES_TOP + 29.0f + (static_cast<float>(s_wave_selected) - s_wave_scroll) * CASE_PITCH, 30.0f} :
	                               s_disc_spot;
	const DiscSpot disc_to = (look == WaveLook::Picture) ? DiscSpot{363.0f, 350.0f, 220.0f} : DiscSpot{900.0f, 312.0f, 220.0f};

	// Cases
	dl->AddRectFilled(panel.Min, panel.Max, PANEL.Pack(0.58f), S(16.0f));
	dl->AddRect(panel.Min, panel.Max, WHITE.Pack(0.10f), S(16.0f), S(1.0f));

	const ImRect list_rect(S(left + 2.0f, CASES_TOP - 1.0f), S(left + 546.0f, CASES_TOP + CASE_PITCH * CASES_VISIBLE + CASE_HEIGHT * CASE_GROWS - 1.0f));
	const float max_scroll = std::max(0.0f, static_cast<float>(count - CASES_VISIBLE));
	const bool over_list = input && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(list_rect.Min, list_rect.Max, false);
	static float s_free_scroll = -1.0f; // where touch or a mouse wheel left it
	static s32 s_scrolled_for = -1;
	if (s_scrolled_for != s_wave_selected)
	{
		s_scrolled_for = s_wave_selected;
		s_free_scroll = -1.0f;
	}
	if (over_list && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
		s_wave_drag = 0.0f;
	if (over_list && ImGui::IsMouseDragging(ImGuiMouseButton_Left, S(8.0f)))
	{
		s_free_scroll = std::clamp(s_wave_scroll - io.MouseDelta.y / S(CASE_PITCH), 0.0f, max_scroll);
		s_wave_scroll = s_free_scroll;
		s_wave_drag += std::abs(io.MouseDelta.y) + 1.0f;
	}
	if (over_list && io.MouseWheel != 0.0f)
		s_free_scroll = std::clamp((s_free_scroll >= 0.0f ? s_free_scroll : s_wave_scroll) - io.MouseWheel, 0.0f, max_scroll);

	float target = std::clamp(s_wave_scroll, static_cast<float>(s_wave_selected - CASES_VISIBLE + 1), static_cast<float>(s_wave_selected));
	if (s_free_scroll >= 0.0f)
		target = s_free_scroll;
	target = std::clamp(target, 0.0f, max_scroll);

	// Soft like a dream, unless a direction is held. The list has to keep up then.
	static std::string s_out_path;
	static float s_scroll_speed = 0.0f;
	static double s_last_change = -10.0, s_change_before = -10.0;
	if (s_out_path != s_wave_selected_path)
	{
		s_out_path = s_wave_selected_path;
		s_change_before = std::exchange(s_last_change, now);
	}
	const float step = std::min(io.DeltaTime, 0.1f);
	const bool hurried = (now - s_last_change < 0.15 && s_last_change - s_change_before < 0.15);
	s_wave_scroll = SmoothDamp(s_wave_scroll, target, &s_scroll_speed, hurried ? 0.045f : 0.10f, step);
	if (std::abs(target - s_wave_scroll) < 0.002f && std::abs(s_scroll_speed) < 0.02f)
	{
		s_wave_scroll = target;
		s_scroll_speed = 0.0f;
	}

	if (hurried)
		s_wave_scroll = std::clamp(s_wave_scroll, target - 1.0f, target + 1.0f);

	// Then the light runs along the cases, and leaves a short trail.
	const float seconds_out = hurried ? 0.08f : CASE_SECONDS, seconds_back = hurried ? 0.2f : CASE_SECONDS;
	if (current)
		s_cases_out.try_emplace(s_wave_selected_path);
	for (auto it = s_cases_out.begin(); it != s_cases_out.end();)
	{
		const bool selected = (it->first == s_wave_selected_path);
		CaseState& state = it->second;
		state.out = std::clamp(state.out + (selected ? step / seconds_out : -step / seconds_back), 0.0f, 1.0f);
		// The cover isn't loaded for games which are only passed by.
		if (selected && state.out >= 0.5f && GetGameListCover(current))
			state.cover = std::min(state.cover + step / CASE_SECONDS, 1.0f);
		if (!selected && state.out <= 0.0f)
			it = s_cases_out.erase(it);
		else
			++it;
	}

	const s32 first = std::max(0, static_cast<s32>(s_wave_scroll) - 1);
	const s32 last = std::min(count - 1, static_cast<s32>(s_wave_scroll) + CASES_VISIBLE + 1);
	static constexpr std::array<float, 8> LEAN = {6.0f, 0.0f, 12.0f, 4.0f, 9.0f, 0.0f, 14.0f, 5.0f};
	const auto how_far_out = [](const GameList::Entry* entry) {
		const auto it = s_cases_out.find(entry->path);
		const float x = (it != s_cases_out.end()) ? it->second.out : 0.0f;
		return x * x * x * (x * (x * 6.0f - 15.0f) + 10.0f); // starts and stops softly
	};

	// The bigger ones push the ones below down. There's room for one, so several share it.
	float all_out = 0.0f;
	for (s32 i = first; i <= last; i++)
		all_out += how_far_out(s_wave_games[i]);
	const float share = CASE_HEIGHT * CASE_GROWS / std::max(all_out, 1.0f);
	std::array<float, CASES_VISIBLE + 4> pushed = {};
	for (s32 i = first; i < last; i++)
	{
		const float on_screen = std::clamp(static_cast<float>(i) - s_wave_scroll + 1.0f, 0.0f, 1.0f);
		pushed[i - first + 1] = pushed[i - first] + how_far_out(s_wave_games[i]) * share * on_screen;
	}

	s32 tapped = -1; // only used after both passes, otherwise one tap would select a game and start it
	for (int pass = 0; pass < 2; pass++) // the selected one lies on top, and its light may leave the list a little
	{
		const float margin = S((pass == 1) ? 13.0f : 0.0f);
		dl->PushClipRect(ImVec2(list_rect.Min.x, list_rect.Min.y - margin), ImVec2(list_rect.Max.x, list_rect.Max.y + margin), true);
		for (s32 i = first; i <= last; i++)
		{
			if ((i == s_wave_selected) != (pass == 1))
				continue;
			const float lean = LEAN[static_cast<size_t>(i) % LEAN.size()], out = how_far_out(s_wave_games[i]), size = 1.0f + CASE_GROWS * out;
			const float x = left + 20.0f + lean + (CASE_LEANS_OUT - lean) * out;
			const float y = CASES_TOP + (static_cast<float>(i) - s_wave_scroll) * CASE_PITCH + pushed[i - first];
			DrawGrownCase(dl, S, x, y, size, s_wave_games[i], out, with_lights);
			if (over_list && s_wave_drag <= S(8.0f) && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
				ImGui::IsMouseHoveringRect(S(x, y), S(x + CASE_WIDTH * size, y + CASE_HEIGHT * size), false))
			{
				tapped = i;
			}
		}
		dl->PopClipRect();
	}
	if (tapped >= 0 && tapped == s_wave_selected)
		activate = true;
	else if (tapped >= 0)
	{
		select(tapped);
		s_wave_selected_path = s_wave_games[s_wave_selected]->path;
	}

	if (max_scroll > 0.0f)
	{
		const float track = CASE_PITCH * CASES_VISIBLE - 6.0f, handle = std::max(track * CASES_VISIBLE / static_cast<float>(count), 30.0f);
		const float at = CASES_TOP + (track - handle) * s_wave_scroll / max_scroll;
		dl->AddRectFilled(S(left + 536.0f, CASES_TOP), S(left + 540.0f, CASES_TOP + track), WHITE.Pack(0.08f), S(2.0f));
		dl->AddRectFilled(S(left + 536.0f, at), S(left + 540.0f, at + handle), WHITE.Pack(0.45f), S(2.0f));
	}

	if (count == 0)
	{
		const char* line1 = (s_wave_filter < 0) ? FSUI_CSTR("No games here yet") : FSUI_CSTR("No games of this kind");
		const char* line2 = (s_wave_filter < 0) ? FSUI_CSTR("Open the menu, then choose the folder with your games.") : FSUI_CSTR("Pick another light below to see more.");
		TextOnLine(dl, S(28.0f), S(left + 274.0f, 0.0f).x - TextSize(S(28.0f), line1).x * 0.5f, S(0.0f, 280.0f).y, TEXT.Pack(1.0f), line1);
		TextOnLine(dl, S(18.0f), S(left + 274.0f, 0.0f).x - TextSize(S(18.0f), line2).x * 0.5f, S(0.0f, 320.0f).y, TEXT_DIM.Pack(1.0f), line2);
	}

	// What the lights mean. Picking one only shows these games.
	for (s32 i = 0; with_lights && i < static_cast<s32>(PlayState::Count); i++)
	{
		const PlayStateInfo& info = s_play_states[i];
		const float x = left + 16.0f + static_cast<float>(i % 2) * 262.0f, y = 540.0f + static_cast<float>(i / 2) * 48.0f;
		const ImVec2 min = S(x, y), max = S(x + 254.0f, y + 44.0f);
		if (s_wave_filter == i)
		{
			dl->AddRectFilled(min, max, info.color.Pack(0.16f), S(8.0f));
			dl->AddRect(min, max, info.color.Pack(1.0f), S(8.0f), S(2.0f));
		}
		DrawGlow(dl, S(x + 20.0f, y + 22.0f), S(16.0f), info.color, 0.8f);
		dl->AddCircleFilled(S(x + 20.0f, y + 22.0f), S(5.5f), info.color.Mix(WHITE, 0.55f).Pack(1.0f), 24);
		TextOnLine(dl, S(18.0f), S(x + 40.0f, 0.0f).x, S(0.0f, y + 22.0f).y, TEXT.Pack(1.0f), Host::TranslateToCString(TR_CONTEXT, info.name));
		if (input && ImGui::IsMouseHoveringRect(min, max, false) && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
			s_wave_filter = (s_wave_filter == i) ? -1 : i;
	}

	// Top
	const bool gamepad = IsGamepadInputSource();
	const auto glyphs = GetGamepadGlyphs();
	{
		const std::string text = GetClockText();
		const float x = S(1240.0f, 0.0f).x - TextSize(S(20.0f), text).x;
		if (!pages)
		{
			TextOnLine(dl, S(28.0f), S(48.0f, 0.0f).x, S(0.0f, 42.0f).y, TEXT.Pack(1.0f), FSUI_VSTR("My games"));
			TextOnLine(dl, S(20.0f), x, S(0.0f, 42.0f).y, TEXT.Pack(1.0f), text);
			Battery::Draw(dl, g_large_font.first, GSConfig.OsdBatteryLook, x - S(BATTERY_GAP), S(0.0f, 42.0f).y, S(BATTERY_HEIGHT), TEXT.Pack(0.9f));
		}

		const std::string settings = fmt::format("{}  {}", gamepad ? glyphs.start : ICON_PF_F2, FSUI_VSTR("Menu"));
		const float battery = Battery::GetWidth(g_large_font.first, GSConfig.OsdBatteryLook, S(BATTERY_HEIGHT));
		const float right = (battery > 0.0f) ? (x - S(BATTERY_GAP) - battery - S(22.0f)) : (x - S(34.0f));
		const float settings_x = right - TextSize(S(20.0f), settings).x;
		TextOnLine(dl, S(20.0f), settings_x, S(0.0f, 42.0f).y, TEXT.Pack(1.0f), settings);
		if (input && ImGui::IsMouseHoveringRect(ImVec2(settings_x - S(10.0f), S(0.0f, 20.0f).y), ImVec2(right + S(10.0f), S(0.0f, 64.0f).y), false) &&
			ImGui::IsMouseClicked(ImGuiMouseButton_Left))
		{
			menu = true;
		}
	}

	// Bottom
	if (current)
	{
		const PlayState state = GetPlayState(current);
		const Color color = with_lights ? s_play_states[static_cast<size_t>(state)].color : TOWERS_EDGE;
		float right = 1248.0f;
		const bool swapped = ImGuiManager::IsGamepadNorthWestSwapped();
		options |= DrawPill(dl, S, &right, 690.0f, 58.0f, 20.0f, gamepad ? (swapped ? glyphs.north : glyphs.west) : ICON_PF_F3, Color::Hex(0xf0a3cf),
			FSUI_CSTR("Game options"), WHITE, 0.22f, PANEL, 0.0f, input);
		if (can_continue)
		{
			ask |= DrawPill(dl, S, &right, 690.0f, 58.0f, 20.0f, gamepad ? (swapped ? glyphs.west : glyphs.north) : ICON_PF_F5, Color::Hex(0x7fe0b0),
				FSUI_CSTR("Start / Load"), WHITE, 0.22f, PANEL, 0.0f, input);
		}
		activate |= DrawPill(dl, S, &right, 690.0f, 58.0f, 24.0f, gamepad ? glyphs.confirm(io.ConfigNavSwapGamepadButtons) : ICON_PF_ENTER, Color::Hex(0x7fa4ff),
			can_continue ? FSUI_CSTR("Continue") : FSUI_CSTR("Play"), color, 1.0f, color, 0.25f, input);

		const std::string& title = current->GetTitle(s_prefer_english_titles);
		const float room = S(right - 24.0f - 48.0f);
		float title_size = S(46.0f);
		if (const float width = TextSize(title_size, title).x; width > room)
			title_size = std::max(title_size * room / width * 0.985f, S(28.0f));
		TextOnLine(dl, title_size, S(48.0f, 0.0f).x, S(0.0f, 684.0f).y, WHITE.Pack(1.0f), FitText(title_size, title, room));

		std::string played;
		if (current->last_played_time == 0)
			played = FSUI_STR("Not played yet");
		else if (current->total_played_time >= 60)
			played = fmt::format(FSUI_FSTR("Last played: {}, {} in total"), GameList::FormatTimestamp(current->last_played_time),
				GameList::FormatTimespan(current->total_played_time, true));
		else
			played = fmt::format(FSUI_FSTR("Last played: {}"), GameList::FormatTimestamp(current->last_played_time));
		if (state == PlayState::Trouble)
			played = fmt::format("{}. {}", FSUI_STR("May have problems"), played);
		TextOnLine(dl, S(20.0f), S(48.0f, 0.0f).x, S(0.0f, 732.0f).y, TEXT_DIM.Pack(1.0f), FitText(S(20.0f), played, room));
	}

	// The disc comes out of its case, then the game starts.
	if (launching)
	{
		const GameList::Entry* entry = GameList::GetEntryForPath(s_launch_path.c_str());
		const ImVec2 center = S(disc_from.x + (disc_to.x - disc_from.x) * launch, disc_from.y + (disc_to.y - disc_from.y) * launch);
		const float radius = S(disc_from.radius + (disc_to.radius - disc_from.radius) * launch), spin = static_cast<float>(now - s_launch_time) * (3.0f + 6.0f * launch);
		const std::array<Color, 3> ring = {tint, tint.Mix(WHITE, 0.6f), tint.Mix(BLUE, 0.5f)};
		dl->AddRectFilled(ImVec2(0.0f, 0.0f), io.DisplaySize, NIGHT.Pack(0.45f * launch));
		DrawHoop(dl, center, radius * 1.16f, radius * 1.42f, 0.9f, -0.2f, radius * 0.06f, t * 3.0f, ring, 0.9f * launch, false);
		DrawDisc(dl, center, radius, spin, entry ? GetGameListCover(entry) : nullptr, tint,
			(look == WaveLook::Picture) ? std::min(launch * 4.0f, 1.0f) : 1.0f);
		DrawHoop(dl, center, radius * 1.16f, radius * 1.42f, 0.9f, -0.2f, radius * 0.06f, t * 3.0f, ring, 0.9f * launch, true);
		if (!s_launch_started && now - s_launch_time >= LAUNCH_SECONDS)
		{
			s_launch_started = true;
			DoStartPath(s_launch_path, s_launch_state);
		}
	}

	const bool close = !dialog && !launching && !s_startup_blocks_input && WantsToCloseMenu();
	EndFullscreenWindow();

	if ((activate || (ask && can_continue)) && current)
	{
		// Load the picture for the disc while it's still in the case.
		GetGameListCover(current);
		const auto start = [path = current->path](std::optional<s32> state) {
			s_launch_path = path;
			s_launch_state = state;
			s_launch_time = ImGui::GetTime();
			s_launch_started = false;
			MenuSounds::Play(MenuSounds::Sound::Start);
		};
		if (can_continue && !ask)
			start(VMManager::GetNewestSaveStateSlot(current->serial.c_str(), current->crc));
		else if (!OpenPlayDialog(current, start) && !OpenLoadStateSelectorForGameResume(current))
			start(std::nullopt);
	}
	else if (options && current)
	{
		HandleGameListOptions(current);
	}
	else if (menu)
	{
		OpenWaveMenu();
	}
	else if (close)
	{
		LeaveGameList();
	}

	std::vector<std::pair<const char*, std::string_view>> footer;
	footer.emplace_back(gamepad ? glyphs.dpad_ud : ICON_PF_ARROW_UP ICON_PF_ARROW_DOWN, FSUI_VSTR("Select Game"));
	if (pages)
		footer.emplace_back(gamepad ? ICON_PF_LEFT_SHOULDER_L1 " " ICON_PF_RIGHT_SHOULDER_R1 : ICON_PF_KEY_Q " " ICON_PF_KEY_E, FSUI_VSTR("Change Page"));
	if (with_lights)
	{
		const char* const buttons = pages ? ICON_PF_LEFT_TRIGGER_L2 " " ICON_PF_RIGHT_TRIGGER_R2 : ICON_PF_LEFT_SHOULDER_L1 " " ICON_PF_RIGHT_SHOULDER_R1;
		footer.emplace_back(gamepad ? buttons : ICON_PF_F4, FSUI_VSTR("Pick a light"));
	}
	footer.emplace_back(gamepad ? glyphs.start : ICON_PF_F2, FSUI_VSTR("Menu"));
	footer.emplace_back(gamepad ? glyphs.cancel(io.ConfigNavSwapGamepadButtons) : ICON_PF_ESC, pages ? FSUI_VSTR("Exit") : FSUI_VSTR("Back"));
	SetFullscreenFooterText(footer);
}

bool FullscreenUI::IsGameLaunching()
{
	return !s_launch_path.empty();
}

void FullscreenUI::ResetGameLaunch()
{
	s_launch_path.clear();
	s_launch_started = false;
}

void FullscreenUI::OpenWaveMenu()
{
	ImGuiFullscreen::ChoiceDialogOptions options = {
		{FSUI_ICONSTR(ICON_FA_WRENCH, "Settings"), false},
		{FSUI_ICONSTR(ICON_FA_FOLDER_OPEN, "Folders With My Games"), false},
		{FSUI_ICONSTR(ICON_FA_IMAGE, "Download Covers"), false},
		{FSUI_ICONSTR(ICON_FA_MAGNIFYING_GLASS, "Look For New Games"), false},
		{FSUI_ICONSTR(ICON_FA_PAINTBRUSH, "Change Look"), false},
		{FSUI_ICONSTR(ICON_FA_BORDER_ALL, "Show As Grid Or List"), false},
		{FSUI_ICONSTR(ICON_FA_POWER_OFF, "Close PCSX2"), false},
		{FSUI_ICONSTR(ICON_FA_SQUARE_XMARK, "Close Menu"), false},
	};
	OpenChoiceDialog(FSUI_CSTR("Menu"), false, std::move(options), [](s32 index, const std::string& title, bool checked) {
		CloseChoiceDialog();
		switch (index)
		{
			case 0:
				SwitchToSettings();
				break;
			case 1:
				s_current_main_window = MainWindowType::GameListSettings;
				QueueResetFocus(FocusResetType::WindowChanged);
				break;
			case 2:
				OpenFindCoversDialog();
				return;
			case 3:
				ShowToast(std::string(), FSUI_STR("Scanning for new games..."), 4.0f);
				Host::RefreshGameListAsync(false);
				break;
			case 4:
				OpenWaveLookMenu();
				break;
			case 5:
				s_game_list_view = GameListView::Grid;
				QueueResetFocus(FocusResetType::WindowChanged);
				break;
			case 6:
				DoRequestExit();
				break;
			default:
				break;
		}
	});
}

void FullscreenUI::OpenWaveLookMenu()
{
	const WaveLook look = GetWaveLook();
	ImGuiFullscreen::ChoiceDialogOptions options;
	for (size_t i = 0; i < std::size(s_wave_look_names); i++)
		options.emplace_back(Host::TranslateToString(TR_CONTEXT, s_wave_look_names[i]), look == static_cast<WaveLook>(i));
	OpenChoiceDialog(FSUI_CSTR("Change Look"), true, std::move(options), [](s32 index, const std::string& title, bool checked) {
		if (index >= 0)
		{
			Host::SetBaseIntSettingValue("UI", "FullscreenUIWaveLook", index);
			Host::CommitBaseSettingChanges();
		}
		CloseChoiceDialog();
	});
}

//////////////////////////////////////////////////////////////////////////
// Pages
//////////////////////////////////////////////////////////////////////////

namespace
{
	struct PageInfo
	{
		FullscreenUI::MainWindowType window;
		const char* name;
		const char* icon;
	};
	constexpr std::array<PageInfo, 5> s_all_pages = {{
		{FullscreenUI::MainWindowType::GameList, FSUI_NSTR("Game Library"), "fullscreenui/media-cdrom.svg"},
		{FullscreenUI::MainWindowType::StartGame, FSUI_NSTR("Start Game"), "fullscreenui/start-game.svg"},
		{FullscreenUI::MainWindowType::Browser, FSUI_NSTR("Browser"), "fullscreenui/browser.svg"},
		{FullscreenUI::MainWindowType::Settings, FSUI_NSTR("Settings"), "fullscreenui/applications-system.svg"},
		{FullscreenUI::MainWindowType::Exit, FSUI_NSTR("Exit"), "fullscreenui/exit.svg"},
	}};
	constexpr float PAGES_HEIGHT = 78.0f;
} // namespace

/// The browser isn't part of every build.
static std::span<const PageInfo> GetPages()
{
	static const std::vector<PageInfo> pages = []() {
		std::vector<PageInfo> result;
		for (const PageInfo& page : s_all_pages)
		{
			if (page.window != FullscreenUI::MainWindowType::Browser || Host::IsWebBrowserAvailable())
				result.push_back(page);
		}
		return result;
	}();
	return pages;
}

static ImU32 FadeColor(ImU32 color, float alpha)
{
	return (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(static_cast<float>(color >> IM_COL32_A_SHIFT) * alpha) << IM_COL32_A_SHIFT);
}

/// The first time a page is opened its pictures are loaded, the movement waits for that instead of skipping ahead.
static float GetPageStep()
{
	return std::min(ImGui::GetIO().DeltaTime, 1.0f / 30.0f);
}

static s32 GetCurrentPage()
{
	const std::span<const PageInfo> pages = GetPages();
	const auto it = std::find_if(pages.begin(), pages.end(), [](const PageInfo& page) { return page.window == FullscreenUI::s_current_main_window; });
	return (it != pages.end()) ? static_cast<s32>(it - pages.begin()) : -1;
}

bool FullscreenUI::ArePagesEnabled()
{
	return Host::GetBaseBoolSettingValue("UI", "FullscreenUIPages", true);
}

bool FullscreenUI::ArePagesShown()
{
	// The settings of a single game are not a page, they were opened from it.
	const bool game_settings = (s_current_main_window == MainWindowType::Settings && s_game_settings_interface);
	return GetCurrentPage() >= 0 && !game_settings && !VMManager::HasValidVM() && ArePagesEnabled();
}

float FullscreenUI::GetPagesHeight()
{
	return ArePagesShown() ? std::floor(Sheet()(0.0f, PAGES_HEIGHT).y) : 0.0f;
}

/// Whether something else needs the buttons.
bool FullscreenUI::ArePagesBusy()
{
	return AreAnyDialogsOpen() || ImGuiFullscreen::IsMessageBoxDialogOpen() || ImGuiFullscreen::IsInputDialogOpen() ||
	       ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) || ImGui::GetIO().WantTextInput ||
	       ImGui::GetCurrentContext()->NavWindowingTarget || !s_launch_path.empty() || s_startup_blocks_input ||
	       VMManager::GetState() != VMState::Shutdown;
}

void FullscreenUI::SwitchToPage(s32 page)
{
	const MainWindowType window = GetPages()[page].window;
	switch (window)
	{
		case MainWindowType::GameList:
			SwitchToGameList();
			break;
		case MainWindowType::Settings:
			SwitchToSettings();
			break;
		default:
			s_current_main_window = window;
			break;
	}
	QueueResetFocus(FocusResetType::WindowChanged);
}

void FullscreenUI::AnimatePage(bool keep_background)
{
	const s32 page = ArePagesShown() ? GetCurrentPage() : -1;
	s_pages_appeared = (page >= 0 && s_page < 0);
	if (page != s_page)
	{
		if (page >= 0 && s_page >= 0)
		{
			s_page_time = 0.0f;
			s_page_from = (page > s_page) ? 1.0f : -1.0f;
		}
		s_page = page;
	}
	if (page < 0)
		return;

	if (s_page_time >= PAGE_SECONDS)
		return;

	const float eased = GetPageProgress();
	s_page_time += GetPageStep();
	const float move = Sheet()(PAGE_MOVES) * s_page_from * (1.0f - eased);
	const ImGuiContext& g = *ImGui::GetCurrentContext();
	for (ImGuiWindow* window : g.Windows)
	{
		if (!window->Active || window->Hidden || (window->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip)))
			continue;

		ImVector<ImDrawVert>& vertices = window->DrawList->VtxBuffer;
		int first = 0;
		if (vertices.Size >= 4 && vertices[0].pos.x == window->Pos.x && vertices[0].pos.y == window->Pos.y)
		{
			// The background covers the whole width, it would leave a gap.
			first = 4;
			for (int i = 0; i < first && !keep_background; i++)
				vertices[i].col = FadeColor(vertices[i].col, eased);
		}
		for (int i = first; i < vertices.Size; i++)
		{
			vertices[i].pos.x += move;
			vertices[i].col = FadeColor(vertices[i].col, eased);
		}

		// What the text is cut off at moves along, except the edges of the screen.
		for (ImDrawCmd& cmd : window->DrawList->CmdBuffer)
		{
			const float width = ImGui::GetIO().DisplaySize.x;
			if (cmd.ClipRect.x > 0.0f)
				cmd.ClipRect.x = std::clamp(cmd.ClipRect.x + move, 0.0f, width - 1.0f);
			if (cmd.ClipRect.z < width)
				cmd.ClipRect.z = std::clamp(cmd.ClipRect.z + move, cmd.ClipRect.x + 1.0f, width);
		}
	}
}

void FullscreenUI::DrawPages()
{
	const s32 page = s_page;
	const std::span<const PageInfo> pages = GetPages();
	const double now = ImGui::GetTime();
	if (page < 0)
		return;

	const Sheet S;
	const ImGuiIO& io = ImGui::GetIO();
	const float launch = s_launch_path.empty() ? 0.0f : Smooth(static_cast<float>(now - s_launch_time) / static_cast<float>(LAUNCH_SECONDS));
	const float alpha = 1.0f - launch;
	const bool input = !ArePagesBusy();

	// Not one of the usual windows, those would end up behind the page.
	ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
	ImGui::SetNextWindowSize(ImVec2(io.DisplaySize.x, GetPagesHeight()));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	ImGui::Begin("pages", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
	ImGui::PopStyleVar();
	ImDrawList* dl = ImGui::GetWindowDrawList();

	const float middle = S(0.0f, 39.0f).y;
	const bool cases = (pages[page].window == MainWindowType::GameList && s_game_list_view == GameListView::Cases);
	const bool own_look = AreWavesEnabled() || cases;
	const ImVec4& theme_text = ImGuiFullscreen::UIPrimaryTextColor;
	if (!own_look)
		dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(io.DisplaySize.x, GetPagesHeight()), ImGui::GetColorU32(ImGuiFullscreen::UIPrimaryColor));
	else if (!cases && s_custom_background_enabled && s_custom_background_texture)
		dl->AddRectFilled(ImVec2(0.0f, 0.0f), ImVec2(io.DisplaySize.x, GetPagesHeight()), NIGHT.Pack(0.55f * alpha));
	const Color outside = own_look ? TEXT : Color{theme_text.x * 255.0f, theme_text.y * 255.0f, theme_text.z * 255.0f};

	// How wide everything is. Long names in other languages make it smaller.
	const bool gamepad = IsGamepadInputSource();
	const char* const left_key = gamepad ? ICON_PF_LEFT_SHOULDER_L1 : ICON_PF_KEY_Q;
	const char* const right_key = gamepad ? ICON_PF_RIGHT_SHOULDER_R1 : ICON_PF_KEY_E;
	std::array<const char*, s_all_pages.size()> names;
	std::array<float, s_all_pages.size() + 1> edges = {};
	float zoom = 1.0f;
	const auto measure = [&]() {
		for (size_t i = 0; i < pages.size(); i++)
		{
			names[i] = Host::TranslateToCString(TR_CONTEXT, pages[i].name);
			edges[i + 1] = edges[i] + S(66.0f * zoom) + TextSize(S(20.0f * zoom), names[i]).x;
		}
	};
	measure();
	const float& total = edges[pages.size()];
	const float room_for_pages = (pages.size() > 4) ? 730.0f : 640.0f;
	if (total > S(room_for_pages))
	{
		zoom = S(room_for_pages - 5.0f) / total;
		measure();
	}
	const float left = std::floor(S(610.0f, 0.0f).x - total * 0.5f); // the battery and the clock need more room on the right
	const float half = S(23.0f), text_size = S(20.0f * zoom), icon = S(24.0f * zoom);

	// Frosted glass
	const ImVec2 bar_min(left - S(6.0f), middle - half - S(6.0f)), bar_max(left + total + S(6.0f), middle + half + S(6.0f));
	dl->AddRectFilled(bar_min, bar_max, PANEL.Pack((own_look ? 0.66f : 0.92f) * alpha), half + S(6.0f));
	dl->AddRect(bar_min, bar_max, WHITE.Pack(0.14f * alpha), half + S(6.0f), S(1.0f));

	// The light slides to the page. The side in front is a little faster, so it stretches on the way.
	static float s_from = 0.0f, s_to = 0.0f;
	const float from = edges[page], to = edges[page + 1];
	if (s_pages_appeared)
	{
		s_from = from;
		s_to = to;
	}
	const float step = GetPageStep();
	const float fast = 1.0f - std::exp(-step * 19.0f), slow = 1.0f - std::exp(-step * 12.0f);
	const bool to_the_right = (to > s_to);
	s_from += (from - s_from) * (to_the_right ? slow : fast);
	s_to += (to - s_to) * (to_the_right ? fast : slow);
	const Color light = Color::Hex(0x8fc4ff);
	const ImVec2 light_min(left + s_from, middle - half), light_max(left + s_to, middle + half);
	for (int i = 3; i > 0; i--)
	{
		const float grow = S(2.5f) * static_cast<float>(i);
		dl->AddRectFilled(ImVec2(light_min.x - grow, light_min.y - grow), ImVec2(light_max.x + grow, light_max.y + grow), light.Pack(0.07f * alpha), half + grow);
	}
	dl->AddRectFilled(light_min, light_max, Color::Hex(0x2f57b4).Pack(0.88f * alpha), half);
	dl->AddRect(light_min, light_max, light.Pack(alpha), half, S(1.0f));

	s32 chosen = page;
	for (s32 i = 0; i < static_cast<s32>(pages.size()); i++)
	{
		// Lights up while the light is on it
		const float width = edges[i + 1] - edges[i];
		const float covered = std::clamp((std::min(s_to, edges[i + 1]) - std::max(s_from, edges[i])) / width, 0.0f, 1.0f);
		const ImU32 color = Color::Hex(0xa9b6cf).Mix(WHITE, covered).Pack(alpha);
		const float x = left + edges[i] + S(16.0f * zoom);
		const ImVec2 icon_min(std::floor(x), std::floor(middle - icon * 0.5f)), icon_size(icon, icon);
		if (GSTexture* const texture = ImGuiFullscreen::GetCachedSvgTexture(pages[i].icon, icon_size, SvgScaling::Fit))
		{
			const ImVec2 uv(icon / static_cast<float>(texture->GetWidth()), icon / static_cast<float>(texture->GetHeight()));
			dl->AddImage(reinterpret_cast<ImTextureID>(texture->GetNativeHandle()), icon_min, ImVec2(icon_min.x + icon, icon_min.y + icon),
				ImVec2(0.0f, 0.0f), uv, color);
		}
		TextOnLine(dl, text_size, x + icon + S(9.0f * zoom), middle, color, names[i]);
		if (input && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
			ImGui::IsMouseHoveringRect(ImVec2(left + edges[i], bar_min.y), ImVec2(left + edges[i + 1], bar_max.y), false))
		{
			chosen = i;
		}
	}

	// Buttons on both sides
	const float key_size = S(30.0f);
	const auto key = [&](const char* glyph, float x, ImGuiKey button, ImGuiKey keyboard, s32 step) {
		const float width = TextSize(key_size, glyph).x;
		x -= (step < 0) ? width : 0.0f;
		const bool held = input && (ImGui::IsKeyDown(button) || ImGui::IsKeyDown(keyboard));
		TextOnLine(dl, key_size, x, middle, outside.Pack((held ? 0.55f : 0.95f) * alpha), glyph);
		const bool tapped = ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
		                    ImGui::IsMouseHoveringRect(ImVec2(x - S(8.0f), bar_min.y), ImVec2(x + width + S(8.0f), bar_max.y), false);
		if (input && (tapped || ImGui::IsKeyPressed(button, false) || ImGui::IsKeyPressed(keyboard, false)))
			chosen = (page + step + static_cast<s32>(pages.size())) % static_cast<s32>(pages.size());
	};
	key(left_key, bar_min.x - S(12.0f), ImGuiKey_GamepadL1, ImGuiKey_Q, -1);
	key(right_key, bar_max.x + S(12.0f), ImGuiKey_GamepadR1, ImGuiKey_E, 1);

	const std::string clock = GetClockText();
	const float clock_x = S(1240.0f, 0.0f).x - TextSize(S(20.0f), clock).x;
	TextOnLine(dl, S(20.0f), clock_x, S(0.0f, 42.0f).y, outside.Pack(alpha), clock);
	Battery::Draw(dl, g_large_font.first, GSConfig.OsdBatteryLook, clock_x - S(BATTERY_GAP), S(0.0f, 42.0f).y, S(BATTERY_HEIGHT), outside.Pack(0.9f * alpha));

	if (Achievements::IsActive())
	{
		const auto lock = Achievements::GetLock();
		if (const char* const user = Achievements::GetLoggedInUserName())
		{
			const float size = S(32.0f), x = S(40.0f, 0.0f).x;
			if (const std::string badge = Achievements::GetLoggedInUserBadgePath(); !badge.empty())
			{
				dl->AddImageRounded(reinterpret_cast<ImTextureID>(ImGuiFullscreen::GetCachedTextureAsync(badge)->GetNativeHandle()), ImVec2(x, middle - size * 0.5f),
					ImVec2(x + size, middle + size * 0.5f), ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), WHITE.Pack(alpha), S(6.0f));
			}
			const float name_x = x + size + S(10.0f), room = bar_min.x - S(60.0f) - name_x;
			if (room > S(40.0f))
				TextOnLine(dl, S(18.0f), name_x, middle, outside.Pack(0.9f * alpha), FitText(S(18.0f), user, room));
		}
	}
	ImGui::End();

	if (chosen != page)
	{
		SwitchToPage(chosen);
		MenuSounds::Play(MenuSounds::Sound::Page);
	}
}
