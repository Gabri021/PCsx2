// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "Priority.h"

#include <QtCore/QDir>
#include <QtCore/QFile>

#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

static constexpr int NICE = 15;

static void GiveWay(const QString& process, int depth)
{
	const QDir tasks(QStringLiteral("/proc/%1/task").arg(process));
	for (const QString& task : tasks.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
	{
		const int id = task.toInt();
		setpriority(PRIO_PROCESS, static_cast<id_t>(id), NICE);
		// There's no function for it in the C library: IOPRIO_WHO_PROCESS, best effort class with the lowest level.
		syscall(SYS_ioprio_set, 1, id, (2 << 13) | 7);

		QFile children(tasks.filePath(task + QStringLiteral("/children")));
		if (depth < 8 && children.open(QFile::ReadOnly))
		{
			for (const QString& child : QString::fromLatin1(children.readAll()).split(QLatin1Char(' '), Qt::SkipEmptyParts))
				GiveWay(child.trimmed(), depth + 1);
		}
	}
}

void Priority::GiveWay()
{
	::GiveWay(QString::number(getpid()), 0);
}
