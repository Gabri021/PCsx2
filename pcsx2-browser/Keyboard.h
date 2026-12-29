// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtWidgets/QWidget>

class QPushButton;

/// The keyboard on the screen. It never takes the focus away from what's typed into.
class Keyboard final : public QWidget
{
	Q_OBJECT

public:
	explicit Keyboard(QWidget* parent);

	/// "qwerty", or "qwertz" with German letters.
	void setLayoutName(const QString& name);
	static QString DefaultLayoutName();

	void move(int x, int y);
	void pressChosen();
	void toggleShift();

Q_SIGNALS:
	/// The text is empty for keys like Backspace.
	void typed(int key, const QString& text);
	void closeRequested();

private:
	struct Key
	{
		QString text;
		int code = 0;
		double width = 1.0;
		QPushButton* button = nullptr;
	};

	void build();
	void press(const Key& key);
	void choose(int row, int column);

	QList<QList<Key>> m_rows;
	QString m_layout;
	int m_row = 1;
	int m_column = 0;
	bool m_shift = false;
	bool m_symbols = false;
};
