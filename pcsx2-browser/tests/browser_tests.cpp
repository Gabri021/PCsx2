// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "Address.h"
#include "Store.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>

#include <gtest/gtest.h>

static QString From(const char* text)
{
	return Address::FromInput(QString::fromUtf8(text), QStringLiteral("duckduckgo")).toString(QUrl::FullyEncoded);
}

TEST(BrowserAddress, OpensAddresses)
{
	EXPECT_EQ(From("https://example.com/a?b=c"), QStringLiteral("https://example.com/a?b=c"));
	EXPECT_EQ(QUrl(From("example.com")).host(), QStringLiteral("example.com"));
	EXPECT_EQ(QUrl(From("example.com")).scheme(), QStringLiteral("https"));
	EXPECT_EQ(QUrl(From(" wiki.pcsx2.net/Main_Page ")).path(), QStringLiteral("/Main_Page"));
	EXPECT_EQ(QUrl(From("192.168.0.1")).host(), QStringLiteral("192.168.0.1"));
	EXPECT_EQ(QUrl(From("localhost:8080")).port(), 8080);
}

TEST(BrowserAddress, SearchesForWords)
{
	for (const char* words : {"pcsx2 settings", "what is a.b c", "zelda", "c++ & c#"})
		EXPECT_TRUE(QUrl(From(words)).host().contains(QStringLiteral("duckduckgo"))) << words;
	EXPECT_TRUE(From("c++ & c#").endsWith(QStringLiteral("c%2B%2B%20%26%20c%23"))) << From("c++ & c#").toStdString();
	EXPECT_TRUE(Address::FromInput(QStringLiteral("  "), {}).isEmpty());
}

TEST(BrowserAddress, NeverRunsScripts)
{
	EXPECT_NE(QUrl(From("javascript:alert(1)")).scheme(), QStringLiteral("javascript"));
	EXPECT_NE(QUrl(From("data:text/html,<script>")).scheme(), QStringLiteral("data"));
}

TEST(BrowserAddress, FileNamesStayInTheFolder)
{
	for (const char* name : {"../../.bashrc", "/etc/passwd", "..", ".", "", "a/b/c.txt", "..\\..\\x.exe", "a\nb.txt", ".hidden"})
	{
		const QString clean = Address::CleanFileName(QString::fromUtf8(name));
		EXPECT_FALSE(clean.isEmpty()) << name;
		EXPECT_FALSE(clean.contains(QLatin1Char('/')) || clean.contains(QLatin1Char('\\')) || clean.contains(QLatin1Char('\n'))) << name;
		EXPECT_FALSE(clean.startsWith(QLatin1Char('.'))) << name;
	}
	const QString long_name = Address::CleanFileName(QString(500, QChar(0x00e4)) + QStringLiteral(".zip"));
	EXPECT_LE(long_name.toUtf8().size(), 255);
	EXPECT_TRUE(long_name.endsWith(QStringLiteral(".zip")));
	EXPECT_EQ(Address::CleanFileName(QStringLiteral("game (USA).iso")), QStringLiteral("game (USA).iso"));
}

TEST(BrowserAddress, NeverOverwritesFiles)
{
	const QTemporaryDir folder;
	const auto create = [&](const char* name) { QFile file(folder.filePath(QString::fromUtf8(name))); ASSERT_TRUE(file.open(QFile::WriteOnly)); };
	EXPECT_EQ(Address::UniqueFileName(folder.path(), QStringLiteral("a.zip")), QStringLiteral("a.zip"));
	create("a.zip");
	const QString second = Address::UniqueFileName(folder.path(), QStringLiteral("a.zip"));
	EXPECT_NE(second, QStringLiteral("a.zip"));
	EXPECT_TRUE(second.endsWith(QStringLiteral(".zip")));
	EXPECT_NE(Address::UniqueFileName(folder.path(), QStringLiteral("a.zip"), {folder.filePath(second)}), second);
}

TEST(BrowserStore, RemembersEverything)
{
	const QTemporaryDir folder;
	const QUrl site(QStringLiteral("https://example.com/"));
	{
		Store store(folder.path());
		store.addBookmark(site, QStringLiteral("Example"));
		store.renameBookmark(site, QStringLiteral("Renamed"));
		store.addVisit(QUrl(QStringLiteral("https://example.org/page")), QStringLiteral("Page"));
		store.set(QStringLiteral("downloadFolder"), QStringLiteral("/somewhere"));
		store.setSession({{QStringLiteral("One"), site}, {QStringLiteral("Two"), QUrl(QStringLiteral("https://example.net/"))}}, 1);
	}
	Store store(folder.path());
	EXPECT_TRUE(store.isBookmarked(site));
	EXPECT_EQ(store.suggest(QStringLiteral("renam"), 5).value(0).url, site);
	ASSERT_EQ(store.history().size(), 1);
	EXPECT_EQ(store.history()[0].title, QStringLiteral("Page"));
	EXPECT_EQ(store.text(QStringLiteral("downloadFolder")), QStringLiteral("/somewhere"));
	ASSERT_EQ(store.session().size(), 2);
	EXPECT_EQ(store.sessionIndex(), 1);
}

TEST(BrowserStore, HistoryCanBeTurnedOff)
{
	const QTemporaryDir folder;
	Store store(folder.path());
	store.set(QStringLiteral("keepHistory"), false);
	store.addVisit(QUrl(QStringLiteral("https://example.org/")), QStringLiteral("Page"));
	EXPECT_TRUE(store.history().isEmpty());
}

TEST(BrowserStore, SurvivesBrokenFiles)
{
	const QTemporaryDir folder;
	{
		Store store(folder.path());
		store.addBookmark(QUrl(QStringLiteral("https://example.com/")), QStringLiteral("Example"));
	}
	for (const QString& name : QDir(folder.path()).entryList(QDir::Files))
	{
		QFile file(folder.filePath(name));
		ASSERT_TRUE(file.open(QFile::WriteOnly));
		file.write("[{\"title\": 3, \"url\"");
	}
	Store store(folder.path());
	store.addBookmark(QUrl(QStringLiteral("https://example.org/")), QStringLiteral("Works"));
	EXPECT_TRUE(store.isBookmarked(QUrl(QStringLiteral("https://example.org/"))));
}

int main(int argc, char** argv)
{
	QCoreApplication app(argc, argv);
	testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
