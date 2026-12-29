// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "PadControl.h"

#include "BrowserWindow.h"
#include "Keyboard.h"
#include "Overlays.h"
#include "SidePanel.h"
#include "Style.h"
#include "WebView.h"

#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QWindow>
#include <QtGui/qpa/qwindowsysteminterface.h>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLineEdit>

#include <algorithm>
#include <cmath>

using Style::S;

static constexpr float CURSOR_SPEED = 1000.0f; // per second, on the screen of the Deck
static constexpr float SCROLL_SPEED = 1700.0f;

PadCursor::PadCursor(QWidget* parent)
	: QWidget(parent)
{
	setAttribute(Qt::WA_TransparentForMouseEvents);
	setAttribute(Qt::WA_NoSystemBackground);
	setFocusPolicy(Qt::NoFocus);
	setFixedSize(S(28), S(34));
}

void PadCursor::paintEvent(QPaintEvent*)
{
	QPainter painter(this);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.scale(Style::Scale(), Style::Scale());
	QPainterPath arrow;
	arrow.moveTo(2, 2);
	for (const QPointF point : {QPointF(2, 25), QPointF(8, 19.5), QPointF(12, 28.5), QPointF(16.5, 26.5), QPointF(12.5, 17.8), QPointF(20.5, 17.5)})
		arrow.lineTo(point);
	arrow.closeSubpath();
	painter.setPen(QPen(QColor(6, 10, 20), 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	painter.setBrush(QColor(255, 255, 255));
	painter.drawPath(arrow);
}

PadControl::PadControl(BrowserWindow* window, Gamepad* gamepad, bool gaming_mode)
	: QObject(window)
	, m_window(window)
	, m_gamepad(gamepad)
	, m_gaming_mode(gaming_mode)
{
	connect(gamepad, &Gamepad::pressed, this, &PadControl::onPressed);
	connect(gamepad, &Gamepad::released, this, &PadControl::onReleased);
	connect(gamepad, &Gamepad::sticksMoved, this, &PadControl::onSticks);
	connect(window->keyboard(), &Keyboard::typed, this, [this](int key, const QString& text) { sendKey(key, text); });
	connect(window->keyboard(), &Keyboard::closeRequested, window, [window]() { window->setKeyboardShown(false); });

	m_hide_timer.setSingleShot(true);
	m_hide_timer.setInterval(3500);
	connect(&m_hide_timer, &QTimer::timeout, this, [this]() {
		if (m_window->isPageFullScreen())
			showCursor(false);
	});
	// The page needs a moment to say that something can be typed.
	m_keyboard_timer.setSingleShot(true);
	m_keyboard_timer.setInterval(220);
	connect(&m_keyboard_timer, &QTimer::timeout, this, &PadControl::checkKeyboard);

	qApp->installEventFilter(this);
	if (gaming_mode)
		QTimer::singleShot(0, this, [this]() { setPadUsed(true); });
}

PadControl::~PadControl()
{
	qApp->removeEventFilter(this);
	delete m_cursor;
}

void PadControl::updateHints()
{
	if (!m_pad_used)
	{
		m_window->setHints({});
		return;
	}
	const auto hint = [this](Gamepad::Button button, const QString& text) { return QStringLiteral("%1  %2").arg(m_gamepad->buttonName(button), text); };
	if (m_window->keyboard()->isVisible())
	{
		m_window->setHints({hint(Gamepad::South, tr("Type")), hint(Gamepad::West, tr("Delete")), hint(Gamepad::North, tr("Space")),
			hint(Gamepad::L2, tr("Capital Letter")), hint(Gamepad::Start, tr("Enter")), hint(Gamepad::East, tr("Close"))});
	}
	else
	{
		m_window->setHints({hint(Gamepad::South, tr("Click")), hint(Gamepad::East, tr("Back")), hint(Gamepad::West, tr("Keyboard")),
			hint(Gamepad::North, tr("Bookmarks, Downloads")), hint(Gamepad::Select, tr("Address")),
			QStringLiteral("%1 %2  %3").arg(m_gamepad->buttonName(Gamepad::L1), m_gamepad->buttonName(Gamepad::R1), tr("Tabs")),
			hint(Gamepad::L2, tr("Menu")), hint(Gamepad::Start, tr("Back To PCSX2"))});
	}
}

void PadControl::setPadUsed(bool used)
{
	if (m_pad_used == used)
		return;
	m_pad_used = used;
	if (used)
	{
		m_real_keyboard = false;
		if (m_position.isNull())
			m_position = m_window->mapToGlobal(QPointF(m_window->rect().center()));
	}
	else
	{
		showCursor(false);
	}
	updateHints();
}

QWidget* PadControl::popup() const
{
	for (QWidget* const widget : QApplication::topLevelWidgets())
	{
		if (widget != m_window && widget->isVisible() && widget->windowType() != Qt::ToolTip && widget->width() > 1)
			return widget;
	}
	// The lists of websites say that they're tooltips, real ones don't have anything in them.
	for (QWidget* const widget : QApplication::topLevelWidgets())
	{
		if (widget != m_window && widget->isVisible() && !widget->inherits("QTipLabel") && widget->width() > 1)
			return widget;
	}
	return nullptr;
}

QWidget* PadControl::windowAtCursor() const
{
	QWidget* const other = popup();
	return (other && other->geometry().contains(m_position.toPoint())) ? other : m_window;
}

void PadControl::showCursor(bool shown)
{
	if (!shown)
	{
		if (m_cursor)
			m_cursor->hide();
		return;
	}
	placeCursor();
	m_hide_timer.start();
}

void PadControl::placeCursor()
{
	QWidget* const parent = windowAtCursor();
	if (!m_cursor)
		m_cursor = new PadCursor(parent);
	else if (m_cursor->parentWidget() != parent)
		m_cursor->setParent(parent);
	// The tip of the arrow isn't in the corner of the picture.
	m_cursor->move(parent->mapFromGlobal(m_position.toPoint()) - QPoint(S(2), S(2)));
	m_cursor->show();
	m_cursor->raise();
}

void PadControl::sendMouse(QEvent::Type type, Qt::MouseButton button)
{
	const QPointer<QWidget> target = windowAtCursor();
	if (!target->windowHandle())
		return;
	if (type == QEvent::MouseButtonPress)
		m_buttons |= button;
	else if (type == QEvent::MouseButtonRelease)
		m_buttons &= ~Qt::MouseButtons(button);
	m_sending = true;
	QWindowSystemInterface::handleMouseEvent<QWindowSystemInterface::SynchronousDelivery>(
		target->windowHandle(), target->mapFromGlobal(m_position), m_position, m_buttons, button, type);
	m_sending = false;
}

void PadControl::sendKey(int key, const QString& text)
{
	if (!m_window->windowHandle())
		return;
	m_sending = true;
	for (const QEvent::Type type : {QEvent::KeyPress, QEvent::KeyRelease})
	{
		QWindowSystemInterface::handleKeyEvent<QWindowSystemInterface::SynchronousDelivery>(
			m_window->windowHandle(), type, key, (text.size() == 1 && text[0].isUpper()) ? Qt::ShiftModifier : Qt::NoModifier, text);
	}
	m_sending = false;
}

void PadControl::onSticks(const QPointF& left, const QPointF& right, float seconds)
{
	if (!m_window->isActiveWindow() && !m_gaming_mode && !popup())
		return;
	setPadUsed(true);
	if (!left.isNull())
	{
		m_choosing = false;
		m_pointed = m_window->overlay();
		const QRectF area(m_window->mapToGlobal(QPointF()), QSizeF(m_window->size()));
		m_position += left * CURSOR_SPEED * Style::Scale() * seconds;
		m_position.setX(std::clamp(m_position.x(), area.left(), area.right() - 1.0));
		m_position.setY(std::clamp(m_position.y(), area.top(), area.bottom() - 1.0));
		showCursor(true);
		sendMouse(QEvent::MouseMove, Qt::NoButton);
	}
	if (!right.isNull())
	{
		// Whole pixels are sent, the rest is kept for the next time.
		m_scroll_rest -= right * SCROLL_SPEED * Style::Scale() * seconds;
		const QPoint pixels(static_cast<int>(m_scroll_rest.x()), static_cast<int>(m_scroll_rest.y()));
		if (pixels.isNull())
			return;
		m_scroll_rest -= pixels;
		QWidget* const target = windowAtCursor();
		if (!target->windowHandle())
			return;
		m_sending = true;
		QWindowSystemInterface::handleWheelEvent(target->windowHandle(), target->mapFromGlobal(m_position), m_position, pixels, pixels * 2);
		QWindowSystemInterface::sendWindowSystemEvents(QEventLoop::AllEvents);
		m_sending = false;
	}
}

bool PadControl::isChoosing() const
{
	// Something is chosen in every new menu or question, until the cursor is moved.
	const QWidget* const overlay = m_window->overlay();
	return overlay ? (m_pointed != overlay) : (m_choosing && popup());
}

void PadControl::moveChoice(int x, int y)
{
	if (m_window->keyboard()->isVisible())
	{
		m_window->keyboard()->move(x, y);
	}
	else if (Overlay* const overlay = m_window->overlay())
	{
		m_pointed = nullptr;
		showCursor(false);
		BrowserWindow::MoveFocus(overlay, x, y);
	}
	else
	{
		m_choosing = (popup() != nullptr);
		if (m_choosing)
			showCursor(false);
		sendKey((x < 0) ? Qt::Key_Left : (x > 0) ? Qt::Key_Right :
									 (y < 0)     ? Qt::Key_Up :
												   Qt::Key_Down);
	}
}

void PadControl::onPressed(Gamepad::Button button, bool repeated)
{
	if (!m_window->isActiveWindow() && !m_gaming_mode && !popup())
		return;
	setPadUsed(true);

	Keyboard* const keyboard = m_window->keyboard();
	Overlay* const overlay = m_window->overlay();
	const bool typing = keyboard->isVisible();
	if (repeated && button == Gamepad::West && !typing)
		return;

	switch (button)
	{
		case Gamepad::Up:
			moveChoice(0, -1);
			break;
		case Gamepad::Down:
			moveChoice(0, 1);
			break;
		case Gamepad::Left:
			moveChoice(-1, 0);
			break;
		case Gamepad::Right:
			moveChoice(1, 0);
			break;

		case Gamepad::South:
			if (typing && !(m_cursor && m_cursor->isVisible()))
			{
				keyboard->pressChosen();
			}
			else if (isChoosing() && overlay)
			{
				QWidget* const focus = QApplication::focusWidget();
				if (QAbstractButton* const chosen = qobject_cast<QAbstractButton*>(focus))
					chosen->click();
				else if (focus && focus->inputMethodQuery(Qt::ImEnabled).toBool())
					m_window->setKeyboardShown(true);
			}
			else if (isChoosing())
			{
				sendKey(Qt::Key_Return, QStringLiteral("\r"));
				m_choosing = false;
			}
			else
			{
				showCursor(true);
				sendMouse(QEvent::MouseMove, Qt::NoButton);
				sendMouse(QEvent::MouseButtonPress, Qt::LeftButton);
			}
			break;

		case Gamepad::R2:
			showCursor(true);
			sendMouse(QEvent::MouseMove, Qt::NoButton);
			sendMouse(QEvent::MouseButtonPress, Qt::LeftButton);
			break;

		case Gamepad::East:
			if (typing)
				m_window->setKeyboardShown(false);
			else if (popup())
				sendKey(Qt::Key_Escape);
			else if (overlay)
				overlay->back();
			else
				m_window->goBack();
			break;

		case Gamepad::West:
			if (typing)
			{
				sendKey(Qt::Key_Backspace);
			}
			else
			{
				m_window->setKeyboardShown(true);
				showCursor(false);
			}
			break;

		case Gamepad::North:
			if (typing)
				sendKey(Qt::Key_Space, QStringLiteral(" "));
			else if (!overlay || qobject_cast<SidePanel*>(overlay))
				m_window->togglePanel();
			break;

		case Gamepad::L1:
		case Gamepad::R1:
			if (typing)
				sendKey((button == Gamepad::L1) ? Qt::Key_Left : Qt::Key_Right);
			else if (SidePanel* const panel = qobject_cast<SidePanel*>(overlay))
				panel->showNext((button == Gamepad::L1) ? -1 : 1);
			else if (!overlay)
				m_window->switchTab((button == Gamepad::L1) ? -1 : 1);
			break;

		case Gamepad::L2:
			if (typing)
			{
				keyboard->toggleShift();
			}
			else
			{
				showCursor(true);
				sendMouse(QEvent::MouseMove, Qt::NoButton);
				sendMouse(QEvent::MouseButtonPress, Qt::RightButton);
			}
			break;

		case Gamepad::Select:
			if (!overlay && !m_window->isPageFullScreen())
			{
				m_window->editAddress();
				m_window->setKeyboardShown(true);
				showCursor(false);
			}
			break;

		case Gamepad::Start:
			if (typing)
			{
				sendKey(Qt::Key_Return, QStringLiteral("\r"));
				m_keyboard_timer.start();
			}
			else
			{
				Q_EMIT m_window->closeRequested();
			}
			break;

		case Gamepad::RightStick:
			if (!overlay && m_window->view())
				m_window->view()->reload();
			break;

		default:
			break;
	}
}

void PadControl::onReleased(Gamepad::Button button)
{
	// A click has to end, no matter what happened in between.
	if ((button == Gamepad::South || button == Gamepad::R2) && (m_buttons & Qt::LeftButton))
	{
		sendMouse(QEvent::MouseButtonRelease, Qt::LeftButton);
		m_keyboard_timer.start();
	}
	else if (button == Gamepad::L2 && (m_buttons & Qt::RightButton))
	{
		sendMouse(QEvent::MouseButtonRelease, Qt::RightButton);
	}
}

void PadControl::checkKeyboard()
{
	const QWidget* const focus = QApplication::focusWidget();
	// Clicks on the keyboard itself don't change the focus.
	const bool can_type = focus && focus->inputMethodQuery(Qt::ImEnabled).toBool();
	if (can_type && (m_pad_used || m_gaming_mode) && !m_real_keyboard)
	{
		if (!m_window->keyboard()->isVisible())
		{
			m_window->setKeyboardShown(true);
			showCursor(false);
		}
	}
	else if (!can_type)
	{
		m_window->setKeyboardShown(false);
	}
}

bool PadControl::eventFilter(QObject* object, QEvent* event)
{
	if (!m_sending && event->spontaneous())
	{
		switch (event->type())
		{
			case QEvent::MouseMove:
				m_position = static_cast<QMouseEvent*>(event)->globalPosition();
				m_pointed = m_window->overlay();
				m_choosing = false;
				if (m_cursor && m_cursor->isVisible())
					showCursor(false);
				break;
			case QEvent::MouseButtonRelease:
				m_choosing = false;
				m_keyboard_timer.start();
				break;
			case QEvent::KeyPress:
				m_real_keyboard = true;
				if (object == m_window->windowHandle())
					m_window->setKeyboardShown(false);
				break;
			default:
				break;
		}
	}
	return QObject::eventFilter(object, event);
}
