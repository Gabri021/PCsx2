// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "Style.h"

#include <QtCore/QDebug>
#include <QtCore/QDir>
#include <QtCore/QRegularExpression>
#include <QtGui/QFontDatabase>
#include <QtWidgets/QApplication>
#include <QtWidgets/QPushButton>

#include <algorithm>

static double s_scale = 1.0;
static QString s_text_family;
static QString s_icon_family;

void Style::Initialize(const QString& resources)
{
	const auto load = [&](const char* name) {
		const int id = QFontDatabase::addApplicationFont(QDir(resources).filePath(QStringLiteral("fonts/") + QLatin1String(name)));
		const QStringList families = QFontDatabase::applicationFontFamilies(id);
		if (families.isEmpty())
			qWarning() << "Can't load the font" << name << "from" << resources;
		return families.value(0);
	};
	s_text_family = load("MPLUS1p-Medium.ttf");
	s_icon_family = load("fa-solid-900.ttf");
}

void Style::SetScreenHeight(int height)
{
	s_scale = std::clamp(height / 800.0, 1.0, 3.0);
}

double Style::Scale()
{
	return s_scale;
}

int Style::S(double size)
{
	return static_cast<int>(size * s_scale + 0.5);
}

QFont Style::IconFont(double size)
{
	QFont font(s_icon_family);
	font.setStyleName(QStringLiteral("Solid"));
	font.setPixelSize(S(size));
	return font;
}

QPushButton* Style::IconButton(char16_t icon, const QString& text, QWidget* parent)
{
	QPushButton* const button = new QPushButton(parent);
	button->setObjectName(QStringLiteral("icon"));
	button->setFixedSize(S(44), S(40));
	SetIcon(button, icon, text);
	return button;
}

void Style::SetIcon(QPushButton* button, char16_t icon, const QString& text)
{
	button->setText(QString(QChar(icon)));
	button->setToolTip(text);
	button->setAccessibleName(text);
}

QString Style::Sheet()
{
	QString sheet = QStringLiteral(R"(
* { font-family: "@text"; font-size: 17px; color: #e8eefc; outline: none; }
#window { background: #0a101e; }
#bar, #hints { background: #0d1424; }
#hints QLabel { font-size: 14px; color: #a9b6cf; }
#tabs { background: #080d19; }
QTabBar { background: #080d19; qproperty-drawBase: 0; }
QTabBar::tab { background: #0f1830; color: #a9b6cf; height: 36px; min-width: 140px; max-width: 220px; padding: 0 10px; margin: 5px 2px 0 2px;
	border-top-left-radius: 9px; border-top-right-radius: 9px; font-size: 15px; }
QTabBar::tab:selected { background: #24407e; color: white; }
QTabBar::scroller { width: 60px; }
QPushButton { background: #16213e; border: 1px solid #2a3d6b; border-radius: 9px; padding: 8px 16px; min-height: 22px; }
QPushButton:hover { background: #24407e; }
QPushButton:focus { background: #2b4a9c; border: 2px solid #8fc4ff; }
QPushButton:pressed { background: #2f57b4; }
QPushButton:disabled { color: #4d5a78; background: #0d1424; border-color: #18233f; }
QPushButton:checked { background: #2f57b4; border-color: #8fc4ff; }
QPushButton#icon { font-family: "@icon"; font-size: 18px; font-weight: 900; padding: 0; min-height: 0; border-color: transparent; background: transparent; }
QPushButton#icon:hover { background: #24407e; }
QPushButton#icon:focus { background: #2b4a9c; border: 2px solid #8fc4ff; }
QPushButton#icon:disabled { color: #3a4663; }
QPushButton#icon[marked="true"] { color: #8fc4ff; }
QPushButton#row { text-align: left; padding: 9px 14px; background: #111a31; border-color: #1b294b; }
QPushButton#row:hover { background: #24407e; }
QPushButton#row:focus { background: #2b4a9c; border: 2px solid #8fc4ff; }
QPushButton#key { font-size: 21px; padding: 0; border-radius: 7px; min-height: 0; }
QPushButton#key[chosen="true"] { background: #2f57b4; border: 2px solid #8fc4ff; }
QPushButton#key[strong="true"] { background: #0d1424; font-size: 17px; }
QLineEdit { background: #060a14; border: 1px solid #2a3d6b; border-radius: 9px; padding: 7px 14px; selection-background-color: #2f57b4; }
QLineEdit:focus { border: 2px solid #8fc4ff; }
#panel, #box { background: #0a101e; border: 1px solid #2a3d6b; border-radius: 14px; }
#title { font-size: 21px; color: white; }
#small { font-size: 14px; color: #a9b6cf; }
#toast { background: #16213e; border: 1px solid #8fc4ff; border-radius: 12px; padding: 12px 20px; }
#shade { background: rgba(2, 4, 12, 170); }
QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; border: none; }
QScrollBar:vertical { background: transparent; width: 10px; }
QScrollBar::handle:vertical { background: #2a3d6b; border-radius: 5px; min-height: 40px; }
QScrollBar::add-line, QScrollBar::sub-line, QScrollBar::add-page, QScrollBar::sub-page { background: none; height: 0; width: 0; }
QProgressBar { background: #060a14; border: none; border-radius: 4px; max-height: 8px; min-height: 8px; }
QProgressBar::chunk { background: #8fc4ff; border-radius: 4px; }
QProgressBar#loading { max-height: 3px; min-height: 3px; border-radius: 0; background: #0d1424; }
QToolTip { background: #16213e; border: 1px solid #2a3d6b; }
)");
	sheet.replace(QStringLiteral("@text"), s_text_family);
	sheet.replace(QStringLiteral("@icon"), s_icon_family);

	// All sizes are for the Deck.
	if (s_scale > 1.0)
	{
		QString scaled;
		qsizetype done = 0;
		static const QRegularExpression pixels(QStringLiteral("(\\d+)px"));
		for (auto it = pixels.globalMatch(sheet); it.hasNext();)
		{
			const QRegularExpressionMatch match = it.next();
			scaled += sheet.mid(done, match.capturedStart() - done) + QString::number(S(match.captured(1).toInt())) + QStringLiteral("px");
			done = match.capturedEnd();
		}
		sheet = scaled + sheet.mid(done);
	}
	return sheet;
}
