/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "KickApi.h"
#include "KickAuth.h"

#include <QJsonDocument>
#include <QUrl>
#include <QUrlQuery>
#include <utility>
#include <libprism.h>
#include <pls-net-url.hpp>

namespace {
QString kickUrl(const QString &route)
{
	return CHANNEL_KICK_API.isEmpty() ? QString{} : CHANNEL_KICK_API.arg(route);
}
}

KickApi::KickApi(QObject *parent) : QObject(parent) {}
KickApi::~KickApi()
{
	abortAll();
}

void KickApi::request(pls::http::Request req, const QString &operation, JsonCallback ok, ErrorCallback failed)
{
	const QUrl url = req.originalUrl();
	if (!pls::platform_url::isHttps(url)) {
		pls_async_call_mt(this, [failed = std::move(failed), operation]() {
			if (failed)
				failed({0, QNetworkReply::ProtocolUnknownError, operation, {}});
		});
		return;
	}
	const quint64 id = ++m_nextId;
	const auto logUrl = [](const QString &url) {
		const QUrl parsed(url);
		return parsed.host() + parsed.path();
	};
	req.receiver(this).timeout(pls::http::REQUEST_DEFAULT_TIMEOUT);
	if (operation != QStringLiteral("exchange_code") && operation != QStringLiteral("refresh_token"))
		req.withLog(logUrl, pls::http::KrResponseBodyLog::Omit);
	req.okResult([this, id, operation, ok = std::move(ok), failed](const pls::http::Reply &reply) mutable {
		   const auto doc = QJsonDocument::fromJson(reply.data());
		   const KickApiError error{reply.statusCode(), reply.error(), operation, reply.errors()};
		   pls_async_call_mt(this, [this, id, operation, doc, ok = std::move(ok), failed, error]() {
			   if (!m_requests.remove(id))
				   return;
			   if ((doc.isObject() || operation == QStringLiteral("update_channel")) && error.status < 400) {
				   if (ok)
					   ok(doc.object());
				   return;
			   }
			   if (failed)
				   failed(error);
		   });
	   }).failResult([this, id, operation, failed = std::move(failed)](const pls::http::Reply &reply) mutable {
		KickApiError error{reply.statusCode(), reply.error(), operation, reply.errors()};
		pls_async_call_mt(this, [this, id, failed = std::move(failed), error]() {
			if (!m_requests.remove(id))
				return;
			if (failed)
				failed(error);
		});
	});
	m_requests.insert(id, req);
	pls::http::request(req);
}

void KickApi::requestToken(const QByteArray &grant, const QString &operation, JsonCallback ok, ErrorCallback failed)
{
	const auto secret = kickOAuthClientSecret();
	if (kickOAuthClientId().isEmpty() || secret.isEmpty()) {
		if (failed)
			failed({0, QNetworkReply::AuthenticationRequiredError, operation, tr("KICK credentials are not configured.")});
		return;
	}
	auto body = grant + "&client_id=" + QUrl::toPercentEncoding(kickOAuthClientId()) + "&client_secret=" + QUrl::toPercentEncoding(secret);
	auto req = pls::http::Request(pls::http::NoDefaultRequestHeaders).method(pls::http::Method::Post).url(QUrl(CHANNEL_KICK_TOKEN_URL)).contentType("application/x-www-form-urlencoded").body(body);
	request(req, operation, std::move(ok), std::move(failed));
}

void KickApi::exchangeCode(const QString &code, const QString &verifier, JsonCallback ok, ErrorCallback failed)
{
	const QByteArray body = "grant_type=authorization_code&code=" + QUrl::toPercentEncoding(code) +
				"&code_verifier=" + QUrl::toPercentEncoding(verifier) + "&redirect_uri=" + QUrl::toPercentEncoding(kickOAuthRedirectUri());
	requestToken(body, QStringLiteral("exchange_code"), std::move(ok), std::move(failed));
}

void KickApi::refreshToken(const QString &token, JsonCallback ok, ErrorCallback failed)
{
	requestToken("grant_type=refresh_token&refresh_token=" + QUrl::toPercentEncoding(token), QStringLiteral("refresh_token"), std::move(ok), std::move(failed));
}

void KickApi::users(const QString &token, JsonCallback ok, ErrorCallback failed)
{
	auto req =
		pls::http::Request().method(pls::http::Method::Get).url(kickUrl(QStringLiteral("users"))).jsonContentType().rawHeader(QStringLiteral("Authorization"), QStringLiteral("Bearer ") + token);
	request(req, QStringLiteral("users"), std::move(ok), std::move(failed));
}

void KickApi::channels(const QString &token, const QString &userId, JsonCallback ok, ErrorCallback failed)
{
	QUrl url(kickUrl(QStringLiteral("channels")));
	QUrlQuery query;
	query.addQueryItem(QStringLiteral("broadcaster_user_id"), userId);
	url.setQuery(query);
	auto req = pls::http::Request().method(pls::http::Method::Get).url(url.toString()).jsonContentType().rawHeader(QStringLiteral("Authorization"), QStringLiteral("Bearer ") + token);
	request(req, QStringLiteral("channels"), std::move(ok), std::move(failed));
}

void KickApi::categories(const QString &token, const QString &query, JsonCallback ok, ErrorCallback failed)
{
	QUrl url(kickUrl(QStringLiteral("categories")));
	QUrlQuery params;
	params.addQueryItem(QStringLiteral("q"), query);
	url.setQuery(params);
	auto req = pls::http::Request().method(pls::http::Method::Get).url(url.toString()).jsonContentType().rawHeader(QStringLiteral("Authorization"), QStringLiteral("Bearer ") + token);
	request(req, QStringLiteral("categories"), std::move(ok), std::move(failed));
}

void KickApi::updateChannel(const QString &token, const QString &title, const QString &categoryId, JsonCallback ok, ErrorCallback failed)
{
	QJsonObject body{{QStringLiteral("stream_title"), title}};
	bool validCategoryId = false;
	const int categoryIdValue = categoryId.toInt(&validCategoryId);
	body.insert(QStringLiteral("category_id"), validCategoryId ? categoryIdValue : 0);
	auto req = pls::http::Request()
			   .method(QByteArrayLiteral("PATCH"))
			   .url(kickUrl(QStringLiteral("channels")))
			   .jsonContentType()
			   .rawHeader(QStringLiteral("Authorization"), QStringLiteral("Bearer ") + token)
			   .body(body);
	request(req, QStringLiteral("update_channel"), std::move(ok), std::move(failed));
}

void KickApi::abortAll()
{
	const auto pending = std::exchange(m_requests, QHash<quint64, pls::http::Request>{});
	for (const auto &request : pending)
		request.abort();
}
