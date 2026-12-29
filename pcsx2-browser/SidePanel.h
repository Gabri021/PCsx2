// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "Overlays.h"

#include <QtCore/QHash>
#include <QtCore/QTimer>

class BrowserWindow;
class QLabel;
class QProgressBar;
struct Download;

/// Bookmarks, history, downloads and settings.
class SidePanel final : public Overlay
{
	Q_OBJECT

public:
	enum class Section
	{
		Bookmarks,
		History,
		Downloads,
		Settings,
		COUNT
	};

	SidePanel(BrowserWindow* window, Section section);

	void show(Section section);
	void showNext(int step);

protected:
	void mousePressEvent(QMouseEvent* event) override;
	void resizeEvent(QResizeEvent* event) override;

private:
	struct DownloadRow
	{
		QLabel* text;
		QProgressBar* bar;
	};

	void rebuild();
	void addBookmarks(QVBoxLayout* rows);
	void addHistory(QVBoxLayout* rows);
	void addDownloads(QVBoxLayout* rows);
	void addSettings(QVBoxLayout* rows);
	void updateProgress();

	BrowserWindow* m_window;
	QWidget* m_box;
	QScrollArea* m_area;
	QList<QPushButton*> m_section_buttons;
	QHash<int, DownloadRow> m_download_rows;
	Section m_section;
	QTimer m_rebuild_timer;
};
