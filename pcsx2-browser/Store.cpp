// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "Store.h"

#include <QtCore/QDateTime>
#include <QtCore/QDebug>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QSaveFile>

static constexpr qsizetype MAX_HISTORY = 2000;

static QJsonArray ToJson(const QList<SiteEntry>& entries)
{
	QJsonArray array;
	for (const SiteEntry& entry : entries)
	{
		array.append(QJsonObject{
			{QStringLiteral("title"), entry.title},
			{QStringLiteral("url"), QString::fromLatin1(entry.url.toEncoded())},
			{QStringLiteral("time"), entry.time},
		});
	}
	return array;
}

static QList<SiteEntry> FromJson(const QJsonArray& array)
{
	QList<SiteEntry> entries;
	for (const QJsonValue& value : array)
	{
		const QJsonObject object = value.toObject();
		SiteEntry entry{object[QStringLiteral("title")].toString(), QUrl::fromEncoded(object[QStringLiteral("url")].toString().toLatin1()),
			object[QStringLiteral("time")].toInteger()};
		if (entry.url.isValid() && !entry.url.isEmpty())
			entries.append(std::move(entry));
	}
	return entries;
}

static qsizetype Find(const QList<SiteEntry>& entries, const QUrl& url)
{
	for (qsizetype i = 0; i < entries.size(); i++)
	{
		if (entries[i].url == url)
			return i;
	}
	return -1;
}

Store::Store(QString folder, QObject* parent)
	: QObject(parent)
	, m_folder(std::move(folder))
{
	QDir().mkpath(m_folder);
	// Only for the user, the history is nobody else's business.
	QFile::setPermissions(m_folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

	m_settings = read(QStringLiteral("settings.json")).object();
	m_history = FromJson(read(QStringLiteral("history.json")).array());
	m_downloads = read(QStringLiteral("downloads.json")).array();
	const QJsonObject session = read(QStringLiteral("session.json")).object();
	m_session = FromJson(session[QStringLiteral("tabs")].toArray());
	m_session_index = session[QStringLiteral("index")].toInt();

	if (QFile::exists(QDir(m_folder).filePath(QStringLiteral("bookmarks.json"))))
	{
		m_bookmarks = FromJson(read(QStringLiteral("bookmarks.json")).array());
	}
	else
	{
		m_bookmarks = {
			{QStringLiteral("PCSX2 Wiki"), QUrl(QStringLiteral("https://wiki.pcsx2.net/"))},
			{QStringLiteral("PCSX2 Compatibility"), QUrl(QStringLiteral("https://pcsx2.net/compat/"))},
			{QStringLiteral("YouTube"), QUrl(QStringLiteral("https://www.youtube.com/"))},
			{QStringLiteral("Wikipedia"), QUrl(QStringLiteral("https://www.wikipedia.org/"))},
		};
		changed(BOOKMARKS);
	}

	m_save_timer.setSingleShot(true);
	m_save_timer.setInterval(2000);
	connect(&m_save_timer, &QTimer::timeout, this, &Store::save);
}

Store::~Store()
{
	save();
}

QJsonDocument Store::read(const QString& name) const
{
	QFile file(QDir(m_folder).filePath(name));
	if (!file.open(QFile::ReadOnly))
		return {};
	QJsonParseError error;
	const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
	if (error.error != QJsonParseError::NoError)
	{
		// Keeps the broken one, otherwise it would be overwritten with nothing.
		qWarning() << "Can't read" << file.fileName() << error.errorString();
		file.close();
		QFile::remove(file.fileName() + QStringLiteral(".broken"));
		QFile::copy(file.fileName(), file.fileName() + QStringLiteral(".broken"));
	}
	return document;
}

bool Store::write(const QString& name, const QJsonDocument& document) const
{
	QSaveFile file(QDir(m_folder).filePath(name));
	if (!file.open(QFile::WriteOnly) || file.write(document.toJson(QJsonDocument::Compact)) < 0 || !file.commit())
	{
		qWarning() << "Can't write" << file.fileName() << file.errorString();
		return false;
	}
	return true;
}

void Store::changed(quint32 what)
{
	m_changed |= what;
	if (!m_save_timer.isActive())
		m_save_timer.start();
}

void Store::save()
{
	const quint32 what = std::exchange(m_changed, 0);
	if (what & SETTINGS)
		write(QStringLiteral("settings.json"), QJsonDocument(m_settings));
	if (what & BOOKMARKS)
		write(QStringLiteral("bookmarks.json"), QJsonDocument(ToJson(m_bookmarks)));
	if (what & HISTORY)
		write(QStringLiteral("history.json"), QJsonDocument(ToJson(m_history)));
	if (what & DOWNLOADS)
		write(QStringLiteral("downloads.json"), QJsonDocument(m_downloads));
	if (what & SESSION)
	{
		write(QStringLiteral("session.json"),
			QJsonDocument(QJsonObject{{QStringLiteral("tabs"), ToJson(m_session)}, {QStringLiteral("index"), m_session_index}}));
	}
}

bool Store::isBookmarked(const QUrl& url) const
{
	return Find(m_bookmarks, url) >= 0;
}

void Store::addBookmark(const QUrl& url, const QString& title)
{
	if (url.isEmpty() || isBookmarked(url))
		return;
	m_bookmarks.append({title.isEmpty() ? url.host() : title, url, QDateTime::currentSecsSinceEpoch()});
	changed(BOOKMARKS);
	Q_EMIT bookmarksChanged();
}

void Store::removeBookmark(const QUrl& url)
{
	if (const qsizetype index = Find(m_bookmarks, url); index >= 0)
	{
		m_bookmarks.removeAt(index);
		changed(BOOKMARKS);
		Q_EMIT bookmarksChanged();
	}
}

void Store::renameBookmark(const QUrl& url, const QString& title)
{
	if (const qsizetype index = Find(m_bookmarks, url); index >= 0 && !title.trimmed().isEmpty())
	{
		m_bookmarks[index].title = title.trimmed();
		changed(BOOKMARKS);
		Q_EMIT bookmarksChanged();
	}
}

void Store::moveBookmark(const QUrl& url, int step)
{
	const qsizetype index = Find(m_bookmarks, url);
	const qsizetype target = index + step;
	if (index < 0 || target < 0 || target >= m_bookmarks.size())
		return;
	m_bookmarks.move(index, target);
	changed(BOOKMARKS);
	Q_EMIT bookmarksChanged();
}

void Store::addVisit(const QUrl& url, const QString& title)
{
	if (!flag(QStringLiteral("keepHistory"), true) || (url.scheme() != QStringLiteral("http") && url.scheme() != QStringLiteral("https")))
		return;

	// Every page is in the list only once. Names and passwords in an address aren't kept.
	const QUrl clean = url.adjusted(QUrl::RemoveUserInfo);
	SiteEntry entry{title.isEmpty() ? clean.host() : title, clean, QDateTime::currentSecsSinceEpoch()};
	if (const qsizetype index = Find(m_history, clean); index >= 0)
		m_history.removeAt(index);
	m_history.prepend(std::move(entry));
	if (m_history.size() > MAX_HISTORY)
		m_history.resize(MAX_HISTORY);
	changed(HISTORY);
	Q_EMIT historyChanged();
}

void Store::removeVisit(const QUrl& url)
{
	if (const qsizetype index = Find(m_history, url); index >= 0)
	{
		m_history.removeAt(index);
		changed(HISTORY);
		Q_EMIT historyChanged();
	}
}

void Store::clearHistory()
{
	m_history.clear();
	changed(HISTORY);
	Q_EMIT historyChanged();
}

QList<SiteEntry> Store::suggest(const QString& text, int count) const
{
	QList<SiteEntry> results;
	const QString words = text.trimmed();
	if (words.isEmpty())
		return results;
	for (const QList<SiteEntry>* list : {&m_bookmarks, &m_history})
	{
		for (const SiteEntry& entry : *list)
		{
			if (results.size() >= count)
				return results;
			if ((entry.title.contains(words, Qt::CaseInsensitive) || entry.url.toDisplayString().contains(words, Qt::CaseInsensitive)) &&
				Find(results, entry.url) < 0)
			{
				results.append(entry);
			}
		}
	}
	return results;
}

QString Store::text(const QString& key, const QString& fallback) const
{
	return m_settings[key].toString(fallback);
}

bool Store::flag(const QString& key, bool fallback) const
{
	return m_settings[key].toBool(fallback);
}

int Store::number(const QString& key, int fallback) const
{
	return m_settings[key].toInt(fallback);
}

void Store::set(const QString& key, const QJsonValue& value)
{
	if (m_settings[key] == value)
		return;
	m_settings[key] = value;
	changed(SETTINGS);
	Q_EMIT settingChanged(key);
}

void Store::setSession(QList<SiteEntry> tabs, int index)
{
	m_session = std::move(tabs);
	m_session_index = index;
	changed(SESSION);
}

void Store::setFinishedDownloads(const QJsonArray& downloads)
{
	m_downloads = downloads;
	changed(DOWNLOADS);
}
