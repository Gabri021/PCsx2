// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QTimer>
#include <QtCore/QUrl>

struct SiteEntry
{
	QString title;
	QUrl url;
	qint64 time = 0; // seconds since 1970
};

/// Everything the browser remembers, apart from what the websites store themselves.
class Store final : public QObject
{
	Q_OBJECT

public:
	explicit Store(QString folder, QObject* parent = nullptr);
	~Store() override;

	const QString& folder() const { return m_folder; }

	const QList<SiteEntry>& bookmarks() const { return m_bookmarks; }
	bool isBookmarked(const QUrl& url) const;
	void addBookmark(const QUrl& url, const QString& title);
	void removeBookmark(const QUrl& url);
	void renameBookmark(const QUrl& url, const QString& title);
	void moveBookmark(const QUrl& url, int step);

	/// The newest one is the first one.
	const QList<SiteEntry>& history() const { return m_history; }
	void addVisit(const QUrl& url, const QString& title);
	void removeVisit(const QUrl& url);
	void clearHistory();

	/// Bookmarks first, then the pages which were visited last.
	QList<SiteEntry> suggest(const QString& text, int count) const;

	QString text(const QString& key, const QString& fallback = {}) const;
	bool flag(const QString& key, bool fallback) const;
	int number(const QString& key, int fallback) const;
	void set(const QString& key, const QJsonValue& value);

	const QList<SiteEntry>& session() const { return m_session; }
	int sessionIndex() const { return m_session_index; }
	void setSession(QList<SiteEntry> tabs, int index);

	QJsonArray finishedDownloads() const { return m_downloads; }
	void setFinishedDownloads(const QJsonArray& downloads);

	/// Happens by itself a moment after something changed.
	void save();

Q_SIGNALS:
	void bookmarksChanged();
	void historyChanged();
	void settingChanged(const QString& key);

private:
	enum : quint32
	{
		SETTINGS = 1,
		BOOKMARKS = 2,
		HISTORY = 4,
		SESSION = 8,
		DOWNLOADS = 16,
	};
	void changed(quint32 what);
	QJsonDocument read(const QString& name) const;
	bool write(const QString& name, const QJsonDocument& document) const;

	QString m_folder;
	QJsonObject m_settings;
	QJsonArray m_downloads;
	QList<SiteEntry> m_bookmarks;
	QList<SiteEntry> m_history;
	QList<SiteEntry> m_session;
	int m_session_index = 0;
	quint32 m_changed = 0;
	QTimer m_save_timer;
};
