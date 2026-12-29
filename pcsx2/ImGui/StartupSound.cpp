// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "ImGui/StartupSound.h"

#include "common/Console.h"
#include "common/FileSystem.h"
#include "common/Path.h"
#include "common/StringUtil.h"
#include "common/Threading.h"

#include "cubeb/cubeb.h"

#ifdef _WIN32
#include "common/RedtapeWindows.h"
#include <objbase.h>
#endif

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "dr_mp3.h"
#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#include "dr_wav.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace
{
	using Clock = std::chrono::steady_clock;

	constexpr float READ_SECONDS = 12.0f; ///< only this much of a long file is looked at
	constexpr float PLAY_SECONDS = 5.0f; ///< and only this much of it is played
	constexpr float CUT_FADE_SECONDS = 1.0f;
	constexpr float SKIP_FADE_SECONDS = 0.25f;
	constexpr float LEAD_SECONDS = 0.03f; ///< what's kept of the silence at the start
	constexpr float SWELL_SECONDS = 1.5f; ///< the loudest moment is searched in here

	struct Sound
	{
		std::vector<float> samples; ///< stereo
		u32 rate = 0;
		StartupSound::Shape shape;

		size_t position = 0; ///< only for the audio callback
		float gain = 1.0f; ///< only for the audio callback
		std::atomic_bool fade_out{false};
		std::atomic_bool finished{false};

		size_t Frames() const { return samples.size() / 2; }
	};

	enum class State
	{
		None,
		Loading,
		Ready,
		Playing,
	};

	struct Player
	{
		std::thread thread;
		std::mutex mutex;
		std::condition_variable wake;
		State state = State::None;
		bool play = false;
		bool stop = false;
		std::shared_ptr<Sound> sound;
		std::optional<float> heard;
		Clock::time_point heard_when;

		~Player() { StartupSound::Stop(); }
	};
} // namespace

static Player s_player;

static bool Decode(const std::string& path, Sound* sound)
{
	const std::optional<std::vector<u8>> file = FileSystem::ReadBinaryFile(path.c_str());
	if (!file.has_value() || file->empty())
		return false;

	std::vector<float> read;
	u32 channels = 0;
	u64 frames = 0;
	const auto prepare = [&](u32 file_channels, u32 rate) {
		channels = file_channels;
		sound->rate = rate;
		if (channels == 0 || channels > 8 || rate < 8000 || rate > 192000)
			return false;
		read.resize(static_cast<size_t>(READ_SECONDS * static_cast<float>(rate)) * channels);
		return true;
	};

	if (StringUtil::compareNoCase(Path::GetExtension(path), "wav"))
	{
		drwav wav;
		if (!drwav_init_memory(&wav, file->data(), file->size(), nullptr))
			return false;
		if (prepare(wav.channels, wav.sampleRate))
			frames = drwav_read_pcm_frames_f32(&wav, read.size() / channels, read.data());
		drwav_uninit(&wav);
	}
	else
	{
		drmp3 mp3;
		if (!drmp3_init_memory(&mp3, file->data(), file->size(), nullptr))
			return false;
		if (prepare(mp3.channels, mp3.sampleRate))
			frames = drmp3_read_pcm_frames_f32(&mp3, read.size() / channels, read.data());
		drmp3_uninit(&mp3);
	}

	sound->samples.resize(static_cast<size_t>(frames) * 2);
	for (size_t i = 0; i < frames; i++)
	{
		sound->samples[i * 2] = read[i * channels];
		sound->samples[i * 2 + 1] = read[i * channels + ((channels > 1) ? 1 : 0)];
	}
	return frames > 0;
}

/// Cuts off the silence at the start, and finds the moments the animation waits for.
static bool FindShape(Sound* sound)
{
	using StartupSound::Shape;
	const size_t step = static_cast<size_t>(Shape::STEP * static_cast<float>(sound->rate));
	const auto measure = [&]() {
		std::vector<float> loudness;
		for (size_t at = 0; at + step <= sound->Frames(); at += step)
		{
			float sum = 0.0f;
			for (size_t i = at * 2; i < (at + step) * 2; i++)
				sum += sound->samples[i] * sound->samples[i];
			loudness.push_back(std::sqrt(sum / static_cast<float>(step * 2)));
		}
		return loudness;
	};

	std::vector<float> loudness = measure();
	const float loudest = loudness.empty() ? 0.0f : *std::max_element(loudness.begin(), loudness.end());
	if (loudest < 0.0005f)
		return false;

	const auto audible = [loudest](float value) { return value > loudest * 0.02f; };
	const size_t onset = static_cast<size_t>(std::find_if(loudness.begin(), loudness.end(), audible) - loudness.begin()) * step;
	const size_t lead = static_cast<size_t>(LEAD_SECONDS * static_cast<float>(sound->rate));
	const size_t cut = (onset > lead) ? (onset - lead) : 0;
	sound->samples.erase(sound->samples.begin(), sound->samples.begin() + cut * 2);

	const size_t longest = static_cast<size_t>(PLAY_SECONDS * static_cast<float>(sound->rate));
	if (sound->Frames() > longest)
	{
		sound->samples.resize(longest * 2);
		const size_t fade = static_cast<size_t>(CUT_FADE_SECONDS * static_cast<float>(sound->rate));
		for (size_t i = 0; i < fade; i++)
		{
			const float gain = static_cast<float>(i) / static_cast<float>(fade);
			sound->samples[(longest - 1 - i) * 2] *= gain;
			sound->samples[(longest - 1 - i) * 2 + 1] *= gain;
		}
	}

	// Smoothed, single waves of a deep tone would make it flicker.
	loudness = measure();
	if (loudness.empty())
		return false;
	Shape& shape = sound->shape;
	shape.loudness.resize(loudness.size());
	for (size_t i = 0; i < loudness.size(); i++)
	{
		float sum = 0.0f;
		for (int k = -2; k <= 2; k++)
			sum += loudness[static_cast<size_t>(std::clamp<int>(static_cast<int>(i) + k, 0, static_cast<int>(loudness.size()) - 1))];
		shape.loudness[i] = sum / 5.0f;
	}

	shape.onset = static_cast<float>(onset - cut) / static_cast<float>(sound->rate);
	const size_t end = std::min(shape.loudness.size(), static_cast<size_t>((shape.onset + SWELL_SECONDS) / Shape::STEP) + 1);
	const auto peak = std::max_element(shape.loudness.begin(), shape.loudness.begin() + end);
	shape.loudest = (static_cast<float>(peak - shape.loudness.begin()) + 0.5f) * Shape::STEP;
	const float scale = 1.0f / std::max(*peak, 0.0001f);
	for (float& value : shape.loudness)
		value = std::min(value * scale, 1.0f);
	return true;
}

static long DataCallback(cubeb_stream*, void* user, const void*, void* output, long frames)
{
	Sound* const sound = static_cast<Sound*>(user);
	float* out = static_cast<float*>(output);
	const float fade = sound->fade_out.load(std::memory_order_relaxed) ? (1.0f / (SKIP_FADE_SECONDS * static_cast<float>(sound->rate))) : 0.0f;
	long done = 0;
	for (; done < frames && sound->position < sound->Frames() && sound->gain > 0.0f; done++, sound->position++)
	{
		*(out++) = sound->samples[sound->position * 2] * sound->gain;
		*(out++) = sound->samples[sound->position * 2 + 1] * sound->gain;
		sound->gain = std::max(sound->gain - fade, 0.0f);
	}
	return done; // less than what was asked for means that it's over
}

static void StateCallback(cubeb_stream*, void* user, cubeb_state state)
{
	if (state == CUBEB_STATE_DRAINED || state == CUBEB_STATE_ERROR)
		static_cast<Sound*>(user)->finished.store(true, std::memory_order_release);
}

static void PlayOnThread(const std::shared_ptr<Sound>& sound, cubeb_stream* stream)
{
	std::unique_lock lock(s_player.mutex);
	s_player.sound = sound;
	s_player.state = State::Ready;
	s_player.wake.wait(lock, []() { return s_player.play || s_player.stop; });
	if (s_player.stop)
		return;

	lock.unlock();
	const bool started = (cubeb_stream_start(stream) == CUBEB_OK);
	lock.lock();
	if (!started)
		return;

	while (!s_player.stop && !sound->finished.load(std::memory_order_acquire))
	{
		lock.unlock();
		u64 position = 0;
		const bool valid = (cubeb_stream_get_position(stream, &position) == CUBEB_OK);
		const Clock::time_point now = Clock::now();
		lock.lock();
		if (valid && position > 0)
		{
			s_player.state = State::Playing;
			s_player.heard = static_cast<float>(position) / static_cast<float>(sound->rate);
			s_player.heard_when = now;
		}
		s_player.wake.wait_for(lock, std::chrono::milliseconds(10), []() { return s_player.stop; });
	}

	lock.unlock();
	cubeb_stream_stop(stream);
}

static void ThreadMain(std::string path)
{
	Threading::SetNameOfCurrentThread("Startup Sound");
#ifdef _WIN32
	const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
#endif

	const std::shared_ptr<Sound> sound = std::make_shared<Sound>();
	cubeb* context = nullptr;
	cubeb_stream* stream = nullptr;
	if (!Decode(path, sound.get()) || !FindShape(sound.get()))
	{
		Console.ErrorFmt("Startup sound '{}' can't be read.", Path::GetFileName(path));
	}
	else if (cubeb_init(&context, "PCSX2", nullptr) != CUBEB_OK)
	{
		Console.Error("Startup sound: No audio output.");
	}
	else
	{
		cubeb_stream_params params = {};
		params.format = CUBEB_SAMPLE_FLOAT32LE;
		params.rate = sound->rate;
		params.channels = 2;
		params.layout = CUBEB_LAYOUT_STEREO;
		params.prefs = CUBEB_STREAM_PREF_NONE;
		u32 latency = 0;
		if (cubeb_get_min_latency(context, &params, &latency) != CUBEB_OK)
			latency = 0;
		latency = std::max(latency, sound->rate / 40);
		if (cubeb_stream_init(context, &stream, "Startup", nullptr, nullptr, nullptr, &params, latency, DataCallback, StateCallback,
				sound.get()) == CUBEB_OK)
		{
			PlayOnThread(sound, stream);
			cubeb_stream_destroy(stream);
		}
		else
		{
			Console.Error("Startup sound: The audio output can't be opened.");
		}
	}
	if (context)
		cubeb_destroy(context);
#ifdef _WIN32
	if (com)
		CoUninitialize();
#endif

	std::unique_lock lock(s_player.mutex);
	s_player.state = State::None;
}

float StartupSound::Shape::LoudnessAt(float time) const
{
	const float at = time / STEP - 0.5f;
	if (at < 0.0f || loudness.empty())
		return 0.0f;
	const size_t index = static_cast<size_t>(at);
	if (index + 1 >= loudness.size())
		return 0.0f;
	const float between = at - static_cast<float>(index);
	return loudness[index] * (1.0f - between) + loudness[index + 1] * between;
}

bool StartupSound::CanPlay(const std::string& path)
{
	Sound sound;
	return Decode(path, &sound) && FindShape(&sound);
}

void StartupSound::Load(std::string path, bool play_now)
{
	Stop();
	s_player.state = State::Loading;
	s_player.play = play_now;
	s_player.thread = std::thread(ThreadMain, std::move(path));
}

bool StartupSound::IsLoading()
{
	std::unique_lock lock(s_player.mutex);
	return s_player.state == State::Loading;
}

const StartupSound::Shape* StartupSound::GetShape()
{
	std::unique_lock lock(s_player.mutex);
	return s_player.sound ? &s_player.sound->shape : nullptr;
}

void StartupSound::Play()
{
	std::unique_lock lock(s_player.mutex);
	s_player.play = true;
	s_player.wake.notify_all();
}

std::optional<float> StartupSound::GetTime()
{
	std::unique_lock lock(s_player.mutex);
	if (!s_player.heard.has_value())
		return std::nullopt;
	return s_player.heard.value() + std::chrono::duration<float>(Clock::now() - s_player.heard_when).count();
}

void StartupSound::FadeOut()
{
	std::unique_lock lock(s_player.mutex);
	if (s_player.play && s_player.sound)
		s_player.sound->fade_out.store(true, std::memory_order_relaxed);
	else
		s_player.stop = true;
	s_player.wake.notify_all();
}

void StartupSound::Stop()
{
	if (s_player.thread.joinable())
	{
		{
			std::unique_lock lock(s_player.mutex);
			s_player.stop = true;
			s_player.wake.notify_all();
		}
		s_player.thread.join();
	}
	s_player.state = State::None;
	s_player.play = false;
	s_player.stop = false;
	s_player.sound.reset();
	s_player.heard.reset();
}
