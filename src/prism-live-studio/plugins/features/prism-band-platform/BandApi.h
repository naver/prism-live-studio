/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PRISM_BAND_API_H
#define PRISM_BAND_API_H

#include <functional>

#include <QHash>
#include <QJsonObject>
#include <QNetworkReply>
#include <QObject>
#include <QUrl>
#include <pls-net-url.hpp>

#include <libhttp-client.h>

inline bool bandPlatformConfigured()
{
	return !CHANNEL_BAND_ID.trimmed().isEmpty() && !CHANNEL_BAND_SECRET.trimmed().isEmpty() && !pls::platform_url::configured(CHANNEL_BAND_LOGIN).isEmpty() &&
	       !pls::platform_url::configured(CHANNEL_BAND_USER_PROFILE).isEmpty() && !pls::platform_url::configured(CHANNEL_BAND_CATEGORY).isEmpty() &&
	       !pls::platform_url::expanded(CHANNEL_BAND_AUTH, QStringLiteral("code")).isEmpty() && !pls::platform_url::expanded(CHANNEL_BAND_REFRESH_TOKEN, QStringLiteral("token")).isEmpty();
}

struct BandApiError {
	int httpStatus = 0;
	QNetworkReply::NetworkError networkError = QNetworkReply::NoError;
	bool timedOut = false;
	bool aborted = false;
	QString operation;
	QString apiCode;
	QString message;
	QString responseBody;
};

bool isBandTokenExpiredError(const BandApiError &error);
QString bandApiErrorCode(const BandApiError &error);

class BandApi final : public QObject {
	Q_OBJECT

public:
	using RequestId = quint64;
	using JsonCallback = std::function<void(const QJsonObject &)>;
	using ErrorCallback = std::function<void(const BandApiError &)>;
	static constexpr RequestId InvalidRequestId = 0;

	explicit BandApi(QObject *parent = nullptr);
	~BandApi() override;

	RequestId exchangeCode(const QString &code, JsonCallback ok, ErrorCallback failed);
	RequestId refreshToken(const QString &refreshToken, JsonCallback ok, ErrorCallback failed);
	RequestId requestProfile(const QString &accessToken, JsonCallback ok, ErrorCallback failed);
	RequestId requestBands(const QString &accessToken, JsonCallback ok, ErrorCallback failed);
	void abortAllRequests();

private:
	RequestId sendJsonRequest(const pls::http::Request &request, const QString &operation, JsonCallback ok,
					 ErrorCallback failed);
	RequestId nextRequestId();

	QHash<RequestId, pls::http::Request> m_pendingRequests;
	RequestId m_nextRequestId = InvalidRequestId;
};

#endif // PRISM_BAND_API_H
