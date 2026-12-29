// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtCore/QElapsedTimer>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtCore/QUrl>

#include <functional>
#include <memory>
#include <vector>

class QWebEngineDownloadRequest;
class QWebEnginePage;
class QWebEngineProfile;
class Store;

struct Download
{
	enum class State
	{
		Running,
		Paused, // by the user
		Waiting, // for the game to end, or for the network
		Done,
		Failed,
		Cancelled,
	};

	int id = 0;
	State state = State::Running;
	QString name;
	QString path;
	QUrl url;
	QString problem;
	qint64 received = 0;
	qint64 total = 0; // 0 or less when the server doesn't say
	qint64 speed = 0; // bytes per second

	bool isActive() const { return state == State::Running || state == State::Paused || state == State::Waiting; }

	QPointer<QWebEngineDownloadRequest> request;
	bool paused_by_user = false;
	int tries = 0;
	qint64 last_received = 0;
	qint64 received_at_try = 0;
};

/// They go on without the window, and without any page.
class Downloads final : public QObject
{
	Q_OBJECT

public:
	/// Asks for a folder. Returns nothing when the user doesn't want to save it.
	using AskForFolder = std::function<QString(const QString& name, const QString& folder)>;

	Downloads(QWebEngineProfile* profile, Store* store, QObject* parent = nullptr);
	~Downloads() override;

	const std::vector<std::unique_ptr<Download>>& all() const { return m_downloads; }
	Download* find(int id) const;
	int activeCount() const;

	QString folder() const;
	bool setFolder(const QString& folder);
	static QString DefaultFolder();
	/// Tries it out, being allowed to isn't enough for a memory card that's write protected.
	static bool CanWriteTo(const QString& folder);

	void setAskForFolder(AskForFolder ask) { m_ask = std::move(ask); }

	void setGameRunning(bool running);
	void setPausedWhilePlaying(bool paused);
	bool isPausedWhilePlaying() const { return m_paused_while_playing; }

	void pause(int id);
	void resume(int id);
	void cancel(int id);
	/// Starts from the beginning.
	void retry(int id);
	/// Only removes it from the list, the file stays.
	void remove(int id);
	void removeFinished();

Q_SIGNALS:
	/// One was added or removed, or has a new state.
	void listChanged();
	/// About once a second while there's something to do.
	void progressed();
	void started(const Download& download);
	void finished(const Download& download);
	/// Something the user has to know.
	void problem(const QString& text);
	/// The tab was only opened for a download.
	void pageNotNeeded(QWebEnginePage* page);

private:
	void onRequested(QWebEngineDownloadRequest* request);
	void onStateChanged(int id);
	void tryAgainLater(Download& download);
	/// Pauses or resumes to match what the user and the game want.
	void apply(Download& download);
	void fail(Download& download, const QString& text);
	void tick();
	void keepFinished();
	bool isHeldByGame() const { return m_game_running && m_paused_while_playing; }

	QWebEngineProfile* m_profile;
	Store* m_store;
	AskForFolder m_ask;
	std::unique_ptr<QWebEnginePage> m_retry_page;
	std::vector<std::unique_ptr<Download>> m_downloads; // the newest one is the first one
	QTimer m_timer;
	QElapsedTimer m_last_tick;
	int m_next_id = 1;
	bool m_game_running = false;
	bool m_paused_while_playing = false;
};
