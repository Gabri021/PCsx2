// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "SidePanel.h"

#include "Address.h"
#include "BrowserWindow.h"
#include "Downloads.h"
#include "Keyboard.h"
#include "Store.h"
#include "Style.h"

#include <QtCore/QDateTime>
#include <QtCore/QLocale>
#include <QtGui/QMouseEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScrollBar>

using Style::S;

SidePanel::SidePanel(BrowserWindow* window, Section section)
	: Overlay(window->area())
	, m_window(window)
	, m_section(section)
{
	m_box = new QWidget(this);
	m_box->setObjectName(QStringLiteral("panel"));
	m_box->setAttribute(Qt::WA_StyledBackground);
	QVBoxLayout* const layout = new QVBoxLayout(m_box);
	layout->setContentsMargins(S(14), S(14), S(8), S(14));
	layout->setSpacing(S(10));

	QHBoxLayout* const sections = new QHBoxLayout();
	sections->setSpacing(S(6));
	sections->addStrut(S(44)); // otherwise long lists squeeze it
	static constexpr std::pair<char16_t, const char*> names[] = {
		{Icon::BOOKMARK, QT_TR_NOOP("Bookmarks")},
		{Icon::CLOCK, QT_TR_NOOP("History")},
		{Icon::DOWNLOAD, QT_TR_NOOP("Downloads")},
		{Icon::GEAR, QT_TR_NOOP("Settings")},
	};
	for (int i = 0; i < static_cast<int>(Section::COUNT); i++)
	{
		QPushButton* const button = Style::IconButton(names[i].first, tr(names[i].second), m_box);
		button->setCheckable(true);
		button->setFixedSize(S(76), S(44));
		connect(button, &QPushButton::clicked, this, [this, i]() { show(static_cast<Section>(i)); });
		sections->addWidget(button);
		m_section_buttons.append(button);
	}
	sections->addStretch(1);
	QPushButton* const close = Style::IconButton(Icon::STOP, tr("Close"), m_box);
	connect(close, &QPushButton::clicked, this, &SidePanel::finish);
	sections->addWidget(close);
	layout->addLayout(sections);

	m_area = new QScrollArea(m_box);
	m_area->setWidgetResizable(true);
	m_area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_area->setFocusPolicy(Qt::NoFocus);
	layout->addWidget(m_area, 1);

	// Rows are often changed by a button that's inside of them.
	m_rebuild_timer.setSingleShot(true);
	m_rebuild_timer.setInterval(0);
	connect(&m_rebuild_timer, &QTimer::timeout, this, &SidePanel::rebuild);
	const auto rebuild_if = [this](Section which) {
		return [this, which]() { if (m_section == which) m_rebuild_timer.start(); };
	};
	connect(window->store(), &Store::bookmarksChanged, this, rebuild_if(Section::Bookmarks));
	connect(window->store(), &Store::historyChanged, this, rebuild_if(Section::History));
	connect(window->store(), &Store::settingChanged, this, rebuild_if(Section::Settings));
	connect(window->downloads(), &Downloads::listChanged, this, rebuild_if(Section::Downloads));
	connect(window->downloads(), &Downloads::progressed, this, &SidePanel::updateProgress);

	open(m_section_buttons[static_cast<int>(section)]);
	show(section);
}

void SidePanel::resizeEvent(QResizeEvent* event)
{
	const int panel_width = std::min(S(560), width());
	m_box->setGeometry(width() - panel_width, 0, panel_width, height());
	Overlay::resizeEvent(event);
}

void SidePanel::mousePressEvent(QMouseEvent* event)
{
	if (!m_box->geometry().contains(event->position().toPoint()))
		back();
}

void SidePanel::show(Section section)
{
	m_section = section;
	for (int i = 0; i < m_section_buttons.size(); i++)
		m_section_buttons[i]->setChecked(i == static_cast<int>(section));
	if (m_area->widget())
		m_area->verticalScrollBar()->setValue(0);
	rebuild();
}

void SidePanel::showNext(int step)
{
	const int count = static_cast<int>(Section::COUNT);
	const int next = (static_cast<int>(m_section) + step + count) % count;
	m_section_buttons[next]->setFocus();
	show(static_cast<Section>(next));
}

static QLabel* AddLabel(QVBoxLayout* rows, const QString& text, const char* name)
{
	QLabel* const label = new QLabel();
	label->setTextFormat(Qt::PlainText);
	label->setText(text);
	label->setObjectName(QLatin1String(name));
	label->setWordWrap(true);
	rows->addWidget(label);
	return label;
}

/// Too long ones are cut off, instead of making the panel wider.
static QPushButton* CreateRowButton(const QString& text, const QString& details)
{
	QPushButton* const button = new QPushButton();
	button->setObjectName(QStringLiteral("row"));
	button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
	const auto fit = [button](const QString& line) {
		return button->fontMetrics().elidedText(line.simplified(), Qt::ElideRight, S(370)).replace(QLatin1Char('&'), QStringLiteral("&&"));
	};
	button->setText(details.isEmpty() ? fit(text) : fit(text) + QLatin1Char('\n') + fit(details));
	button->setToolTip(details);
	return button;
}

void SidePanel::rebuild()
{
	// The focus stays at the same place in the list.
	const QWidget* const focus = QApplication::focusWidget();
	int focus_index = -1;
	if (QWidget* const old = m_area->widget(); old && old->isAncestorOf(focus))
	{
		const QList<QPushButton*> buttons = old->findChildren<QPushButton*>();
		focus_index = static_cast<int>(std::find(buttons.begin(), buttons.end(), focus) - buttons.begin());
	}
	const int scroll = m_area->verticalScrollBar()->value();

	QWidget* const content = new QWidget();
	QVBoxLayout* const rows = new QVBoxLayout(content);
	rows->setContentsMargins(0, 0, S(8), 0);
	rows->setSpacing(S(6));
	m_download_rows.clear();
	switch (m_section)
	{
		case Section::Bookmarks:
			addBookmarks(rows);
			break;
		case Section::History:
			addHistory(rows);
			break;
		case Section::Downloads:
			addDownloads(rows);
			break;
		default:
			addSettings(rows);
			break;
	}
	rows->addStretch(1);
	m_area->setWidget(content);
	content->show();

	if (focus_index >= 0)
	{
		const QList<QPushButton*> buttons = content->findChildren<QPushButton*>();
		(buttons.isEmpty() ? m_section_buttons[static_cast<int>(m_section)] : buttons[std::min<qsizetype>(focus_index, buttons.size() - 1)])
			->setFocus(Qt::OtherFocusReason);
	}
	QTimer::singleShot(0, this, [this, scroll]() { m_area->verticalScrollBar()->setValue(scroll); });
}

void SidePanel::addBookmarks(QVBoxLayout* rows)
{
	AddLabel(rows, tr("Bookmarks"), "title");
	const QList<SiteEntry>& bookmarks = m_window->store()->bookmarks();
	if (bookmarks.isEmpty())
		AddLabel(rows, tr("Press the star next to the address to keep a page here."), "small");
	for (const SiteEntry& entry : bookmarks)
	{
		QHBoxLayout* const row = new QHBoxLayout();
		row->setSpacing(S(4));
		QPushButton* const open_button = CreateRowButton(entry.title, entry.url.host());
		connect(open_button, &QPushButton::clicked, this, [this, url = entry.url]() {
			finish();
			m_window->go(url);
		});
		row->addWidget(open_button, 1);
		QPushButton* const more = Style::IconButton(Icon::PEN, tr("Change %1").arg(entry.title), nullptr);
		connect(more, &QPushButton::clicked, this, [this, more, entry]() {
			Store* const store = m_window->store();
			new ActionMenu(m_window->area(),
				{
					{tr("Open In New Tab"), [this, entry]() { m_window->openTab(entry.url, true); }},
					{tr("Rename"),
						[this, store, entry]() {
							Prompt* const prompt = new Prompt(m_window->area(), tr("Rename Bookmark"), {}, {tr("Save"), tr("Cancel")}, {{tr("Name"), entry.title}});
							connect(prompt, &Overlay::closed, store, [store, prompt, entry]() {
								if (prompt->chosen() == 0)
									store->renameBookmark(entry.url, prompt->fieldText(0));
							});
						}},
					{tr("Move Up"), [store, entry]() { store->moveBookmark(entry.url, -1); }},
					{tr("Move Down"), [store, entry]() { store->moveBookmark(entry.url, 1); }},
					{tr("Delete"), [store, entry]() { store->removeBookmark(entry.url); }},
				},
				m_window->area()->mapFromGlobal(more->mapToGlobal(QPoint(0, more->height()))));
		});
		row->addWidget(more);
		rows->addLayout(row);
	}
}

void SidePanel::addHistory(QVBoxLayout* rows)
{
	AddLabel(rows, tr("History"), "title");
	Store* const store = m_window->store();
	const QList<SiteEntry>& history = store->history();
	if (history.isEmpty())
	{
		AddLabel(rows, store->flag(QStringLiteral("keepHistory"), true) ? tr("The pages you visit are listed here.") : tr("The history is turned off in the settings."), "small");
		return;
	}
	QPushButton* const clear = new QPushButton(tr("Clear History"));
	connect(clear, &QPushButton::clicked, this, [this]() {
		Prompt::Ask(m_window->area(), tr("Clear History"), tr("All visited pages are removed from the list. Bookmarks stay."), {tr("Clear"), tr("Cancel")}, [window = m_window](int button) {
			if (button == 0)
				window->store()->clearHistory();
		});
	});
	rows->addWidget(clear);

	QDate day;
	for (const SiteEntry& entry : history.first(std::min<qsizetype>(history.size(), 150)))
	{
		const QDateTime time = QDateTime::fromSecsSinceEpoch(entry.time);
		if (time.date() != day)
		{
			day = time.date();
			AddLabel(rows, (day == QDate::currentDate()) ? tr("Today") : QLocale::system().toString(day, QLocale::LongFormat), "small");
		}
		QHBoxLayout* const row = new QHBoxLayout();
		row->setSpacing(S(4));
		QPushButton* const open_button = CreateRowButton(entry.title, QStringLiteral("%1   %2").arg(time.toString(QStringLiteral("HH:mm")), entry.url.host()));
		connect(open_button, &QPushButton::clicked, this, [this, url = entry.url]() {
			finish();
			m_window->go(url);
		});
		row->addWidget(open_button, 1);
		QPushButton* const remove = Style::IconButton(Icon::STOP, tr("Remove from the history"), nullptr);
		connect(remove, &QPushButton::clicked, store, [store, url = entry.url]() { store->removeVisit(url); });
		row->addWidget(remove);
		rows->addLayout(row);
	}
}

static QString DescribeDownload(const Download& download)
{
	const QString size = (download.total > 0) ?
	                         SidePanel::tr("%1 of %2").arg(Address::FormatSize(download.received), Address::FormatSize(download.total)) :
	                         Address::FormatSize(download.received);
	switch (download.state)
	{
		case Download::State::Running:
		{
			QString text = SidePanel::tr("%1, %2 per second").arg(size, Address::FormatSize(download.speed));
			if (download.speed > 0 && download.total > download.received)
				text += SidePanel::tr(", %1 left").arg(Address::FormatDuration((download.total - download.received) / download.speed));
			return text;
		}
		case Download::State::Paused:
			return SidePanel::tr("Paused, %1").arg(size);
		case Download::State::Waiting:
			return QStringLiteral("%1, %2").arg(download.problem, size);
		case Download::State::Done:
			return SidePanel::tr("Finished, %1").arg(Address::FormatSize(download.received));
		case Download::State::Cancelled:
			return SidePanel::tr("Cancelled");
		default:
			return SidePanel::tr("Failed: %1").arg(download.problem);
	}
}

void SidePanel::addDownloads(QVBoxLayout* rows)
{
	Downloads* const downloads = m_window->downloads();
	AddLabel(rows, tr("Downloads"), "title");
	AddLabel(rows, tr("They go on when you close the browser, also while you play. PCSX2 has to stay open."), "small");
	QPushButton* const folder = CreateRowButton(tr("Download Folder"), downloads->folder());
	connect(folder, &QPushButton::clicked, m_window, &BrowserWindow::chooseDownloadFolder);
	rows->addWidget(folder);

	bool any_finished = false;
	for (const std::unique_ptr<Download>& download : downloads->all())
	{
		const int id = download->id;
		any_finished |= !download->isActive();
		QWidget* const box = new QWidget();
		box->setObjectName(QStringLiteral("box"));
		box->setAttribute(Qt::WA_StyledBackground);
		QHBoxLayout* const row = new QHBoxLayout(box);
		row->setContentsMargins(S(12), S(8), S(6), S(8));
		row->setSpacing(S(2));
		QVBoxLayout* const texts = new QVBoxLayout();
		texts->setSpacing(S(4));
		QLabel* const name = AddLabel(texts, box->fontMetrics().elidedText(download->name, Qt::ElideMiddle, S(330)), "text");
		name->setWordWrap(false);
		name->setToolTip(download->path);
		QProgressBar* const bar = new QProgressBar();
		bar->setTextVisible(false);
		bar->setVisible(download->isActive());
		texts->addWidget(bar);
		QLabel* const details = AddLabel(texts, DescribeDownload(*download), "small");
		m_download_rows.insert(id, {details, bar});
		row->addLayout(texts, 1);

		const auto add_button = [&](char16_t icon, const QString& text, void (Downloads::*function)(int)) {
			QPushButton* const button = Style::IconButton(icon, text, box);
			connect(button, &QPushButton::clicked, downloads, [downloads, function, id]() { (downloads->*function)(id); });
			row->addWidget(button);
		};
		if (download->isActive())
		{
			if (download->state == Download::State::Paused)
				add_button(Icon::PLAY, tr("Go on"), &Downloads::resume);
			else
				add_button(Icon::PAUSE, tr("Pause"), &Downloads::pause);
			add_button(Icon::STOP, tr("Cancel"), &Downloads::cancel);
		}
		else
		{
			if (download->state != Download::State::Done)
				add_button(Icon::REPEAT, tr("Start again"), &Downloads::retry);
			add_button(Icon::STOP, tr("Remove from the list"), &Downloads::remove);
		}
		rows->addWidget(box);
	}
	if (any_finished)
	{
		QPushButton* const clear = new QPushButton(tr("Clear List"));
		clear->setToolTip(tr("The files stay."));
		connect(clear, &QPushButton::clicked, downloads, &Downloads::removeFinished);
		rows->addWidget(clear);
	}
	updateProgress();
}

void SidePanel::updateProgress()
{
	for (auto it = m_download_rows.begin(); it != m_download_rows.end(); ++it)
	{
		const Download* const download = m_window->downloads()->find(it.key());
		if (!download)
			continue;
		it->text->setText(DescribeDownload(*download));
		it->bar->setRange(0, (download->total > 0) ? 1000 : 0);
		if (download->total > 0)
			it->bar->setValue(static_cast<int>(download->received * 1000 / download->total));
	}
}

void SidePanel::addSettings(QVBoxLayout* rows)
{
	Store* const store = m_window->store();
	Downloads* const downloads = m_window->downloads();
	const auto add = [&](const QString& name, const QString& value, auto callback) {
		QPushButton* const button = CreateRowButton(name, value);
		connect(button, &QPushButton::clicked, m_window, std::move(callback));
		rows->addWidget(button);
	};
	const auto add_switch = [&](const QString& name, const QString& key, bool fallback, const QString& on, const QString& off) {
		const bool value = store->flag(key, fallback);
		add(name, value ? on : off, [store, key, value]() { store->set(key, !value); });
	};

	AddLabel(rows, tr("Settings"), "title");
	AddLabel(rows, tr("Downloads"), "small");
	add(tr("Download Folder"), downloads->folder(), [window = m_window]() { window->chooseDownloadFolder(); });
	add_switch(tr("Ask Where To Save Each File"), QStringLiteral("askForFolder"), false, tr("On"), tr("Off"));
	add(tr("Downloads While Playing"), downloads->isPausedWhilePlaying() ? tr("Wait until the game ends") : tr("Go on in the background"),
		[downloads]() { downloads->setPausedWhilePlaying(!downloads->isPausedWhilePlaying()); });

	AddLabel(rows, tr("Pages"), "small");
	const Address::SearchEngine& engine = Address::FindSearchEngine(store->text(QStringLiteral("searchEngine")));
	add(tr("Search With"), QLatin1String(engine.name), [store, id = QLatin1String(engine.id)]() {
		const QList<Address::SearchEngine>& engines = Address::SearchEngines();
		const auto it = std::find_if(engines.begin(), engines.end(), [id](const Address::SearchEngine& other) { return id == QLatin1String(other.id); });
		store->set(QStringLiteral("searchEngine"), QLatin1String(engines[(it - engines.begin() + 1) % engines.size()].id));
	});
	QHBoxLayout* const zoom_row = new QHBoxLayout();
	QLabel* const zoom_label = new QLabel(tr("Page Size: %1%").arg(m_window->zoom()));
	zoom_row->addWidget(zoom_label, 1);
	for (const auto& [text, step] : {std::pair(QStringLiteral("−"), -10), std::pair(QStringLiteral("+"), 10)})
	{
		QPushButton* const button = new QPushButton(text);
		connect(button, &QPushButton::clicked, m_window, [window = m_window, step]() { window->setZoom(window->zoom() + step); });
		zoom_row->addWidget(button);
	}
	rows->addLayout(zoom_row);
	add_switch(tr("Open The Tabs From Last Time"), QStringLiteral("restoreTabs"), true, tr("On"), tr("Off"));
	const QString layout = store->text(QStringLiteral("keyboard"), Keyboard::DefaultLayoutName());
	add(tr("Keyboard On The Screen"), layout.toUpper(), [store, layout]() {
		store->set(QStringLiteral("keyboard"), (layout == QStringLiteral("qwerty")) ? QStringLiteral("qwertz") : QStringLiteral("qwerty"));
	});

	AddLabel(rows, tr("Privacy"), "small");
	add_switch(tr("Keep A History"), QStringLiteral("keepHistory"), true, tr("On"), tr("Off"));
	add(tr("Delete Website Data"), tr("Logs you out everywhere and frees space"), [window = m_window]() { window->clearWebsiteData(); });
}
