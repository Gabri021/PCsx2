// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtCore/QPointer>
#include <QtCore/QUrl>
#include <QtWidgets/QWidget>

#include <functional>

class QBoxLayout;
class QEventLoop;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

/// Something in front of the page. It isn't a window of its own, because Gaming Mode only shows one at a time.
class Overlay : public QWidget
{
	Q_OBJECT

public:
	explicit Overlay(QWidget* parent);

	/// The button for going back was pressed.
	virtual void back() { finish(); }
	/// Waits until it's closed.
	void run();

Q_SIGNALS:
	void closed();

protected:
	/// Covers the whole window and gives the focus to the widget.
	void open(QWidget* focus);
	/// Hides and deletes itself.
	void finish();
	bool eventFilter(QObject* object, QEvent* event) override;
	void paintEvent(QPaintEvent* event) override;
	void keyPressEvent(QKeyEvent* event) override;

private:
	QPointer<QWidget> m_previous_focus;
	bool m_finished = false;
};

/// A question with buttons, and with something to type in if it's needed.
class Prompt final : public Overlay
{
	Q_OBJECT

public:
	struct Field
	{
		QString name;
		QString text;
		bool secret = false;
	};

	Prompt(QWidget* parent, const QString& title, const QString& text, const QStringList& buttons, const QList<Field>& fields = {});

	/// The button, or -1.
	int chosen() const { return m_chosen; }
	QString fieldText(int index) const;

	static void Ask(QWidget* parent, const QString& title, const QString& text, const QStringList& buttons, std::function<void(int)> callback);

private:
	QList<QLineEdit*> m_fields;
	int m_chosen = -1;
};

/// A list of things to do, for the menu button and for the right mouse button.
class ActionMenu final : public Overlay
{
	Q_OBJECT

public:
	struct Action
	{
		QString text;
		std::function<void()> run;
		bool enabled = true;
	};

	ActionMenu(QWidget* parent, const QList<Action>& actions, const QPoint& position);

protected:
	void mousePressEvent(QMouseEvent* event) override;
};

/// Chooses a folder or files with a controller, a finger or a mouse.
class Picker final : public Overlay
{
	Q_OBJECT

public:
	enum class Mode
	{
		Folder,
		File,
		Files,
	};

	Picker(QWidget* parent, Mode mode, const QString& title, const QString& start, const QStringList& filters = {});

	/// Nothing if it was cancelled.
	const QStringList& results() const { return m_results; }

	void back() override;

	/// Memory cards and drives.
	static QStringList Drives();

private:
	void show(const QString& folder);
	void createFolder();
	void updateChoose();

	Mode m_mode;
	QString m_folder;
	QStringList m_filters;
	QStringList m_marked;
	QStringList m_results;
	QLabel* m_path;
	QPushButton* m_choose;
	QScrollArea* m_area;
};
