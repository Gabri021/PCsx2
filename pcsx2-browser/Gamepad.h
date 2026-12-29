// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtCore/QElapsedTimer>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QPointF>
#include <QtCore/QTimer>

struct SDL_Gamepad;

/// All controllers together count as one. It only looks at them while the window is there.
class Gamepad final : public QObject
{
	Q_OBJECT

public:
	enum Button
	{
		South,
		East,
		West,
		North,
		Select,
		Start,
		LeftStick,
		RightStick,
		L1,
		R1,
		L2,
		R2,
		Up,
		Down,
		Left,
		Right,
		COUNT
	};
	Q_ENUM(Button)

	explicit Gamepad(QObject* parent = nullptr);
	~Gamepad() override;

	void setEnabled(bool enabled);
	/// Like "A" or "Cross", depending on the controller.
	QString buttonName(Button button) const;

Q_SIGNALS:
	/// Directions are repeated while they're held.
	void pressed(Gamepad::Button button, bool repeated);
	void released(Gamepad::Button button);
	/// Comes about 100 times per second while a stick is used. Both go from -1 to 1.
	void sticksMoved(const QPointF& left, const QPointF& right, float seconds);

private:
	void poll();

	QList<SDL_Gamepad*> m_gamepads;
	QTimer m_timer;
	QElapsedTimer m_clock;
	quint32 m_down = 0;
	/// Everything that was held when it started, that was still meant for the menu.
	quint32 m_ignored = 0;
	qint64 m_repeat_at = 0;
	qint64 m_last = 0;
	bool m_started = false;
	bool m_first = true;
};
