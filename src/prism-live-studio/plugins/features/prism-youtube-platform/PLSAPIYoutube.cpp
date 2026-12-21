/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSAPIYoutube.h"
#include "YouTubeConfig.h"
#include <qfileinfo.h>
#include <QNetworkCookieJar>
#include <QUrl>
#include <vector>
#include <liblog.h>
#include "PLSYoutubeDateTime.h"

#include <PLSDateTime.h>
#include <quuid.h>
#include "PLSAPICommon.h"
#include <libutils-api.h>
#include <QFile>
#include <QStandardPaths>
#include <pls-net-url.hpp>
#include <InstanceManager.h>
#include "YouTubePlatform.h"

using namespace std;

namespace {
void sendYoutubeRequest(const pls::http::Request &request, QObject *receiver, const PLSAPICommon::errorCallback &onFailed)
{
	if (!youtube::configured() || !pls::platform_url::isHttps(request.originalUrl())) {
		if (onFailed && !pls_get_app_exiting())
			pls_async_call_mt(receiver, [onFailed]() { onFailed(0, {}, QNetworkReply::AuthenticationRequiredError); });
		return;
	}
	pls::http::request(request);
}

std::shared_ptr<YouTubePlatform> findYouTubePlatform()
{
	auto platform = pls_query_instance<pls::ILivePlatform>(pls::IID::LivePlatform, pls::PlatformId::YouTube);
	return std::dynamic_pointer_cast<YouTubePlatform>(platform);
}
} // namespace

constexpr auto HTTP_CONTENT_TYPE_VALUE = "application/json;charset=UTF-8";
constexpr auto HTTP_CONTENT_TYPE_URL_ENCODED_VALUE = "application/x-www-form-urlencoded;charset=UTF-8";

// the log name of api failed
const QString YT_Name_Pre = QString("YouTube") + " ";
const QString YT_API_RequestTestLive = YT_Name_Pre + "Post /liveBroadcasts/transition?broadcastStatus=testing";
const QString YT_API_GetLiveBroadcastLoop = YT_Name_Pre + "Get /liveBroadcasts in loop"; //in loop, not print error
const QString YT_API_RequestScheduleList = YT_Name_Pre + "Get /liveBroadcasts?broadcastStatus=upcoming";
const QString YT_API_RequestCurrentSelectData = YT_Name_Pre + "Get /liveBroadcasts?id=x";
const QString YT_API_PostLiveBroadcasts = YT_Name_Pre + "Post /liveBroadcasts";
const QString YT_API_PutLiveBroadcasts = YT_Name_Pre + "Put /liveBroadcasts";
const QString YT_API_GetLiveStream = YT_Name_Pre + "Get /liveStreams";
const QString YT_API_PostLiveStreams = YT_Name_Pre + "Post /liveStreams";
const QString YT_API_DeleteLiveStreams = YT_Name_Pre + "Delete /liveStreams";
const QString YT_API_DeleteLiveBroadcasts = YT_Name_Pre + "Delete /liveBroadcasts";
const QString YT_API_PostLiveBroadcastsBind = YT_Name_Pre + "Post /liveBroadcasts/bind";
const QString YT_API_GetVideo = YT_Name_Pre + "Get /videos";
const QString YT_API_PutVideo = YT_Name_Pre + "Put /videos";
const QString YT_API_GetCategoryList = YT_Name_Pre + "Get /videoCategories";
const QString YT_API_RefreshYoutubeToken = YT_Name_Pre + "Post /token?grant_type=refresh_token";
const QString YT_API_PostToken = YT_Name_Pre + "Post /token?grant_type=authorization_code";
const QString YT_API_UploadImage = YT_Name_Pre + "Post /upload/youtube/v3/thumbnails/set";
const QString YT_API_GetChannels = YT_Name_Pre + "Get /channels";
const QString YT_API_liveStreamingDetails = YT_Name_Pre + "Get /videos in loop";
const QString YT_API_RequestStopLive = YT_Name_Pre + "Post /liveBroadcasts/transition?broadcastStatus=complete";

PLSAPIYoutube::PLSAPIYoutube(QObject *parent) : QObject(parent) {}

void PLSAPIYoutube::configDefaultRequest(const pls::http::Request &_request, QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed,
					 const QByteArray &logName, bool isSetContentType)
{
	PLSAPIYoutube::setAuthorizationHeader(_request);
	if (isSetContentType) {
		_request.contentType(HTTP_CONTENT_TYPE_VALUE);
	}
	_request.timeout(PRISM_NET_REQUEST_TIMEOUT)
		.receiver(receiver)
		.okResult([onSucceed, receiver](const pls::http::Reply &reply) {
			if (onSucceed && !pls_get_app_exiting()) {
				auto _data = reply.data();
				pls_async_call_mt(receiver, [onSucceed, _data] {
					pls_check_app_exiting();
					onSucceed(_data);
				});
			}
		})
		.failResult([onFailed, receiver, logName](const pls::http::Reply &reply) {
			showFailedLog(logName, reply);
			auto _code = reply.statusCode();
			auto _data = reply.data();
			auto _err = reply.error();
			if (reply.isTimeout()) {
				_err = QNetworkReply::NetworkError::TimeoutError;
			}

			if (onFailed && !pls_get_app_exiting()) {
				pls_async_call_mt(receiver, [onFailed, _code, _data, _err] {
					pls_check_app_exiting();
					onFailed(_code, _data, _err);
				});
			}
		});
}

void PLSAPIYoutube::requestTestLive(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType)
{
	auto _getNetworkReply = [receiver, onSucceed, onFailed] {
		auto yt = findYouTubePlatform();
		auto &_id = yt->getSelectData()._id;
		QMap<QString, QString> map = {{"broadcastStatus", "testing"}, {"id", _id}, {"part", "status,snippet,contentDetails"}};
		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, YT_API_RequestTestLive.toUtf8());
		_request.method(pls::http::Method::Post).url(QString("%1/liveBroadcasts/transition").arg(g_plsYoutubeAPIHost)).urlParams(map);
		PLSAPICommon::maskingUrlKeys(_request, {_id}, pls::http::KrResponseBodyLog::Omit);
		sendYoutubeRequest(_request, receiver, onFailed);
	};
	PLS_INFO(MODULE_PlatformService, "requestTestLive start");

	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}

void PLSAPIYoutube::getChannels(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType)
{
	auto _getNetworkReply = [receiver, onSucceed, onFailed] {
		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, YT_API_GetChannels.toUtf8());
		QMap<QString, QString> map = {{"part", "snippet"}, {"mine", "true"}};
		_request.method(pls::http::Method::Get) //
			.url(QString("%1/channels").arg(g_plsYoutubeAPIHost))
			.urlParams(map);
		sendYoutubeRequest(_request, receiver, onFailed);
	};
	PLS_INFO(MODULE_PlatformService, "getChannels start");
	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}

void PLSAPIYoutube::getChannelsWithToken(QObject *receiver, const QString &tokenType, const QString &accessToken, const PLSAPICommon::dataCallback &onSucceed,
					 const PLSAPICommon::errorCallback &onFailed)
{
	const auto request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
	PLSAPIYoutube::configDefaultRequest(request, receiver, onSucceed, onFailed, YT_API_GetChannels.toUtf8());
	const QMap<QString, QString> params = {{QStringLiteral("part"), QStringLiteral("snippet")}, {QStringLiteral("mine"), QStringLiteral("true")}};
	request.method(pls::http::Method::Get)
		.url(QStringLiteral("%1/channels").arg(g_plsYoutubeAPIHost))
		.urlParams(params)
		.rawHeader("Authorization", QStringLiteral("%1 %2").arg(tokenType, accessToken));
	sendYoutubeRequest(request, receiver, onFailed);
}

namespace {
bool missingTokenClient(const PLSAPICommon::errorCallback &onFailed)
{
	if (youtube::configured())
		return false;
	if (onFailed)
		onFailed(0, {}, QNetworkReply::AuthenticationRequiredError);
	return true;
}

QByteArray tokenClientParameters()
{
	return "&client_id=" + QUrl::toPercentEncoding(YOUTUBE_CLIENT_ID) + "&client_secret=" + QUrl::toPercentEncoding(YOUTUBE_CLIENT_SECRET);
}

QByteArray refreshTokenForm(const QString &token)
{
	return "grant_type=refresh_token&refresh_token=" + QUrl::toPercentEncoding(token) + tokenClientParameters();
}
}

void PLSAPIYoutube::refreshTokenCandidate(QObject *receiver, const QString &refreshToken, const std::function<void(const QJsonObject &token)> &onSucceed, const PLSAPICommon::errorCallback &onFailed)
{
	if (missingTokenClient(onFailed))
		return;
	const auto body = refreshTokenForm(refreshToken);
	const auto request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
	request.contentType(HTTP_CONTENT_TYPE_URL_ENCODED_VALUE)
		.timeout(PRISM_NET_REQUEST_TIMEOUT)
		.receiver(receiver)
		.okResult([onSucceed, onFailed, receiver](const pls::http::Reply &reply) {
			QJsonParseError parseError;
			const auto document = QJsonDocument::fromJson(reply.data(), &parseError);
			if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
				if (onFailed)
					pls_async_call_mt(receiver, [onFailed, data = reply.data()]() { onFailed(1999, data, QNetworkReply::InternalServerError); });
				return;
			}
			if (onSucceed)
				pls_async_call_mt(receiver, [onSucceed, token = document.object()]() { onSucceed(token); });
		})
		.failResult([onFailed, receiver](const pls::http::Reply &reply) {
			showFailedLog(YT_API_RefreshYoutubeToken.toUtf8(), reply);
			if (onFailed) {
				const int code = reply.statusCode();
				const auto data = reply.data();
				const auto error = reply.error();
				pls_async_call_mt(receiver, [onFailed, code, data, error]() { onFailed(code, data, error); });
			}
		});
	request.method(pls::http::Method::Post).url(g_plsYoutubeAPIToken).body(body);
	sendYoutubeRequest(request, receiver, onFailed);
}

void PLSAPIYoutube::exchangeAuthCodeForToken(QObject *receiver, const QString &code, const QString &redirectUri, const std::function<void(const QJsonObject &token)> &onSucceed,
					     const PLSAPICommon::errorCallback &onFailed)
{
	if (missingTokenClient(onFailed))
		return;
	const auto body = "grant_type=authorization_code&code=" + QUrl::toPercentEncoding(code) + "&redirect_uri=" + QUrl::toPercentEncoding(redirectUri) + tokenClientParameters();
	const auto request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
	const PLSAPICommon::dataCallback onTokenData = [onSucceed, onFailed](QByteArray data) {
		QJsonParseError parseError;
		const auto document = QJsonDocument::fromJson(data, &parseError);
		if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
			if (onFailed)
				onFailed(1999, data, QNetworkReply::InternalServerError);
			return;
		}
		if (onSucceed)
			onSucceed(document.object());
	};
	PLSAPIYoutube::configDefaultRequest(request, receiver, onTokenData, onFailed, YT_API_PostToken.toUtf8(), false);
	request.contentType(HTTP_CONTENT_TYPE_URL_ENCODED_VALUE);
	request.method(pls::http::Method::Post).url(g_plsYoutubeAPIToken).body(body);
	sendYoutubeRequest(request, receiver, onFailed);
}

void PLSAPIYoutube::requestLiveBroadcastStatus(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType)
{
	auto _getNetworkReply = [receiver, onSucceed, onFailed] {
		auto yt = findYouTubePlatform();
		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, YT_API_GetLiveBroadcastLoop.toUtf8());
		auto &_id = yt->getSelectData()._id;
		QMap<QString, QString> map = {{"id", _id}, {"part", "id,status,contentDetails,snippet"}};
		_request.method(pls::http::Method::Get) //
			.url(QString("%1/liveBroadcasts").arg(g_plsYoutubeAPIHost))
			.urlParams(map);
		PLSAPICommon::maskingAfterUrlKeys(_request, {_id}, pls::http::KrResponseBodyLog::Omit);
		sendYoutubeRequest(_request, receiver, onFailed);
	};
	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}

void PLSAPIYoutube::requestVideoStatus(const QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType)
{
	auto yt = findYouTubePlatform();
	auto _getNetworkReply = [receiver, onSucceed, onFailed, yt] {
		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);

		PLSAPIYoutube::configDefaultRequest(_request, yt.get(), onSucceed, onFailed, YT_API_liveStreamingDetails.toUtf8());

		auto &_id = yt->getSelectData()._id;
		QMap<QString, QString> map = {{"part", "statistics, liveStreamingDetails"}, {"id", _id}};
		_request.method(pls::http::Method::Get) //
			.url(QString("%1/videos").arg(g_plsYoutubeAPIHost))
			.urlParams(map);
		PLSAPICommon::maskingAfterUrlKeys(_request, {_id}, pls::http::KrResponseBodyLog::Omit);
		sendYoutubeRequest(_request, yt.get(), onFailed);
	};
	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, yt.get(), onSucceed, onFailed);
}

void PLSAPIYoutube::requestStopLive(QObject *receiver)
{
	PLS_INFO(MODULE_PlatformService, "requestStopLive start.");
	auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
	auto &_id = findYouTubePlatform()->getSelectData()._id;
	PLSAPIYoutube::configDefaultRequest(_request, receiver, nullptr, nullptr, YT_API_RequestStopLive.toUtf8(), true);
	QMap<QString, QString> map = {{"broadcastStatus", "complete"}, {"id", _id}, {"part", "status"}};
	_request.method(pls::http::Method::Post).url(QString("%1/liveBroadcasts/transition").arg(g_plsYoutubeAPIHost)).urlParams(map).allowAbort(true);
	PLSAPICommon::maskingUrlKeys(_request, {_id}, pls::http::KrResponseBodyLog::Omit);
	sendYoutubeRequest(_request, receiver, nullptr);
}

void PLSAPIYoutube::requestLiveBroadcastsInsert(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType)
{
	auto platform = findYouTubePlatform();
	if (!platform) {
		PLS_ERROR(MODULE_PlatformService, "requestLiveBroadcastsInsert failed, platform not found");
		if (onFailed)
			onFailed(0, QByteArray(), QNetworkReply::NoError);
		return;
	}

	const auto &tryData = platform->getTrySaveDataData();
	auto object = QJsonObject();
	object["status"] = QJsonObject({{"privacyStatus", tryData.privacyStatus.toLower()}, {"selfDeclaredMadeForKids", tryData.isForKids}});

	auto nowTime = PLSYoutubeDateTime::timeStampToString(PLSDateTime::getNowTimeStamp() + 20);
	object["snippet"] = QJsonObject({{"title", tryData.title}, {"scheduledStartTime", nowTime}, {"description", tryData.description}});

	auto cdnObject = QJsonObject();
	cdnObject["enableAutoStart"] = tryData.startData.enableAutoStart;
	cdnObject["enableAutoStop"] = tryData.startData.enableAutoStop;
	setLatency(cdnObject, tryData.latency);

	auto monitorObj = QJsonObject();
	monitorObj["enableMonitorStream"] = tryData.startData.enableMonitorStream;
	cdnObject["monitorStream"] = monitorObj;
	object["contentDetails"] = cdnObject;

	auto _getNetworkReply = [receiver, onSucceed, onFailed, object] {
		auto platform = findYouTubePlatform();
		if (!platform) {
			PLS_ERROR(MODULE_PlatformService, "requestLiveBroadcastsInsert failed, platform not found");
			if (onFailed)
				onFailed(0, QByteArray(), QNetworkReply::NoError);
			return;
		}
		auto _id = platform->getSelectData()._id;

		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, YT_API_PostLiveBroadcasts.toUtf8());

		_request.method(pls::http::Method::Post) //
			.url(QString("%1/liveBroadcasts").arg(g_plsYoutubeAPIHost))
			.urlParam("part", "snippet,status,contentDetails")
			.body(object);
		PLSAPICommon::maskingUrlKeys(_request, {_id}, pls::http::KrResponseBodyLog::Omit);
		sendYoutubeRequest(_request, receiver, onFailed);
	};
	PLS_INFO(MODULE_PlatformService, "requestLiveBroadcastsInsert start with start time: %s", nowTime.toUtf8().constData());
	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}

void PLSAPIYoutube::requestLiveStreamsInsert(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType)
{

	auto platform = findYouTubePlatform();
	if (!platform) {
		PLS_ERROR(MODULE_PlatformService, "requestLiveStreamsInsert failed, platform not found");
		if (onFailed)
			onFailed(0, QByteArray(), QNetworkReply::NoError);
		return;
	}

	auto object = QJsonObject();
	bool isHls = PLSYoutubeLiveinfoData::IngestionType::Hls == platform->getSettingIngestionType();
	const char *ingestionType = isHls ? "hls" : "rtmp";

	const auto &itemData = platform->getTrySaveDataData();
	if (itemData.isNormalLive) {
		auto snippetObject = QJsonObject();
		snippetObject["title"] = QUuid::createUuid().toString();
		object["snippet"] = snippetObject;
		auto cdnObject = QJsonObject();
		cdnObject["frameRate"] = "variable";
		cdnObject["ingestionType"] = ingestionType;

		cdnObject["resolution"] = "variable";
		object["cdn"] = cdnObject;

		auto contentDetails = QJsonObject();
		contentDetails["isReusable"] = false;
		object["contentDetails"] = contentDetails;

	} else {
		object["snippet"] = itemData.streamAPIData["snippet"].toObject();

		auto cdnObject = QJsonObject();

		cdnObject["frameRate"] = itemData.streamAPIData["cdn"].toObject()["frameRate"].toString();
		cdnObject["ingestionType"] = ingestionType;

		cdnObject["resolution"] = itemData.streamAPIData["cdn"].toObject()["resolution"].toString();
		object["cdn"] = cdnObject;

		auto contentDetails = QJsonObject();
		contentDetails["isReusable"] = itemData.streamAPIData["contentDetails"].toObject()["isReusable"].toBool();
		object["contentDetails"] = contentDetails;
	}

	auto _getNetworkReply = [receiver, onSucceed, onFailed, object] {
		auto platform = findYouTubePlatform();
		if (!platform) {
			PLS_ERROR(MODULE_PlatformService, "requestLiveStreamsInsert failed, platform not found");
			if (onFailed)
				onFailed(0, QByteArray(), QNetworkReply::NoError);
			return;
		}
		auto _id = platform->getSelectData()._id;
		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, YT_API_PostLiveStreams.toUtf8());
		_request.method(pls::http::Method::Post) //
			.url(QString("%1/liveStreams").arg(g_plsYoutubeAPIHost))
			.urlParam("part", "snippet,cdn,contentDetails,status")
			.body(object);
		PLSAPICommon::maskingUrlKeys(_request, {_id}, pls::http::KrResponseBodyLog::Omit);
		sendYoutubeRequest(_request, receiver, onFailed);
	};
	PLS_INFO(MODULE_PlatformService, "requestLiveStreamsInsert start");
	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}

void PLSAPIYoutube::requestLiveBroadcastsBindOrUnbind(QObject *receiver, const PLSYoutubeLiveinfoData &data, bool isBind, const PLSAPICommon::dataCallback &onSucceed,
						      const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType)
{
	auto _getNetworkReply = [receiver, onSucceed, onFailed, isBind, data] {
		auto &_id = data._id;
		auto &_bsID = data.boundStreamId;
		QMap<QString, QString> map = {{"id", _id}, {"part", "id,contentDetails,status"}};
		if (isBind) {
			map.insert("streamId", _bsID);
		}
		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, YT_API_PostLiveBroadcastsBind.toUtf8());

		_request.method(pls::http::Method::Post).url(QString("%1/liveBroadcasts/bind").arg(g_plsYoutubeAPIHost)).urlParams(map);

		QStringList maskKeys = {_id};
		if (isBind) {
			maskKeys.append(_bsID);
		}
		PLSAPICommon::maskingUrlKeys(_request, maskKeys, pls::http::KrResponseBodyLog::Omit);
		sendYoutubeRequest(_request, receiver, onFailed);
	};
	PLS_INFO(MODULE_PlatformService, "requestLiveBroadcastsBindOrUnbind start");
	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}

void PLSAPIYoutube::requestDeleteStream(QObject *receiver, const QString &deleteID, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed,
					PLSAPICommon::RefreshType refreshType)
{
	auto _getNetworkReply = [receiver, onSucceed, onFailed, deleteID] {
		QMap<QString, QString> map = {{"id", deleteID}};

		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, YT_API_DeleteLiveStreams.toUtf8());

		_request.method(pls::http::Method::Delete) //
			.url(QString("%1/liveStreams").arg(g_plsYoutubeAPIHost))
			.urlParams(map);
		PLSAPICommon::maskingUrlKeys(_request, {deleteID}, pls::http::KrResponseBodyLog::Omit);
		sendYoutubeRequest(_request, receiver, onFailed);
	};
	PLS_INFO(MODULE_PlatformService, "requestDeleteStream start");

	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}

void PLSAPIYoutube::requestDeleteLiveBroadcast(QObject *receiver, const QString &deleteID, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed,
					       PLSAPICommon::RefreshType refreshType)
{
	auto _getNetworkReply = [receiver, onSucceed, onFailed, deleteID] {
		QMap<QString, QString> map = {{"id", deleteID}};

		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, YT_API_DeleteLiveBroadcasts.toUtf8());

		_request.method(pls::http::Method::Delete) //
			.url(QString("%1/liveBroadcasts").arg(g_plsYoutubeAPIHost))
			.urlParams(map);
		PLSAPICommon::maskingUrlKeys(_request, {deleteID}, pls::http::KrResponseBodyLog::Omit);
		sendYoutubeRequest(_request, receiver, onFailed);
	};
	PLS_INFO(MODULE_PlatformService, "requestDeleteLiveBroadcast start");

	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}

void PLSAPIYoutube::requestLiveBroadcastsUpdate(QObject *receiver, const PLSYoutubeStart &startData, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed,
						PLSAPICommon::RefreshType refreshType)
{
	auto platform = findYouTubePlatform();
	if (!platform) {
		PLS_ERROR(MODULE_PlatformService, "requestLiveBroadcastsUpdate failed, platform not found");
		if (onFailed)
			onFailed(0, QByteArray(), QNetworkReply::NoError);
		return;
	}

	const auto &data = platform->getTrySaveDataData();
	QJsonObject details = data.livebroadcastAPIData["contentDetails"].toObject();
	setLatency(details, data.latency);

	details["enableAutoStart"] = startData.enableAutoStart;
	details["enableAutoStop"] = startData.enableAutoStop;

	auto monitorObj = details["monitorStream"].toObject();
	monitorObj["enableMonitorStream"] = startData.enableMonitorStream;
	if (monitorObj["enableMonitorStream"].toBool() == true && !monitorObj.contains("broadcastStreamDelayMs")) {
		monitorObj["broadcastStreamDelayMs"] = 0;
	}
	details["monitorStream"] = monitorObj;

	auto object = QJsonObject();
	object["id"] = data._id;
	object["contentDetails"] = details;
	object["status"] = QJsonObject({{"privacyStatus", data.privacyStatus.toLower()}});

	auto snippet = data.livebroadcastAPIData["snippet"].toObject();

	snippet["title"] = data.title;
	snippet["description"] = data.description;
	snippet["categoryId"] = data.categoryID;
	object["snippet"] = snippet;

	//when kids is true, then this api will call failed.  Put api can't change kids value.
	auto _getNetworkReply = [receiver, onSucceed, onFailed, object] {
		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, YT_API_PutLiveBroadcasts.toUtf8());

		_request.method(pls::http::Method::Put) //
			.url(QString("%1/liveBroadcasts").arg(g_plsYoutubeAPIHost))
			.urlParam("part", "contentDetails,status,snippet")
			.body(object);
		sendYoutubeRequest(_request, receiver, onFailed);
	};
	PLS_INFO(MODULE_PlatformService, "requestLiveBroadcastsUpdate start");
	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}

void PLSAPIYoutube::requestCategoryID(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType,
				      const QString &searchID)
{
	QStringList ids;

	if (!searchID.isEmpty()) {
		ids << searchID;
	} else {
		auto platform = findYouTubePlatform();
		if (!platform) {
			PLS_ERROR(MODULE_PlatformService, "requestCategoryID failed, platform not found");
			if (onFailed)
				onFailed(0, QByteArray(), QNetworkReply::NoError);
			return;
		}
		for (const auto &sche : platform->getScheduleDatas()) {
			if (!sche._id.isEmpty()) {
				ids << sche._id;
			}
		}
	}

	QString liveID = ids.join(",");

	auto _getNetworkReply = [liveID, receiver, onSucceed, onFailed, ids] {
		QMap<QString, QString> map = {{"id", liveID}, {"part", "snippet,status"}};
		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, YT_API_GetVideo.toUtf8());

		_request.method(pls::http::Method::Get) //
			.url(QString("%1/videos").arg(g_plsYoutubeAPIHost))
			.urlParams(map);
		PLSAPICommon::maskingUrlKeys(_request, ids, pls::http::KrResponseBodyLog::Omit);
		sendYoutubeRequest(_request, receiver, onFailed);
	};
	PLS_INFO(MODULE_PlatformService, "requestCategoryID start");
	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}

void PLSAPIYoutube::requestCategoryList(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType)
{
	auto _getNetworkReply = [receiver, onSucceed, onFailed] {
		QMap<QString, QString> map = {{"hl", pls_get_current_language()}, {"regionCode", "US"}, {"part", "snippet"}};

		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, YT_API_GetCategoryList.toUtf8());

		_request.method(pls::http::Method::Get) //
			.url(QString("%1/videoCategories").arg(g_plsYoutubeAPIHost))
			.urlParams(map);
		sendYoutubeRequest(_request, receiver, onFailed);
	};
	PLS_INFO(MODULE_PlatformService, "requestCategoryList start");
	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}

void PLSAPIYoutube::requestScheduleList(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType)
{
	auto _getNetworkReply = [receiver, onSucceed, onFailed] {
		//The API say the max is 50, but if set 50, they only return 7 items, So change to 51 > 50, they can return 50 items.
		QMap<QString, QString> map = {{"part", "contentDetails,snippet,status"}, {"broadcastStatus", "upcoming"}, {"maxResults", "51"}};

		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, YT_API_RequestScheduleList.toUtf8());
		_request.method(pls::http::Method::Get) //
			.url(QString("%1/liveBroadcasts").arg(g_plsYoutubeAPIHost))
			.urlParams(map);
		sendYoutubeRequest(_request, receiver, onFailed);
	};
	PLS_INFO(MODULE_PlatformService, "requestScheduleList start");
	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}

void PLSAPIYoutube::requestCurrentSelectData(QObject *receiver, const QString &broadcastId, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed,
					     PLSAPICommon::RefreshType refreshType)
{
	auto _getNetworkReply = [receiver, broadcastId, onSucceed, onFailed] {
		if (broadcastId.isEmpty()) {
			PLS_ERROR(MODULE_PlatformService, "requestCurrentSelectData failed, broadcast id is empty");
			if (onFailed)
				onFailed(0, QByteArray(), QNetworkReply::NoError);
			return;
		}
		QMap<QString, QString> map = {{"part", "contentDetails,snippet,status"}, {"id", broadcastId}};

		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, YT_API_RequestCurrentSelectData.toUtf8());

		_request.method(pls::http::Method::Get) //
			.url(QString("%1/liveBroadcasts").arg(g_plsYoutubeAPIHost))
			.urlParams(map);
		PLSAPICommon::maskingUrlKeys(_request, {broadcastId}, pls::http::KrResponseBodyLog::Omit);
		sendYoutubeRequest(_request, receiver, onFailed);
	};
	PLS_INFO(MODULE_PlatformService, "requestCurrentSelectData start");
	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}
void PLSAPIYoutube::requestLiveStream(const QStringList &ids, QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed,
				      PLSAPICommon::RefreshType refreshType, const QString &queryKeys, const QByteArray &logName)
{
	auto _getNetworkReply = [receiver, onSucceed, onFailed, ids, queryKeys, logName] {
		QMap<QString, QString> map = {{"part", queryKeys}, {"id", ids.join(",")}, {"maxResults", "50"}};

		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, logName);

		_request.method(pls::http::Method::Get) //
			.url(QString("%1/liveStreams").arg(g_plsYoutubeAPIHost))
			.urlParams(map);
		sendYoutubeRequest(_request, receiver, onFailed);
	};

	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}

void PLSAPIYoutube::requestUpdateVideoData(QObject *receiver, const PLSAPICommon::dataCallback &onSucceed, const PLSAPICommon::errorCallback &onFailed, PLSAPICommon::RefreshType refreshType,
					   const PLSYoutubeLiveinfoData &data)
{

	auto tempStatus = data.statusData;
	tempStatus["privacyStatus"] = data.privacyStatus.toLower();
	tempStatus["selfDeclaredMadeForKids"] = data.isForKids;
	if (data.isNormalLive) {
		tempStatus["embeddable"] = true;
	}

	auto tempSnippet = data.snippetData;
	tempSnippet["description"] = data.description;
	tempSnippet["title"] = data.title;
	tempSnippet["categoryId"] = data.categoryID;

	QJsonObject object;
	object["snippet"] = tempSnippet;
	object["status"] = tempStatus;
	object["id"] = data._id;

	auto _getNetworkReply = [object, receiver, onSucceed, onFailed] {
		const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
		PLSAPIYoutube::configDefaultRequest(_request, receiver, onSucceed, onFailed, YT_API_PutVideo.toUtf8());

		_request.method(pls::http::Method::Put) //
			.url(QString("%1/videos").arg(g_plsYoutubeAPIHost))
			.urlParam("part", "snippet,status")
			.body(object);

		sendYoutubeRequest(_request, receiver, onFailed);
	};
	PLS_INFO(MODULE_PlatformService, "requestUpdateVideoData start");
	refreshYoutubeTokenBeforeRequest(refreshType, _getNetworkReply, receiver, onSucceed, onFailed);
}

void PLSAPIYoutube::refreshYoutubeTokenBeforeRequest(PLSAPICommon::RefreshType refreshType, const std::function<void()> &originNetworkReplay, QObject *originReceiver,
						     const PLSAPICommon::dataCallback &originOnSucceed, const PLSAPICommon::errorCallback &originOnFailed)
{
	if (pls_get_app_exiting()) {
		return;
	}

	auto platform = findYouTubePlatform();
	if (!platform) {
		PLS_ERROR(MODULE_PlatformService, "refreshYoutubeTokenBeforeRequest failed, platform not found");
		if (originOnFailed)
			originOnFailed(0, QByteArray(), QNetworkReply::NoError);
		return;
	}

	if (platform->isRestoringRehearsalSettings()) {
		if (originOnFailed)
			originOnFailed(BroadcastInfoPreparingError, {}, QNetworkReply::NoError);
		return;
	}

	if (refreshType == PLSAPICommon::RefreshType::NotRefresh || (refreshType == PLSAPICommon::RefreshType::CheckRefresh && platform->isAccessTokenValid())) {
		if (originNetworkReplay != nullptr) {
			originNetworkReplay();
		} else if (nullptr != originOnSucceed) {
			originOnSucceed(nullptr);
		}
		return;
	}

	PLS_INFO(MODULE_PlatformService, "refreshYoutubeTokenBeforeRequest start");

	auto _onSucceed = [originNetworkReplay, originOnSucceed, originOnFailed](QByteArray data) {
		PLS_INFO(MODULE_PlatformService, "refreshYoutubeTokenBeforeRequest succeed");
		auto doc = QJsonDocument::fromJson(data);
		if (!doc.isObject()) {
			PLS_ERROR(MODULE_PlatformService, "refreshYoutubeTokenBeforeRequest failed, doc is not object");
			if (nullptr != originOnFailed) {
				originOnFailed(1999, data, QNetworkReply::InternalServerError);
			}
			return;
		}
		if (auto p = findYouTubePlatform())
			p->updateTokenFromResponse(doc.object());
		if (originNetworkReplay != nullptr) {
			originNetworkReplay();
		} else if (nullptr != originOnSucceed) {
			originOnSucceed(data);
		}
	};

	auto _onFail = [originOnFailed](int code, QByteArray data, QNetworkReply::NetworkError error) {
		PLS_ERROR(MODULE_PlatformService, "refreshYoutubeTokenBeforeRequest failed");
		if (originOnFailed)
			originOnFailed(code, data, error);
	};

	if (missingTokenClient(originOnFailed))
		return;
	const auto bodyByte = refreshTokenForm(platform->refreshToken());

	const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
	PLSAPIYoutube::configDefaultRequest(_request, originReceiver, _onSucceed, _onFail, YT_API_RefreshYoutubeToken.toUtf8());
	_request.contentType(HTTP_CONTENT_TYPE_URL_ENCODED_VALUE);

	_request.method(pls::http::Method::Post).url(g_plsYoutubeAPIToken).body(bodyByte);

	sendYoutubeRequest(_request, originReceiver, _onFail);
}

bool PLSAPIYoutube::dealUploadImageSucceed(const QByteArray &data, QString &imgUrl)
{
	QJsonParseError jsonError;
	QJsonDocument respJson = QJsonDocument::fromJson(data, &jsonError);
	if (jsonError.error != QJsonParseError::NoError) {
		PLS_INFO(MODULE_PlatformService, "dealUploadImageSucceed failed, reason: %s", jsonError.errorString().toUtf8().constData());
		return false;
	}

	QJsonObject object = respJson.object();
	if (object.contains("items")) {
		auto items = object["items"].toArray();
		if (!items.isEmpty()) {
			imgUrl = items[0].toObject()["medium"].toObject()["url"].toString();
		}
	}

	if (!imgUrl.isEmpty()) {
		PLS_INFO(MODULE_PlatformService, "dealUploadImageSucceed success");
		return true;
	} else {
		PLS_INFO(MODULE_PlatformService, "dealUploadImageSucceed failed");
		return false;
	}
}

void PLSAPIYoutube::uploadImage(QObject *receiver, const QString &imageFilePath, const PLSAPICommon::uploadImageCallback &callback, const PLSAPICommon::errorCallback &onFailed)
{
	PLS_INFO(MODULE_PlatformService, "uploadImage start");

	auto platform = findYouTubePlatform();
	if (!platform) {
		PLS_ERROR(MODULE_PlatformService, "uploadImage failed, platform not found");
		if (onFailed)
			onFailed(0, QByteArray(), QNetworkReply::NoError);
		return;
	}

	auto okCallback = [callback](QByteArray data) {
		QString imgUrl;
		callback(dealUploadImageSucceed(data, imgUrl), imgUrl);
	};
	const auto _request = pls::http::Request(pls::http::NoDefaultRequestHeaders);
	PLSAPIYoutube::configDefaultRequest(_request, receiver, okCallback, onFailed, YT_API_UploadImage.toUtf8(), false);

	_request.urlParam("videoId", platform->getTrySaveDataData()._id)
		.timeout(PRISM_NET_REQUEST_TIMEOUT)
		.method(pls::http::Method::Post)
		.url(QString("%1/upload/youtube/v3/thumbnails/set").arg(g_plsGoogleApiHost))
		.form("name", imageFilePath, true);
	sendYoutubeRequest(_request, receiver, onFailed);
}

void PLSAPIYoutube::getLatency(const QJsonObject &object, PLSYoutubeLiveinfoData::Latency &latency)
{
	auto latencyPreference = object["latencyPreference"].toString();
	if (latencyPreference == s_latencyNormal) {
		latency = PLSYoutubeLiveinfoData::Latency::Normal;
	} else if (latencyPreference == s_latencyLow) {
		latency = PLSYoutubeLiveinfoData::Latency::Low;
	} else if (latencyPreference == s_latencyUltraLow) {
		latency = PLSYoutubeLiveinfoData::Latency::UltraLow;
	} else {
		latency = PLSYoutubeLiveinfoData::Latency::Low;
	}
}

void PLSAPIYoutube::setLatency(QJsonObject &object, PLSYoutubeLiveinfoData::Latency latency)
{
	switch (latency) {
	case PLSYoutubeLiveinfoData::Latency::Normal:
		object["latencyPreference"] = s_latencyNormal;
		break;
	case PLSYoutubeLiveinfoData::Latency::Low:
		object["latencyPreference"] = s_latencyLow;
		break;
	case PLSYoutubeLiveinfoData::Latency::UltraLow:
		object["latencyPreference"] = s_latencyUltraLow;
		break;
	default:
		break;
	}

	if (object.contains("enableLowLatency")) {
		object.remove("enableLowLatency");
	}
}

void PLSAPIYoutube::setAuthorizationHeader(const pls::http::Request &_request)
{
	auto platform = findYouTubePlatform();
	if (!platform || platform->accessToken().isEmpty()) {
		return;
	}

	_request.rawHeader("Authorization", QString("%1 %2").arg(platform->tokenType(), platform->accessToken()));
}

PLSYoutubeApiError PLSAPIYoutube::parseApiError(int statusCode, const QByteArray &data, QNetworkReply::NetworkError networkError)
{
	PLSYoutubeApiError apiError;
	apiError.statusCode = statusCode;
	apiError.networkError = networkError;

	const auto document = QJsonDocument::fromJson(data);
	if (!document.isObject())
		return apiError;

	const auto root = document.object();
	if (root["error"].isString()) {
		apiError.reason = root["error"].toString();
		apiError.message = root["error_description"].toString();
		return apiError;
	}

	const auto errorObject = root["error"].toObject();
	apiError.message = errorObject["message"].toString();

	const auto errors = errorObject["errors"].toArray();
	if (errors.isEmpty())
		return apiError;

	const auto detail = errors.first().toObject();
	apiError.reason = detail["reason"].toString();
	const auto detailMessage = detail["message"].toString();
	if (!detailMessage.isEmpty())
		apiError.message = detailMessage;
	apiError.extendedHelp = QUrl(detail["extendedHelp"].toString());
	return apiError;
}

void PLSAPIYoutube::showFailedLog(const QString &logName, const pls::http::Reply &reply)
{
	if (!logName.isEmpty())
		PLS_ERROR(MODULE_PlatformService, "%s failed, HTTP status=%d, network error=%d", qUtf8Printable(logName), reply.statusCode(), static_cast<int>(reply.error()));

	const auto apiError = parseApiError(reply.statusCode(), reply.data(), reply.error());
	if (apiError.reason == "quotaExceeded")
		PLS_ERROR(MODULE_PlatformService, "YouTube API quota exceeded, operation=%s", qUtf8Printable(logName));
}
