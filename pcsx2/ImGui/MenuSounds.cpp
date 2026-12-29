// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "ImGui/MenuSounds.h"

#include "Config.h"
#include "Host.h"

#include "common/Console.h"
#include "common/FileSystem.h"
#include "common/Threading.h"

#include "cubeb/cubeb.h"
#include "fmt/format.h"
#include "imgui.h"
#include "imgui_internal.h"

#ifdef _WIN32
#include "common/RedtapeWindows.h"
#include <objbase.h>
#endif

#define DR_WAV_NO_STDIO
#include "dr_wav.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace
{
	using MenuSounds::Sound;

	constexpr size_t NUM_SOUNDS = static_cast<size_t>(Sound::Count);
	constexpr std::array<const char*, NUM_SOUNDS> s_names = {
		"move", "back", "choose", "off", "on", "page", "popup", "start", "pause", "saved", "notpossible"};

	constexpr u32 RATE = 48000;
	constexpr size_t MAX_VOICES = 8;
	constexpr auto IDLE_TIME = std::chrono::seconds(30); ///< the audio output is closed after this long without a sound
	constexpr auto RETRY_TIME = std::chrono::seconds(5);
	constexpr int MOVE_FRAMES = 3; ///< how long it can take from a button to the next item

	struct Request
	{
		u8 sound;
		float gain;
	};

	struct Voice
	{
		const std::vector<s16>* samples = nullptr;
		size_t position = 0;
		float gain = 0.0f;
	};

	struct Mixer
	{
		std::thread thread;
		std::mutex mutex;
		std::condition_variable wake;
		std::vector<Request> requests;
		bool stop = false;

		std::array<std::vector<s16>, NUM_SOUNDS> sounds; ///< stereo

		// From the thread to the audio callback
		std::array<Request, 16> queue;
		std::atomic<u32> queued{0};
		std::atomic<u32> taken{0};
		std::atomic_bool broken{false};

		std::array<Voice, MAX_VOICES> voices; ///< only for the audio callback

		~Mixer() { MenuSounds::Stop(); }
	};
} // namespace

static Mixer s_mixer;
static std::atomic<u32> s_wanted{0};
static int s_new_press_frame = -MOVE_FRAMES - 1;
static bool s_prepared = false;

static void LoadSounds()
{
	for (size_t i = 0; i < NUM_SOUNDS; i++)
	{
		std::vector<s16>& samples = s_mixer.sounds[i];
		samples.clear();

		const std::string path = EmuFolders::GetOverridableResourcePath(fmt::format("sounds/menu/{}.wav", s_names[i]));
		const std::optional<std::vector<u8>> file = FileSystem::ReadBinaryFile(path.c_str());
		drwav wav;
		if (!file.has_value() || !drwav_init_memory(&wav, file->data(), file->size(), nullptr))
		{
			Console.WarningFmt("Menu sounds: '{}' can't be read.", path);
			continue;
		}
		if (wav.channels == 2 && wav.sampleRate == RATE && wav.totalPCMFrameCount < RATE * 10)
		{
			samples.resize(static_cast<size_t>(wav.totalPCMFrameCount) * 2);
			samples.resize(static_cast<size_t>(drwav_read_pcm_frames_s16(&wav, wav.totalPCMFrameCount, samples.data())) * 2);
		}
		else
		{
			Console.WarningFmt("Menu sounds: '{}' has to be stereo, 48000 Hz, and shorter than 10 seconds.", path);
		}
		drwav_uninit(&wav);
	}
}

static long DataCallback(cubeb_stream*, void*, const void*, void* output, long frames)
{
	u32 taken = s_mixer.taken.load(std::memory_order_relaxed);
	for (; taken != s_mixer.queued.load(std::memory_order_acquire); taken++)
	{
		const Request& request = s_mixer.queue[taken % s_mixer.queue.size()];
		// The one that's closest to its end makes room.
		const auto left = [](const Voice& voice) { return voice.samples ? (voice.samples->size() - voice.position) : 0; };
		Voice& voice = *std::min_element(s_mixer.voices.begin(), s_mixer.voices.end(),
			[&left](const Voice& a, const Voice& b) { return left(a) < left(b); });
		voice = {&s_mixer.sounds[request.sound], 0, request.gain / 32768.0f};
	}
	s_mixer.taken.store(taken, std::memory_order_release);

	float* const out = static_cast<float*>(output);
	const size_t wanted = static_cast<size_t>(frames) * 2;
	std::fill_n(out, wanted, 0.0f);
	for (Voice& voice : s_mixer.voices)
	{
		if (!voice.samples)
			continue;

		const size_t count = std::min(wanted, voice.samples->size() - voice.position);
		const s16* const samples = voice.samples->data() + voice.position;
		for (size_t i = 0; i < count; i++)
			out[i] += static_cast<float>(samples[i]) * voice.gain;
		voice.position += count;
		if (voice.position == voice.samples->size())
			voice.samples = nullptr;
	}
	for (size_t i = 0; i < wanted; i++)
		out[i] = std::clamp(out[i], -1.0f, 1.0f);
	return frames;
}

static void StateCallback(cubeb_stream*, void*, cubeb_state state)
{
	if (state == CUBEB_STATE_ERROR)
		s_mixer.broken.store(true, std::memory_order_release);
}

static cubeb_stream* OpenStream(cubeb* context)
{
	cubeb_stream_params params = {};
	params.format = CUBEB_SAMPLE_FLOAT32LE;
	params.rate = RATE;
	params.channels = 2;
	params.layout = CUBEB_LAYOUT_STEREO;
	params.prefs = CUBEB_STREAM_PREF_NONE;
	u32 latency = 0;
	if (cubeb_get_min_latency(context, &params, &latency) != CUBEB_OK)
		latency = 0;
	latency = std::max(latency, RATE / 50);

	cubeb_stream* stream = nullptr;
	s_mixer.broken.store(false, std::memory_order_release);
	if (cubeb_stream_init(context, &stream, "Menu", nullptr, nullptr, nullptr, &params, latency, DataCallback, StateCallback, nullptr) != CUBEB_OK)
		return nullptr;
	return stream;
}

static void ThreadMain()
{
	Threading::SetNameOfCurrentThread("Menu Sounds");
#ifdef _WIN32
	const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
#endif

	LoadSounds();

	using Clock = std::chrono::steady_clock;
	cubeb* context = nullptr;
	cubeb_stream* stream = nullptr;
	bool running = false;
	bool complained = false;
	Clock::time_point next_try;
	std::vector<Request> requests;

	const auto close = [&]() {
		if (stream)
		{
			if (running)
				cubeb_stream_stop(stream);
			cubeb_stream_destroy(stream);
		}
		if (context)
			cubeb_destroy(context);
		stream = nullptr;
		context = nullptr;
		running = false;
		s_mixer.voices = {};
		s_mixer.taken.store(s_mixer.queued.load(std::memory_order_relaxed), std::memory_order_relaxed);
	};

	std::unique_lock lock(s_mixer.mutex);
	while (!s_mixer.stop)
	{
		lock.unlock();
		if (s_mixer.broken.exchange(false, std::memory_order_acq_rel))
			close();

		// It's opened before the first sound is needed, that takes a moment.
		if (!stream && Clock::now() >= next_try && (!complained || !requests.empty()))
		{
			if (cubeb_init(&context, "PCSX2", nullptr) == CUBEB_OK)
				stream = OpenStream(context);
			else
				context = nullptr;
			if (!stream)
			{
				if (!std::exchange(complained, true))
					Console.Error("Menu sounds: The audio output can't be opened.");
				close();
				next_try = Clock::now() + RETRY_TIME;
			}
		}
		if (stream && !requests.empty())
		{
			for (const Request& request : requests)
			{
				const u32 queued = s_mixer.queued.load(std::memory_order_relaxed);
				if (queued - s_mixer.taken.load(std::memory_order_acquire) < s_mixer.queue.size())
				{
					s_mixer.queue[queued % s_mixer.queue.size()] = request;
					s_mixer.queued.store(queued + 1, std::memory_order_release);
				}
			}
			if (!running)
				running = (cubeb_stream_start(stream) == CUBEB_OK);
			if (!running)
				s_mixer.broken.store(true, std::memory_order_release);
		}
		requests.clear();

		lock.lock();
		const auto wanted = []() { return s_mixer.stop || !s_mixer.requests.empty(); };
		if (running)
		{
			if (!s_mixer.wake.wait_for(lock, IDLE_TIME, wanted))
			{
				lock.unlock();
				cubeb_stream_stop(stream);
				running = false;
				lock.lock();
			}
		}
		if (!running)
			s_mixer.wake.wait(lock, wanted);
		requests.swap(s_mixer.requests);
	}
	lock.unlock();

	close();
#ifdef _WIN32
	if (com)
		CoUninitialize();
#endif
}

void MenuSounds::Play(Sound sound)
{
	s_wanted.fetch_or(1u << static_cast<u32>(sound), std::memory_order_relaxed);
}

/// Whether one of the buttons which are used for moving went down in this frame.
static bool IsNewPress()
{
	static constexpr std::array keys = {ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight,
		ImGuiKey_GamepadLStickUp, ImGuiKey_GamepadLStickDown, ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight,
		ImGuiKey_GamepadL1, ImGuiKey_GamepadR1, ImGuiKey_GamepadL2, ImGuiKey_GamepadR2, ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_LeftArrow,
		ImGuiKey_RightArrow, ImGuiKey_PageUp, ImGuiKey_PageDown, ImGuiKey_Home, ImGuiKey_End, ImGuiKey_Tab, ImGuiKey_Q, ImGuiKey_E, ImGuiKey_F4};
	return std::any_of(keys.begin(), keys.end(), [](ImGuiKey key) { return ImGui::IsKeyPressed(key, false); });
}

void MenuSounds::PlayForNewPress(Sound sound)
{
	if (IsNewPress())
		Play(sound);
}

void MenuSounds::Update()
{
	const ImGuiContext& g = *ImGui::GetCurrentContext();
	if (IsNewPress())
		s_new_press_frame = g.FrameCount;
	if (g.NavJustMovedToId != 0 && g.FrameCount - s_new_press_frame <= MOVE_FRAMES)
		Play(Sound::Move);

	// The files are read and the output is opened while nobody waits for it.
	const u32 wanted = s_wanted.exchange(0, std::memory_order_relaxed);
	if (wanted == 0 && s_prepared)
		return;
	// One sound per press. Another page also selects something, a moment later.
	if (wanted != 0)
		s_new_press_frame = -MOVE_FRAMES - 1;
	if (!Host::GetBaseBoolSettingValue("UI", "FullscreenUISounds", true))
	{
		s_prepared = true;
		return;
	}
	s_prepared = true;

	const std::unique_lock lock(s_mixer.mutex);
	if (!s_mixer.thread.joinable())
		s_mixer.thread = std::thread(ThreadMain);
	if (wanted == 0)
		return;

	const u32 sound = static_cast<u32>(std::bit_width(wanted)) - 1;
	const float volume = static_cast<float>(std::clamp(Host::GetBaseIntSettingValue("UI", "FullscreenUISoundVolume", DEFAULT_VOLUME), 0, 100)) / 100.0f;
	if (volume <= 0.0f)
		return;

	DevCon.WriteLnFmt("Menu sound: {}", s_names[sound]);
	s_mixer.requests.push_back({static_cast<u8>(sound), volume});
	s_mixer.wake.notify_one();
}

void MenuSounds::Stop()
{
	if (s_mixer.thread.joinable())
	{
		{
			const std::unique_lock lock(s_mixer.mutex);
			s_mixer.stop = true;
			s_mixer.wake.notify_one();
		}
		s_mixer.thread.join();
	}
	s_mixer.stop = false;
	s_mixer.requests.clear();
	s_prepared = false;
	s_wanted.store(0, std::memory_order_relaxed);
}
