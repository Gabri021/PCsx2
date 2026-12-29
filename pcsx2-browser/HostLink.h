// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QJsonObject>
#include <QtCore/QObject>

class QSocketNotifier;

/// Talks to PCSX2, one line of JSON at a time. Without PCSX2 nothing happens.
class HostLink final : public QObject
{
	Q_OBJECT

public:
	/// Has to be the same as in pcsx2-qt/BrowserProcess.cpp.
	static constexpr const char* PREFIX = "@browser ";

	HostLink(bool linked, QObject* parent = nullptr);

	bool isLinked() const { return m_linked; }
	void send(const QJsonObject& message);

Q_SIGNALS:
	void received(const QString& command, const QJsonObject& message);
	/// PCSX2 has ended.
	void closed();

private:
	void readMore();

	bool m_linked;
	QByteArray m_buffer;
	QSocketNotifier* m_notifier = nullptr;
};
