/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QObject>
#include "YouTubePlatform.h"
#include "PLSAPICommon.h"
#include <QUrl>
#include <qwidget.h>

const extern QString YT_API_RequestScheduleList;
const extern QString YT_API_RequestCurrentSelectData;
const extern QString YT_API_PostLiveBroadcasts;
const extern QString YT_API_PutLiveBroadcasts;
const extern QString YT_API_GetLiveStream;
const extern QString YT_API_PostLiveStreams;
const extern QString YT_API_DeleteLiveStreams;
const extern QString YT_API_DeleteLiveBroadcasts;
const extern QString YT_API_PostLiveBroadcastsBind;
const extern QString YT_API_GetVideo;
const extern QString YT_API_PutVideo;
const extern QString YT_API_GetCategoryList;
const extern QString YT_API_RefreshYoutubeToken;
const extern QString YT_API_PostToken;
const extern QString YT_API_UploadImage;
const extern QString YT_API_GetChannels;

struct PLSYoutubeApiError {
	int statusCode = 0;
	QNetworkReply::NetworkError networkError = QNetworkReply::NoError;
	QString reason;
	QString message;
	QUrl extendedHelp;
};

class PLSAPIYoutube : public QObject {
	Q_OBJECT
public:
	explicit PLSAPIYoutube(QObject *parent = nullptr);

	static constexpr int BroadcastInfoPreparingError = -1001;

	static void requestTestLive(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType);

	static void getChannels(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType);
	static void getChannelsWithToken(QObject *receiver, const QString &tokenType, const QString &accessToken, const PLSAPICommon::dataCallback &onSucceed,
					 const PLSAPICommon::errorCallback &onFailed);
	static void refreshTokenCandidate(QObject *receiver, const QString &refreshToken, const std::function<void(const QJsonObject &token)> &onSucceed, const PLSAPICommon::errorCallback &onFailed);
	static void exchangeAuthCodeForToken(QObject *receiver, const QString &code, const QString &redirectUri, const std::function<void(const QJsonObject &token)> &onSucceed,
					     const PLSAPICommon::errorCallback &onFailed);

	static void configDefaultRequest(const pls::http::Request &_request, QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed,
					 const QByteArray &logName = {}, bool isSetContentType = true);

	static void setAuthorizationHeader(const pls::http::Request &_request);
	//below three api is to creat a new schedule.
	static void requestLiveBroadcastsInsert(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType);
	static void requestLiveStreamsInsert(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType);
	static void requestLiveBroadcastsBindOrUnbind(QObject *receiver, const PLSYoutubeLiveinfoData &data, bool isBind, const PLSAPICommon::dataCallback &onSucceed,
						      const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType);

	static void requestDeleteStream(QObject *receiver, const QString &deleteID, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed,
					PLSAPICommon::RefreshType refreshType);
	static void requestDeleteLiveBroadcast(QObject *receiver, const QString &deleteID, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed,
					PLSAPICommon::RefreshType refreshType);

	//to change schedule live to start and stop live by auto.
	static void requestLiveBroadcastsUpdate(QObject *receiver, const PLSYoutubeStart &startData, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed,
						PLSAPICommon::RefreshType refreshType);

	static void requestCurrentSelectData(QObject *receiver, const QString &broadcastId, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed,
					     PLSAPICommon::RefreshType refreshType);
	static void requestLiveBroadcastStatus(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType);
	static void requestVideoStatus(const QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType);
	static void requestStopLive(QObject *receiver);

	static void requestCategoryID(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType,
				      const QString &searchID);
	static void requestCategoryList(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType);
	static void requestScheduleList(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType);
	static void requestLiveStream(const QStringList &ids, QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed,
				      PLSAPICommon::RefreshType refreshType, const QString &queryKeys, const QByteArray &logName = "requestLiveStream");
	static void requestUpdateVideoData(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType,
					   const PLSYoutubeLiveinfoData &data);

	static void refreshYoutubeTokenBeforeRequest(PLSAPICommon::RefreshType refreshType, const std::function<void()> &originNetworkReplay, QObject *originReceiver,
						     const PLSAPICommon::dataCallback &originOnSucceed = nullptr, const PLSAPICommon::errorCallback &originOnFailed = nullptr);

	static bool dealUploadImageSucceed(const QByteArray &data, QString &imgUrl);
	static void uploadImage(QObject *receiver, const QString &imageFilePath, const PLSAPICommon::uploadImageCallback &callback, const PLSAPICommon::errorCallback &onFailed);

	static void setLatency(QJsonObject &object, PLSYoutubeLiveinfoData::Latency latency);
	static void getLatency(const QJsonObject &object, PLSYoutubeLiveinfoData::Latency &latency);

	static PLSYoutubeApiError parseApiError(int statusCode, const QByteArray &data, QNetworkReply::NetworkError networkError);
	static void showFailedLog(const QString &logName, const pls::http::Reply &reply);
};
