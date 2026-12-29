// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "Gamepad.h"

#include <QtCore/QDebug>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>

static constexpr float DEAD_ZONE = 0.18f;

Gamepad::Gamepad(QObject* parent)
	: QObject(parent)
{
	m_timer.setTimerType(Qt::PreciseTimer);
	m_timer.setInterval(10);
	connect(&m_timer, &QTimer::timeout, this, &Gamepad::poll);
}

Gamepad::~Gamepad()
{
	setEnabled(false);
}

void Gamepad::setEnabled(bool enabled)
{
	if (m_started == enabled)
		return;

	if (enabled)
	{
		// There's no window that SDL knows about.
		SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
		SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
		if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD))
		{
			qWarning() << "Controllers can't be used:" << SDL_GetError();
			return;
		}
		m_first = true;
		m_down = 0;
		m_last = 0;
		m_clock.start();
		m_timer.start();
	}
	else
	{
		m_timer.stop();
		for (SDL_Gamepad* gamepad : std::as_const(m_gamepads))
			SDL_CloseGamepad(gamepad);
		m_gamepads.clear();
		SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
	}
	m_started = enabled;
}

void Gamepad::poll()
{
	SDL_Event event;
	while (SDL_PollEvent(&event))
	{
		if (event.type == SDL_EVENT_GAMEPAD_ADDED)
		{
			if (SDL_Gamepad* const gamepad = SDL_OpenGamepad(event.gdevice.which))
				m_gamepads.append(gamepad);
		}
		else if (event.type == SDL_EVENT_GAMEPAD_REMOVED)
		{
			if (SDL_Gamepad* const gamepad = SDL_GetGamepadFromID(event.gdevice.which); gamepad && m_gamepads.removeAll(gamepad) > 0)
				SDL_CloseGamepad(gamepad);
		}
	}

	static constexpr std::pair<Button, SDL_GamepadButton> buttons[] = {
		{South, SDL_GAMEPAD_BUTTON_SOUTH},
		{East, SDL_GAMEPAD_BUTTON_EAST},
		{West, SDL_GAMEPAD_BUTTON_WEST},
		{North, SDL_GAMEPAD_BUTTON_NORTH},
		{Select, SDL_GAMEPAD_BUTTON_BACK},
		{Start, SDL_GAMEPAD_BUTTON_START},
		{LeftStick, SDL_GAMEPAD_BUTTON_LEFT_STICK},
		{RightStick, SDL_GAMEPAD_BUTTON_RIGHT_STICK},
		{L1, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
		{R1, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
		{Up, SDL_GAMEPAD_BUTTON_DPAD_UP},
		{Down, SDL_GAMEPAD_BUTTON_DPAD_DOWN},
		{Left, SDL_GAMEPAD_BUTTON_DPAD_LEFT},
		{Right, SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
	};

	quint32 down = 0;
	QPointF left, right;
	for (SDL_Gamepad* gamepad : std::as_const(m_gamepads))
	{
		for (const auto& [button, sdl_button] : buttons)
		{
			if (SDL_GetGamepadButton(gamepad, sdl_button))
				down |= 1u << button;
		}
		const auto axis = [gamepad](SDL_GamepadAxis which) { return static_cast<float>(SDL_GetGamepadAxis(gamepad, which)) / 32767.0f; };
		if (axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 0.5f)
			down |= 1u << L2;
		if (axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 0.5f)
			down |= 1u << R2;

		const auto stick = [&](SDL_GamepadAxis x, SDL_GamepadAxis y, QPointF& result) {
			const float dx = axis(x), dy = axis(y), length = std::hypot(dx, dy);
			if (length < DEAD_ZONE)
				return;
			// Slow in the middle, for small links.
			const float strength = std::pow(std::min((length - DEAD_ZONE) / (1.0f - DEAD_ZONE), 1.0f), 2.0f);
			const QPointF moved(dx / length * strength, dy / length * strength);
			if (moved.manhattanLength() > result.manhattanLength())
				result = moved;
		};
		stick(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, left);
		stick(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, right);
	}

	const qint64 now = m_clock.elapsed();
	// The timer is late when a page keeps the window busy. After a longer break it shouldn't jump.
	const float seconds = static_cast<float>(std::clamp<qint64>(now - std::exchange(m_last, now), 1, 50)) / 1000.0f;
	static constexpr quint32 REPEATED = (1u << Up) | (1u << Down) | (1u << Left) | (1u << Right) | (1u << West);
	if (m_first)
	{
		// The controllers only show up after a moment.
		m_ignored = down;
		m_first = m_gamepads.isEmpty();
	}
	m_ignored &= down;
	down &= ~m_ignored;

	const quint32 changed = down ^ std::exchange(m_down, down);
	for (int i = 0; i < COUNT; i++)
	{
		const quint32 bit = 1u << i;
		if ((changed & bit) && (down & bit))
		{
			m_repeat_at = now + 380;
			Q_EMIT pressed(static_cast<Button>(i), false);
		}
		else if (changed & bit)
		{
			Q_EMIT released(static_cast<Button>(i));
		}
		else if ((down & bit & REPEATED) && now >= m_repeat_at)
		{
			m_repeat_at = now + 70;
			Q_EMIT pressed(static_cast<Button>(i), true);
		}
	}

	if (!left.isNull() || !right.isNull())
		Q_EMIT sticksMoved(left, right, seconds);
}

QString Gamepad::buttonName(Button button) const
{
	const SDL_GamepadType type = m_gamepads.isEmpty() ? SDL_GAMEPAD_TYPE_XBOX360 : SDL_GetGamepadType(m_gamepads.first());
	const bool playstation = (type == SDL_GAMEPAD_TYPE_PS3 || type == SDL_GAMEPAD_TYPE_PS4 || type == SDL_GAMEPAD_TYPE_PS5);
	const bool nintendo = (type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO);
	switch (button)
	{
		case South:
			return playstation ? QStringLiteral("✕") : (nintendo ? QStringLiteral("B") : QStringLiteral("A"));
		case East:
			return playstation ? QStringLiteral("○") : (nintendo ? QStringLiteral("A") : QStringLiteral("B"));
		case West:
			return playstation ? QStringLiteral("□") : (nintendo ? QStringLiteral("Y") : QStringLiteral("X"));
		case North:
			return playstation ? QStringLiteral("△") : (nintendo ? QStringLiteral("X") : QStringLiteral("Y"));
		case Select:
			return tr("Select");
		case Start:
			return tr("Start");
		case L1:
			return QStringLiteral("L1");
		case R1:
			return QStringLiteral("R1");
		case L2:
			return QStringLiteral("L2");
		case R2:
			return QStringLiteral("R2");
		default:
			return {};
	}
}
