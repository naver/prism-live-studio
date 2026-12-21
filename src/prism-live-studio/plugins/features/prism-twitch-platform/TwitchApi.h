/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PRISM_TWITCH_API_H
#define PRISM_TWITCH_API_H

#include <functional>

#include <QHash>
#include <QList>
#include <QNetworkReply>
#include <QObject>
#include <QJsonObject>

#include <libhttp-client.h>

struct TwitchApiError {
	int httpStatus = 0;
	QNetworkReply::NetworkError networkError = QNetworkReply::NoError;
	bool timedOut = false;
	bool aborted = false;
	QString operation;
	QString message;
	QString responseBody;
	QString prismCode;
	qint64 retryAtSeconds = 0;
};

inline bool isTwitchTokenExpiredError(const TwitchApiError &error)
{
	if (error.aborted)
		return false;
	return error.httpStatus == 401 || error.prismCode == QStringLiteral("Twitch.Error.TokenExpired") || error.prismCode == QStringLiteral("Twitch.Error.Reauthorize");
}

QString twitchErrorCode(const TwitchApiError &apiError, const QString &operation = {});

class TwitchApi final : public QObject {
	Q_OBJECT

public:
	using RequestId = quint64;
	using JsonCallback = std::function<void(const QJsonObject &)>;
	using DataCallback = std::function<void(const QByteArray &)>;
	using VoidCallback = std::function<void()>;
	using ErrorCallback = std::function<void(const TwitchApiError &)>;
	static constexpr RequestId InvalidRequestId = 0;

	explicit TwitchApi(QObject *parent = nullptr);

	RequestId validateToken(const QString &accessToken, JsonCallback ok, ErrorCallback failed);
	RequestId requestUser(const QString &tokenType, const QString &accessToken, JsonCallback ok, ErrorCallback failed);
	RequestId requestChannelInfo(const QString &tokenType, const QString &accessToken, const QString &broadcasterId, JsonCallback ok, ErrorCallback failed);
	RequestId requestStreamKey(const QString &tokenType, const QString &accessToken, const QString &broadcasterId, JsonCallback ok, ErrorCallback failed);
	RequestId requestIngestServers(JsonCallback ok, ErrorCallback failed);
	RequestId requestGame(const QString &tokenType, const QString &accessToken, const QString &gameId, JsonCallback ok, ErrorCallback failed);
	RequestId requestTopGames(const QString &tokenType, const QString &accessToken, int first, JsonCallback ok, ErrorCallback failed);
	RequestId searchCategories(const QString &tokenType, const QString &accessToken, const QString &query, int first, JsonCallback ok, ErrorCallback failed);
	RequestId requestStreams(const QString &tokenType, const QString &accessToken, const QString &gameId, const QString &language, int first, JsonCallback ok, ErrorCallback failed);
	RequestId requestContentClassificationLabels(const QString &tokenType, const QString &accessToken, const QString &locale, JsonCallback ok, ErrorCallback failed);
	RequestId modifyChannel(const QString &tokenType, const QString &accessToken, const QString &broadcasterId, const QJsonObject &body, VoidCallback ok, ErrorCallback failed);
	RequestId exchangeCode(const QString &code, JsonCallback ok, ErrorCallback failed);
	RequestId refreshToken(const QString &refreshToken, JsonCallback ok, ErrorCallback failed);
	RequestId requestData(const QString &url, DataCallback ok, ErrorCallback failed, const QString &operation = QStringLiteral("data"));

	void abortRequest(RequestId requestId);
	void abortRequests(const QList<RequestId> &requestIds);
	void abortAllRequests();

private:
	RequestId sendJsonRequest(const pls::http::Request &request, const QString &operation, JsonCallback ok, ErrorCallback failed, bool sensitiveUrl = false);
	RequestId sendDataRequest(const pls::http::Request &request, const QString &operation, DataCallback ok, ErrorCallback failed);
	RequestId sendVoidRequest(const pls::http::Request &request, const QString &operation, VoidCallback ok, ErrorCallback failed);
	RequestId nextRequestId();

	QHash<RequestId, pls::http::Request> m_pendingRequests;
	RequestId m_nextRequestId = InvalidRequestId;
};

#endif // PRISM_TWITCH_API_H
