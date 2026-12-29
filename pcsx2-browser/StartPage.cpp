// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "StartPage.h"

#include "Address.h"
#include "Store.h"

#include <QtCore/QBuffer>
#include <QtCore/QUrlQuery>
#include <QtWebEngineCore/QWebEngineUrlRequestJob>
#include <QtWebEngineCore/QWebEngineUrlScheme>

StartPage::StartPage(Store* store, QObject* parent)
	: QWebEngineUrlSchemeHandler(parent)
	, m_store(store)
{
}

void StartPage::RegisterScheme()
{
	QWebEngineUrlScheme scheme(SCHEME);
	scheme.setSyntax(QWebEngineUrlScheme::Syntax::Host);
	// Local, so that websites can't lead to it.
	scheme.setFlags(QWebEngineUrlScheme::SecureScheme | QWebEngineUrlScheme::LocalScheme);
	QWebEngineUrlScheme::registerScheme(scheme);
}

QUrl StartPage::Url()
{
	return QUrl(QStringLiteral("pcsx2://start/"));
}

QString StartPage::SearchWords(const QUrl& url)
{
	if (url.scheme() != QLatin1String(SCHEME) || url.host() != QStringLiteral("search"))
		return {};
	QString words = QUrlQuery(url).queryItemValue(QStringLiteral("q"), QUrl::PrettyDecoded);
	words.replace(QLatin1Char('+'), QLatin1Char(' ')); // what forms do with spaces
	return QUrl::fromPercentEncoding(words.toUtf8());
}

void StartPage::requestStarted(QWebEngineUrlRequestJob* job)
{
	if (job->requestUrl().host() != QStringLiteral("start"))
	{
		job->fail(QWebEngineUrlRequestJob::UrlNotFound);
		return;
	}
	QBuffer* const buffer = new QBuffer(job);
	buffer->setData(html().toUtf8());
	buffer->open(QBuffer::ReadOnly);
	job->reply(QByteArrayLiteral("text/html;charset=utf-8"), buffer);
}

static QString Tile(const SiteEntry& entry)
{
	const QString host = entry.url.host().startsWith(QStringLiteral("www.")) ? entry.url.host().mid(4) : entry.url.host();
	const QString letter = (host.isEmpty() ? entry.title : host).left(1).toUpper();
	// A color of its own for every website, but always the same one.
	const uint hue = qHash(host, 7) % 360;
	return QStringLiteral("<a class=\"tile\" href=\"%1\"><span class=\"letter\" style=\"background:hsl(%2,45%,38%)\">%3</span>"
						  "<span class=\"text\"><b>%4</b><i>%5</i></span></a>")
	    .arg(QString::fromLatin1(entry.url.toEncoded()).toHtmlEscaped(), QString::number(hue), letter.toHtmlEscaped(), entry.title.toHtmlEscaped(),
			host.toHtmlEscaped());
}

QString StartPage::html() const
{
	QString bookmarks, recent;
	for (const SiteEntry& entry : m_store->bookmarks())
		bookmarks += Tile(entry);
	const QList<SiteEntry>& history = m_store->history();
	for (const SiteEntry& entry : history.first(std::min<qsizetype>(history.size(), 6)))
		recent += Tile(entry);

	QString page = QStringLiteral(R"(<!DOCTYPE html><html><head><meta charset="utf-8"><title>@title</title><style>
*{box-sizing:border-box}
body{margin:0;min-height:100vh;color:#e8eefc;font:17px "M PLUS 1p","Noto Sans",sans-serif;
background:radial-gradient(1200px 500px at 75% 110%,#24407e,transparent),radial-gradient(900px 400px at 10% 105%,#2b4a9c88,transparent),#0a101e;background-attachment:fixed}
main{max-width:1040px;margin:0 auto;padding:44px 28px}
form{display:flex;margin:0 auto 36px;max-width:680px}
input{flex:1;font:inherit;font-size:20px;color:#fff;background:#060a14cc;border:1px solid #2a3d6b;border-radius:26px;padding:13px 26px;outline:none}
input:focus{border-color:#8fc4ff;box-shadow:0 0 0 3px #8fc4ff44}
h2{font-size:16px;font-weight:500;color:#a9b6cf;margin:26px 4px 12px}
.tiles{display:grid;grid-template-columns:repeat(auto-fill,minmax(225px,1fr));gap:12px}
.tile{display:flex;align-items:center;gap:13px;padding:13px;border-radius:14px;background:#111a31cc;border:1px solid #1b294b;color:inherit;text-decoration:none;min-width:0}
.tile:hover,.tile:focus{background:#24407e;border-color:#8fc4ff;outline:none}
.letter{flex:none;width:42px;height:42px;border-radius:11px;display:grid;place-items:center;font-size:21px;color:#fff}
.text{min-width:0}b,i{display:block;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;font-weight:500;font-style:normal}i{font-size:13px;color:#a9b6cf}
</style></head><body><main><form action="pcsx2://search/"><input name="q" placeholder="@search" autocomplete="off"></form>)");
	page.replace(QStringLiteral("@title"), tr("Start Page").toHtmlEscaped());
	page.replace(QStringLiteral("@search"),
		tr("Search with %1").arg(QLatin1String(Address::FindSearchEngine(m_store->text(QStringLiteral("searchEngine"))).name)).toHtmlEscaped());
	if (!bookmarks.isEmpty())
		page += QStringLiteral("<h2>%1</h2><div class=\"tiles\">%2</div>").arg(tr("Bookmarks").toHtmlEscaped(), bookmarks);
	if (!recent.isEmpty())
		page += QStringLiteral("<h2>%1</h2><div class=\"tiles\">%2</div>").arg(tr("Visited last").toHtmlEscaped(), recent);
	return page + QStringLiteral("</main></body></html>");
}
