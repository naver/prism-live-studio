/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "BandApi.h"

#include <QJsonDocument>
#include <QJsonValue>
#include <QUrl>

#include <utility>

#include <pls-net-url.hpp>

namespace {
QString jsonString(const QJsonObject &object, const QStringList &paths)
{
	for (const auto &path : paths) {
		QJsonValue value = object;
		for (const auto &part : path.split(QLatin1Char('.'))) {
			if (!value.isObject()) {
				value = {};
				break;
			}
			value = value.toObject().value(part);
		}
		if (value.isString() && !value.toString().isEmpty())
			return value.toString();
		if (value.isDouble())
			return QString::number(value.toInt());
	}
	return {};
}

bool isSuccessfulBusinessCode(const QString &code)
{
	return code.isEmpty() || code == QStringLiteral("0") || code == QStringLiteral("1") || code == QStringLiteral("200");
}

bool isBusinessErrorResponse(const QJsonObject &object)
{
	const QString resultCode = jsonString(object, {QStringLiteral("result_code")});
	if (!resultCode.isEmpty() && !isSuccessfulBusinessCode(resultCode))
		return true;

	const QString statusCode = jsonString(object, {QStringLiteral("statusCode")});
	if (!isSuccessfulBusinessCode(statusCode))
		return true;

	const QString code = jsonString(object, {QStringLiteral("code"), QStringLiteral("data.code")});
	return !isSuccessfulBusinessCode(code);
}

QString responseErrorCode(const QJsonObject &object)
{
	const QString resultCode = jsonString(object, {QStringLiteral("result_code")});
	const QString dataCode = jsonString(object, {QStringLiteral("data.code")});
	const QString code = jsonString(object, {QStringLiteral("code")});
	const QString statusCode = jsonString(object, {QStringLiteral("statusCode")});

	// BAND's business errors use result_code/data.code/code, while statusCode is normally
	// the HTTP-style status. Prefer a failed business code even when the HTTP
	// request itself returned 200.
	for (const auto &businessCode : {resultCode, dataCode, code}) {
		if (!isSuccessfulBusinessCode(businessCode))
			return businessCode;
	}
	return statusCode;
}

QVariantMap bandHeaders(const QString &accessToken)
{
	return {{QStringLiteral("Accept"), QStringLiteral("application/json")},
		{QStringLiteral("Authorization"), QStringLiteral("Bearer %1").arg(accessToken)}};
}

bool missingClientCredentials(const BandApi::ErrorCallback &failed, const QString &operation)
{
	if (!CHANNEL_BAND_ID.isEmpty() && !CHANNEL_BAND_SECRET.isEmpty())
		return false;
	if (failed) {
		BandApiError error;
		error.operation = operation;
		error.message = QObject::tr("Configure the BAND OAuth client ID and secret before connecting this channel.");
		failed(error);
	}
	return true;
}

QString basicAuthHeader()
{
	const QByteArray raw = (CHANNEL_BAND_ID + QLatin1Char(':') + CHANNEL_BAND_SECRET).toUtf8().toBase64();
	return QStringLiteral("Basic %1").arg(QString::fromLatin1(raw));
}

pls::http::Request bandRequest(const QString &accessToken = {})
{
	auto request = pls::http::Request().jsonContentType();
	if (!accessToken.isEmpty())
		request.rawHeaders(bandHeaders(accessToken));
	return request;
}

BandApiError makeError(const pls::http::Reply &reply, const QString &operation, const QString &message = {})
{
	BandApiError error;
	error.httpStatus = reply.statusCode();
	error.networkError = reply.error();
	error.timedOut = reply.isTimeout();
	error.aborted = reply.isAborted();
	error.operation = operation;
	error.responseBody = QString::fromUtf8(reply.data());
	error.message = message;

	const auto document = QJsonDocument::fromJson(reply.data());
	if (document.isObject()) {
		const auto object = document.object();
		error.apiCode = responseErrorCode(object);
		if (error.message.isEmpty())
			error.message = jsonString(object, {QStringLiteral("message"), QStringLiteral("result_data.message"), QStringLiteral("data.message"),
							    QStringLiteral("error_description")});
	}
	if (error.message.isEmpty())
		error.message = reply.errors();
	return error;
}

QString bandUrlForLog(const QString &url, const QString &operation)
{
	QUrl parsed(url);
	if (operation == QStringLiteral("exchange_code") || operation == QStringLiteral("refresh_token")) {
		QString path = parsed.path();
		const int lastSlash = path.lastIndexOf(QLatin1Char('/'));
		if (lastSlash >= 0)
			parsed.setPath(path.left(lastSlash + 1) + QStringLiteral("[redacted]"));
	}
	QString masked = parsed.host();
	const QString path = parsed.path(QUrl::FullyEncoded);
	return masked + (path.isEmpty() ? QStringLiteral("/") : path);
}

bool isBandGroupAccessError(const BandApiError &error)
{
	return error.apiCode == QStringLiteral("10403") || error.apiCode == QStringLiteral("60102") || error.apiCode == QStringLiteral("60106");
}
} // namespace

bool isBandTokenExpiredError(const BandApiError &error)
{
	if (error.aborted || isBandGroupAccessError(error))
		return false;
	return error.httpStatus == 401 || error.httpStatus == 403 || error.apiCode == QStringLiteral("401") ||
	       error.apiCode == QStringLiteral("403") || error.apiCode == QStringLiteral("10401");
}

QString bandApiErrorCode(const BandApiError &error)
{
	if (isBandTokenExpiredError(error))
		return QStringLiteral("Band.Error.TokenExpired");
	if (error.httpStatus >= 500)
		return QStringLiteral("Band.Error.Server");
	if (isBandGroupAccessError(error))
		return QStringLiteral("Band.Error.NoPermission");
	if (error.timedOut || (error.networkError != QNetworkReply::NoError && !error.aborted))
		return QStringLiteral("Band.Error.Network");
	return QStringLiteral("Band.Error.Server");
}

BandApi::BandApi(QObject *parent) : QObject(parent) {}

BandApi::~BandApi()
{
	abortAllRequests();
}

BandApi::RequestId BandApi::nextRequestId()
{
	if (++m_nextRequestId == InvalidRequestId)
		++m_nextRequestId;
	return m_nextRequestId;
}

BandApi::RequestId BandApi::sendJsonRequest(const pls::http::Request &request, const QString &operation, JsonCallback ok,
							    ErrorCallback failed)
{
	const QUrl url = request.originalUrl();
	if (!pls::platform_url::isHttps(url)) {
		BandApiError error;
		error.operation = operation;
		error.networkError = QNetworkReply::ProtocolUnknownError;
		pls_async_call_mt(this, [failed = std::move(failed), error]() {
			if (failed)
				failed(error);
		});
		return InvalidRequestId;
	}
	const RequestId requestId = nextRequestId();
	request.receiver(this).timeout(pls::http::REQUEST_DEFAULT_TIMEOUT);
	const auto urlMasking = [operation](const QString &url) { return bandUrlForLog(url, operation); };
		request.withLog(urlMasking, pls::http::KrResponseBodyLog::Omit);

	request.okResult([this, requestId, operation, ok = std::move(ok), failed](const pls::http::Reply &reply) mutable {
			QJsonParseError parseError{};
			const auto document = QJsonDocument::fromJson(reply.data(), &parseError);
			if (!document.isObject()) {
				BandApiError error = makeError(reply, operation, parseError.errorString());
				pls_async_call_mt(this, [this, requestId, failed = std::move(failed), error]() {
					if (m_pendingRequests.remove(requestId) == 0)
						return;
					if (failed)
						failed(error);
				});
				return;
			}
			const QJsonObject object = document.object();
			if (isBusinessErrorResponse(object)) {
				const BandApiError error = makeError(reply, operation);
				pls_async_call_mt(this, [this, requestId, failed = std::move(failed), error]() {
					if (m_pendingRequests.remove(requestId) == 0)
						return;
					if (failed)
						failed(error);
				});
				return;
			}
			pls_async_call_mt(this, [this, requestId, ok = std::move(ok), object]() {
				if (m_pendingRequests.remove(requestId) == 0)
					return;
				if (ok)
					ok(object);
			});
		})
		.failResult([this, requestId, operation, failed = std::move(failed)](const pls::http::Reply &reply) mutable {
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

BandApi::RequestId BandApi::exchangeCode(const QString &code, JsonCallback ok, ErrorCallback failed)
{
	if (missingClientCredentials(failed, QStringLiteral("exchange_code")))
		return InvalidRequestId;
	auto request = bandRequest();
	request.method(pls::http::Method::Get).rawHeader(QStringLiteral("Authorization"), basicAuthHeader()).url(pls::platform_url::expanded(CHANNEL_BAND_AUTH, code));
	return sendJsonRequest(request, QStringLiteral("exchange_code"), std::move(ok), std::move(failed));
}

BandApi::RequestId BandApi::refreshToken(const QString &refreshToken, JsonCallback ok, ErrorCallback failed)
{
	if (missingClientCredentials(failed, QStringLiteral("refresh_token")))
		return InvalidRequestId;
	auto request = bandRequest();
	request.method(pls::http::Method::Get).rawHeader(QStringLiteral("Authorization"), basicAuthHeader()).url(pls::platform_url::expanded(CHANNEL_BAND_REFRESH_TOKEN, refreshToken));
	return sendJsonRequest(request, QStringLiteral("refresh_token"), std::move(ok), std::move(failed));
}

BandApi::RequestId BandApi::requestProfile(const QString &accessToken, JsonCallback ok, ErrorCallback failed)
{
	auto request = bandRequest(accessToken);
	request.method(pls::http::Method::Get).url(CHANNEL_BAND_USER_PROFILE);
	return sendJsonRequest(request, QStringLiteral("profile"), std::move(ok), std::move(failed));
}

BandApi::RequestId BandApi::requestBands(const QString &accessToken, JsonCallback ok, ErrorCallback failed)
{
	auto request = bandRequest(accessToken);
	request.method(pls::http::Method::Get).url(CHANNEL_BAND_CATEGORY);
	return sendJsonRequest(request, QStringLiteral("bands"), std::move(ok), std::move(failed));
}

void BandApi::abortAllRequests()
{
	const auto requests = std::exchange(m_pendingRequests, QHash<RequestId, pls::http::Request>{});
	for (const auto &request : requests)
		request.abort();
}
