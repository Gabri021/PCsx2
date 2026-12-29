// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtWidgets/QWidget>

class Downloads;
class Gamepad;
class Keyboard;
class Overlay;
class PadControl;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QTabBar;
class QVBoxLayout;
class QWebEngineNewWindowRequest;
class QWebEnginePage;
class QWebEngineProfile;
class SidePanel;
class Store;
class WebView;

/// Exists only while it's visible. The pages go away together with it, the downloads don't.
class BrowserWindow final : public QWidget
{
	Q_OBJECT

public:
	BrowserWindow(QWebEngineProfile* profile, Store* store, Downloads* downloads, bool gaming_mode);
	~BrowserWindow() override;

	Store* store() const { return m_store; }
	Downloads* downloads() const { return m_downloads; }
	QWebEngineProfile* profile() const { return m_profile; }
	Keyboard* keyboard() const { return m_keyboard; }
	QLineEdit* addressEdit() const { return m_address; }
	/// What overlays belong to: everything except the keyboard and the hints.
	QWidget* area() const { return m_area; }
	/// The one in front.
	Overlay* overlay() const;
	WebView* view() const;
	int tabCount() const;

	WebView* openTab(const QUrl& url, bool in_background);
	void openRequest(QWebEngineNewWindowRequest& request);
	void closeTab(int index);
	void closePage(QWebEnginePage* page);
	void switchTab(int step);
	/// Loads it in the tab that's open.
	void go(const QUrl& url);

	void goBack();
	void editAddress();
	void togglePanel();
	void showDownloads();
	void showMenu();
	void showMessage(const QString& text);
	void setPageFullScreen(bool on);
	bool isPageFullScreen() const { return m_page_full_screen; }
	void setKeyboardShown(bool shown);
	void setHints(const QStringList& hints);
	void chooseDownloadFolder();
	int zoom() const;
	void setZoom(int percent);
	void clearWebsiteData();
	/// Moves to the next button in this direction.
	static bool MoveFocus(QWidget* root, int x, int y);

Q_SIGNALS:
	void closeRequested();
	void activeChanged();

protected:
	void closeEvent(QCloseEvent* event) override;
	void changeEvent(QEvent* event) override;
	void resizeEvent(QResizeEvent* event) override;
	bool eventFilter(QObject* object, QEvent* event) override;

private:
	void createBars(QVBoxLayout* layout);
	void createShortcuts();
	WebView* addView(bool in_background);
	void onTabChanged(int index);
	void updateTab(WebView* view);
	void updateBars();
	void updateDownloads();
	void updateSuggestions();
	void submitAddress();
	void toggleBookmark();
	void showFind(bool shown);
	void find(bool backwards);
	void rest();
	void restoreSession();
	void keepSession();
	void placeMessage();

	QWebEngineProfile* m_profile;
	Store* m_store;
	Downloads* m_downloads;
	bool m_gaming_mode;
	bool m_page_full_screen = false;
	bool m_was_full_screen = false;
	bool m_closing = false;

	QWidget* m_area;
	QWidget* m_top;
	QTabBar* m_tabs;
	QLineEdit* m_address;
	QPushButton* m_back;
	QPushButton* m_forward;
	QPushButton* m_reload;
	QPushButton* m_star;
	QPushButton* m_downloads_button;
	QProgressBar* m_progress;
	QWidget* m_find_bar;
	QLineEdit* m_find_edit;
	QLabel* m_find_result;
	QStackedWidget* m_stack;
	QWidget* m_suggestions;
	QLabel* m_message;
	QTimer m_message_timer;
	QTimer m_rest_timer;
	Keyboard* m_keyboard;
	QWidget* m_hints;
	QLabel* m_hints_text;
	QPointer<SidePanel> m_panel;
	QList<QUrl> m_closed_tabs;
	Gamepad* m_gamepad;
	PadControl* m_pad;
};
