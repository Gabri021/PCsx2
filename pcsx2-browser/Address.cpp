// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "Address.h"

#include <QtCore/QFileInfo>
#include <QtCore/QDir>
#include <QtCore/QRegularExpression>
#include <QtCore/QUrlQuery>

const QList<Address::SearchEngine>& Address::SearchEngines()
{
	static const QList<SearchEngine> engines = {
		{"duckduckgo", "DuckDuckGo", "https://duckduckgo.com/?q="},
		{"google", "Google", "https://www.google.com/search?q="},
		{"bing", "Bing", "https://www.bing.com/search?q="},
		{"startpage", "Startpage", "https://www.startpage.com/do/search?q="},
		{"ecosia", "Ecosia", "https://www.ecosia.org/search?q="},
	};
	return engines;
}

const Address::SearchEngine& Address::FindSearchEngine(const QString& id)
{
	for (const SearchEngine& engine : SearchEngines())
	{
		if (id == QLatin1String(engine.id))
			return engine;
	}
	return SearchEngines().first();
}

QUrl Address::Search(const QString& words, const QString& engine)
{
	return QUrl::fromEncoded(QByteArray(FindSearchEngine(engine).url) + QUrl::toPercentEncoding(words.trimmed()));
}

static bool HasScheme(const QString& text)
{
	static const QRegularExpression scheme(QStringLiteral("^(https?|file|view-source|pcsx2)://?."), QRegularExpression::CaseInsensitiveOption);
	return scheme.match(text).hasMatch() || text == QStringLiteral("about:blank");
}

static bool IsLocal(const QString& text)
{
	static const QRegularExpression local(QStringLiteral("^(localhost|\\d{1,3}(\\.\\d{1,3}){3}|\\[[0-9a-f:]+\\])(:\\d+)?([/?#].*)?$"),
		QRegularExpression::CaseInsensitiveOption);
	return local.match(text).hasMatch();
}

static bool IsDomain(const QString& text)
{
	// Letters of any language, and an ending which isn't a number, so that "3.5" is searched for.
	static const QRegularExpression domain(
		QStringLiteral("^([\\p{L}\\p{N}_]([\\p{L}\\p{N}_-]*[\\p{L}\\p{N}_])?\\.)+(\\p{L}{2,}|xn--[a-z0-9-]+)\\.?(:\\d+)?([/?#].*)?$"),
		QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
	return domain.match(text).hasMatch();
}

QUrl Address::FromInput(const QString& text, const QString& engine)
{
	const QString trimmed = text.trimmed();
	if (trimmed.isEmpty())
		return {};

	const bool one_word = !trimmed.contains(QRegularExpression(QStringLiteral("\\s")));
	if (HasScheme(trimmed))
	{
		if (const QUrl url(trimmed, QUrl::TolerantMode); url.isValid())
			return url;
	}
	else if (one_word && IsLocal(trimmed))
	{
		if (const QUrl url(QStringLiteral("http://") + trimmed, QUrl::TolerantMode); url.isValid())
			return url;
	}
	else if (one_word && IsDomain(trimmed))
	{
		if (const QUrl url(QStringLiteral("https://") + trimmed, QUrl::TolerantMode); url.isValid() && !url.host().isEmpty())
			return url;
	}
	return Search(trimmed, engine);
}

bool Address::IsGuess(const QString& text)
{
	const QString trimmed = text.trimmed();
	return !HasScheme(trimmed) && !IsLocal(trimmed) && IsDomain(trimmed);
}

QString Address::CleanFileName(const QString& name)
{
	QString clean = name;
	// The last group isn't allowed on the memory cards of other systems.
	static const QRegularExpression bad(QStringLiteral("[\\x00-\\x1f\\x7f/\\\\<>:\"|?*]"));
	clean.replace(bad, QStringLiteral("_"));
	clean = clean.trimmed();
	while (clean.startsWith(QLatin1Char('.')))
		clean.remove(0, 1);

	// File names can't be longer than 255 bytes, and there has to be room for a number and the ending while it's loading.
	const QString ending = QFileInfo(clean).suffix().left(16);
	while (clean.toUtf8().size() > 220)
	{
		QString base = ending.isEmpty() ? clean : clean.left(clean.size() - ending.size() - 1);
		base.chop(qMax<qsizetype>(1, (clean.toUtf8().size() - 220) / 4));
		clean = ending.isEmpty() ? base : base + QLatin1Char('.') + ending;
	}
	return clean.isEmpty() ? QStringLiteral("download") : clean;
}

QString Address::UniqueFileName(const QString& folder, const QString& name, const QStringList& taken)
{
	const QString clean = CleanFileName(name);
	const QDir dir(folder);
	const auto is_free = [&](const QString& candidate) {
		return !taken.contains(dir.filePath(candidate)) && !QFileInfo::exists(dir.filePath(candidate)) &&
		       !QFileInfo::exists(dir.filePath(candidate + QStringLiteral(".download")));
	};
	if (is_free(clean))
		return clean;

	// Both parts of .tar.gz belong together.
	static const QRegularExpression double_ending(QStringLiteral("\\.tar\\.[a-z0-9]{1,4}$"), QRegularExpression::CaseInsensitiveOption);
	qsizetype dot = clean.lastIndexOf(double_ending);
	if (dot < 0)
		dot = clean.lastIndexOf(QLatin1Char('.'));
	if (dot <= 0)
		dot = clean.size();
	for (int number = 1;; number++)
	{
		const QString candidate = QStringLiteral("%1 (%2)%3").arg(clean.left(dot)).arg(number).arg(clean.mid(dot));
		if (is_free(candidate))
			return candidate;
	}
}

QString Address::FormatSize(qint64 bytes)
{
	static constexpr const char* units[] = {"KB", "MB", "GB", "TB"};
	if (bytes < 1000)
		return QStringLiteral("%1 B").arg(qMax<qint64>(bytes, 0));
	double value = static_cast<double>(bytes) / 1000.0;
	size_t unit = 0;
	while (value >= 999.5 && unit < std::size(units) - 1)
	{
		value /= 1000.0;
		unit++;
	}
	return QStringLiteral("%1 %2").arg(value, 0, 'f', value < 10.0 ? 1 : 0).arg(QLatin1String(units[unit]));
}

QString Address::FormatDuration(qint64 seconds)
{
	if (seconds < 60)
		return QStringLiteral("%1 s").arg(qMax<qint64>(seconds, 1));
	if (seconds < 3600)
		return QStringLiteral("%1 min").arg((seconds + 30) / 60);
	return QStringLiteral("%1 h %2 min").arg(seconds / 3600).arg((seconds % 3600) / 60);
}
