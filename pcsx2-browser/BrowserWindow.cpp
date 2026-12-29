// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "BrowserWindow.h"

#include "Address.h"
#include "Downloads.h"
#include "Gamepad.h"
#include "Keyboard.h"
#include "Overlays.h"
#include "PadControl.h"
#include "SidePanel.h"
#include "StartPage.h"
#include "Store.h"
#include "Style.h"
#include "WebView.h"

#include <QtCore/QDateTime>
#include <QtGui/QCloseEvent>
#include <QtGui/QShortcut>
#include <QtWebEngineCore/QWebEngineCookieStore>
#include <QtWebEngineCore/QWebEngineFindTextResult>
#include <QtWebEngineCore/QWebEngineHistory>
#include <QtWebEngineCore/QWebEngineNewWindowRequest>
#include <QtWebEngineCore/QWebEngineProfile>
#include <QtWidgets/QApplication>
#include <QtWidgets/QBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStyle>
#include <QtWidgets/QTabBar>

using Style::S;

static constexpr int MAX_SUGGESTIONS = 6;
static constexpr int DEFAULT_ZOOM = 110;
static constexpr qint64 REST_AFTER = 60; // seconds

BrowserWindow::BrowserWindow(QWebEngineProfile* profile, Store* store, Downloads* downloads, bool gaming_mode)
	: m_profile(profile)
	, m_store(store)
	, m_downloads(downloads)
	, m_gaming_mode(gaming_mode)
{
	setObjectName(QStringLiteral("window"));
	setAttribute(Qt::WA_StyledBackground);
	setWindowTitle(tr("Browser"));
	setStyleSheet(Style::Sheet());

	QVBoxLayout* const outer = new QVBoxLayout(this);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->setSpacing(0);
	m_area = new QWidget(this);
	outer->addWidget(m_area, 1);
	m_keyboard = new Keyboard(this);
	m_keyboard->setLayoutName(store->text(QStringLiteral("keyboard"), Keyboard::DefaultLayoutName()));
	outer->addWidget(m_keyboard);
	m_hints = new QWidget(this);
	m_hints->setObjectName(QStringLiteral("hints"));
	m_hints->setAttribute(Qt::WA_StyledBackground);
	QHBoxLayout* const hints_layout = new QHBoxLayout(m_hints);
	hints_layout->setContentsMargins(S(14), S(5), S(14), S(6));
	m_hints_text = new QLabel(m_hints);
	m_hints_text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
	m_hints_text->setAlignment(Qt::AlignCenter);
	hints_layout->addWidget(m_hints_text);
	m_hints->hide();
	outer->addWidget(m_hints);

	QVBoxLayout* const layout = new QVBoxLayout(m_area);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);
	createBars(layout);
	m_stack = new QStackedWidget(m_area);
	layout->addWidget(m_stack, 1);

	m_suggestions = new QWidget(m_area);
	m_suggestions->setObjectName(QStringLiteral("box"));
	m_suggestions->setAttribute(Qt::WA_StyledBackground);
	m_suggestions->hide();
	m_message = new QLabel(m_area);
	m_message->setObjectName(QStringLiteral("toast"));
	m_message->setTextFormat(Qt::PlainText);
	m_message->setAttribute(Qt::WA_TransparentForMouseEvents);
	m_message->setWordWrap(true);
	m_message->hide();
	m_message_timer.setSingleShot(true);
	connect(&m_message_timer, &QTimer::timeout, m_message, &QWidget::hide);

	m_rest_timer.setInterval(15000);
	connect(&m_rest_timer, &QTimer::timeout, this, &BrowserWindow::rest);
	m_rest_timer.start();

	connect(store, &Store::bookmarksChanged, this, &BrowserWindow::updateBars);
	connect(store, &Store::settingChanged, this, [this](const QString& key) {
		if (key == QStringLiteral("keyboard"))
			m_keyboard->setLayoutName(m_store->text(key));
	});
	connect(downloads, &Downloads::listChanged, this, &BrowserWindow::updateDownloads);
	connect(downloads, &Downloads::problem, this, &BrowserWindow::showMessage);
	connect(downloads, &Downloads::started, this, [this](const Download& download) { showMessage(tr("Downloading %1").arg(download.name)); });
	connect(downloads, &Downloads::finished, this, [this](const Download& download) {
		showMessage((download.state == Download::State::Done) ? tr("%1 is finished").arg(download.name) : tr("%1 failed. %2").arg(download.name, download.problem));
	});
	connect(downloads, &Downloads::pageNotNeeded, this, [this](QWebEnginePage* page) {
		if (tabCount() > 1)
			closePage(page);
	});
	downloads->setAskForFolder([this](const QString& name, const QString& folder) {
		Picker* const picker = new Picker(m_area, Picker::Mode::Folder, tr("Where should %1 be saved?").arg(name), folder);
		QString chosen;
		connect(picker, &Overlay::closed, picker, [&]() { chosen = picker->results().value(0); });
		picker->run();
		return chosen;
	});

	createShortcuts();
	updateDownloads();

	m_gamepad = new Gamepad(this);
	m_pad = new PadControl(this, m_gamepad, gaming_mode);
	m_gamepad->setEnabled(true);

	restoreSession();
}

BrowserWindow::~BrowserWindow()
{
	m_closing = true;
	m_downloads->setAskForFolder({});
	disconnect(m_tabs, nullptr, this, nullptr);
	keepSession();
}

//////////////////////////////////////////////////////////////////////////
// Bars
//////////////////////////////////////////////////////////////////////////

void BrowserWindow::createBars(QVBoxLayout* layout)
{
	m_top = new QWidget(m_area);
	QVBoxLayout* const top_layout = new QVBoxLayout(m_top);
	top_layout->setContentsMargins(0, 0, 0, 0);
	top_layout->setSpacing(0);

	QWidget* const tab_row = new QWidget(m_top);
	tab_row->setObjectName(QStringLiteral("tabs"));
	tab_row->setAttribute(Qt::WA_StyledBackground);
	QHBoxLayout* const tab_layout = new QHBoxLayout(tab_row);
	tab_layout->setContentsMargins(S(8), 0, S(8), 0);
	tab_layout->setSpacing(S(4));
	m_tabs = new QTabBar(tab_row);
	m_tabs->setExpanding(false);
	m_tabs->setMovable(false);
	m_tabs->setElideMode(Qt::ElideRight);
	m_tabs->setUsesScrollButtons(true);
	m_tabs->setFocusPolicy(Qt::NoFocus);
	m_tabs->setIconSize(QSize(S(18), S(18)));
	m_tabs->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
	connect(m_tabs, &QTabBar::currentChanged, this, &BrowserWindow::onTabChanged);
	tab_layout->addWidget(m_tabs);

	const auto add = [](QHBoxLayout* row, QWidget* parent, char16_t icon, const QString& text, auto callback) {
		QPushButton* const button = Style::IconButton(icon, text, parent);
		button->setFocusPolicy(Qt::TabFocus);
		connect(button, &QPushButton::clicked, parent, callback);
		row->addWidget(button);
		return button;
	};
	add(tab_layout, tab_row, Icon::PLUS, tr("New Tab"), [this]() { openTab(StartPage::Url(), false); });
	tab_layout->addStretch(1);
	QPushButton* const close = new QPushButton(tr("Back To PCSX2"), tab_row);
	close->setFocusPolicy(Qt::TabFocus);
	connect(close, &QPushButton::clicked, this, &BrowserWindow::closeRequested);
	tab_layout->addWidget(close);
	top_layout->addWidget(tab_row);

	QWidget* const bar = new QWidget(m_top);
	bar->setObjectName(QStringLiteral("bar"));
	bar->setAttribute(Qt::WA_StyledBackground);
	QHBoxLayout* const bar_layout = new QHBoxLayout(bar);
	bar_layout->setContentsMargins(S(8), S(6), S(8), S(6));
	bar_layout->setSpacing(S(4));
	m_back = add(bar_layout, bar, Icon::BACK, tr("Back"), [this]() { goBack(); });
	m_forward = add(bar_layout, bar, Icon::FORWARD, tr("Forward"), [this]() { if (view()) view()->forward(); });
	m_reload = add(bar_layout, bar, Icon::RELOAD, tr("Reload"), [this]() {
		if (view() && view()->page()->isLoading())
			view()->stop();
		else if (view())
			view()->reload();
	});
	add(bar_layout, bar, Icon::HOME, tr("Start Page"), [this]() { go(StartPage::Url()); });
	m_address = new QLineEdit(bar);
	m_address->setPlaceholderText(tr("Search or enter an address"));
	m_address->installEventFilter(this);
	connect(m_address, &QLineEdit::returnPressed, this, &BrowserWindow::submitAddress);
	connect(m_address, &QLineEdit::textEdited, this, &BrowserWindow::updateSuggestions);
	bar_layout->addWidget(m_address, 1);
	m_star = add(bar_layout, bar, Icon::STAR, tr("Add To Bookmarks"), [this]() { toggleBookmark(); });
	m_downloads_button = add(bar_layout, bar, Icon::DOWNLOAD, tr("Downloads"), [this]() { showDownloads(); });
	add(bar_layout, bar, Icon::BOOKMARK, tr("Bookmarks And Settings"), [this]() { togglePanel(); });
	add(bar_layout, bar, Icon::MENU, tr("Menu"), [this]() { showMenu(); });
	top_layout->addWidget(bar);

	m_progress = new QProgressBar(m_top);
	m_progress->setObjectName(QStringLiteral("loading"));
	m_progress->setTextVisible(false);
	m_progress->setRange(0, 100);
	top_layout->addWidget(m_progress);

	m_find_bar = new QWidget(m_top);
	m_find_bar->setObjectName(QStringLiteral("bar"));
	m_find_bar->setAttribute(Qt::WA_StyledBackground);
	QHBoxLayout* const find_layout = new QHBoxLayout(m_find_bar);
	find_layout->setContentsMargins(S(8), S(6), S(8), S(6));
	m_find_edit = new QLineEdit(m_find_bar);
	m_find_edit->setPlaceholderText(tr("Find in this page"));
	m_find_edit->installEventFilter(this);
	connect(m_find_edit, &QLineEdit::textChanged, this, [this]() { find(false); });
	connect(m_find_edit, &QLineEdit::returnPressed, this, [this]() { find(false); });
	find_layout->addWidget(m_find_edit, 1);
	m_find_result = new QLabel(m_find_bar);
	m_find_result->setObjectName(QStringLiteral("small"));
	find_layout->addWidget(m_find_result);
	add(find_layout, m_find_bar, Icon::UP, tr("Previous"), [this]() { find(true); });
	add(find_layout, m_find_bar, Icon::DOWN, tr("Next"), [this]() { find(false); });
	add(find_layout, m_find_bar, Icon::STOP, tr("Close"), [this]() { showFind(false); });
	m_find_bar->hide();
	top_layout->addWidget(m_find_bar);
	layout->addWidget(m_top);
}

void BrowserWindow::createShortcuts()
{
	const auto add = [this](const QKeySequence& keys, auto callback) {
		connect(new QShortcut(keys, this), &QShortcut::activated, this, [this, callback]() { if (!overlay()) callback(); });
	};
	add(QKeySequence(Qt::CTRL | Qt::Key_T), [this]() { openTab(StartPage::Url(), false); });
	add(QKeySequence(Qt::CTRL | Qt::Key_W), [this]() { closeTab(m_tabs->currentIndex()); });
	add(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T), [this]() { if (!m_closed_tabs.isEmpty()) openTab(m_closed_tabs.takeLast(), false); });
	add(QKeySequence(Qt::CTRL | Qt::Key_Tab), [this]() { switchTab(1); });
	add(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), [this]() { switchTab(-1); });
	add(QKeySequence(Qt::CTRL | Qt::Key_L), [this]() { editAddress(); });
	add(QKeySequence(Qt::CTRL | Qt::Key_F), [this]() { showFind(true); });
	add(QKeySequence(Qt::CTRL | Qt::Key_D), [this]() { toggleBookmark(); });
	add(QKeySequence(Qt::CTRL | Qt::Key_J), [this]() { showDownloads(); });
	add(QKeySequence(Qt::CTRL | Qt::Key_B), [this]() { togglePanel(); });
	add(QKeySequence(Qt::CTRL | Qt::Key_R), [this]() { if (view()) view()->reload(); });
	add(QKeySequence(Qt::Key_F5), [this]() { if (view()) view()->reload(); });
	add(QKeySequence(Qt::ALT | Qt::Key_Left), [this]() { goBack(); });
	add(QKeySequence(Qt::ALT | Qt::Key_Right), [this]() { if (view()) view()->forward(); });
	add(QKeySequence(Qt::CTRL | Qt::Key_Plus), [this]() { setZoom(zoom() + 10); });
	add(QKeySequence(Qt::CTRL | Qt::Key_Minus), [this]() { setZoom(zoom() - 10); });
	add(QKeySequence(Qt::CTRL | Qt::Key_0), [this]() { setZoom(DEFAULT_ZOOM); });
	add(QKeySequence(Qt::Key_F11), [this]() { setWindowState(windowState() ^ Qt::WindowFullScreen); });
}

void BrowserWindow::updateBars()
{
	WebView* const current = view();
	if (!current)
		return;

	const QUrl url = current->shownUrl();
	const bool start = (url == StartPage::Url());
	if (!m_address->hasFocus())
	{
		m_address->setText(start ? QString() : url.toDisplayString());
		m_address->setCursorPosition(0);
	}
	m_back->setEnabled(current->page()->history()->canGoBack());
	m_forward->setEnabled(current->page()->history()->canGoForward());
	const bool marked = m_store->isBookmarked(url);
	m_star->setEnabled(!start && !url.isEmpty());
	m_star->setProperty("marked", marked);
	m_star->style()->unpolish(m_star);
	m_star->style()->polish(m_star);
	Style::SetIcon(m_star, Icon::STAR, marked ? tr("Remove From Bookmarks") : tr("Add To Bookmarks"));
	const bool loading = current->page()->isLoading();
	Style::SetIcon(m_reload, loading ? Icon::STOP : Icon::RELOAD, loading ? tr("Stop") : tr("Reload"));
	if (!loading)
		m_progress->setValue(0);
	setWindowTitle(tr("%1 - Browser").arg(current->shownTitle()));
}

void BrowserWindow::updateDownloads()
{
	const int active = m_downloads->activeCount();
	m_downloads_button->setProperty("marked", active > 0);
	m_downloads_button->style()->unpolish(m_downloads_button);
	m_downloads_button->style()->polish(m_downloads_button);
	m_downloads_button->setToolTip((active > 0) ? tr("Downloads (%1 running)").arg(active) : tr("Downloads"));
}

void BrowserWindow::toggleBookmark()
{
	if (!view() || !m_star->isEnabled())
		return;
	const QUrl url = view()->shownUrl();
	if (m_store->isBookmarked(url))
	{
		m_store->removeBookmark(url);
		showMessage(tr("Removed from the bookmarks"));
	}
	else
	{
		m_store->addBookmark(url, view()->shownTitle());
		showMessage(tr("Added to the bookmarks"));
	}
}

void BrowserWindow::editAddress()
{
	m_top->show();
	m_address->setFocus(Qt::ShortcutFocusReason);
	m_address->selectAll();
}

void BrowserWindow::submitAddress()
{
	const QString text = m_address->text();
	const QUrl url = Address::FromInput(text, m_store->text(QStringLiteral("searchEngine")));
	if (url.isEmpty() || !view())
		return;
	m_suggestions->hide();
	setKeyboardShown(false);
	view()->setFocus();
	if (Address::IsGuess(text))
		view()->loadGuess(url);
	else
		go(url);
}

void BrowserWindow::updateSuggestions()
{
	const QList<SiteEntry> found = m_store->suggest(m_address->text(), MAX_SUGGESTIONS);
	for (QPushButton* old : m_suggestions->findChildren<QPushButton*>())
	{
		old->hide();
		old->deleteLater();
	}
	delete m_suggestions->layout();
	if (found.isEmpty() || !m_address->hasFocus())
	{
		m_suggestions->hide();
		return;
	}

	QVBoxLayout* const layout = new QVBoxLayout(m_suggestions);
	layout->setContentsMargins(S(6), S(6), S(6), S(6));
	layout->setSpacing(S(2));
	for (const SiteEntry& entry : found)
	{
		QPushButton* const button = new QPushButton(m_suggestions);
		button->setObjectName(QStringLiteral("row"));
		button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
		button->setText(fontMetrics().elidedText(QStringLiteral("%1   %2").arg(entry.title.simplified(), entry.url.toDisplayString()), Qt::ElideRight, m_address->width() - S(60)).replace(QLatin1Char('&'), QStringLiteral("&&")));
		button->installEventFilter(this);
		connect(button, &QPushButton::clicked, this, [this, url = entry.url]() {
			m_suggestions->hide();
			setKeyboardShown(false);
			go(url);
			view()->setFocus();
		});
		layout->addWidget(button);
	}
	const QPoint corner = m_address->mapTo(m_area, QPoint(0, m_address->height() + S(4)));
	layout->activate();
	m_suggestions->setGeometry(corner.x(), corner.y(), m_address->width(), layout->sizeHint().height());
	m_suggestions->show();
	m_suggestions->raise();
}

bool BrowserWindow::eventFilter(QObject* object, QEvent* event)
{
	if (event->type() == QEvent::KeyPress)
	{
		const int key = static_cast<QKeyEvent*>(event)->key();
		if (object == m_find_edit && key == Qt::Key_Escape)
		{
			showFind(false);
			return true;
		}
		if (object != m_find_edit)
		{
			if (key == Qt::Key_Escape)
			{
				m_suggestions->hide();
				if (view())
					view()->setFocus();
				updateBars();
				return true;
			}
			if (m_suggestions->isVisible() && (key == Qt::Key_Down || key == Qt::Key_Up))
			{
				if (object == m_address && key == Qt::Key_Down)
					m_suggestions->findChildren<QPushButton*>().last()->parentWidget()->layout()->itemAt(0)->widget()->setFocus();
				else if (object != m_address && !MoveFocus(m_suggestions, 0, (key == Qt::Key_Down) ? 1 : -1) && key == Qt::Key_Up)
					m_address->setFocus();
				return true;
			}
		}
	}
	else if (event->type() == QEvent::FocusOut && object != m_find_edit)
	{
		QTimer::singleShot(0, this, [this]() {
			if (!m_address->hasFocus() && !m_suggestions->isAncestorOf(QApplication::focusWidget()))
			{
				m_suggestions->hide();
				updateBars();
			}
		});
	}
	return QWidget::eventFilter(object, event);
}

//////////////////////////////////////////////////////////////////////////
// Tabs
//////////////////////////////////////////////////////////////////////////

WebView* BrowserWindow::view() const
{
	// WebView is the only thing that's ever put into it.
	return static_cast<WebView*>(m_stack->currentWidget());
}

int BrowserWindow::tabCount() const
{
	return m_tabs->count();
}

WebView* BrowserWindow::addView(bool in_background)
{
	WebView* const added = new WebView(m_profile, this);
	added->setZoomFactor(zoom() / 100.0 * Style::Scale());
	connect(added, &QWebEngineView::titleChanged, this, [this, added]() { updateTab(added); });
	connect(added, &QWebEngineView::iconChanged, this, [this, added]() { updateTab(added); });
	connect(added, &QWebEngineView::urlChanged, this, [this, added]() { updateTab(added); });
	connect(added, &QWebEngineView::loadStarted, this, [this, added]() { updateTab(added); });
	connect(added, &QWebEngineView::loadProgress, this, [this, added](int progress) {
		if (added == view())
			m_progress->setValue((progress < 100) ? std::max(progress, 5) : 0);
	});
	connect(added, &QWebEngineView::loadFinished, this, [this, added](bool okay) {
		added->setZoomFactor(zoom() / 100.0 * Style::Scale());
		if (okay)
			m_store->addVisit(added->url(), added->title());
		updateTab(added);
	});

	const int index = m_tabs->currentIndex() + 1;
	m_stack->insertWidget(index, added);
	const QSignalBlocker blocker(m_tabs);
	const int tab = m_tabs->insertTab(index, tr("New Tab"));
	QPushButton* const close = Style::IconButton(Icon::STOP, tr("Close Tab"), m_tabs);
	close->setFixedSize(S(26), S(26));
	close->setFocusPolicy(Qt::NoFocus);
	connect(close, &QPushButton::clicked, this, [this, added]() { closePage(added->page()); });
	m_tabs->setTabButton(tab, QTabBar::RightSide, close);
	if (!in_background || m_tabs->count() == 1)
	{
		m_tabs->setCurrentIndex(tab);
		onTabChanged(tab);
	}
	return added;
}

WebView* BrowserWindow::openTab(const QUrl& url, bool in_background)
{
	WebView* const added = addView(in_background);
	added->load(url);
	if (!in_background)
		added->setFocus();
	return added;
}

void BrowserWindow::openRequest(QWebEngineNewWindowRequest& request)
{
	WebView* const added = addView(request.destination() == QWebEngineNewWindowRequest::InNewBackgroundTab);
	added->setProperty("openedByPage", true);
	request.openIn(added->page());
}

void BrowserWindow::closeTab(int index)
{
	WebView* const closed = static_cast<WebView*>(m_stack->widget(index));
	if (!closed)
		return;
	if (const QUrl url = closed->shownUrl(); !url.isEmpty() && url != StartPage::Url())
		m_closed_tabs.append(url);
	if (m_tabs->count() == 1)
	{
		// There's always one. It's opened first, otherwise nothing would be there for a moment.
		openTab(StartPage::Url(), false);
		index = m_stack->indexOf(closed);
	}
	if (m_page_full_screen && closed == view())
		setPageFullScreen(false);
	{
		const QSignalBlocker blocker(m_tabs);
		m_tabs->removeTab(index);
		m_stack->removeWidget(closed);
	}
	closed->hide();
	closed->deleteLater();
	onTabChanged(m_tabs->currentIndex());
}

void BrowserWindow::closePage(QWebEnginePage* page)
{
	for (int i = 0; i < m_stack->count(); i++)
	{
		if (static_cast<WebView*>(m_stack->widget(i))->page() == page)
		{
			closeTab(i);
			return;
		}
	}
}

void BrowserWindow::switchTab(int step)
{
	if (m_tabs->count() > 1)
		m_tabs->setCurrentIndex((m_tabs->currentIndex() + step + m_tabs->count()) % m_tabs->count());
}

void BrowserWindow::onTabChanged(int index)
{
	if (index < 0 || index >= m_stack->count())
		return;
	const bool had_focus = view() && view()->isAncestorOf(QApplication::focusWidget());
	showFind(false);
	m_stack->setCurrentIndex(index);
	view()->loadNow();
	view()->page()->setLifecycleState(QWebEnginePage::LifecycleState::Active);
	if (had_focus)
		view()->setFocus();
	m_progress->setValue(0);
	updateBars();
}

void BrowserWindow::updateTab(WebView* changed)
{
	const int index = m_stack->indexOf(changed);
	if (index < 0 || m_closing)
		return;
	QString title = changed->shownTitle();
	m_tabs->setTabText(index, title.isEmpty() ? tr("New Tab") : title.simplified().replace(QLatin1Char('&'), QStringLiteral("&&")));
	m_tabs->setTabToolTip(index, title.toHtmlEscaped());
	m_tabs->setTabIcon(index, changed->icon());
	if (changed == view())
		updateBars();
}

void BrowserWindow::rest()
{
	// Tabs which weren't looked at for a while stop working, unless there's music or something else that shouldn't stop.
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	for (int i = 0; i < m_stack->count(); i++)
	{
		const WebView* const resting = static_cast<WebView*>(m_stack->widget(i));
		QWebEnginePage* const page = resting->page();
		if (resting->isVisible() || resting->hiddenSince() == 0 || now - resting->hiddenSince() < REST_AFTER)
			continue;
		if (page->recommendedState() != QWebEnginePage::LifecycleState::Active && page->lifecycleState() == QWebEnginePage::LifecycleState::Active)
			page->setLifecycleState(QWebEnginePage::LifecycleState::Frozen);
	}
}

void BrowserWindow::restoreSession()
{
	const QList<SiteEntry> session = m_store->session();
	if (!m_store->flag(QStringLiteral("restoreTabs"), true) || session.isEmpty())
	{
		openTab(StartPage::Url(), false);
		return;
	}
	for (const SiteEntry& entry : session)
	{
		WebView* const added = addView(false);
		added->loadLater(entry.url, entry.title);
		updateTab(added);
	}
	const int index = std::clamp<int>(m_store->sessionIndex(), 0, m_tabs->count() - 1);
	m_tabs->setCurrentIndex(index);
	onTabChanged(index);
	view()->setFocus();
}

void BrowserWindow::keepSession()
{
	QList<SiteEntry> session;
	int index = 0;
	for (int i = 0; i < m_stack->count(); i++)
	{
		const WebView* const kept = static_cast<WebView*>(m_stack->widget(i));
		const QUrl url = kept->shownUrl();
		if (url.isEmpty() || (url == StartPage::Url() && m_stack->count() > 1))
			continue;
		if (i <= m_stack->currentIndex())
			index = static_cast<int>(session.size());
		session.append({kept->shownTitle(), url});
	}
	m_store->setSession(session, index);
	m_store->save();
}

//////////////////////////////////////////////////////////////////////////
// Everything else
//////////////////////////////////////////////////////////////////////////

void BrowserWindow::go(const QUrl& url)
{
	if (!view())
		return;
	view()->loadLater({}, {});
	view()->load(url);
	view()->setFocus();
}

void BrowserWindow::goBack()
{
	if (m_page_full_screen)
		view()->page()->triggerAction(QWebEnginePage::ExitFullScreen);
	else if (view() && view()->page()->history()->canGoBack())
		view()->back();
	else if (view() && tabCount() > 1 && view()->property("openedByPage").toBool())
		closeTab(m_tabs->currentIndex()); // the page with the link is in another one
	else
		showMessage(m_pad->isUsed() ? tr("This is the first page. Press Start to go back to PCSX2.") : tr("This is the first page"));
}

Overlay* BrowserWindow::overlay() const
{
	const QObjectList& children = m_area->children();
	for (auto it = children.rbegin(); it != children.rend(); ++it)
	{
		if (Overlay* const found = qobject_cast<Overlay*>(*it); found && found->isVisible())
			return found;
	}
	return nullptr;
}

void BrowserWindow::togglePanel()
{
	if (m_panel && m_panel->isVisible())
		m_panel->back();
	else
		m_panel = new SidePanel(this, SidePanel::Section::Bookmarks);
}

void BrowserWindow::showDownloads()
{
	if (m_panel && m_panel->isVisible())
		m_panel->show(SidePanel::Section::Downloads);
	else
		m_panel = new SidePanel(this, SidePanel::Section::Downloads);
}

void BrowserWindow::showMenu()
{
	if (!view())
		return;
	new ActionMenu(m_area,
		{
			{tr("New Tab"), [this]() { openTab(StartPage::Url(), false); }},
			{tr("Close This Tab"), [this]() { closeTab(m_tabs->currentIndex()); }},
			{tr("Open Closed Tab Again"), [this]() { openTab(m_closed_tabs.takeLast(), false); }, !m_closed_tabs.isEmpty()},
			{tr("Find In This Page"), [this]() { showFind(true); }},
			{tr("Bigger"), [this]() { setZoom(zoom() + 10); }},
			{tr("Smaller"), [this]() { setZoom(zoom() - 10); }},
			{tr("Save This Page"), [this]() { view()->page()->triggerAction(QWebEnginePage::SavePage); }},
			{tr("Bookmarks And History"), [this]() { togglePanel(); }},
			{tr("Settings"), [this]() { m_panel = new SidePanel(this, SidePanel::Section::Settings); }},
			{tr("Back To PCSX2"), [this]() { Q_EMIT closeRequested(); }},
		},
		QPoint(m_area->width(), m_top->height()));
}

void BrowserWindow::showFind(bool shown)
{
	if (shown)
	{
		m_find_bar->show();
		m_find_edit->setFocus();
		m_find_edit->selectAll();
	}
	else if (m_find_bar->isVisible())
	{
		m_find_bar->hide();
		m_find_result->clear();
		if (view())
		{
			view()->findText({});
			view()->setFocus();
		}
	}
}

void BrowserWindow::find(bool backwards)
{
	if (!view())
		return;
	view()->findText(m_find_edit->text(), backwards ? QWebEnginePage::FindBackward : QWebEnginePage::FindFlags(),
		[guard = QPointer<BrowserWindow>(this)](const QWebEngineFindTextResult& result) {
			if (!guard)
				return;
			guard->m_find_result->setText(guard->m_find_edit->text().isEmpty() ? QString() :
										  (result.numberOfMatches() > 0)       ? tr("%1 of %2").arg(result.activeMatch()).arg(result.numberOfMatches()) :
																				 tr("Nothing found"));
		});
}

void BrowserWindow::showMessage(const QString& text)
{
	m_message->setText(text.left(300));
	m_message->show();
	placeMessage();
	m_message->raise();
	m_message_timer.start(4500);
}

void BrowserWindow::placeMessage()
{
	if (!m_message->isVisible())
		return;
	const int message_width = std::min(m_message->fontMetrics().horizontalAdvance(m_message->text()) + S(60), std::min(S(720), m_area->width() - S(40)));
	m_message->setFixedWidth(message_width);
	m_message->setFixedHeight(m_message->heightForWidth(message_width));
	m_message->move((m_area->width() - message_width) / 2, m_area->height() - m_message->height() - S(24));
}

void BrowserWindow::setPageFullScreen(bool on)
{
	if (m_page_full_screen == on)
		return;
	m_page_full_screen = on;
	m_top->setVisible(!on);
	if (on)
	{
		setKeyboardShown(false);
		m_was_full_screen = isFullScreen();
		if (!m_was_full_screen)
			showFullScreen();
		showMessage(tr("Press %1 or Escape to leave the full screen").arg(m_gamepad->buttonName(Gamepad::East)));
	}
	else if (!m_was_full_screen)
	{
		setWindowState(windowState() & ~Qt::WindowFullScreen);
	}
	m_pad->updateHints();
}

void BrowserWindow::setKeyboardShown(bool shown)
{
	if (m_keyboard->isVisible() == shown)
		return;
	m_keyboard->setVisible(shown);
	m_pad->updateHints();
}

void BrowserWindow::setHints(const QStringList& hints)
{
	m_hints->setVisible(!hints.isEmpty() && !m_page_full_screen);
	m_hints_text->setText(hints.join(QStringLiteral("       ")));
}

void BrowserWindow::chooseDownloadFolder()
{
	Picker* const picker = new Picker(m_area, Picker::Mode::Folder, tr("Where should downloads be saved?"), m_downloads->folder());
	connect(picker, &Overlay::closed, this, [this, picker]() {
		if (const QString folder = picker->results().value(0); !folder.isEmpty() && m_downloads->setFolder(folder))
			showMessage(tr("Downloads are saved in %1").arg(m_downloads->folder()));
	});
}

int BrowserWindow::zoom() const
{
	return std::clamp(m_store->number(QStringLiteral("zoom"), DEFAULT_ZOOM), 30, 300);
}

void BrowserWindow::setZoom(int percent)
{
	m_store->set(QStringLiteral("zoom"), std::clamp(percent, 30, 300));
	for (int i = 0; i < m_stack->count(); i++)
		static_cast<WebView*>(m_stack->widget(i))->setZoomFactor(zoom() / 100.0 * Style::Scale());
	showMessage(tr("Page Size: %1%").arg(zoom()));
}

void BrowserWindow::clearWebsiteData()
{
	Prompt::Ask(m_area, tr("Delete Website Data"),
		tr("You will be logged out everywhere. Bookmarks, history and downloads stay."), {tr("Delete"), tr("Cancel")}, [this](int button) {
			if (button != 0)
				return;
			m_profile->cookieStore()->deleteAllCookies();
			m_profile->clearHttpCache();
			for (const QWebEnginePermission& permission : m_profile->listAllPermissions())
				permission.reset();
			// The rest is in use now, Main.cpp deletes it at the next start.
			m_store->set(QStringLiteral("deleteWebsiteData"), true);
			showMessage(tr("Deleted. Pages that are still open may remember you until the browser is closed."));
		});
}

bool BrowserWindow::MoveFocus(QWidget* root, int x, int y)
{
	QWidget* const current = QApplication::focusWidget();
	if (!current || !root->isAncestorOf(current))
	{
		for (QWidget* const widget : root->findChildren<QWidget*>())
		{
			if (widget->isVisible() && widget->isEnabled() && (widget->focusPolicy() & Qt::TabFocus))
			{
				widget->setFocus(Qt::TabFocusReason);
				return true;
			}
		}
		return false;
	}

	const QRect from(current->mapTo(root, QPoint()), current->size());
	QWidget* best = nullptr;
	int best_distance = 0;
	for (QWidget* const widget : root->findChildren<QWidget*>())
	{
		if (widget == current || !widget->isVisible() || !widget->isEnabled() || !(widget->focusPolicy() & Qt::TabFocus))
			continue;
		const QRect to(widget->mapTo(root, QPoint()), widget->size());
		// How far it is in the direction, and how far it's off to the side.
		const int along = (x > 0) ? to.left() - from.right() : (x < 0) ? from.left() - to.right() :
		                                                   (y > 0)     ? to.top() - from.bottom() :
		                                                                 from.top() - to.bottom();
		if (along < -S(6))
			continue;
		const int aside = (x != 0) ? std::max({0, to.top() - from.bottom(), from.top() - to.bottom()}) : std::max({0, to.left() - from.right(), from.left() - to.right()});
		const int middle = (x != 0) ? std::abs(to.center().y() - from.center().y()) : std::abs(to.left() - from.left());
		const int distance = std::max(along, 0) * 4 + aside * 12 + middle;
		if (!best || distance < best_distance)
		{
			best = widget;
			best_distance = distance;
		}
	}
	if (!best)
		return false;
	best->setFocus(Qt::TabFocusReason);
	for (QWidget* parent = best->parentWidget(); parent; parent = parent->parentWidget())
	{
		if (QScrollArea* const scroll = qobject_cast<QScrollArea*>(parent))
			scroll->ensureWidgetVisible(best, 0, S(50));
	}
	return true;
}

void BrowserWindow::closeEvent(QCloseEvent* event)
{
	event->ignore(); // Main.cpp decides
	Q_EMIT closeRequested();
}

void BrowserWindow::changeEvent(QEvent* event)
{
	if (event->type() == QEvent::ActivationChange)
		Q_EMIT activeChanged();
	QWidget::changeEvent(event);
}

void BrowserWindow::resizeEvent(QResizeEvent* event)
{
	QWidget::resizeEvent(event);
	m_suggestions->hide();
	QTimer::singleShot(0, this, &BrowserWindow::placeMessage);
}
