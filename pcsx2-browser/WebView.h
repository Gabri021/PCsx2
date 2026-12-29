// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtCore/QPointer>
#include <QtWebEngineCore/QWebEnginePage>
#include <QtWebEngineWidgets/QWebEngineView>

class BrowserWindow;

class WebPage final : public QWebEnginePage
{
	Q_OBJECT

public:
	WebPage(QWebEngineProfile* profile, BrowserWindow* window);

protected:
	QStringList chooseFiles(FileSelectionMode mode, const QStringList& old_files, const QStringList& types) override;
	void javaScriptAlert(const QUrl& origin, const QString& text) override;
	bool javaScriptConfirm(const QUrl& origin, const QString& text) override;
	bool javaScriptPrompt(const QUrl& origin, const QString& text, const QString& value, QString* result) override;
	void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel, const QString&, int, const QString&) override {}
	bool acceptNavigationRequest(const QUrl& url, NavigationType type, bool is_main_frame) override;

private:
	QPointer<BrowserWindow> m_window;
};

/// One tab. Tabs from the last time are only loaded when they're looked at.
class WebView final : public QWebEngineView
{
	Q_OBJECT

public:
	WebView(QWebEngineProfile* profile, BrowserWindow* window);

	/// Loads it when it's shown for the first time.
	void loadLater(const QUrl& url, const QString& title);
	void loadNow();

	/// Tries again without encryption if that's what's wrong with it.
	void loadGuess(const QUrl& url);

	QUrl shownUrl() const;
	QString shownTitle() const;
	qint64 hiddenSince() const { return m_hidden_since; }

protected:
	void contextMenuEvent(QContextMenuEvent* event) override;
	void showEvent(QShowEvent* event) override;
	void hideEvent(QHideEvent* event) override;

private:
	QPointer<BrowserWindow> m_window;
	QUrl m_later_url;
	QString m_later_title;
	QUrl m_guess;
	qint64 m_hidden_since = 0;
};
