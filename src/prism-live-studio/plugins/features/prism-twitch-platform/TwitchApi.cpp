/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <ChannelAuthorization.h>
#include "TwitchApi.h"
#include "TwitchConfig.h"

#include <utility>

#include <QDebug>
#include <QJsonDocument>
#include <QtGlobal>
#include <QUrl>
#include <QUrlQuery>

#include <libhttp-client.h>
#include <pls-net-url.hpp>

namespace {
QString twitchApiUrl(const QString &path)
{
	if (!pls::platform_url::isHttps(QUrl(g_plsTwitchAPIHost, QUrl::StrictMode)))
		return {};
	return pls::platform_url::configured(g_plsTwitchAPIHost + path);
}

bool rejectUnconfiguredRequest(QObject *receiver, const pls::http::Request &request, const QString &operation, const TwitchApi::ErrorCallback &failed)
{
	if (twitch::configured() && pls::platform_url::isHttps(request.originalUrl()))
		return false;
	if (failed) {
		TwitchApiError error;
		error.operation = operation;
		error.networkError = QNetworkReply::AuthenticationRequiredError;
		pls_async_call_mt(receiver, [failed, error]() { failed(error); });
	}
	return true;
}

QString bearerHeader(const QString &accessToken)
{
	return QStringLiteral("Bearer %1").arg(accessToken);
}

QString twitchUrlForLog(const QString &url)
{
	const QUrl parsed(url);
	QString masked = parsed.host();
	const QString path = parsed.path(QUrl::FullyEncoded);
	return masked + (path.isEmpty() ? QStringLiteral("/") : path);
}

bool missingTokenClient(const TwitchApi::ErrorCallback &failed, const QString &operation)
{
	if (twitch::configured())
		return false;
	if (failed) {
		TwitchApiError error;
		error.operation = operation;
		error.networkError = QNetworkReply::AuthenticationRequiredError;
		error.message = QObject::tr("Configure the Twitch OAuth client ID and secret before connecting this channel.");
		failed(error);
	}
	return true;
}

QVariantMap twitchApiHeaders(const QString &accessToken)
{
	return {{QStringLiteral("Client-ID"), TWITCH_CLIENT_ID},
		{QStringLiteral("Authorization"), bearerHeader(accessToken)},
		{QStringLiteral("Accept"), QStringLiteral("application/json")}};
}

pls::http::Request twitchApiRequest(const QString &tokenType, const QString &accessToken)
{
	Q_UNUSED(tokenType);
	auto request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
	request.jsonContentType().rawHeaders(twitchApiHeaders(accessToken));
	return request;
}

QUrl urlWithQuery(const QString &baseUrl, const QList<QPair<QString, QString>> &items)
{
	QUrl url(baseUrl);
	QUrlQuery query;
	for (const auto &item : items)
		query.addQueryItem(item.first, item.second);
	url.setQuery(query);
	return url;
}

QString responseMessage(const QByteArray &data)
{
	const auto document = QJsonDocument::fromJson(data);
	if (!document.isObject())
		return {};
	const auto object = document.object();
	const QString message = object.value(QStringLiteral("message")).toString();
	return message.isEmpty() ? object.value(QStringLiteral("error")).toString() : message;
}

TwitchApiError makeError(const pls::http::Reply &reply, const QString &operation, const QString &message = {})
{
	TwitchApiError error;
	error.httpStatus = reply.statusCode();
	error.networkError = reply.error();
	error.timedOut = reply.isTimeout();
	error.aborted = reply.isAborted();
	error.operation = operation;
	error.responseBody = QString::fromUtf8(reply.data());
	error.message = message;
	if (error.message.isEmpty())
		error.message = responseMessage(reply.data());
	if (error.message.isEmpty())
		error.message = reply.errors();

	bool retryAtOk = false;
	error.retryAtSeconds = reply.rawHeader(QByteArrayLiteral("Ratelimit-Reset")).toLongLong(&retryAtOk);
	if (!retryAtOk)
		error.retryAtSeconds = 0;

	if (operation == QStringLiteral("refresh_token") && (error.httpStatus == 400 || error.httpStatus == 401)) {
		error.httpStatus = 401;
		error.prismCode = QStringLiteral("Twitch.Error.Reauthorize");
	} else if (error.httpStatus == 401)
		error.prismCode = QStringLiteral("Twitch.Error.TokenExpired");
	else if (error.httpStatus == 400)
		error.prismCode = QStringLiteral("Twitch.Error.BadRequest");
	else if (error.httpStatus == 403)
		error.prismCode = QStringLiteral("Twitch.Error.Forbidden");
	else if (error.httpStatus == 409)
		error.prismCode = QStringLiteral("Twitch.Error.BrandedContentRateLimited");
	else if (error.httpStatus == 429)
		error.prismCode = QStringLiteral("Twitch.Error.RateLimited");
	else if (error.httpStatus >= 500)
		error.prismCode = QStringLiteral("Twitch.Error.Server");
	else if (error.timedOut)
		error.prismCode = QStringLiteral("Twitch.Error.Timeout");
	else if (error.networkError != QNetworkReply::NoError && !error.aborted)
		error.prismCode = QStringLiteral("Twitch.Error.Network");
	else
		error.prismCode = QStringLiteral("Twitch.Error.Request");
	return error;
}
} // namespace

QString twitchErrorCode(const TwitchApiError &apiError, const QString &operation)
{
	if (isTwitchTokenExpiredError(apiError))
		return QStringLiteral("Twitch.Error.TokenExpired");
	if (apiError.timedOut || apiError.networkError == QNetworkReply::TimeoutError)
		return QStringLiteral("Twitch.Error.Timeout");
	if (apiError.prismCode == QStringLiteral("Twitch.Error.InvalidResponse") || apiError.prismCode == QStringLiteral("Twitch.Error.Parse"))
		return QStringLiteral("Twitch.Error.Parse");
	switch (apiError.httpStatus) {
	case 400:
		return QStringLiteral("Twitch.Error.BadRequest");
	case 401:
		return QStringLiteral("Twitch.Error.Unauthorized");
	case 403:
		return QStringLiteral("Twitch.Error.Forbidden");
	case 409:
		return QStringLiteral("Twitch.Error.BrandedContentRateLimited");
	case 429:
		return QStringLiteral("Twitch.Error.RateLimited");
	default:
		if (apiError.httpStatus >= 500)
			return QStringLiteral("Twitch.Error.Server");
		break;
	}
	if (apiError.networkError != QNetworkReply::NoError && apiError.networkError != QNetworkReply::OperationCanceledError && !apiError.aborted)
		return QStringLiteral("Twitch.Error.Network");
	if (!apiError.prismCode.isEmpty() && apiError.prismCode != QStringLiteral("Twitch.Error.Request"))
		return apiError.prismCode;
	if (operation == QStringLiteral("load"))
		return QStringLiteral("Twitch.Error.Load");
	if (operation == QStringLiteral("search"))
		return QStringLiteral("Twitch.Error.Search");
	if (operation == QStringLiteral("save"))
		return QStringLiteral("Twitch.Error.Save");
	return QStringLiteral("Twitch.Error.Request");
}

TwitchApi::TwitchApi(QObject *parent) : QObject(parent) {}

TwitchApi::RequestId TwitchApi::nextRequestId()
{
	if (++m_nextRequestId == InvalidRequestId)
		++m_nextRequestId;
	return m_nextRequestId;
}

TwitchApi::RequestId TwitchApi::sendJsonRequest(const pls::http::Request &request, const QString &operation,
						JsonCallback ok, ErrorCallback failed, bool sensitiveUrl)
{
	Q_UNUSED(sensitiveUrl);
	if (rejectUnconfiguredRequest(this, request, operation, failed))
		return InvalidRequestId;
	const RequestId requestId = nextRequestId();
	request.receiver(this).timeout(pls::http::REQUEST_DEFAULT_TIMEOUT);
	request.withLog(twitchUrlForLog, pls::http::KrResponseBodyLog::Omit);

	request.okResult(
		       [this, requestId, operation, ok = std::move(ok), failed](const pls::http::Reply &reply) mutable {
			       QJsonParseError parseError{};
			       const auto document = QJsonDocument::fromJson(reply.data(), &parseError);
			       if (!document.isObject()) {
				       auto error = makeError(reply, operation, parseError.errorString());
				       error.prismCode = QStringLiteral("Twitch.Error.InvalidResponse");
				       pls_async_call_mt(this, [this, requestId, failed = std::move(failed), error]() {
					       if (m_pendingRequests.remove(requestId) == 0)
						       return;
					       if (failed)
						       failed(error);
				       });
				       return;
			       }
			       const QJsonObject object = document.object();
			       pls_async_call_mt(this, [this, requestId, ok = std::move(ok), object]() {
				       if (m_pendingRequests.remove(requestId) == 0)
					       return;
				       if (ok)
					       ok(object);
			       });
		       })
		.failResult([this, requestId, operation,
			     failed = std::move(failed)](const pls::http::Reply &reply) mutable {
			qWarning().noquote()
				<< "Twitch request failed. operation=" << operation << "status=" << reply.statusCode()
				<< "networkError=" << static_cast<int>(reply.error());
			const auto error = makeError(reply, operation);
			pls_async_call_mt(this, [this, requestId, failed = std::move(failed), error]() {
				if (m_pendingRequests.remove(requestId) == 0)
					return;
				if (failed)
					failed(error);
			});
		});
	m_pendingRequests.insert(requestId, request);
	pls::http::request(request);
	return requestId;
}

TwitchApi::RequestId TwitchApi::sendDataRequest(const pls::http::Request &request, const QString &operation,
						DataCallback ok, ErrorCallback failed)
{
	if (rejectUnconfiguredRequest(this, request, operation, failed))
		return InvalidRequestId;
	const RequestId requestId = nextRequestId();
	request.receiver(this)
		.timeout(pls::http::REQUEST_DEFAULT_TIMEOUT)
		.withLog(twitchUrlForLog)
		.okResult([this, requestId, operation, ok = std::move(ok),
			   failed](const pls::http::Reply &reply) mutable {
			const QByteArray data = reply.data();
			if (data.isEmpty()) {
				auto error = makeError(reply, operation, QStringLiteral("empty response"));
				error.prismCode = QStringLiteral("Twitch.Error.InvalidResponse");
				pls_async_call_mt(this, [this, requestId, failed = std::move(failed), error]() {
					if (m_pendingRequests.remove(requestId) == 0)
						return;
					if (failed)
						failed(error);
				});
				return;
			}
			pls_async_call_mt(this, [this, requestId, ok = std::move(ok), data]() {
				if (m_pendingRequests.remove(requestId) == 0)
					return;
				if (ok)
					ok(data);
			});
		})
		.failResult([this, requestId, operation,
			     failed = std::move(failed)](const pls::http::Reply &reply) mutable {
			const auto error = makeError(reply, operation);
			pls_async_call_mt(this, [this, requestId, failed = std::move(failed), error]() {
				if (m_pendingRequests.remove(requestId) == 0)
					return;
				if (failed)
					failed(error);
			});
		});
	m_pendingRequests.insert(requestId, request);
	pls::http::request(request);
	return requestId;
}

TwitchApi::RequestId TwitchApi::sendVoidRequest(const pls::http::Request &request, const QString &operation,
						VoidCallback ok, ErrorCallback failed)
{
	if (rejectUnconfiguredRequest(this, request, operation, failed))
		return InvalidRequestId;
	const RequestId requestId = nextRequestId();
	request.receiver(this)
		.timeout(pls::http::REQUEST_DEFAULT_TIMEOUT)
		.withLog(twitchUrlForLog)
		.okResult([this, requestId, operation, ok = std::move(ok),
			   failed](const pls::http::Reply &reply) mutable {
			if (reply.statusCode() != 204) {
				auto error = makeError(reply, operation, QStringLiteral("expected HTTP 204"));
				error.prismCode = QStringLiteral("Twitch.Error.InvalidResponse");
				pls_async_call_mt(this, [this, requestId, failed = std::move(failed), error]() {
					if (m_pendingRequests.remove(requestId) == 0)
						return;
					if (failed)
						failed(error);
				});
				return;
			}
			pls_async_call_mt(this, [this, requestId, ok = std::move(ok)]() {
				if (m_pendingRequests.remove(requestId) == 0)
					return;
				if (ok)
					ok();
			});
		})
		.failResult([this, requestId, operation,
			     failed = std::move(failed)](const pls::http::Reply &reply) mutable {
			const auto error = makeError(reply, operation);
			pls_async_call_mt(this, [this, requestId, failed = std::move(failed), error]() {
				if (m_pendingRequests.remove(requestId) == 0)
					return;
				if (failed)
					failed(error);
			});
		});
	m_pendingRequests.insert(requestId, request);
	pls::http::request(request);
	return requestId;
}

TwitchApi::RequestId TwitchApi::validateToken(const QString &accessToken, JsonCallback ok, ErrorCallback failed)
{
	const auto request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
	request.method(pls::http::Method::Get)
		.url(g_plsTwitchValidateTokenUrl)
		.rawHeader(QStringLiteral("Authorization"), QStringLiteral("OAuth %1").arg(accessToken))
		.rawHeader(QStringLiteral("Accept"), QStringLiteral("application/json"));
	return sendJsonRequest(request, QStringLiteral("validate_token"), std::move(ok), std::move(failed));
}

TwitchApi::RequestId TwitchApi::requestUser(const QString &tokenType, const QString &accessToken, JsonCallback ok,
					    ErrorCallback failed)
{
	const auto request = twitchApiRequest(tokenType, accessToken);
	request.method(pls::http::Method::Get).url(CHANNEL_TWITCH_URL);
	return sendJsonRequest(request, QStringLiteral("users"), std::move(ok), std::move(failed));
}

TwitchApi::RequestId TwitchApi::requestChannelInfo(const QString &tokenType, const QString &accessToken,
						   const QString &broadcasterId, JsonCallback ok, ErrorCallback failed)
{
	const auto request = twitchApiRequest(tokenType, accessToken);
	request.method(pls::http::Method::Get).url(urlWithQuery(twitchApiUrl(QStringLiteral("/channels")), {{QStringLiteral("broadcaster_id"), broadcasterId}}));
	return sendJsonRequest(request, QStringLiteral("get_channel"), std::move(ok), std::move(failed));
}

TwitchApi::RequestId TwitchApi::requestStreamKey(const QString &tokenType, const QString &accessToken,
						 const QString &broadcasterId, JsonCallback ok,
						 ErrorCallback failed)
{
	const auto request = twitchApiRequest(tokenType, accessToken);
	request.method(pls::http::Method::Get).url(urlWithQuery(twitchApiUrl(QStringLiteral("/streams/key")), {{QStringLiteral("broadcaster_id"), broadcasterId}}));
	return sendJsonRequest(request, QStringLiteral("get_stream_key"), std::move(ok), std::move(failed), true);
}

TwitchApi::RequestId TwitchApi::requestIngestServers(JsonCallback ok, ErrorCallback failed)
{
	const auto request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
	request.method(pls::http::Method::Get).url(g_plsTwitchIngestServersUrl).rawHeader(QStringLiteral("Accept"), QStringLiteral("application/json"));
	return sendJsonRequest(request, QStringLiteral("get_ingest_servers"), std::move(ok), std::move(failed));
}

TwitchApi::RequestId TwitchApi::requestGame(const QString &tokenType, const QString &accessToken, const QString &gameId,
					    JsonCallback ok, ErrorCallback failed)
{
	const auto request = twitchApiRequest(tokenType, accessToken);
	request.method(pls::http::Method::Get).url(urlWithQuery(twitchApiUrl(QStringLiteral("/games")), {{QStringLiteral("id"), gameId}}));
	return sendJsonRequest(request, QStringLiteral("get_game"), std::move(ok), std::move(failed));
}

TwitchApi::RequestId TwitchApi::requestTopGames(const QString &tokenType, const QString &accessToken, int first,
					       JsonCallback ok, ErrorCallback failed)
{
	const auto request = twitchApiRequest(tokenType, accessToken);
	request.method(pls::http::Method::Get).url(urlWithQuery(twitchApiUrl(QStringLiteral("/games/top")), {{QStringLiteral("first"), QString::number(qBound(1, first, 100))}}));
	return sendJsonRequest(request, QStringLiteral("get_top_games"), std::move(ok), std::move(failed));
}

TwitchApi::RequestId TwitchApi::searchCategories(const QString &tokenType, const QString &accessToken,
						 const QString &query, int first, JsonCallback ok, ErrorCallback failed)
{
	const auto request = twitchApiRequest(tokenType, accessToken);
	request.method(pls::http::Method::Get)
		.url(urlWithQuery(twitchApiUrl(QStringLiteral("/search/categories")), {{QStringLiteral("query"), query}, {QStringLiteral("first"), QString::number(qBound(1, first, 100))}}));
	return sendJsonRequest(request, QStringLiteral("search_categories"), std::move(ok), std::move(failed));
}

TwitchApi::RequestId TwitchApi::requestStreams(const QString &tokenType, const QString &accessToken,
					       const QString &gameId, const QString &language, int first,
					       JsonCallback ok, ErrorCallback failed)
{
	QList<QPair<QString, QString>> query = {
		{QStringLiteral("first"), QString::number(qBound(1, first, 100))}};
	if (!gameId.trimmed().isEmpty())
		query.append({QStringLiteral("game_id"), gameId.trimmed()});
	const QString normalizedLanguage = language.trimmed().toLower();
	if (!normalizedLanguage.isEmpty() && normalizedLanguage != QStringLiteral("other"))
		query.append({QStringLiteral("language"), normalizedLanguage});

	const auto request = twitchApiRequest(tokenType, accessToken);
	request.method(pls::http::Method::Get).url(urlWithQuery(twitchApiUrl(QStringLiteral("/streams")), query));
	return sendJsonRequest(request, QStringLiteral("get_streams"), std::move(ok), std::move(failed));
}

TwitchApi::RequestId TwitchApi::requestContentClassificationLabels(const QString &tokenType, const QString &accessToken,
								   const QString &locale, JsonCallback ok,
								   ErrorCallback failed)
{
	const auto request = twitchApiRequest(tokenType, accessToken);
	QList<QPair<QString, QString>> query;
	if (!locale.trimmed().isEmpty())
		query.append({QStringLiteral("locale"), locale.trimmed()});
	request.method(pls::http::Method::Get).url(urlWithQuery(twitchApiUrl(QStringLiteral("/content_classification_labels")), query));
	return sendJsonRequest(request, QStringLiteral("get_ccl"), std::move(ok), std::move(failed));
}

TwitchApi::RequestId TwitchApi::modifyChannel(const QString &tokenType, const QString &accessToken,
					      const QString &broadcasterId, const QJsonObject &body, VoidCallback ok,
					      ErrorCallback failed)
{
	const auto request = twitchApiRequest(tokenType, accessToken);
	request.method(QByteArrayLiteral("PATCH")).url(urlWithQuery(twitchApiUrl(QStringLiteral("/channels")), {{QStringLiteral("broadcaster_id"), broadcasterId}})).body(body);
	return sendVoidRequest(request, QStringLiteral("modify_channel"), std::move(ok), std::move(failed));
}

TwitchApi::RequestId TwitchApi::exchangeCode(const QString &code, JsonCallback ok, ErrorCallback failed)
{
	if (missingTokenClient(failed, QStringLiteral("authorization_code")))
		return InvalidRequestId;
	QVariantMap parameters;
	parameters[QStringLiteral("client_id")] = TWITCH_CLIENT_ID;
	parameters[QStringLiteral("client_secret")] = TWITCH_CLIENT_SECRET;
	parameters[QStringLiteral("code")] = code;
	parameters[QStringLiteral("grant_type")] = QStringLiteral("authorization_code");
	parameters[QStringLiteral("redirect_uri")] = pls::channelAuthorizationRedirect().toString();

	const auto request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
	request.method(pls::http::Method::Post)
		.url(g_plsTwitchAuthTokenUrl)
		.form(parameters)
		.contentType(QStringLiteral("application/x-www-form-urlencoded"));
	return sendJsonRequest(request, QStringLiteral("authorization_code"), std::move(ok), std::move(failed), true);
}

TwitchApi::RequestId TwitchApi::refreshToken(const QString &refreshToken, JsonCallback ok, ErrorCallback failed)
{
	if (missingTokenClient(failed, QStringLiteral("refresh_token")))
		return InvalidRequestId;
	QVariantMap parameters;
	parameters[QStringLiteral("client_id")] = TWITCH_CLIENT_ID;
	parameters[QStringLiteral("client_secret")] = TWITCH_CLIENT_SECRET;
	parameters[QStringLiteral("grant_type")] = QStringLiteral("refresh_token");
	parameters[QStringLiteral("refresh_token")] = refreshToken;

	const auto request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
	request.method(pls::http::Method::Post)
		.url(g_plsTwitchAuthTokenUrl)
		.form(parameters)
		.contentType(QStringLiteral("application/x-www-form-urlencoded"));
	return sendJsonRequest(request, QStringLiteral("refresh_token"), std::move(ok), std::move(failed), true);
}

TwitchApi::RequestId TwitchApi::requestData(const QString &url, DataCallback ok, ErrorCallback failed,
					    const QString &operation)
{
	const auto request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
	request.method(pls::http::Method::Get).url(url);
	return sendDataRequest(request, operation, std::move(ok), std::move(failed));
}

void TwitchApi::abortRequest(RequestId requestId)
{
	if (requestId == InvalidRequestId)
		return;
	if (m_pendingRequests.contains(requestId)) {
		auto request = m_pendingRequests.take(requestId);
		request.abort();
	}
}

void TwitchApi::abortRequests(const QList<RequestId> &requestIds)
{
	for (const auto requestId : requestIds)
		abortRequest(requestId);
}

void TwitchApi::abortAllRequests()
{
	const auto requests = std::exchange(m_pendingRequests, QHash<RequestId, pls::http::Request>{});
	for (const auto &request : requests)
		request.abort();
}
