// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "Gamepad.h"

#include <QtCore/QEvent>
#include <QtCore/QObject>
#include <QtCore/QPointF>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtWidgets/QWidget>

class BrowserWindow;

/// The arrow. It's drawn here, because the one of the system isn't always shown in Gaming Mode.
class PadCursor final : public QWidget
{
public:
	explicit PadCursor(QWidget* parent);

protected:
	void paintEvent(QPaintEvent* event) override;
};

/// Uses the browser with a controller. Everything goes through the same way as a real mouse and a real keyboard.
class PadControl final : public QObject
{
	Q_OBJECT

public:
	PadControl(BrowserWindow* window, Gamepad* gamepad, bool gaming_mode);
	~PadControl() override;

	void updateHints();
	bool isUsed() const { return m_pad_used; }

protected:
	bool eventFilter(QObject* object, QEvent* event) override;

private:
	void onPressed(Gamepad::Button button, bool repeated);
	void onReleased(Gamepad::Button button);
	void onSticks(const QPointF& left, const QPointF& right, float seconds);
	void setPadUsed(bool used);
	void showCursor(bool shown);
	void placeCursor();
	void sendMouse(QEvent::Type type, Qt::MouseButton button);
	void sendKey(int key, const QString& text = {});
	void moveChoice(int x, int y);
	bool isChoosing() const;
	/// The window at the cursor, lists on websites have one of their own.
	QWidget* windowAtCursor() const;
	QWidget* popup() const;
	void checkKeyboard();

	BrowserWindow* m_window;
	Gamepad* m_gamepad;
	QPointer<PadCursor> m_cursor;
	QPointF m_position; // on the screen
	QPointF m_scroll_rest;
	Qt::MouseButtons m_buttons;
	QTimer m_hide_timer;
	QTimer m_keyboard_timer;
	/// Where the cursor was moved the last time.
	QPointer<QWidget> m_pointed;
	bool m_gaming_mode;
	bool m_pad_used = false;
	bool m_choosing = false; // with the directions instead of the cursor
	bool m_sending = false;
	bool m_real_keyboard = false;
};
