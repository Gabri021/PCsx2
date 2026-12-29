// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "Keyboard.h"

#include "Style.h"

#include <QtCore/QLocale>
#include <QtCore/QTimer>
#include <QtWidgets/QBoxLayout>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QStyle>

using Style::S;

namespace
{
	enum SpecialKey : int
	{
		KEY_SHIFT = -1,
		KEY_SYMBOLS = -2,
		KEY_CLOSE = -3,
	};
} // namespace

Keyboard::Keyboard(QWidget* parent)
	: QWidget(parent)
	, m_layout(DefaultLayoutName())
{
	setObjectName(QStringLiteral("bar"));
	setAttribute(Qt::WA_StyledBackground);
	setLayout(new QVBoxLayout(this));
	layout()->setContentsMargins(S(10), S(8), S(10), S(8));
	layout()->setSpacing(S(5));
	build();
	hide();
}

QString Keyboard::DefaultLayoutName()
{
	const QLocale::Language language = QLocale::system().language();
	return (language == QLocale::German) ? QStringLiteral("qwertz") : QStringLiteral("qwerty");
}

void Keyboard::setLayoutName(const QString& name)
{
	if (m_layout == name)
		return;
	m_layout = name;
	build();
}

void Keyboard::build()
{
	while (QLayoutItem* const item = layout()->takeAt(0))
	{
		// It can be the button that's just being pressed.
		item->widget()->hide();
		item->widget()->deleteLater();
		delete item;
	}
	m_rows.clear();

	const auto letters = [this](const QString& text) {
		QList<Key> keys;
		for (const QString& letter : text.split(QLatin1Char(' ')))
			keys.append({(m_shift && letter != QStringLiteral("ß")) ? letter.toUpper() : letter});
		return keys;
	};
	const Key backspace{QStringLiteral("⌫"), Qt::Key_Backspace, 1.6};
	const Key enter{tr("Enter"), Qt::Key_Return, 1.6};
	const Key shift{QStringLiteral("⇧"), KEY_SHIFT, 1.6};

	if (m_symbols)
	{
		m_rows.append(letters(QStringLiteral("1 2 3 4 5 6 7 8 9 0")) << backspace);
		m_rows.append(letters(QStringLiteral("! \" § $ % & / ( ) = ?")));
		m_rows.append(letters(QStringLiteral("+ * # ' ~ < > | { } [ ]")) << enter);
		m_rows.append(letters(QStringLiteral("\\ ^ ` ´ ; : € @ é è à ç ñ")));
	}
	else if (m_layout == QStringLiteral("qwertz"))
	{
		m_rows.append(letters(QStringLiteral("1 2 3 4 5 6 7 8 9 0 ß")) << backspace);
		m_rows.append(letters(QStringLiteral("q w e r t z u i o p ü")));
		m_rows.append(letters(QStringLiteral("a s d f g h j k l ö ä")) << enter);
		m_rows.append(QList<Key>{shift} << letters(QStringLiteral("y x c v b n m , . -")));
	}
	else
	{
		m_rows.append(letters(QStringLiteral("1 2 3 4 5 6 7 8 9 0")) << backspace);
		m_rows.append(letters(QStringLiteral("q w e r t y u i o p")));
		m_rows.append(letters(QStringLiteral("a s d f g h j k l")) << enter);
		m_rows.append(QList<Key>{shift} << letters(QStringLiteral("z x c v b n m , . -")));
	}
	m_rows.append({
		{m_symbols ? QStringLiteral("abc") : QStringLiteral("#+="), KEY_SYMBOLS, 1.6},
		{QStringLiteral("/")},
		{QStringLiteral("@")},
		{QStringLiteral(" "), Qt::Key_Space, 5.0},
		{QStringLiteral("_")},
		{QStringLiteral(".com"), 0, 1.4},
		{QStringLiteral("◀"), Qt::Key_Left},
		{QStringLiteral("▶"), Qt::Key_Right},
		{tr("Close"), KEY_CLOSE, 1.6},
	});

	for (int row = 0; row < m_rows.size(); row++)
	{
		QWidget* const line = new QWidget(this);
		QHBoxLayout* const line_layout = new QHBoxLayout(line);
		line_layout->setContentsMargins(0, 0, 0, 0);
		line_layout->setSpacing(S(5));
		for (int column = 0; column < m_rows[row].size(); column++)
		{
			Key& key = m_rows[row][column];
			key.button = new QPushButton(QString(key.text).replace(QLatin1Char('&'), QStringLiteral("&&")), line);
			key.button->setObjectName(QStringLiteral("key"));
			key.button->setProperty("strong", key.code != 0 && key.code != Qt::Key_Space);
			key.button->setFocusPolicy(Qt::NoFocus);
			key.button->setFixedHeight(S(46));
			key.button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
			key.button->setAutoRepeat(key.code == Qt::Key_Backspace || key.code == Qt::Key_Left || key.code == Qt::Key_Right);
			key.button->setCheckable(key.code == KEY_SHIFT);
			key.button->setChecked(key.code == KEY_SHIFT && m_shift);
			connect(key.button, &QPushButton::clicked, this, [this, row, column]() {
				choose(row, column);
				press(Key(m_rows[row][column])); // a copy, because it can build new ones
			});
			line_layout->addWidget(key.button, static_cast<int>(key.width * 10.0));
		}
		layout()->addWidget(line);
	}
	choose(std::min<int>(m_row, m_rows.size() - 1), m_column);
}

void Keyboard::choose(int row, int column)
{
	const auto mark = [this](bool on) {
		if (m_row >= m_rows.size() || m_column >= m_rows[m_row].size())
			return;
		QPushButton* const button = m_rows[m_row][m_column].button;
		button->setProperty("chosen", on);
		button->style()->unpolish(button);
		button->style()->polish(button);
	};
	mark(false);
	m_row = row;
	m_column = std::clamp<int>(column, 0, m_rows[row].size() - 1);
	mark(true);
}

void Keyboard::move(int x, int y)
{
	const int row = (m_row + y + m_rows.size()) % m_rows.size();
	if (y != 0)
	{
		// The one which is underneath, they aren't all equally wide.
		const int middle = m_rows[m_row][m_column].button->geometry().center().x();
		int best = 0;
		for (int i = 1; i < m_rows[row].size(); i++)
		{
			const auto distance = [&](int column) { return std::abs(m_rows[row][column].button->geometry().center().x() - middle); };
			const QRect area = m_rows[row][i].button->geometry();
			if ((area.left() <= middle && area.right() >= middle) || distance(i) < distance(best))
				best = i;
			if (area.left() <= middle && area.right() >= middle)
				break;
		}
		choose(row, best);
	}
	else
	{
		choose(m_row, (m_column + x + m_rows[m_row].size()) % m_rows[m_row].size());
	}
}

void Keyboard::pressChosen()
{
	press(Key(m_rows[m_row][m_column]));
}

void Keyboard::toggleShift()
{
	m_shift = !m_shift;
	m_symbols = false;
	build();
}

void Keyboard::press(const Key& key)
{
	switch (key.code)
	{
		case KEY_SHIFT:
			toggleShift();
			break;
		case KEY_SYMBOLS:
			m_symbols = !m_symbols;
			m_shift = false;
			build();
			break;
		case KEY_CLOSE:
			Q_EMIT closeRequested();
			break;
		case 0:
			for (const QChar character : key.text)
				Q_EMIT typed(character.toUpper().unicode(), QString(character));
			if (m_shift)
				toggleShift();
			break;
		case Qt::Key_Space:
			Q_EMIT typed(key.code, QStringLiteral(" "));
			break;
		case Qt::Key_Return:
			Q_EMIT typed(key.code, QStringLiteral("\r"));
			break;
		default:
			Q_EMIT typed(key.code, {});
			break;
	}
}
