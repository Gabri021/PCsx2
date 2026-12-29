// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "WebView.h"

#include "Address.h"
#include "BrowserWindow.h"
#include "Overlays.h"
#include "StartPage.h"
#include "Store.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QMimeDatabase>
#include <QtCore/QTimer>
#include <QtGui/QClipboard>
#include <QtGui/QContextMenuEvent>
#include <QtGui/QGuiApplication>
#include <QtNetwork/QAuthenticator>
#include <QtWebEngineCore/QWebEngineCertificateError>
#include <QtWebEngineCore/QWebEngineContextMenuRequest>
#include <QtWebEngineCore/QWebEngineFullScreenRequest>
#include <QtWebEngineCore/QWebEngineHistory>
#include <QtWebEngineCore/QWebEngineNewWindowRequest>
#include <QtWebEngineCore/QWebEnginePermission>
#include <QtWebEngineCore/QWebEngineProfile>

WebPage::WebPage(QWebEngineProfile* profile, BrowserWindow* window)
	: QWebEnginePage(profile)
	, m_window(window)
{
	setBackgroundColor(Qt::white); // pages without a color of their own expect it

	connect(this, &QWebEnginePage::newWindowRequested, this, [this](QWebEngineNewWindowRequest& request) {
		if (!m_window)
			return;
		if (!request.isUserInitiated())
		{
			m_window->showMessage(tr("%1 wanted to open a window by itself, that was blocked.").arg(url().host()));
			return;
		}
		m_window->openRequest(request);
	});
	connect(this, &QWebEnginePage::windowCloseRequested, this, [this]() { if (m_window) m_window->closePage(this); });
	connect(this, &QWebEnginePage::fullScreenRequested, this, [this](QWebEngineFullScreenRequest request) {
		if (!m_window)
			return;
		request.accept();
		m_window->setPageFullScreen(request.toggleOn());
	});

	connect(this, &QWebEnginePage::permissionRequested, this, [this](QWebEnginePermission permission) {
		using Type = QWebEnginePermission::PermissionType;
		QString what;
		switch (permission.permissionType())
		{
			case Type::MediaAudioCapture:
				what = tr("wants to use the microphone.");
				break;
			case Type::MediaVideoCapture:
				what = tr("wants to use the camera.");
				break;
			case Type::MediaAudioVideoCapture:
				what = tr("wants to use the camera and the microphone.");
				break;
			case Type::Geolocation:
				what = tr("wants to know where you are.");
				break;
			case Type::ClipboardReadWrite:
				what = tr("wants to read what you copied.");
				break;
			case Type::MouseLock:
				what = tr("wants to control the mouse cursor.");
				break;
			default:
				// Notifications wouldn't be shown anyway, and the screen isn't shared with anybody.
				permission.deny();
				return;
		}
		if (!m_window)
		{
			permission.deny();
			return;
		}
		Prompt::Ask(m_window->area(), permission.origin().host(), what, {tr("Block"), tr("Allow")}, [permission](int button) {
			if (button == 1)
				permission.grant();
			else
				permission.deny();
		});
	});

	connect(this, &QWebEnginePage::certificateError, this, [this](const QWebEngineCertificateError& original) {
		QWebEngineCertificateError error(original);
		if (!m_window || !error.isOverridable() || !error.isMainFrame())
		{
			error.rejectCertificate();
			return;
		}
		error.defer();
		Prompt::Ask(m_window->area(), tr("This connection isn't safe"),
			tr("%1 can't prove that it's the real one (%2). Somebody could read or change what you send.").arg(error.url().host(), error.description()),
			{tr("Go Back"), tr("Open Anyway")}, [error](int button) mutable {
				if (button == 1)
					error.acceptCertificate();
				else
					error.rejectCertificate();
			});
	});

	const auto log_in = [this](const QString& text, QAuthenticator* authenticator) {
		if (!m_window)
			return;
		const QPointer<Prompt> prompt = new Prompt(m_window->area(), tr("Log In"), text, {tr("Log In"), tr("Cancel")},
			{{tr("User name"), authenticator->user()}, {tr("Password"), {}, true}});
		bool okay = false;
		QString user, password;
		connect(prompt, &Overlay::closed, prompt, [&]() {
			okay = (prompt->chosen() == 0);
			user = prompt->fieldText(0);
			password = prompt->fieldText(1);
		});
		prompt->run();
		if (okay)
		{
			authenticator->setUser(user);
			authenticator->setPassword(password);
		}
		else
		{
			*authenticator = QAuthenticator();
		}
	};
	connect(this, &QWebEnginePage::authenticationRequired, this,
		[log_in](const QUrl& url, QAuthenticator* authenticator) { log_in(tr("%1 needs a name and a password.").arg(url.host()), authenticator); });
	connect(this, &QWebEnginePage::proxyAuthenticationRequired, this, [log_in](const QUrl&, QAuthenticator* authenticator, const QString& proxy) {
		log_in(tr("The proxy %1 needs a name and a password.").arg(proxy), authenticator);
	});

	connect(this, &QWebEnginePage::renderProcessTerminated, this, [this](RenderProcessTerminationStatus status, int) {
		if (m_window && status != NormalTerminationStatus)
			m_window->showMessage(tr("This page stopped working. Reload it to try again."));
	});
}

bool WebPage::acceptNavigationRequest(const QUrl& url, NavigationType, bool is_main_frame)
{
	if (const QString words = StartPage::SearchWords(url); !words.isEmpty() && is_main_frame && m_window)
	{
		QTimer::singleShot(0, this, [this, words]() { if (m_window) load(Address::Search(words, m_window->store()->text(QStringLiteral("searchEngine")))); });
		return false;
	}
	return true;
}

QStringList WebPage::chooseFiles(FileSelectionMode mode, const QStringList&, const QStringList& types)
{
	if (!m_window || mode == FileSelectSave)
		return {};

	QStringList filters;
	const QMimeDatabase database;
	for (const QString& type : types)
	{
		if (type.startsWith(QLatin1Char('.')))
		{
			filters << QLatin1Char('*') + type.toLower() << QLatin1Char('*') + type.toUpper();
		}
		else if (type.endsWith(QStringLiteral("/*")))
		{
			for (const QMimeType& known : database.allMimeTypes())
			{
				if (known.name().startsWith(type.chopped(1)))
					filters += known.globPatterns();
			}
		}
		else
		{
			filters += database.mimeTypeForName(type).globPatterns();
		}
	}

	const Picker::Mode picker_mode =
		(mode == FileSelectUploadFolder) ? Picker::Mode::Folder : (mode == FileSelectOpenMultiple ? Picker::Mode::Files : Picker::Mode::File);
	Picker* const picker = new Picker(m_window->area(), picker_mode, tr("Choose what to send to %1").arg(url().host()), QDir::homePath(), filters);
	QStringList files;
	connect(picker, &Overlay::closed, picker, [&]() { files = picker->results(); });
	picker->run();
	return files;
}

void WebPage::javaScriptAlert(const QUrl& origin, const QString& text)
{
	if (m_window)
		(new Prompt(m_window->area(), origin.host(), text, {tr("Close")}))->run();
}

bool WebPage::javaScriptConfirm(const QUrl& origin, const QString& text)
{
	if (!m_window)
		return false;
	Prompt* const prompt = new Prompt(m_window->area(), origin.host(), text, {tr("OK"), tr("Cancel")});
	bool okay = false;
	connect(prompt, &Overlay::closed, prompt, [&]() { okay = (prompt->chosen() == 0); });
	prompt->run();
	return okay;
}

bool WebPage::javaScriptPrompt(const QUrl& origin, const QString& text, const QString& value, QString* result)
{
	if (!m_window)
		return false;
	Prompt* const prompt = new Prompt(m_window->area(), origin.host(), text, {tr("OK"), tr("Cancel")}, {{QString(), value}});
	bool okay = false;
	connect(prompt, &Overlay::closed, prompt, [&]() {
		okay = (prompt->chosen() == 0);
		*result = prompt->fieldText(0);
	});
	prompt->run();
	return okay;
}

//////////////////////////////////////////////////////////////////////////
// WebView
//////////////////////////////////////////////////////////////////////////

WebView::WebView(QWebEngineProfile* profile, BrowserWindow* window)
	: m_window(window)
{
	WebPage* const web_page = new WebPage(profile, window);
	setPage(web_page);
	web_page->setParent(this);
	connect(this, &QWebEngineView::loadFinished, this, [this](bool okay) {
		const QUrl guess = std::exchange(m_guess, {});
		if (okay || guess.isEmpty() || page()->requestedUrl().host() != guess.host())
			return;
		QUrl plain = guess;
		plain.setScheme(QStringLiteral("http"));
		load(plain);
	});
}

void WebView::loadGuess(const QUrl& url)
{
	m_later_url.clear();
	m_guess = url;
	load(url);
}

void WebView::loadLater(const QUrl& url, const QString& title)
{
	m_later_url = url;
	m_later_title = title;
}

void WebView::loadNow()
{
	if (const QUrl url = std::exchange(m_later_url, {}); !url.isEmpty())
		load(url);
}

QUrl WebView::shownUrl() const
{
	return m_later_url.isEmpty() ? url() : m_later_url;
}

QString WebView::shownTitle() const
{
	const QString shown = m_later_url.isEmpty() ? title() : m_later_title;
	return shown.isEmpty() ? shownUrl().host() : shown;
}

void WebView::showEvent(QShowEvent* event)
{
	m_hidden_since = 0;
	QWebEngineView::showEvent(event);
}

void WebView::hideEvent(QHideEvent* event)
{
	m_hidden_since = QDateTime::currentSecsSinceEpoch();
	QWebEngineView::hideEvent(event);
}

void WebView::contextMenuEvent(QContextMenuEvent* event)
{
	const QWebEngineContextMenuRequest* const request = lastContextMenuRequest();
	if (!m_window || !request)
		return;

	const auto trigger = [this](QWebEnginePage::WebAction action) {
		return [this, action]() { page()->triggerAction(action); };
	};
	QList<ActionMenu::Action> actions;
	if (const QUrl link = request->linkUrl(); !link.isEmpty())
	{
		actions.append({tr("Open In New Tab"), [this, link]() { m_window->openTab(link, true); }});
		actions.append({tr("Copy Link"), [link]() { QGuiApplication::clipboard()->setText(link.toString()); }});
		actions.append({tr("Download Link"), trigger(QWebEnginePage::DownloadLinkToDisk)});
		actions.append({tr("Add Link To Bookmarks"),
			[this, link, text = request->linkText()]() { m_window->store()->addBookmark(link, text.simplified().left(100)); }});
	}
	if (request->mediaType() == QWebEngineContextMenuRequest::MediaTypeImage && !request->mediaUrl().isEmpty())
	{
		actions.append({tr("Open Picture"), [this, picture = request->mediaUrl()]() { m_window->openTab(picture, false); }});
		actions.append({tr("Save Picture"), trigger(QWebEnginePage::DownloadImageToDisk)});
		actions.append({tr("Copy Picture"), trigger(QWebEnginePage::CopyImageToClipboard)});
	}
	if (request->mediaType() == QWebEngineContextMenuRequest::MediaTypeVideo || request->mediaType() == QWebEngineContextMenuRequest::MediaTypeAudio)
	{
		actions.append({tr("Play Or Pause"), trigger(QWebEnginePage::ToggleMediaPlayPause)});
		actions.append({tr("Sound On Or Off"), trigger(QWebEnginePage::ToggleMediaMute)});
		actions.append({tr("Save Video Or Sound"), trigger(QWebEnginePage::DownloadMediaToDisk),
			request->mediaFlags().testFlag(QWebEngineContextMenuRequest::MediaCanSave)});
	}
	if (const QString text = request->selectedText(); !text.isEmpty())
	{
		actions.append({tr("Copy"), trigger(QWebEnginePage::Copy)});
		actions.append({tr("Search For This"),
			[this, text]() { m_window->openTab(Address::Search(text.left(300), m_window->store()->text(QStringLiteral("searchEngine"))), false); }});
	}
	if (request->isContentEditable())
	{
		actions.append({tr("Cut"), trigger(QWebEnginePage::Cut), request->editFlags().testFlag(QWebEngineContextMenuRequest::CanCut)});
		actions.append({tr("Paste"), trigger(QWebEnginePage::Paste), request->editFlags().testFlag(QWebEngineContextMenuRequest::CanPaste)});
		actions.append({tr("Select All"), trigger(QWebEnginePage::SelectAll)});
	}
	if (actions.isEmpty())
	{
		actions.append({tr("Back"), [this]() { back(); }, page()->history()->canGoBack()});
		actions.append({tr("Forward"), [this]() { forward(); }, page()->history()->canGoForward()});
		actions.append({tr("Reload"), [this]() { reload(); }});
		actions.append({tr("Save Page"), trigger(QWebEnginePage::SavePage)});
		actions.append({tr("Copy Address"), [this]() { QGuiApplication::clipboard()->setText(url().toString()); }});
	}
	new ActionMenu(m_window->area(), actions, m_window->area()->mapFromGlobal(event->globalPos()));
}
