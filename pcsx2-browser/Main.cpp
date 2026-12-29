// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

// The browser of PCSX2. It's a program of its own, so that it only needs memory while it's open.
// PCSX2 starts it, see pcsx2-qt/BrowserProcess.cpp.

#include "BrowserWindow.h"
#include "Downloads.h"
#include "HostLink.h"
#include "Priority.h"
#include "StartPage.h"
#include "Store.h"
#include "Style.h"

#include <QtCore/QCommandLineParser>
#include <QtCore/QDebug>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QLocale>
#include <QtCore/QPointer>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimer>
#include <QtGui/QScreen>
#include <QtWebEngineCore/QWebEngineProfile>
#include <QtWebEngineCore/QWebEngineProfileBuilder>
#include <QtWebEngineCore/QWebEngineSettings>
#include <QtWidgets/QApplication>

#include <memory>

static constexpr int MAX_CACHE = 250'000'000;

/// Decides when there's a window, and when the program isn't needed anymore.
class Browser final : public QObject
{
public:
	Browser(const QString& folder, bool gaming_mode, bool full_screen, bool linked)
		: m_link(linked)
		, m_store(folder)
		, m_gaming_mode(gaming_mode)
		, m_full_screen(gaming_mode || full_screen)
	{
		const QDir dir(folder);
		if (m_store.flag(QStringLiteral("deleteWebsiteData"), false))
		{
			QDir(dir.filePath(QStringLiteral("websites"))).removeRecursively();
			QDir(dir.filePath(QStringLiteral("cache"))).removeRecursively();
			m_store.set(QStringLiteral("deleteWebsiteData"), false);
		}

		QWebEngineProfileBuilder builder;
		builder.setPersistentStoragePath(dir.filePath(QStringLiteral("websites")));
		builder.setCachePath(dir.filePath(QStringLiteral("cache")));
		builder.setHttpCacheMaximumSize(MAX_CACHE);
		builder.setPersistentCookiesPolicy(QWebEngineProfile::AllowPersistentCookies);
		m_profile.reset(builder.createProfile(QStringLiteral("browser")));
		// Some websites don't let anything in that they don't know. It's the same engine as in Chromium.
		m_profile->setHttpUserAgent(m_profile->httpUserAgent().remove(QRegularExpression(QStringLiteral("QtWebEngine/\\S+ "))));
		m_profile->setHttpAcceptLanguage(QLocale::system().uiLanguages().join(QLatin1Char(',')));
		QWebEngineSettings* const settings = m_profile->settings();
		settings->setAttribute(QWebEngineSettings::FullScreenSupportEnabled, true);
		settings->setAttribute(QWebEngineSettings::PluginsEnabled, true);
		settings->setAttribute(QWebEngineSettings::PdfViewerEnabled, true);
		settings->setAttribute(QWebEngineSettings::PlaybackRequiresUserGesture, true);
		settings->setAttribute(QWebEngineSettings::ScrollAnimatorEnabled, true);
		settings->setAttribute(QWebEngineSettings::BackForwardCacheEnabled, false); // it's fast, but it needs a lot of memory
		settings->setUnknownUrlSchemePolicy(QWebEngineSettings::DisallowUnknownUrlSchemes);
		m_start_page = std::make_unique<StartPage>(&m_store);
		m_profile->installUrlSchemeHandler(StartPage::SCHEME, m_start_page.get());

		m_downloads = std::make_unique<Downloads>(m_profile.get(), &m_store);
		connect(m_downloads.get(), &Downloads::listChanged, this, [this]() {
			sendStatus();
			endIfNotNeeded();
		});
		connect(m_downloads.get(), &Downloads::progressed, this, &Browser::sendStatus);
		connect(m_downloads.get(), &Downloads::finished, this, [this](const Download& download) {
			m_link.send({{QStringLiteral("event"), QStringLiteral("finished")}, {QStringLiteral("name"), download.name},
				{QStringLiteral("okay"), download.state == Download::State::Done}, {QStringLiteral("problem"), download.problem}});
		});
		connect(&m_store, &Store::settingChanged, this, [this](const QString& key) {
			if (key == QStringLiteral("downloadFolder"))
				m_link.send({{QStringLiteral("event"), QStringLiteral("folder")}, {QStringLiteral("path"), m_downloads->folder()}});
			else if (key == QStringLiteral("pauseWhilePlaying"))
				m_link.send({{QStringLiteral("event"), QStringLiteral("pauseWhilePlaying")}, {QStringLiteral("value"), m_downloads->isPausedWhilePlaying()}});
		});
		connect(&m_link, &HostLink::received, this, &Browser::onCommand);
		connect(&m_link, &HostLink::closed, this, []() { QCoreApplication::quit(); });
	}

	~Browser() override
	{
		// Pages have to go before the profile.
		delete m_window;
		m_downloads.reset();
		m_profile.reset();
		// PCSX2 can't rely on the exit code, without this it takes the end for a crash.
		m_link.send({{QStringLiteral("event"), QStringLiteral("ended")}});
	}

	Downloads* downloads() { return m_downloads.get(); }

	void open(bool show_downloads, const QString& address = {})
	{
		if (!m_window)
		{
			m_window = new BrowserWindow(m_profile.get(), &m_store, m_downloads.get(), m_gaming_mode);
			connect(m_window, &BrowserWindow::closeRequested, this, &Browser::close, Qt::QueuedConnection);
			connect(m_window, &BrowserWindow::activeChanged, this, &Browser::sendStatus);
			if (m_full_screen)
			{
				m_window->showFullScreen();
			}
			else
			{
				m_window->resize(QGuiApplication::primaryScreen()->availableSize() * 0.85);
				m_window->show();
			}
		}
		m_window->raise();
		m_window->activateWindow();
		if (!address.isEmpty())
			m_window->openTab(QUrl::fromUserInput(address), false);
		if (show_downloads)
			m_window->showDownloads();
		sendStatus();
	}

private:
	void close()
	{
		if (!m_window)
			return;
		m_window->hide();
		m_window->deleteLater();
		m_window = nullptr;
		sendStatus();
		// The pages are deleted later than now.
		QTimer::singleShot(0, this, &Browser::endIfNotNeeded);
	}

	void endIfNotNeeded()
	{
		if (!m_window && m_downloads->activeCount() == 0)
			QTimer::singleShot(0, this, [this]() { if (!m_window && m_downloads->activeCount() == 0) QCoreApplication::quit(); });
	}

	void onCommand(const QString& command, const QJsonObject& message)
	{
		if (command == QStringLiteral("open"))
		{
			open(message[QStringLiteral("downloads")].toBool());
		}
		else if (command == QStringLiteral("game"))
		{
			const bool running = message[QStringLiteral("running")].toBool();
			m_downloads->setGameRunning(running);
			if (running)
				Priority::GiveWay();
		}
		else if (command == QStringLiteral("folder"))
		{
			m_downloads->setFolder(message[QStringLiteral("path")].toString());
		}
		else if (command == QStringLiteral("pauseWhilePlaying"))
		{
			m_downloads->setPausedWhilePlaying(message[QStringLiteral("value")].toBool());
		}
		else if (command == QStringLiteral("quit"))
		{
			QCoreApplication::quit();
		}
	}

	void sendStatus()
	{
		QJsonArray list;
		for (const std::unique_ptr<Download>& download : m_downloads->all())
		{
			if (!download->isActive())
				continue;
			list.append(QJsonObject{{QStringLiteral("name"), download->name}, {QStringLiteral("received"), download->received},
				{QStringLiteral("total"), download->total}, {QStringLiteral("speed"), download->speed},
				{QStringLiteral("running"), download->state == Download::State::Running}});
		}
		// In Gaming Mode there's only ever one window to be seen, on the desktop it can be behind the one of PCSX2.
		const bool in_front = m_window && (m_gaming_mode || m_window->isActiveWindow());
		m_link.send({{QStringLiteral("event"), QStringLiteral("status")}, {QStringLiteral("open"), m_window != nullptr},
			{QStringLiteral("inFront"), in_front}, {QStringLiteral("downloads"), list}});
	}

	HostLink m_link;
	Store m_store;
	std::unique_ptr<QWebEngineProfile> m_profile;
	std::unique_ptr<StartPage> m_start_page;
	std::unique_ptr<Downloads> m_downloads;
	QPointer<BrowserWindow> m_window;
	bool m_gaming_mode;
	bool m_full_screen;
};

int main(int argc, char* argv[])
{
	StartPage::RegisterScheme();
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
	QCoreApplication::setApplicationName(QStringLiteral("PCSX2 Browser"));
	QGuiApplication::setDesktopFileName(QStringLiteral("net.pcsx2.PCSX2"));

	// The engine reads this when it starts. Every website doesn't need a process of its own on a Deck.
	QByteArray flags = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS") + " --renderer-process-limit=6";
	for (int i = 1; i < argc; i++)
	{
		if (qstrcmp(argv[i], "--safe-graphics") == 0)
			flags += " --disable-gpu";
	}
	qputenv("QTWEBENGINE_CHROMIUM_FLAGS", flags.trimmed());

	QApplication app(argc, argv);
	QApplication::setQuitOnLastWindowClosed(false);

	QCommandLineParser parser;
	const QCommandLineOption data(QStringLiteral("data"), QStringLiteral("Folder for bookmarks and everything else."), QStringLiteral("folder"));
	const QCommandLineOption resources(QStringLiteral("resources"), QStringLiteral("Resources of PCSX2."), QStringLiteral("folder"));
	const QCommandLineOption downloads(QStringLiteral("downloads"), QStringLiteral("Folder for downloads."), QStringLiteral("folder"));
	const QCommandLineOption controllers(QStringLiteral("controllers"), QStringLiteral("Database of controllers."), QStringLiteral("file"));
	const QCommandLineOption gaming_mode(QStringLiteral("gaming-mode"), QStringLiteral("Fills the screen, there are no other windows."));
	const QCommandLineOption full_screen(QStringLiteral("full-screen"), QStringLiteral("Fills the screen, other windows can still be in front."));
	const QCommandLineOption linked(QStringLiteral("linked"), QStringLiteral("Started by PCSX2, takes commands."));
	const QCommandLineOption show_downloads(QStringLiteral("show-downloads"), QStringLiteral("Starts with the list of downloads."));
	const QCommandLineOption safe_graphics(QStringLiteral("safe-graphics"), QStringLiteral("Doesn't use the graphics chip for websites."));
	const QCommandLineOption pause(QStringLiteral("pause-while-playing"), QStringLiteral("0 or 1."), QStringLiteral("value"));
	parser.addOptions({data, resources, downloads, controllers, gaming_mode, full_screen, linked, show_downloads, safe_graphics, pause});
	parser.addPositionalArgument(QStringLiteral("address"), QStringLiteral("Page to open."));
	parser.addHelpOption();
	parser.process(app);

	if (!parser.isSet(data))
	{
		qCritical() << "--data is missing";
		return EXIT_FAILURE;
	}
	if (parser.isSet(controllers))
		qputenv("SDL_GAMECONTROLLERCONFIG_FILE", parser.value(controllers).toUtf8());

	Style::Initialize(parser.value(resources));
	Style::SetScreenHeight(app.primaryScreen()->size().height());

	Browser browser(parser.value(data), parser.isSet(gaming_mode), parser.isSet(full_screen), parser.isSet(linked));
	if (parser.isSet(downloads))
		browser.downloads()->setFolder(parser.value(downloads));
	if (parser.isSet(pause))
		browser.downloads()->setPausedWhilePlaying(parser.value(pause) == QStringLiteral("1"));
	browser.open(parser.isSet(show_downloads), parser.positionalArguments().value(0));
	return app.exec();
}
