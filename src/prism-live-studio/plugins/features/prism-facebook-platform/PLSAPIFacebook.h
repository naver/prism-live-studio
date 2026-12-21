/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSAPIFACEBOOK_H
#define PLSAPIFACEBOOK_H

#include "FacebookCommon.h"

#include <functional>
#include <QHash>
#include <QList>
#include <QJsonObject>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <libhttp-client.h>

namespace pls {

class PLSAPIFacebook : public QObject {
	Q_OBJECT
public:
	explicit PLSAPIFacebook(QObject *parent = nullptr);
	~PLSAPIFacebook() override;
	static PLSAPIFacebook *instance();

	using GetLongAccessTokenCallback = std::function<void(bool success, const QString &accessToken, const FacebookCommon::RequestError &error)>;
	using ExchangeCodeCallback = std::function<void(bool success, const QString &accessToken, const FacebookCommon::RequestError &error)>;
	using GetUserInfoCallback = std::function<void(bool success, const QString &name, const QString &userId, const FacebookCommon::RequestError &error)>;
	enum class PageListResult { Complete, Partial, Failed };
	using GetMyPageListCallback = std::function<void(PageListResult result, const QList<FacebookPageInfo> &pages, const FacebookCommon::RequestError &error)>;
	using GetLiveVideoTitleDesCallback = std::function<void(bool success, const QString &title, const QString &description, const FacebookCommon::RequestError &error)>;
	using TimelinePrivacyFunction = std::function<void(bool success, const QString &privacyId, const FacebookCommon::RequestError &error)>;
	using StartLivingCallback = std::function<void(bool success, const QString &streamUrl, const QString &liveId, const QString &videoId, const QString &shareLink,
											 const FacebookCommon::RequestError &error)>;
	using SimpleCallback = std::function<void(bool success, const FacebookCommon::RequestError &error)>;
	using PermissionCallback = std::function<void(bool granted, const QStringList &missingPermissionList, const FacebookCommon::RequestError &error)>;
	void checkPermission(FacebookCommon::PLSAPI requestType, const QString &accessToken, QStringList permissionList, PermissionCallback callback);

	void exchangeCode(const QString &code, const QString &redirectUri, ExchangeCodeCallback callback);
	void getLongLiveUserAccessToken(const QString &accessToken, GetLongAccessTokenCallback callback);
	void getUserInfo(const QString &accessToken, GetUserInfoCallback callback);
	void getMyPageListRequest(const QString &accessToken, GetMyPageListCallback callback);
	void getLiveVideoTitleDesRequest(const QString &liveVideoId, const QString &accessToken, const GetLiveVideoTitleDesCallback &callback);
	void getTimelinePrivacyRequest(const QString &videoId, const QString &accessToken, const TimelinePrivacyFunction &callback);

	// Create live video broadcast (POST /{target_id}/live_videos), using the
	// explicit request type, target, token, and privacy values from the legacy Facebook flow.
	void startLiving(FacebookCommon::PLSAPI requestType, const QString &itemId, const QString &privacy, const QString &accessToken, const FacebookLiveInfoData &infoData,
			const StartLivingCallback &callback);

	// Update live video details (POST /{video_id})
	void updateFacebookLiving(const QString &accessToken, const FacebookLiveInfoData &infoData, SimpleCallback callback);

	// End live video (POST /{video_id} with end_live_video=true)
	void stopFacebookLiving(const QString &accessToken, const QString &videoId, SimpleCallback callback);

private:
	using MyRequestSuccessFunction = std::function<void(const QJsonObject &)>;
	using MyRequestTypeFunction = std::function<void(const FacebookCommon::RequestError &)>;

	FacebookCommon::RequestError handleApiErrorCode(const FacebookCommon::RequestError &requestError) const;
	static QString getFaceboolURL(const QString &endpoint);
	const char *getApiName(FacebookCommon::PLSAPI requestType) const;
	void startRequestApi(FacebookCommon::PLSAPI requestType, const http::Request &request, const MyRequestSuccessFunction &successFunction,
				    const MyRequestTypeFunction &failedFunction);

	void getMyPageListBatch(const http::Request &request, QList<FacebookPageInfo> pages, QSet<QString> visited, GetMyPageListCallback callback);

	QHash<FacebookCommon::PLSAPI, http::Request> m_reply;
	QHash<FacebookCommon::PLSAPI, quint64> m_requestGeneration;
	QMutex m_replyMutex;
};

} // namespace pls

#define PLSFaceBookRquest pls::PLSAPIFacebook::instance()

#endif // PLSAPIFACEBOOK_H
