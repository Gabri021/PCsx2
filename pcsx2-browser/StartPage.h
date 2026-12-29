// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtWebEngineCore/QWebEngineUrlSchemeHandler>

class Store;

/// The page of a new tab, with the bookmarks. It's at pcsx2://start.
class StartPage final : public QWebEngineUrlSchemeHandler
{
	Q_OBJECT

public:
	static constexpr const char* SCHEME = "pcsx2";

	explicit StartPage(Store* store, QObject* parent = nullptr);

	/// Has to be called before there's a QApplication.
	static void RegisterScheme();
	static QUrl Url();
	/// The search box of the page leads here. Returns nothing for any other address.
	static QString SearchWords(const QUrl& url);

	void requestStarted(QWebEngineUrlRequestJob* job) override;
	QString html() const;

private:
	Store* m_store;
};
