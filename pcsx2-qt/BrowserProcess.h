// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "pcsx2/WebBrowser.h"

#include <QtCore/QByteArray>
#include <QtCore/QObject>
#include <QtCore/QProcess>

class QJsonObject;
class QWidget;

/// Starts the browser and listens to it. Everything has to be called on the UI thread.
/// The other side is pcsx2-browser/Main.cpp.
class BrowserProcess final : public QObject
{
	Q_OBJECT

public:
	static bool IsAvailable();
	static void Open(bool show_downloads);
	static void UpdateSettings();
	static void SetGameRunning(bool running);
	/// Asks whether running downloads can be stopped.
	static bool ConfirmExit(QWidget* parent);
	static void Stop();

private:
	BrowserProcess();
	~BrowserProcess() override;

	void open(bool show_downloads);
	void send(const QJsonObject& message);
	void readOutput();
	void onEvent(const QJsonObject& message);
	void onFinished();

	QProcess m_process;
	QByteArray m_buffer;
	/// It said that it ends. The exit code can't be used, PCSX2 doesn't collect child processes (see QtHost::HookSignals()).
	bool m_ended = false;
	/// It was still ending when it was opened again.
	bool m_open_again = false;
	bool m_open_downloads = false;
	/// Pages can bring down the graphics driver, the next start then goes without it.
	bool m_safe_graphics = false;
};
