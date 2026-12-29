// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "HostLink.h"

#include <QtCore/QJsonDocument>
#include <QtCore/QSocketNotifier>

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>

HostLink::HostLink(bool linked, QObject* parent)
	: QObject(parent)
	, m_linked(linked)
{
	if (!m_linked)
		return;

	fcntl(STDIN_FILENO, F_SETFL, fcntl(STDIN_FILENO, F_GETFL) | O_NONBLOCK);
	m_notifier = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, this);
	connect(m_notifier, &QSocketNotifier::activated, this, &HostLink::readMore);
}

void HostLink::send(const QJsonObject& message)
{
	if (!m_linked)
		return;
	const QByteArray line = PREFIX + QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
	std::fwrite(line.constData(), 1, static_cast<size_t>(line.size()), stdout);
	std::fflush(stdout);
}

void HostLink::readMore()
{
	char data[4096];
	ssize_t size;
	while ((size = read(STDIN_FILENO, data, sizeof(data))) > 0)
		m_buffer.append(data, size);
	const bool ended = (size == 0 || (size < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR));

	for (qsizetype end; (end = m_buffer.indexOf('\n')) >= 0;)
	{
		const QJsonObject message = QJsonDocument::fromJson(m_buffer.first(end)).object();
		m_buffer.remove(0, end + 1);
		if (const QString command = message[QStringLiteral("command")].toString(); !command.isEmpty())
			Q_EMIT received(command, message);
	}

	if (ended)
	{
		m_notifier->setEnabled(false);
		m_linked = false;
		Q_EMIT closed();
	}
}
