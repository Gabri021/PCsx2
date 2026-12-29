// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QUrl>

/// What the address bar understands, and names for files.
namespace Address
{
	struct SearchEngine
	{
		const char* id;
		const char* name;
		const char* url; // the words are added to the end
	};

	const QList<SearchEngine>& SearchEngines();
	/// Uses the first one if there's none with this name.
	const SearchEngine& FindSearchEngine(const QString& id);
	QUrl Search(const QString& words, const QString& engine);

	/// Either opens the address, or searches for the words.
	QUrl FromInput(const QString& text, const QString& engine);
	/// True if FromInput() had to guess that it's https.
	bool IsGuess(const QString& text);

	/// Without anything that could lead out of the folder.
	QString CleanFileName(const QString& name);
	/// Adds a number when there's already a file, or an unfinished one, with this name.
	/// Paths in "taken" aren't used either.
	QString UniqueFileName(const QString& folder, const QString& name, const QStringList& taken = {});

	/// Like "1.2 GB".
	QString FormatSize(qint64 bytes);
	/// Like "3 min 20 s".
	QString FormatDuration(qint64 seconds);
} // namespace Address
