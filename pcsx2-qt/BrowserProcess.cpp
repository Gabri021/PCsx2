// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "BrowserProcess.h"
#include "MainWindow.h"
#include "QtHost.h"

#include "pcsx2/Config.h"
#include "pcsx2/Host.h"
#include "pcsx2/ImGui/FullscreenUI.h"
#include "pcsx2/ImGui/ImGuiFullscreen.h"

#include "common/Console.h"
#include "common/Path.h"

#include "IconsFontAwesome.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QStatusBar>

#include "fmt/format.h"

#include <algorithm>

/// Has to be the same as in pcsx2-browser/HostLink.h.
static constexpr const char* PREFIX = "@browser ";

static BrowserProcess* s_browser = nullptr;
static bool s_game_running = false;

static QString GetProgram()
{
	return QCoreApplication::applicationDirPath() + QStringLiteral("/pcsx2-browser");
}

static void ShowMessage(const char* icon, const QString& message, float duration)
{
	if (!g_emu_thread->isRunningFullscreenUI() && !s_game_running)
	{
		g_main_window->statusBar()->showMessage(message, static_cast<int>(duration * 1000.0f));
		return;
	}

	Host::RunOnGSThread([icon, message = message.toStdString(), duration]() {
		// The usual messages are only shown in games.
		if (FullscreenUI::HasActiveWindow())
			ImGuiFullscreen::ShowToast({}, fmt::format("{}  {}", icon, message), duration);
		else
			Host::AddIconOSDMessage("WebBrowser", icon, message, duration);
	});
}

BrowserProcess::BrowserProcess()
	: QObject(nullptr)
{
	// What it prints itself belongs to the log.
	m_process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
	connect(&m_process, &QProcess::readyReadStandardOutput, this, &BrowserProcess::readOutput);
	connect(&m_process, &QProcess::finished, this, &BrowserProcess::onFinished);
	connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
		if (error == QProcess::FailedToStart)
			onFinished();
	});
}

BrowserProcess::~BrowserProcess()
{
	m_process.disconnect(this);
	if (m_process.state() == QProcess::NotRunning)
		return;

	// Bookmarks and logins are written when it ends, that's quick.
	send({{QStringLiteral("command"), QStringLiteral("quit")}});
	m_process.closeWriteChannel();
	if (!m_process.waitForFinished(4000))
	{
		m_process.kill();
		m_process.waitForFinished(1000);
	}
}

bool BrowserProcess::IsAvailable()
{
	static const bool available = QFileInfo(GetProgram()).isExecutable();
	return available;
}

void BrowserProcess::Open(bool show_downloads)
{
	if (!IsAvailable())
		return;
	if (!s_browser)
		s_browser = new BrowserProcess();
	s_browser->open(show_downloads);
}

void BrowserProcess::open(bool show_downloads)
{
	if (m_process.state() != QProcess::NotRunning)
	{
		m_open_again = true;
		m_open_downloads = show_downloads;
		send({{QStringLiteral("command"), QStringLiteral("open")}, {QStringLiteral("downloads"), show_downloads}});
		return;
	}

	const auto to_qt = [](const std::string& text) { return QString::fromStdString(text); };
	QStringList arguments = {
		QStringLiteral("--linked"),
		QStringLiteral("--data"),
		to_qt(Path::Combine(EmuFolders::DataRoot, "browser")),
		QStringLiteral("--resources"),
		to_qt(EmuFolders::Resources),
		QStringLiteral("--downloads"),
		to_qt(WebBrowser::GetDownloadDirectory()),
		QStringLiteral("--controllers"),
		to_qt(Path::Combine(EmuFolders::Resources, "game_controller_db.txt")),
		QStringLiteral("--pause-while-playing"),
		WebBrowser::ArePausedWhilePlaying() ? QStringLiteral("1") : QStringLiteral("0"),
	};
	if (QtHost::ShouldUseGamingModeInterface())
		arguments << QStringLiteral("--gaming-mode");
	else if (g_emu_thread->isRunningFullscreenUI() && g_emu_thread->isFullscreen())
		arguments << QStringLiteral("--full-screen");
	if (show_downloads)
		arguments << QStringLiteral("--show-downloads");
	if (m_safe_graphics)
		arguments << QStringLiteral("--safe-graphics");

	// The overlay of Steam gets into every program that's started, the processes of the browser don't cope with that.
	QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
	environment.remove(QStringLiteral("LD_PRELOAD"));
	m_process.setProcessEnvironment(environment);

	m_buffer.clear();
	m_ended = false;
	m_open_again = false;
	ShowMessage(ICON_FA_GLOBE, tr("Opening the browser..."), Host::OSD_QUICK_DURATION);
	m_process.start(GetProgram(), arguments);
	if (s_game_running)
		send({{QStringLiteral("command"), QStringLiteral("game")}, {QStringLiteral("running"), true}});
}

void BrowserProcess::send(const QJsonObject& message)
{
	if (m_process.state() != QProcess::NotRunning)
		m_process.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
}

void BrowserProcess::readOutput()
{
	m_buffer += m_process.readAllStandardOutput();
	for (qsizetype end; (end = m_buffer.indexOf('\n')) >= 0;)
	{
		const QByteArray line = m_buffer.first(end);
		m_buffer.remove(0, end + 1);
		if (line.startsWith(PREFIX))
			onEvent(QJsonDocument::fromJson(line.mid(qstrlen(PREFIX))).object());
	}
}

void BrowserProcess::onEvent(const QJsonObject& message)
{
	const QString event = message[QStringLiteral("event")].toString();
	if (event == QStringLiteral("ended"))
	{
		m_ended = true;
	}
	else if (event == QStringLiteral("status"))
	{
		WebBrowser::Status status;
		status.open = message[QStringLiteral("open")].toBool();
		if (status.open)
			m_open_again = false;
		status.in_front = message[QStringLiteral("inFront")].toBool();
		const QJsonArray downloads = message[QStringLiteral("downloads")].toArray();
		status.downloads = static_cast<u32>(downloads.size());
		for (const QJsonValue& value : downloads)
		{
			const QJsonObject download = value.toObject();
			const bool running = download[QStringLiteral("running")].toBool();
			// One that waits doesn't say much if there's also one that runs.
			if (status.name.empty() || (running && !status.downloading))
			{
				status.name = download[QStringLiteral("name")].toString().toStdString();
				status.received = download[QStringLiteral("received")].toInteger();
				status.total = download[QStringLiteral("total")].toInteger();
			}
			status.downloading |= running;
			status.speed += download[QStringLiteral("speed")].toInteger();
		}
		WebBrowser::SetStatus(std::move(status));
	}
	else if (event == QStringLiteral("finished"))
	{
		const QString name = message[QStringLiteral("name")].toString();
		if (message[QStringLiteral("okay")].toBool())
			ShowMessage(ICON_FA_DOWNLOAD, tr("Download finished: %1").arg(name), Host::OSD_INFO_DURATION);
		else
			ShowMessage(ICON_FA_TRIANGLE_EXCLAMATION, tr("Download failed: %1. %2").arg(name, message[QStringLiteral("problem")].toString()), Host::OSD_WARNING_DURATION);
	}
	else if (event == QStringLiteral("folder"))
	{
		// It also answers with the one that it got from here, that isn't a change.
		const std::string path = message[QStringLiteral("path")].toString().toStdString();
		if (!path.empty() && path != WebBrowser::GetDownloadDirectory())
			WebBrowser::SetDownloadDirectory(path);
	}
	else if (event == QStringLiteral("pauseWhilePlaying"))
	{
		const bool value = message[QStringLiteral("value")].toBool();
		if (value != WebBrowser::ArePausedWhilePlaying())
		{
			Host::SetBaseBoolSettingValue("Browser", "PauseWhilePlaying", value);
			Host::CommitBaseSettingChanges();
		}
	}
}

void BrowserProcess::onFinished()
{
	readOutput();
	const bool was_downloading = (WebBrowser::GetStatus().downloads > 0);
	WebBrowser::SetStatus({});
	if (m_ended)
	{
		if (m_open_again)
			QMetaObject::invokeMethod(this, [this]() { open(m_open_downloads); }, Qt::QueuedConnection);
		return;
	}

	Console.ErrorFmt("The browser ended unexpectedly: {}", m_process.errorString().toStdString());
	m_safe_graphics = true;
	ShowMessage(ICON_FA_TRIANGLE_EXCLAMATION,
		was_downloading ? tr("The browser stopped working. Its downloads have to be started again.") : tr("The browser stopped working. Please open it again."),
		Host::OSD_ERROR_DURATION);
}

void BrowserProcess::UpdateSettings()
{
	if (!s_browser)
		return;
	s_browser->send({{QStringLiteral("command"), QStringLiteral("folder")}, {QStringLiteral("path"), QString::fromStdString(WebBrowser::GetDownloadDirectory())}});
	s_browser->send({{QStringLiteral("command"), QStringLiteral("pauseWhilePlaying")}, {QStringLiteral("value"), WebBrowser::ArePausedWhilePlaying()}});
}

void BrowserProcess::SetGameRunning(bool running)
{
	s_game_running = running;
	if (s_browser)
		s_browser->send({{QStringLiteral("command"), QStringLiteral("game")}, {QStringLiteral("running"), running}});
}

bool BrowserProcess::ConfirmExit(QWidget* parent)
{
	const WebBrowser::Status status = WebBrowser::GetStatus();
	if (status.downloads == 0)
		return true;
	return QMessageBox::question(parent, tr("Downloads"),
			   tr("The browser is still downloading: %1\n\nThe download ends when PCSX2 is closed. Do you want to close it anyway?")
				   .arg(QString::fromStdString(WebBrowser::DescribeDownloads(status))),
			   QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
}

void BrowserProcess::Stop()
{
	delete s_browser;
	s_browser = nullptr;
}

bool Host::IsWebBrowserAvailable()
{
	return BrowserProcess::IsAvailable();
}

void Host::OpenWebBrowser(bool show_downloads)
{
	QtHost::RunOnUIThread([show_downloads]() { BrowserProcess::Open(show_downloads); });
}

void Host::UpdateWebBrowserSettings()
{
	QtHost::RunOnUIThread([]() { BrowserProcess::UpdateSettings(); });
}
