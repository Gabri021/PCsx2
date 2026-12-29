// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtCore/QString>
#include <QtGui/QFont>

class QPushButton;
class QWidget;

/// The colors of the waves in the menu of PCSX2, and sizes for the screen that's used.
namespace Style
{
	/// Loads the fonts from the resources of PCSX2. Has to be called before anything else in here.
	void Initialize(const QString& resources);
	/// 1 on the screen of the Deck, more on a TV.
	void SetScreenHeight(int height);
	double Scale();
	int S(double size);

	QString Sheet();
	QFont IconFont(double size);

	/// One of the symbols of Font Awesome. The text is for the tooltip and for screen readers.
	QPushButton* IconButton(char16_t icon, const QString& text, QWidget* parent);
	void SetIcon(QPushButton* button, char16_t icon, const QString& text);
} // namespace Style

namespace Icon
{
	inline constexpr char16_t BACK = 0xf060, FORWARD = 0xf061, RELOAD = 0xf2f9, STOP = 0xf00d, HOME = 0xf015, STAR = 0xf005, DOWNLOAD = 0xf019,
							  MENU = 0xf0c9, PLUS = 0x2b, GAMEPAD = 0xf11b, PAUSE = 0xf04c, PLAY = 0xf04b, TRASH = 0xf1f8, PEN = 0xf304, UP = 0xf062,
							  DOWN = 0xf063, FOLDER = 0xf07b, FOLDER_PLUS = 0xf65e, FILE = 0xf15b, CLOCK = 0xf1da, GEAR = 0xf013, BOOKMARK = 0xf02e, REPEAT = 0xf01e,
							  KEYBOARD = 0xf11c;
} // namespace Icon
