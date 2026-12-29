// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "Downloads.h"

#include "Address.h"
#include "Store.h"

#include <QtCore/QDebug>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QStandardPaths>
#include <QtCore/QStorageInfo>
#include <QtCore/QTemporaryFile>
#include <QtWebEngineCore/QWebEngineDownloadRequest>
#include <QtWebEngineCore/QWebEngineHistory>
#include <QtWebEngineCore/QWebEnginePage>
#include <QtWebEngineCore/QWebEngineProfile>

static constexpr int MAX_TRIES = 40; // about half an hour, a Deck that was asleep needs a moment for its Wi-Fi
static constexpr qsizetype MAX_KEPT = 50;
static constexpr qint64 SPARE_ROOM = 200'000'000; // the system needs some of it, too

Downloads::Downloads(QWebEngineProfile* profile, Store* store, QObject* parent)
	: QObject(parent)
	, m_profile(profile)
	, m_store(store)
{
	m_paused_while_playing = store->flag(QStringLiteral("pauseWhilePlaying"), false);
	for (const QJsonValue& value : store->finishedDownloads())
	{
		const QJsonObject object = value.toObject();
		auto download = std::make_unique<Download>();
		download->id = m_next_id++;
		download->name = object[QStringLiteral("name")].toString();
		download->path = object[QStringLiteral("path")].toString();
		download->url = QUrl(object[QStringLiteral("url")].toString());
		download->total = object[QStringLiteral("size")].toInteger();
		download->received = download->total;
		download->problem = object[QStringLiteral("problem")].toString();
		const QString state = object[QStringLiteral("state")].toString();
		download->state = (state == QStringLiteral("done")) ? Download::State::Done : Download::State::Failed;
		if (state == QStringLiteral("running"))
		{
			// The browser crashed or the Deck was turned off. Nothing can go on with the unfinished file.
			download->problem = tr("It was interrupted.");
			QFile::remove(download->path + QStringLiteral(".download"));
		}
		m_downloads.push_back(std::move(download));
	}

	connect(profile, &QWebEngineProfile::downloadRequested, this, &Downloads::onRequested);
	m_timer.setInterval(1000);
	connect(&m_timer, &QTimer::timeout, this, &Downloads::tick);
}

Downloads::~Downloads()
{
	// The next start can't go on with these, so they're listed as failed and can be started again.
	for (const std::unique_ptr<Download>& download : m_downloads)
	{
		if (!download->isActive())
			continue;
		download->state = Download::State::Failed;
		download->problem = tr("PCSX2 was closed before it was finished.");
		if (download->request)
		{
			disconnect(download->request, nullptr, this, nullptr);
			download->request->cancel();
		}
	}
	keepFinished();
}

Download* Downloads::find(int id) const
{
	for (const std::unique_ptr<Download>& download : m_downloads)
	{
		if (download->id == id)
			return download.get();
	}
	return nullptr;
}

int Downloads::activeCount() const
{
	return static_cast<int>(std::count_if(m_downloads.begin(), m_downloads.end(), [](const auto& download) { return download->isActive(); }));
}

QString Downloads::DefaultFolder()
{
	const QString folder = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
	return folder.isEmpty() ? QDir::home().filePath(QStringLiteral("Downloads")) : folder;
}

bool Downloads::CanWriteTo(const QString& folder)
{
	if (folder.isEmpty() || !QDir().mkpath(folder))
		return false;
	QTemporaryFile file(QDir(folder).filePath(QStringLiteral(".pcsx2-XXXXXX")));
	return file.open();
}

QString Downloads::folder() const
{
	return m_store->text(QStringLiteral("downloadFolder"), DefaultFolder());
}

bool Downloads::setFolder(const QString& folder)
{
	if (!CanWriteTo(folder))
	{
		Q_EMIT problem(tr("Nothing can be saved in %1. Please choose another folder.").arg(folder));
		return false;
	}
	m_store->set(QStringLiteral("downloadFolder"), QDir::cleanPath(folder));
	return true;
}

void Downloads::onRequested(QWebEngineDownloadRequest* request)
{
	// Not accepting it is the same as cancelling it.
	const QString wanted_name = Address::CleanFileName(request->suggestedFileName());
	QString target = folder();
	if (m_store->flag(QStringLiteral("askForFolder"), false) && m_ask)
	{
		// A page can be closed while the question is open, the request disappears together with it.
		const QPointer<QWebEngineDownloadRequest> guard(request);
		target = m_ask(wanted_name, target);
		if (target.isEmpty() || !guard)
			return;
	}
	if (!CanWriteTo(target))
	{
		Q_EMIT problem(tr("%1 can't be saved in %2. Is the memory card still there?").arg(wanted_name, target));
		return;
	}
	const qint64 room = QStorageInfo(target).bytesAvailable();
	if (request->totalBytes() > 0 && room >= 0 && request->totalBytes() + SPARE_ROOM > room)
	{
		Q_EMIT problem(tr("There isn't enough space for %1. It needs %2, but only %3 are free.")
						   .arg(wanted_name, Address::FormatSize(request->totalBytes()), Address::FormatSize(room)));
		return;
	}

	QStringList taken;
	for (const std::unique_ptr<Download>& other : m_downloads)
	{
		if (other->isActive())
			taken.append(other->path);
	}

	auto owned = std::make_unique<Download>();
	Download& download = *owned;
	download.id = m_next_id++;
	download.name = Address::UniqueFileName(target, wanted_name, taken);
	download.path = QDir(target).filePath(download.name);
	download.url = request->url();
	download.total = request->totalBytes();
	download.request = request;
	m_downloads.insert(m_downloads.begin(), std::move(owned));

	const int id = download.id;
	connect(request, &QWebEngineDownloadRequest::stateChanged, this, [this, id]() { onStateChanged(id); });
	connect(request, &QObject::destroyed, this, [this, id]() {
		if (Download* gone = find(id); gone && gone->isActive())
			fail(*gone, tr("It was stopped."));
	});

	QWebEnginePage* const page = request->page();
	request->setDownloadDirectory(target);
	request->setDownloadFileName(download.name);
	request->accept();

	m_last_tick.start();
	m_timer.start();
	apply(download);
	keepFinished(); // also the running ones, in case it doesn't end properly
	Q_EMIT started(download);
	Q_EMIT listChanged();

	// Links which open in a new tab leave an empty one behind.
	if (page && page != m_retry_page.get() && page->url().isEmpty() && page->history()->count() == 0)
		QTimer::singleShot(0, this, [this, guard = QPointer<QWebEnginePage>(page)]() { if (guard) Q_EMIT pageNotNeeded(guard); });
}

void Downloads::onStateChanged(int id)
{
	Download* const download = find(id);
	if (!download || !download->request || !download->isActive())
		return;

	switch (download->request->state())
	{
		case QWebEngineDownloadRequest::DownloadCompleted:
			download->state = Download::State::Done;
			download->received = download->request->receivedBytes();
			download->total = download->received;
			download->problem.clear();
			keepFinished();
			Q_EMIT finished(*download);
			Q_EMIT listChanged();
			break;

		case QWebEngineDownloadRequest::DownloadCancelled:
			download->state = Download::State::Cancelled;
			keepFinished();
			Q_EMIT listChanged();
			break;

		case QWebEngineDownloadRequest::DownloadInterrupted:
			switch (download->request->interruptReason())
			{
				case QWebEngineDownloadRequest::NetworkFailed:
				case QWebEngineDownloadRequest::NetworkTimeout:
				case QWebEngineDownloadRequest::NetworkDisconnected:
				case QWebEngineDownloadRequest::NetworkServerDown:
				case QWebEngineDownloadRequest::ServerUnreachable:
				case QWebEngineDownloadRequest::FileTransientError:
					tryAgainLater(*download);
					break;
				case QWebEngineDownloadRequest::FileNoSpace:
					fail(*download, tr("There isn't enough space left."));
					break;
				case QWebEngineDownloadRequest::FileFailed:
				case QWebEngineDownloadRequest::FileAccessDenied:
					fail(*download, tr("The file couldn't be written."));
					break;
				default:
					fail(*download, download->request->interruptReasonString());
					break;
			}
			break;

		default:
			break;
	}
}

void Downloads::tryAgainLater(Download& download)
{
	// It's a new problem if there was some progress since the last one.
	if (download.received > download.received_at_try)
		download.tries = 0;
	download.received_at_try = download.received;
	if (++download.tries > MAX_TRIES)
	{
		fail(download, tr("The connection was lost."));
		return;
	}

	download.state = Download::State::Waiting;
	download.problem = tr("Waiting for the network");
	download.speed = 0;
	Q_EMIT listChanged();
	QTimer::singleShot(std::min(3000 * download.tries, 60000), this, [this, id = download.id]() {
		Download* const waiting = find(id);
		if (waiting && waiting->isActive() && waiting->request && waiting->request->state() == QWebEngineDownloadRequest::DownloadInterrupted &&
			!waiting->paused_by_user && !isHeldByGame())
		{
			waiting->request->resume();
			waiting->state = Download::State::Running;
			waiting->problem.clear();
			Q_EMIT listChanged();
		}
	});
}

void Downloads::apply(Download& download)
{
	if (!download.isActive() || !download.request)
		return;

	const bool hold = download.paused_by_user || isHeldByGame();
	const bool interrupted = (download.request->state() == QWebEngineDownloadRequest::DownloadInterrupted);
	if (hold && !download.request->isPaused() && !interrupted)
		download.request->pause();
	else if (!hold && (download.request->isPaused() || interrupted))
		download.request->resume();

	download.problem.clear();
	if (download.paused_by_user)
	{
		download.state = Download::State::Paused;
	}
	else if (hold)
	{
		download.state = Download::State::Waiting;
		download.problem = tr("Goes on after the game");
	}
	else
	{
		download.state = Download::State::Running;
	}
	download.speed = 0;
}

void Downloads::fail(Download& download, const QString& text)
{
	qWarning() << "Download failed:" << download.name << text;
	download.state = Download::State::Failed;
	download.problem = text;
	keepFinished();
	Q_EMIT finished(download);
	Q_EMIT listChanged();
}

void Downloads::tick()
{
	const qint64 elapsed = std::max<qint64>(m_last_tick.restart(), 1);
	bool active = false;
	for (const std::unique_ptr<Download>& download : m_downloads)
	{
		if (!download->isActive() || !download->request)
			continue;
		active = true;
		download->received = download->request->receivedBytes();
		download->total = download->request->totalBytes();
		const qint64 now = std::max<qint64>(download->received - download->last_received, 0) * 1000 / elapsed;
		download->last_received = download->received;
		// Smooth enough to read, but it doesn't take long to show the real one.
		download->speed = (download->state != Download::State::Running) ? 0 : (download->speed == 0 ? now : (download->speed * 3 + now) / 4);
	}
	if (!active)
		m_timer.stop();
	Q_EMIT progressed();
}

void Downloads::keepFinished()
{
	QJsonArray kept;
	for (const std::unique_ptr<Download>& download : m_downloads)
	{
		if (download->state == Download::State::Cancelled || (kept.size() >= MAX_KEPT && !download->isActive()))
			continue;
		kept.append(QJsonObject{
			{QStringLiteral("name"), download->name},
			{QStringLiteral("path"), download->path},
			{QStringLiteral("url"), download->url.toString()},
			{QStringLiteral("size"), download->received},
			{QStringLiteral("problem"), download->problem},
			{QStringLiteral("state"), download->isActive()                       ? QStringLiteral("running") :
									  (download->state == Download::State::Done) ? QStringLiteral("done") :
																				   QStringLiteral("failed")},
		});
	}
	m_store->setFinishedDownloads(kept);
}

void Downloads::setGameRunning(bool running)
{
	if (m_game_running == running)
		return;
	m_game_running = running;
	for (const std::unique_ptr<Download>& download : m_downloads)
		apply(*download);
	Q_EMIT listChanged();
}

void Downloads::setPausedWhilePlaying(bool paused)
{
	if (m_paused_while_playing == paused)
		return;
	m_paused_while_playing = paused;
	m_store->set(QStringLiteral("pauseWhilePlaying"), paused);
	for (const std::unique_ptr<Download>& download : m_downloads)
		apply(*download);
	Q_EMIT listChanged();
}

void Downloads::pause(int id)
{
	if (Download* const download = find(id); download && download->isActive())
	{
		download->paused_by_user = true;
		apply(*download);
		Q_EMIT listChanged();
	}
}

void Downloads::resume(int id)
{
	if (Download* const download = find(id); download && download->isActive())
	{
		download->paused_by_user = false;
		download->tries = 0;
		apply(*download);
		Q_EMIT listChanged();
	}
}

void Downloads::cancel(int id)
{
	Download* const download = find(id);
	if (!download || !download->isActive())
		return;
	download->state = Download::State::Cancelled;
	if (download->request)
		download->request->cancel(); // this also deletes the unfinished file
	keepFinished();
	Q_EMIT listChanged();
}

void Downloads::retry(int id)
{
	const Download* const download = find(id);
	if (!download || download->isActive() || !download->url.isValid())
		return;
	const QUrl url = download->url;
	const QString name = download->name;
	remove(id);
	if (!m_retry_page)
		m_retry_page = std::make_unique<QWebEnginePage>(m_profile);
	m_retry_page->download(url, name);
}

void Downloads::remove(int id)
{
	const auto it = std::find_if(m_downloads.begin(), m_downloads.end(), [id](const auto& download) { return download->id == id; });
	if (it == m_downloads.end() || (*it)->isActive())
		return;
	m_downloads.erase(it);
	keepFinished();
	Q_EMIT listChanged();
}

void Downloads::removeFinished()
{
	std::erase_if(m_downloads, [](const auto& download) { return !download->isActive(); });
	keepFinished();
	Q_EMIT listChanged();
}
