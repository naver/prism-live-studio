/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSAPIFacebook.h"

#include <algorithm>
#include <memory>
#include <utility>

#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonValue>
#include <QMetaEnum>
#include <QNetworkReply>
#include <QApplication>
#include <QSet>
#include <QUrl>
#include <QUrlQuery>
#include <QVariantMap>

#include <liblog.h>
#include <pls-net-url.hpp>

namespace pls {
namespace {

constexpr auto MODULE_PlatformService = "PlatformService";
constexpr int kFacebook100FollowersErrorSubcode = 1363144;
constexpr auto HTTP_CLIENT_ID = "client_id";
constexpr auto HTTP_CLIENT_SECRET = "client_secret";

QString facebookShareLink(const QJsonObject &root)
{
	for (QString queryUrl : root.value(QStringLiteral("embed_html")).toString().split(QLatin1Char(' '))) {
		if (!queryUrl.startsWith(QStringLiteral("src=")))
			continue;
		queryUrl = QUrl::fromPercentEncoding(queryUrl.toUtf8()).trimmed();
		queryUrl.remove(QStringLiteral("src="));
		for (const auto &item : QUrlQuery(QUrl(queryUrl).query()).queryItems()) {
			if (item.first.compare(QStringLiteral("href"), Qt::CaseInsensitive) == 0)
				return item.second.trimmed().remove(QLatin1Char('"'));
		}
	}
	return {};
}

} // namespace

PLSAPIFacebook::PLSAPIFacebook(QObject *parent) : QObject(parent) {}

PLSAPIFacebook *PLSAPIFacebook::instance()
{
	static PLSAPIFacebook *instance = nullptr;
	if (!instance) {
		instance = new PLSAPIFacebook();
		instance->moveToThread(qApp->thread());
		QObject::connect(qApp, &QCoreApplication::aboutToQuit, [] {
			delete instance;
			instance = nullptr;
		});
	}
	return instance;
}

PLSAPIFacebook::~PLSAPIFacebook()
{}

QString PLSAPIFacebook::getFaceboolURL(const QString &endpoint)
{
	return FACEBOOK_GRAPHA_DOMAIN.isEmpty() ? QString{} : FACEBOOK_GRAPHA_DOMAIN + endpoint;
}

FacebookCommon::RequestError PLSAPIFacebook::handleApiErrorCode(const FacebookCommon::RequestError &requestError) const
{
	FacebookCommon::RequestError error = requestError;
	const QJsonObject root = QJsonDocument::fromJson(error.data).object();
	const QJsonObject apiError = root.value(QStringLiteral("error")).toObject();
	const QJsonObject errorObject = apiError.isEmpty() ? root : apiError;
	const int code = errorObject.value(QStringLiteral("code")).toInt();
	const int errorSubcode = errorObject.value(QStringLiteral("error_subcode")).toInt();
	const QString apiMessage = errorObject.value(QStringLiteral("message")).toString();

	if (!apiMessage.isEmpty()) {
		PLS_ERROR(MODULE_PlatformService, "PLSAPIFacebook %s request failed code=%d, error_subcode=%d, http_status=%d", getApiName(error.requestType), code, errorSubcode, error.statusCode);
		error.message = errorObject.value(QStringLiteral("error_user_msg")).toString();
		if (error.message.isEmpty())
			error.message = apiMessage;
	} else if (error.error == QNetworkReply::OperationCanceledError) {
		PLS_ERROR(MODULE_PlatformService, "PLSAPIFacebook %s request failed because the network request was cancelled", getApiName(error.requestType));
	} else {
		PLS_ERROR(MODULE_PlatformService, "PLSAPIFacebook %s request failed because network error=%d, code=%d, error_subcode=%d", getApiName(error.requestType), static_cast<int>(error.error),
			  code, errorSubcode);
	}

	if (code == 200) {
		switch (errorSubcode) {
		case 1363120:
			error.apiType = FacebookCommon::PLSAPIFacebookType::PLSFacebookDeclined_60Days;
			break;
		case kFacebook100FollowersErrorSubcode:
			error.apiType = FacebookCommon::PLSAPIFacebookType::PLSFacebookDeclined_100Followers;
			break;
		default:
			error.apiType = FacebookCommon::PLSAPIFacebookType::PLSFacebookDeclined;
			break;
		}
	} else if (code == 190) {
		error.apiType = error.requestType == FacebookCommon::PLSAPIStartPageLiving ? FacebookCommon::PLSAPIFacebookType::PLSFacebookObjectDontExist
											   : FacebookCommon::PLSAPIFacebookType::PLSFacebookInvalidAccessToken;
	} else if (code == 100) {
		error.apiType = FacebookCommon::PLSAPIFacebookType::PLSFacebookObjectDontExist;
	} else if (error.statusCode == 0 && error.error > QNetworkReply::NoError && error.error <= QNetworkReply::UnknownNetworkError) {
		error.apiType = FacebookCommon::PLSAPIFacebookType::PLSFacebookNetworkError;
	} else {
		error.apiType = FacebookCommon::PLSAPIFacebookType::PLSFacebookFailed;
	}

	if (error.message.isEmpty()) {
		if (error.isTimeout)
			error.message = QStringLiteral("Facebook request timed out.");
		else if (error.error != QNetworkReply::NoError)
			error.message = QStringLiteral("Facebook network request failed.");
		else if (error.statusCode > 0)
			error.message = QStringLiteral("Facebook request failed with HTTP status %1.").arg(error.statusCode);
		else
			error.message = QStringLiteral("Facebook request failed.");
	}
	return error;
}

const char *PLSAPIFacebook::getApiName(FacebookCommon::PLSAPI requestType) const
{
	return QMetaEnum::fromType<FacebookCommon::PLSAPI>().valueToKey(requestType);
}

void PLSAPIFacebook::startRequestApi(FacebookCommon::PLSAPI requestType, const http::Request &request, const MyRequestSuccessFunction &successFunction, const MyRequestTypeFunction &failedFunction)
{
	const QUrl url = request.originalUrl();
	if (!pls::platform_url::isHttps(url)) {
		PLS_WARN(MODULE_PlatformService, "Facebook API endpoint is not configured");
		pls_async_call_mt(this, [requestType, failedFunction]() {
			if (failedFunction)
				failedFunction({requestType, {}, false, QNetworkReply::ProtocolUnknownError, {}, 0});
		});
		return;
	}
	http::Request cancelRequest;
	quint64 requestGeneration;
	{
		QMutexLocker locker(&m_replyMutex);
		if (m_reply.contains(requestType))
			cancelRequest = m_reply.take(requestType);
		requestGeneration = ++m_requestGeneration[requestType];
	}
	cancelRequest.abort();
	const auto clearRequest = [this, requestType, requestGeneration]() {
		QMutexLocker locker(&m_replyMutex);
		if (m_requestGeneration.value(requestType) != requestGeneration || !m_reply.contains(requestType))
			return false;
		m_reply.remove(requestType);
		return true;
	};
	request.receiver(this)
		.timeout(PRISM_NET_REQUEST_TIMEOUT)
		.okResult([this, requestType, successFunction, failedFunction, clearRequest](const http::Reply &reply) mutable {
			QJsonParseError parseError{};
			const QJsonDocument document = QJsonDocument::fromJson(reply.data(), &parseError);
			if (!document.isObject()) {
				const FacebookCommon::RequestError error = handleApiErrorCode({requestType, parseError.errorString(), false, QNetworkReply::NoError, reply.data(), reply.statusCode()});
				pls_async_call_mt(this, [clearRequest, failedFunction, error]() {
					if (!clearRequest())
						return;
					if (failedFunction)
						failedFunction(error);
				});
				return;
			}
			const QJsonObject object = document.object();
			pls_async_call_mt(this, [clearRequest, successFunction, object]() {
				if (!clearRequest())
					return;
				if (successFunction)
					successFunction(object);
			});
		})
		.failResult([this, requestType, failedFunction, clearRequest](const http::Reply &reply) mutable {
			if (reply.isAborted())
				return;
			const FacebookCommon::RequestError error = handleApiErrorCode({requestType, reply.errors(), reply.isTimeout(), reply.error(), reply.data(), reply.statusCode()});
			pls_async_call_mt(this, [clearRequest, failedFunction, error]() {
				if (!clearRequest())
					return;
				if (failedFunction)
					failedFunction(error);
			});
		});
	{
		QMutexLocker locker(&m_replyMutex);
		m_reply.insert(requestType, request);
	}
	http::request(request);
}

void PLSAPIFacebook::checkPermission(FacebookCommon::PLSAPI requestType, const QString &accessToken, QStringList permissionList, PermissionCallback callback)
{
	permissionList.removeDuplicates();
	permissionList.removeAll(QString{});
	QVariantMap params;
	params.insert(QStringLiteral("access_token"), accessToken);
	http::Request request(http::NoDefaultRequestHeaders);
	request.method(http::Method::Get).url(getFaceboolURL(QStringLiteral("me/permissions"))).urlParams(params);
	startRequestApi(
		requestType, request,
		[requestType, permissionList = std::move(permissionList), callback](const QJsonObject &root) mutable {
			QSet<QString> granted;
			QStringList grantedPermissions;
			for (const QJsonValue &value : root.value(QStringLiteral("data")).toArray()) {
				const QJsonObject permission = value.toObject();
				if (permission.value(QStringLiteral("status")).toString().trimmed().compare(QStringLiteral("granted"), Qt::CaseInsensitive) != 0)
					continue;
				const QString name = permission.value(QStringLiteral("permission")).toString().trimmed();
				granted.insert(name);
				grantedPermissions.append(name);
			}
			QStringList missing;
			for (const QString &permission : permissionList) {
				if (!granted.contains(permission.trimmed()))
					missing.append(permission);
			}
			PLS_INFO(MODULE_PlatformService, "PLSAPIFacebook::checkPermission requested=%s granted=%s missing=%s", permissionList.join(QChar(',')).toUtf8().constData(),
				 grantedPermissions.join(QChar(',')).toUtf8().constData(), missing.join(QChar(',')).toUtf8().constData());
			if (callback)
				callback(missing.isEmpty(), missing, {requestType, missing.join(QStringLiteral(",")), false, QNetworkReply::NoError, {}, 0});
		},
		[callback](const FacebookCommon::RequestError &error) mutable {
			if (callback)
				callback(false, {}, error);
		});
}

void PLSAPIFacebook::exchangeCode(const QString &code, const QString &redirectUri, ExchangeCodeCallback callback)
{
	if (CHANNEL_FACEBOOK_CLIENT_ID.isEmpty() || CHANNEL_FACEBOOK_SECRET.isEmpty()) {
		if (callback)
			callback(false, {}, {FacebookCommon::PLSAPIExchangeCode, QObject::tr("Configure the Facebook OAuth client ID and secret."), false, QNetworkReply::AuthenticationRequiredError, {}, 0});
		return;
	}
	if (code.trimmed().isEmpty() || redirectUri.trimmed().isEmpty()) {
		if (callback)
			callback(false, {}, {FacebookCommon::PLSAPIExchangeCode, QStringLiteral("Facebook OAuth code or redirect URI is empty."), false, QNetworkReply::NoError, {}, 0});
		return;
	}

	QVariantMap params;
	params.insert(HTTP_CLIENT_ID, CHANNEL_FACEBOOK_CLIENT_ID);
	params.insert(HTTP_CLIENT_SECRET, CHANNEL_FACEBOOK_SECRET);
	params.insert(QStringLiteral("code"), code);
	params.insert(QStringLiteral("redirect_uri"), redirectUri);
	params.insert(QStringLiteral("grant_type"), QStringLiteral("authorization_code"));
	http::Request request(http::NoDefaultRequestHeaders);
	const QString url = FACEBOOK_AUTH_TOKEN_URL;
	request.method(http::Method::Post).url(url).form(params).contentType(QStringLiteral("application/x-www-form-urlencoded")).withLog(url, http::KrResponseBodyLog::Omit);
	startRequestApi(
		FacebookCommon::PLSAPIExchangeCode, request,
		[callback](const QJsonObject &root) mutable {
			const QString accessToken = root.value(QStringLiteral("access_token")).toString();
			if (accessToken.isEmpty()) {
				if (callback)
					callback(false, {}, {FacebookCommon::PLSAPIExchangeCode, QStringLiteral("Facebook token response has no access token."), false, QNetworkReply::NoError, {}, 0});
				return;
			}
			if (callback)
				callback(true, accessToken, {});
		},
		[callback](const FacebookCommon::RequestError &error) mutable {
			if (callback)
				callback(false, {}, error);
		});
}

void PLSAPIFacebook::getLongLiveUserAccessToken(const QString &accessToken, GetLongAccessTokenCallback callback)
{
	if (CHANNEL_FACEBOOK_CLIENT_ID.isEmpty() || CHANNEL_FACEBOOK_SECRET.isEmpty()) {
		if (callback)
			callback(false, {}, {FacebookCommon::PLSAPIGetLongLiveUserAccessToken, QObject::tr("Configure the Facebook OAuth client ID and secret."), false, QNetworkReply::AuthenticationRequiredError, {}, 0});
		return;
	}
	if (accessToken.trimmed().isEmpty()) {
		if (callback)
			callback(false, {}, {FacebookCommon::PLSAPIGetLongLiveUserAccessToken, QStringLiteral("Facebook access token is empty."), false, QNetworkReply::NoError, {}, 0});
		return;
	}

	QVariantMap params;
	params.insert(HTTP_CLIENT_ID, CHANNEL_FACEBOOK_CLIENT_ID);
	params.insert(HTTP_CLIENT_SECRET, CHANNEL_FACEBOOK_SECRET);
	params.insert("grant_type", "fb_exchange_token");
	params.insert("fb_exchange_token", accessToken);
	const QString url = FACEBOOK_AUTH_TOKEN_URL;
	http::Request request(http::NoDefaultRequestHeaders);
	request.url(url).urlParams(params);
	startRequestApi(
		FacebookCommon::PLSAPIGetLongLiveUserAccessToken, request,
		[callback](const QJsonObject &root) mutable {
			QString accessToken = root.value("access_token").toString();
			if (accessToken.isEmpty()) {
				if (callback)
					callback(false, {},
						 {FacebookCommon::PLSAPIGetLongLiveUserAccessToken,
						  QStringLiteral("Facebook long-lived access token response has no access token."),
						  false,
						  QNetworkReply::NoError,
						  {},
						  0});
				return;
			}
			if (callback)
				callback(true, accessToken, {});
		},
		[callback](const FacebookCommon::RequestError &error) mutable {
			if (callback)
				callback(false, {}, error);
		});
}

void PLSAPIFacebook::getUserInfo(const QString &accessToken, GetUserInfoCallback callback)
{
	if (accessToken.trimmed().isEmpty()) {
		if (callback)
			callback(false, {}, {}, {FacebookCommon::PLSAPIGetUserInfo, QStringLiteral("Facebook access token is empty."), false, QNetworkReply::NoError, {}, 0});
		return;
	}
	QString url = getFaceboolURL(QStringLiteral("me"));
	QVariantMap params;
	params.insert(QStringLiteral("access_token"), accessToken);
	params.insert(QStringLiteral("fields"), QStringLiteral("id,name"));
	http::Request request(http::NoDefaultRequestHeaders);
	request.method(http::Method::Get);
	request.url(url).urlParams(params);
	startRequestApi(
		FacebookCommon::PLSAPIGetUserInfo, request,
		[callback](const QJsonObject &root) mutable {
			const QString userId = root.value(QStringLiteral("id")).toString().trimmed();
			if (userId.isEmpty()) {
				if (callback)
					callback(false, {}, {}, {FacebookCommon::PLSAPIGetUserInfo, QStringLiteral("Facebook user info response has no id."), false, QNetworkReply::NoError, {}, 0});
				return;
			}
			if (callback)
				callback(true, root.value(QStringLiteral("name")).toString().trimmed(), userId, {});
		},
		[callback](const FacebookCommon::RequestError &error) mutable {
			if (callback)
				callback(false, {}, {}, error);
		});
}

void PLSAPIFacebook::getMyPageListRequest(const QString &accessToken, GetMyPageListCallback callback)
{
	if (!callback)
		return;
	if (accessToken.trimmed().isEmpty()) {
		callback(PageListResult::Failed, {}, {FacebookCommon::PLSAPIGetMyPageListRequest, QStringLiteral("Facebook access token is empty."), false, QNetworkReply::NoError, {}, 0});
		return;
	}

	QVariantMap params;
	params.insert(QStringLiteral("access_token"), accessToken);
	params.insert(QStringLiteral("fields"), QStringLiteral("id,name,access_token"));
	http::Request request(http::NoDefaultRequestHeaders);
	request.method(http::Method::Get).url(getFaceboolURL(QStringLiteral("me/accounts"))).urlParams(params);
	getMyPageListBatch(request, {}, {}, std::move(callback));
}

void PLSAPIFacebook::getMyPageListBatch(const http::Request &request, QList<FacebookPageInfo> pages, QSet<QString> visited, GetMyPageListCallback callback)
{
	const bool firstRequest = visited.isEmpty();
	visited.insert(request.originalUrl().toString());
	startRequestApi(
		FacebookCommon::PLSAPIGetMyPageListRequest, request,
		[this, pages, visited, callback, firstRequest](const QJsonObject &root) mutable {
			const QJsonArray data = root.value(QStringLiteral("data")).toArray();
			if (!root.value(QStringLiteral("data")).isArray() || std::any_of(data.cbegin(), data.cend(), [](const QJsonValue &value) {
				    return !value.isObject() || value.toObject().value(QStringLiteral("id")).toString().trimmed().isEmpty() ||
					   value.toObject().value(QStringLiteral("access_token")).toString().trimmed().isEmpty();
			    })) {
				callback(firstRequest ? PageListResult::Failed : PageListResult::Partial, pages,
					 {FacebookCommon::PLSAPIGetMyPageListRequest, QStringLiteral("Facebook Page list data is invalid."), false, QNetworkReply::NoError, {}, 0});
				return;
			}
			for (const QJsonValue &value : data) {
				const FacebookPageInfo page(value.toObject());
				const auto existing = std::find_if(pages.begin(), pages.end(), [&page](const auto &item) { return item.id == page.id; });
				if (existing == pages.end())
					pages.append(page);
				else
					*existing = page;
			}
			const QJsonValue paging = root.value(QStringLiteral("paging"));
			const QJsonValue nextValue = paging.toObject().value(QStringLiteral("next"));
			const bool validPaging = (paging.isUndefined() || paging.isNull() || paging.isObject()) && (nextValue.isUndefined() || nextValue.isNull() || nextValue.isString());
			if (!validPaging) {
				callback(PageListResult::Partial, pages,
					 {FacebookCommon::PLSAPIGetMyPageListRequest, QStringLiteral("Facebook Page list pagination is invalid."), false, QNetworkReply::NoError, {}, 0});
				return;
			}
			const QString next = nextValue.toString();
			if (next.isEmpty()) {
				PLS_INFO(MODULE_PlatformService, "get my page count is %lld", static_cast<long long>(pages.size()));
				callback(PageListResult::Complete, pages, {});
				return;
			}
			const QUrl nextUrl(next);
			if (!nextUrl.isValid() || visited.contains(nextUrl.toString())) {
				callback(PageListResult::Partial, pages,
					 {FacebookCommon::PLSAPIGetMyPageListRequest, QStringLiteral("Facebook Page list pagination is invalid or repeated."), false, QNetworkReply::NoError, {}, 0});
				return;
			}
			http::Request nextRequest(http::NoDefaultRequestHeaders);
			nextRequest.method(http::Method::Get).url(nextUrl);
			getMyPageListBatch(nextRequest, std::move(pages), visited, std::move(callback));
		},
		[pages, callback, firstRequest](const FacebookCommon::RequestError &error) { callback(firstRequest ? PageListResult::Failed : PageListResult::Partial, pages, error); });
}

void PLSAPIFacebook::startLiving(FacebookCommon::PLSAPI requestType, const QString &itemId, const QString &privacy, const QString &accessToken, const FacebookLiveInfoData &infoData,
				 const StartLivingCallback &callback)
{
	const QString url = getFaceboolURL(itemId + QStringLiteral("/live_videos"));
	QVariantMap params;
	params.insert(QStringLiteral("status"), QStringLiteral("LIVE_NOW"));
	params.insert(QStringLiteral("title"), infoData.title);
	params.insert(QStringLiteral("description"), infoData.description);
	params.insert(QStringLiteral("privacy"), privacy);
	params.insert(QStringLiteral("access_token"), accessToken);
	params.insert(QStringLiteral("fields"), QStringLiteral("embed_html,secure_stream_url,video"));

	http::Request request(http::NoDefaultRequestHeaders);
	request.form(params);
	request.url(url).method(http::Method::Post);
	request.contentType(QStringLiteral("application/x-www-form-urlencoded"));

	PLS_INFO(MODULE_PlatformService, "PLSAPIFacebook::startLiving request type=%s", getApiName(requestType));

	startRequestApi(
		requestType, request,
		[callback](const QJsonObject &root) mutable {
			const QString streamUrl = root.value(QStringLiteral("secure_stream_url")).toString();
			const QString liveId = root.value(QStringLiteral("id")).toString();
			const QString videoId = root.value(QStringLiteral("video")).toObject().value(QStringLiteral("id")).toString();
			const QString shareLink = facebookShareLink(root);
			PLS_INFO(MODULE_PlatformService, "PLSAPIFacebook::startLiving success liveId=%s, videoId=%s", liveId.toUtf8().constData(), videoId.toUtf8().constData());
			if (callback)
				callback(true, streamUrl, liveId, videoId, shareLink, {});
		},
		[callback](const FacebookCommon::RequestError &error) {
			if (callback)
				callback(false, {}, {}, {}, {}, error);
		});
}

void PLSAPIFacebook::getLiveVideoTitleDesRequest(const QString &liveVideoId, const QString &accessToken, const GetLiveVideoTitleDesCallback &callback)
{
	const QString url = getFaceboolURL(liveVideoId);
	QVariantMap params;
	params.insert(QStringLiteral("access_token"), accessToken);
	params.insert(QStringLiteral("fields"), QStringLiteral("title,description"));
	http::Request request(http::NoDefaultRequestHeaders);
	request.method(http::Method::Get).url(url).urlParams(params);
	startRequestApi(
		FacebookCommon::PLSAPIGetLiveVideoTitleDescRequest, request,
		[callback](const QJsonObject &root) {
			const QString title = root.value(QStringLiteral("title")).toString();
			const QString description = root.value(QStringLiteral("description")).toString();
			if (callback)
				callback(true, title, description, {});
		},
		[callback](const FacebookCommon::RequestError &error) {
			if (callback)
				callback(false, {}, {}, error);
		});
}

void PLSAPIFacebook::getTimelinePrivacyRequest(const QString &videoId, const QString &accessToken, const TimelinePrivacyFunction &callback)
{
	const QString url = getFaceboolURL(videoId);
	QVariantMap params;
	params.insert(QStringLiteral("access_token"), accessToken);
	params.insert(QStringLiteral("fields"), QStringLiteral("privacy"));
	http::Request request(http::NoDefaultRequestHeaders);
	request.method(http::Method::Get).url(url).urlParams(params);
	startRequestApi(
		FacebookCommon::PLSAPIGetLiveVideoPrivacyRequest, request,
		[callback](const QJsonObject &root) {
			QString privacyId = TimelineSelfId;
			const QJsonObject privacyObject = root.value(QStringLiteral("privacy")).toObject();
			const QString privacyValue = privacyObject.value(QStringLiteral("value")).toString();
			if (privacyValue == QStringLiteral("ALL_FRIENDS"))
				privacyId = TimelineFriendsId;
			else if (privacyValue == QStringLiteral("EVERYONE"))
				privacyId = TimelinePublicId;
			if (callback)
				callback(true, privacyId, {});
		},
		[callback](const FacebookCommon::RequestError &error) {
			if (callback)
				callback(false, {}, error);
		});
}

void PLSAPIFacebook::updateFacebookLiving(const QString &accessToken, const FacebookLiveInfoData &infoData, SimpleCallback callback)
{
	const QString liveId = infoData.liveId.isEmpty() ? infoData.videoId : infoData.liveId;
	if (liveId.isEmpty()) {
		if (callback)
			callback(false, {FacebookCommon::PLSAPIUpdateFacebookLiving, QStringLiteral("Facebook live ID is empty"), false, QNetworkReply::NoError, {}, 0});
		return;
	}
	QVariantMap parameters{{QStringLiteral("access_token"), accessToken},
			       {QStringLiteral("title"), infoData.title},
			       {QStringLiteral("description"), infoData.description}};
	if (infoData.isTimeline())
		parameters.insert(QStringLiteral("privacy"), infoData.secondObjectId);
	http::Request request(http::NoDefaultRequestHeaders);
	request.form(parameters);
	request.url(getFaceboolURL(liveId)).method(http::Method::Post);
	startRequestApi(
		FacebookCommon::PLSAPIUpdateFacebookLiving, request,
		[callback](const QJsonObject &) {
			if (callback)
				callback(true, {});
		},
		[callback](const FacebookCommon::RequestError &error) mutable {
			if (callback)
				callback(false, error);
		});
}

void PLSAPIFacebook::stopFacebookLiving(const QString &accessToken, const QString &videoId, SimpleCallback callback)
{
	if (videoId.isEmpty()) {
		if (callback)
			callback(false, {FacebookCommon::PLSAPIStopFacebookLiving, QStringLiteral("Video ID is empty"), false, QNetworkReply::NoError, {}, 0});
		return;
	}
	QVariantMap parameters{{QStringLiteral("access_token"), accessToken}, {QStringLiteral("end_live_video"), QStringLiteral("true")}};
	http::Request request(http::NoDefaultRequestHeaders);
	request.form(parameters);
	request.url(getFaceboolURL(videoId)).method(http::Method::Post);
	startRequestApi(
		FacebookCommon::PLSAPIStopFacebookLiving, request,
		[callback](const QJsonObject &) {
			if (callback)
				callback(true, {});
		},
		[callback](const FacebookCommon::RequestError &error) mutable {
			if (callback)
				callback(false, error);
		});
}

} // namespace pls
