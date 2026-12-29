// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "Overlays.h"

#include "Downloads.h"
#include "Style.h"

#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QEventLoop>
#include <QtCore/QStandardPaths>
#include <QtCore/QStorageInfo>
#include <QtGui/QKeyEvent>
#include <QtGui/QPainter>
#include <QtWidgets/QApplication>
#include <QtWidgets/QBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>

using Style::S;

Overlay::Overlay(QWidget* parent)
	: QWidget(parent)
{
	parent->installEventFilter(this);
	setFocusPolicy(Qt::StrongFocus);
}

void Overlay::open(QWidget* focus)
{
	m_previous_focus = QApplication::focusWidget();
	setGeometry(parentWidget()->rect());
	QWidget::show();
	raise();
	(focus ? focus : this)->setFocus(Qt::OtherFocusReason);
}

void Overlay::finish()
{
	if (std::exchange(m_finished, true))
		return;
	hide();
	if (m_previous_focus && m_previous_focus->isVisible())
		m_previous_focus->setFocus(Qt::OtherFocusReason);
	Q_EMIT closed();
	deleteLater();
}

void Overlay::run()
{
	// Also ends when the window is closed while the question is still open.
	QEventLoop loop;
	connect(this, &Overlay::closed, &loop, &QEventLoop::quit);
	connect(this, &QObject::destroyed, &loop, &QEventLoop::quit);
	if (!m_finished)
		loop.exec(QEventLoop::DialogExec);
}

bool Overlay::eventFilter(QObject* object, QEvent* event)
{
	if (object == parentWidget() && event->type() == QEvent::Resize)
		setGeometry(parentWidget()->rect());
	return QWidget::eventFilter(object, event);
}

void Overlay::paintEvent(QPaintEvent*)
{
	QPainter painter(this);
	painter.fillRect(rect(), QColor(2, 4, 12, 150));
}

void Overlay::keyPressEvent(QKeyEvent* event)
{
	if (event->key() == Qt::Key_Escape)
		back();
	event->accept(); // the page behind it doesn't get anything
}

static QWidget* CreateBox(Overlay* overlay, int width, bool tall, QVBoxLayout** layout)
{
	QVBoxLayout* const outer = new QVBoxLayout(overlay);
	outer->setContentsMargins(S(16), S(16), S(16), S(16));
	QWidget* const box = new QWidget(overlay);
	box->setObjectName(QStringLiteral("box"));
	box->setAttribute(Qt::WA_StyledBackground);
	box->setMaximumWidth(S(width));
	box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
	outer->addStretch(1);
	QHBoxLayout* const middle = new QHBoxLayout();
	middle->addStretch(1);
	middle->addWidget(box, 100);
	middle->addStretch(1);
	outer->addLayout(middle, tall ? 100 : 0);
	outer->addStretch(1);

	*layout = new QVBoxLayout(box);
	(*layout)->setContentsMargins(S(22), S(20), S(22), S(20));
	(*layout)->setSpacing(S(12));
	return box;
}

static QLabel* CreateLabel(const QString& text, const char* name, QWidget* parent)
{
	QLabel* const label = new QLabel(parent);
	label->setTextFormat(Qt::PlainText); // a lot of it comes from websites
	label->setText(text);
	label->setObjectName(QLatin1String(name));
	label->setWordWrap(true);
	return label;
}

//////////////////////////////////////////////////////////////////////////
// Prompt
//////////////////////////////////////////////////////////////////////////

Prompt::Prompt(QWidget* parent, const QString& title, const QString& text, const QStringList& buttons, const QList<Field>& fields)
	: Overlay(parent)
{
	QVBoxLayout* layout;
	QWidget* const box = CreateBox(this, 620, false, &layout);
	layout->addWidget(CreateLabel(title, "title", box));
	if (!text.isEmpty())
	{
		// Websites can write as much as they want.
		QString shown = text.left(1500);
		if (shown.count(QLatin1Char('\n')) > 14)
			shown = shown.section(QLatin1Char('\n'), 0, 14) + QStringLiteral(" …");
		layout->addWidget(CreateLabel(shown, "text", box));
	}
	for (const Field& field : fields)
	{
		QLineEdit* const edit = new QLineEdit(field.text, box);
		edit->setPlaceholderText(field.name);
		edit->setEchoMode(field.secret ? QLineEdit::Password : QLineEdit::Normal);
		connect(edit, &QLineEdit::returnPressed, this, [this, edit]() {
			if (edit != m_fields.last())
			{
				m_fields[m_fields.indexOf(edit) + 1]->setFocus();
				return;
			}
			m_chosen = 0;
			finish();
		});
		layout->addWidget(edit);
		m_fields.append(edit);
	}

	QHBoxLayout* const row = new QHBoxLayout();
	row->setSpacing(S(10));
	row->addStretch(1);
	QPushButton* first = nullptr;
	for (int i = 0; i < buttons.size(); i++)
	{
		QPushButton* const button = new QPushButton(buttons[i], box);
		connect(button, &QPushButton::clicked, this, [this, i]() {
			m_chosen = i;
			finish();
		});
		row->addWidget(button);
		first = first ? first : button;
	}
	layout->addLayout(row);
	open(m_fields.isEmpty() ? static_cast<QWidget*>(first) : m_fields.first());
}

QString Prompt::fieldText(int index) const
{
	return m_fields[index]->text();
}

void Prompt::Ask(QWidget* parent, const QString& title, const QString& text, const QStringList& buttons, std::function<void(int)> callback)
{
	Prompt* const prompt = new Prompt(parent, title, text, buttons);
	connect(prompt, &Overlay::closed, parent, [prompt, callback = std::move(callback)]() { callback(prompt->chosen()); });
}

//////////////////////////////////////////////////////////////////////////
// ActionMenu
//////////////////////////////////////////////////////////////////////////

ActionMenu::ActionMenu(QWidget* parent, const QList<Action>& actions, const QPoint& position)
	: Overlay(parent)
{
	QWidget* const box = new QWidget(this);
	box->setObjectName(QStringLiteral("box"));
	box->setAttribute(Qt::WA_StyledBackground);
	QVBoxLayout* const layout = new QVBoxLayout(box);
	layout->setContentsMargins(S(8), S(8), S(8), S(8));
	layout->setSpacing(S(3));
	QPushButton* first = nullptr;
	for (const Action& action : actions)
	{
		QPushButton* const button = new QPushButton(action.text, box);
		button->setObjectName(QStringLiteral("row"));
		button->setEnabled(action.enabled);
		connect(button, &QPushButton::clicked, this, [this, run = action.run]() {
			finish();
			run();
		});
		layout->addWidget(button);
		if (!first && action.enabled)
			first = button;
	}
	open(first);
	box->ensurePolished();
	const QSize size = box->sizeHint().expandedTo(QSize(S(260), 0));
	box->setGeometry(QRect(QPoint(std::clamp(position.x(), S(6), std::max(S(6), width() - size.width() - S(6))),
							   std::clamp(position.y(), S(6), std::max(S(6), height() - size.height() - S(6)))),
		size));
}

void ActionMenu::mousePressEvent(QMouseEvent*)
{
	back();
}

//////////////////////////////////////////////////////////////////////////
// Picker
//////////////////////////////////////////////////////////////////////////

QStringList Picker::Drives()
{
	QStringList drives;
	for (const QStorageInfo& volume : QStorageInfo::mountedVolumes())
	{
		const QString root = volume.rootPath();
		if (volume.isValid() && volume.isReady() &&
			(root.startsWith(QStringLiteral("/run/media/")) || root.startsWith(QStringLiteral("/media/")) || root.startsWith(QStringLiteral("/mnt/"))))
		{
			drives.append(root);
		}
	}
	return drives;
}

Picker::Picker(QWidget* parent, Mode mode, const QString& title, const QString& start, const QStringList& filters)
	: Overlay(parent)
	, m_mode(mode)
	, m_filters(filters)
{
	QVBoxLayout* layout;
	QWidget* const box = CreateBox(this, 980, true, &layout);
	box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	layout->addWidget(CreateLabel(title, "title", box));
	m_path = CreateLabel(QString(), "small", box);
	layout->addWidget(m_path);

	QHBoxLayout* const columns = new QHBoxLayout();
	columns->setSpacing(S(14));
	QVBoxLayout* const places = new QVBoxLayout();
	places->setSpacing(S(6));
	const auto add_place = [&](const QString& name, const QString& folder) {
		QPushButton* const button = new QPushButton(name, box);
		button->setObjectName(QStringLiteral("row"));
		button->setFixedWidth(S(220));
		connect(button, &QPushButton::clicked, this, [this, folder]() { show(folder); });
		places->addWidget(button);
	};
	add_place(tr("Home"), QDir::homePath());
	add_place(tr("Downloads"), Downloads::DefaultFolder());
	for (const QString& drive : Drives())
		add_place(tr("Drive: %1").arg(drive.section(QLatin1Char('/'), -1)), drive);
	add_place(tr("Everything"), QStringLiteral("/"));
	places->addStretch(1);
	columns->addLayout(places);

	m_area = new QScrollArea(box);
	m_area->setWidgetResizable(true);
	m_area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_area->setFocusPolicy(Qt::NoFocus);
	columns->addWidget(m_area, 1);
	layout->addLayout(columns, 1);

	QHBoxLayout* const row = new QHBoxLayout();
	row->setSpacing(S(10));
	if (mode == Mode::Folder)
	{
		QPushButton* const create = new QPushButton(tr("New Folder"), box);
		connect(create, &QPushButton::clicked, this, &Picker::createFolder);
		row->addWidget(create);
	}
	row->addStretch(1);
	QPushButton* const cancel = new QPushButton(tr("Cancel"), box);
	connect(cancel, &QPushButton::clicked, this, &Picker::finish);
	row->addWidget(cancel);
	m_choose = new QPushButton((mode == Mode::Folder) ? tr("Use This Folder") : tr("Open"), box);
	m_choose->setVisible(mode != Mode::File);
	connect(m_choose, &QPushButton::clicked, this, [this]() {
		m_results = (m_mode == Mode::Folder) ? QStringList{m_folder} : m_marked;
		finish();
	});
	row->addWidget(m_choose);
	layout->addLayout(row);

	open(m_choose->isVisibleTo(this) ? m_choose : cancel);
	QString folder = start;
	while (!folder.isEmpty() && !QFileInfo(folder).isDir())
		folder = (QFileInfo(folder).path() == folder) ? QString() : QFileInfo(folder).path();
	show(folder.isEmpty() ? QDir::homePath() : folder);
}

void Picker::updateChoose()
{
	m_choose->setEnabled((m_mode == Mode::Folder) ? QFileInfo(m_folder).isWritable() : !m_marked.isEmpty());
}

void Picker::show(const QString& folder)
{
	QDir dir(folder);
	if (!dir.isReadable())
		return;
	const QString previous = m_folder;
	m_folder = dir.absolutePath();
	m_marked.clear();

	QString path = m_folder;
	if (const QStorageInfo volume(m_folder); m_mode == Mode::Folder && volume.isValid())
		path += tr("   (%1 GB free)").arg(static_cast<double>(volume.bytesAvailable()) / 1e9, 0, 'f', 1);
	if (m_mode == Mode::Folder && !QFileInfo(m_folder).isWritable())
		path += tr("   Nothing can be saved here.");
	m_path->setText(path);
	updateChoose();

	QWidget* const content = new QWidget();
	QVBoxLayout* const rows = new QVBoxLayout(content);
	rows->setContentsMargins(0, 0, S(8), 0);
	rows->setSpacing(S(4));
	QPushButton* focus = nullptr;
	const auto add_row = [&](const QString& name) {
		QPushButton* const button = new QPushButton(QString(name).replace(QLatin1Char('&'), QStringLiteral("&&")), content);
		button->setObjectName(QStringLiteral("row"));
		button->setMinimumWidth(0);
		button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
		rows->addWidget(button);
		return button;
	};
	// The folder is rebuilt by the button that's in it, so it has to wait until that's done.
	const auto go_to = [this](QPushButton* button, const QString& target) {
		connect(button, &QPushButton::clicked, this, [this, target]() { show(target); }, Qt::QueuedConnection);
	};
	if (m_folder != QStringLiteral("/"))
	{
		QPushButton* const up = add_row(tr("..  (one folder up)"));
		go_to(up, QFileInfo(m_folder).path());
		focus = up;
	}
	for (const QString& name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase | QDir::LocaleAware))
	{
		QPushButton* const button = add_row(QStringLiteral("▸  ") + name);
		go_to(button, dir.filePath(name));
		if (dir.filePath(name) == previous)
			focus = button;
	}
	if (m_mode != Mode::Folder)
	{
		const QStringList files = dir.entryList(m_filters, QDir::Files | QDir::Readable, QDir::Name | QDir::IgnoreCase | QDir::LocaleAware);
		for (const QString& name : files.first(std::min<qsizetype>(files.size(), 1000)))
		{
			QPushButton* const button = add_row(name);
			button->setCheckable(m_mode == Mode::Files);
			connect(button, &QPushButton::clicked, this, [this, file = dir.filePath(name)](bool checked) {
				if (m_mode == Mode::File)
				{
					m_results = {file};
					finish();
					return;
				}
				if (checked)
					m_marked.append(file);
				else
					m_marked.removeAll(file);
				updateChoose();
			});
		}
	}
	rows->addStretch(1);

	const bool had_focus = m_area->widget() && m_area->widget()->isAncestorOf(QApplication::focusWidget());
	m_area->setWidget(content);
	if (focus && had_focus)
	{
		focus->setFocus(Qt::OtherFocusReason);
		m_area->ensureWidgetVisible(focus);
	}
}

void Picker::back()
{
	finish();
}

void Picker::createFolder()
{
	Prompt* const prompt = new Prompt(parentWidget(), tr("New Folder"), {}, {tr("Create"), tr("Cancel")}, {{tr("Name"), {}}});
	connect(prompt, &Overlay::closed, this, [this, prompt]() {
		const QString name = prompt->fieldText(0).trimmed();
		if (prompt->chosen() != 0 || name.isEmpty())
			return;
		const QDir dir(m_folder);
		if (name.contains(QLatin1Char('/')) || name.startsWith(QLatin1Char('.')) || (!dir.exists(name) && !dir.mkdir(name)))
		{
			new Prompt(parentWidget(), tr("The folder couldn't be created"), tr("Please try another name, or another place."), {tr("Close")});
			return;
		}
		show(dir.filePath(name));
	});
}
