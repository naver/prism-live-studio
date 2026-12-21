/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef FACEBOOKCOMMON_H
#define FACEBOOKCOMMON_H

#include <QByteArray>
#include <QJsonObject>
#include <QNetworkReply>
#include <QObject>
#include <QPair>
#include <QString>
#include <QUrl>
#include <pls-net-url.hpp>

namespace pls {

inline bool facebookPlatformConfigured()
{
	if (CHANNEL_FACEBOOK_CLIENT_ID.isEmpty() || CHANNEL_FACEBOOK_SECRET.isEmpty())
		return false;
	for (const auto &endpoint : {CHANNEL_FACEBOOK_LOGIN_URL, FACEBOOK_GRAPHA_DOMAIN, FACEBOOK_AUTH_TOKEN_URL}) {
		if (pls::platform_url::configured(endpoint).isEmpty())
			return false;
	}
	return true;
}

constexpr auto timeline_living_permission = "publish_video";
constexpr auto group_living_permission = "publish_to_groups";
constexpr auto pages_manage_posts_permission = "pages_manage_posts";
constexpr auto pages_read_engagement_permission = "pages_read_engagement";
constexpr auto business_management_permission = "business_management";
constexpr auto pages_read_user_content_permission = "pages_read_user_content";
constexpr auto page_show_list_permission = "pages_show_list";
constexpr auto PublicObjectId = "public";
constexpr auto PageObjectId = "page";
constexpr auto TimelinePublicId = "{value:'EVERYONE'}";
constexpr auto TimelineFriendsId = "{value:'ALL_FRIENDS'}";
constexpr auto TimelineSelfId = "{value:'SELF'}";

QString moduleText(const char *key, const char *fallback);
QPair<QString, QString> splitFacebookStreamUrl(const QString &streamUrl);

struct FacebookPageInfo {
	explicit FacebookPageInfo(const QJsonObject &json)
		: id(json.value(QStringLiteral("id")).toString().trimmed()),
		  name(json.value(QStringLiteral("name")).toString().trimmed()),
		  accessToken(json.value(QStringLiteral("access_token")).toString())
	{
	}

	QString id;
	QString name;
	QString accessToken;
};

QString facebookTimelineObjectFlags();
QString facebookPageObjectFlags();
QString facebookPageComboxDefaultText();
QString facebookTimelinePublicName();
QString facebookTimelineFriendsName();
QString facebookTimelineSelfName();

#define TimelineObjectFlags ::pls::facebookTimelineObjectFlags()
#define PageObjectFlags ::pls::facebookPageObjectFlags()
#define PAGE_COMBOX_DEFAULT_TEXT ::pls::facebookPageComboxDefaultText()
#define TimelinePublicName ::pls::facebookTimelinePublicName()
#define TimelineFriendsName ::pls::facebookTimelineFriendsName()
#define TimelineSelfName ::pls::facebookTimelineSelfName()

class FacebookCommon {
	Q_GADGET

public:
	static bool isLiving();

	struct FacebookLiveInfoData {
		QString firstObjectId = PublicObjectId;
		QString firstObjectName = TimelineObjectFlags;
		QString secondObjectName = TimelinePublicName;
		QString secondObjectId = TimelinePublicId;
		QString liveId;
		QString videoId;
		QString shareLink;
		QString title;
		QString description;
		QString streamUrl;
		QString streamKey;

		bool isTimeline() const { return firstObjectId == PublicObjectId; }
		bool isPage() const { return firstObjectId == PageObjectId; }
		bool isTimelinePublic() const { return isTimeline() && secondObjectId == TimelinePublicId; }
		bool isTimelineFriend() const { return isTimeline() && secondObjectId == TimelineFriendsId; }
		bool isTimelinePrivate() const { return isTimeline() && secondObjectId == TimelineSelfId; }
		QString getFirstObjectName() const
		{
			if (isTimeline())
				return TimelineObjectFlags;
			if (isPage())
				return PageObjectFlags;
			return {};
		}
		QString getTimelineSecondObjectName() const
		{
			if (isTimelineFriend())
				return TimelineFriendsName;
			if (isTimelinePrivate())
				return TimelineSelfName;
			if (isTimelinePublic())
				return TimelinePublicName;
			return {};
		}
	};

	enum PLSAPI {
		PLSAPIGetLongLiveUserAccessToken,
		PLSAPIGetUserInfo,
		PLSAPIGetUserIdByToken,
		PLSAPIGetMyGroupListRequest,
		PLSAPIGetMyPageListRequest,
		PLSAPIGetMyGameListRequest,
		PLSAPICheckMyGroupListPermission,
		PLSAPICheckMyPageListPermission,
		PLSAPICheckTimelineLivingPermission,
		PLSAPICheckGroupLivingPermission,
		PLSAPICheckGroupGetInfoPermission,
		PLSAPICheckPageLivingPermission,
		PLSAPICheckPageGetInfoPermission,
		PLSAPIStartTimelineLiving,
		PLSAPIStartGroupLiving,
		PLSAPIStartPageLiving,
		PLSAPIGetFacebookItemUserInfo,
		PLSAPIGetLiveVideoStatisticRequest,
		PLSAPIGetLiveVideoTitleDescRequest,
		PLSAPIGetLiveVideoPrivacyRequest,
		PLSAPIUpdateFacebookLiving,
		PLSAPIStopFacebookLiving,
		PLSAPIExchangeCode,
	};
	Q_ENUM(PLSAPI)

	enum class PLSAPIFacebookType {
		PLSFacebookSuccess,
		PLSFacebookFailed,
		PLSFacebookNotObject,
		PLSFacebookDeclined,
		PLSFacebookGranted,
		PLSFacebookInvalidAccessToken,
		PLSFacebookObjectDontExist,
		PLSRequestPermissionReject,
		PLSLivingPermissionReject,
		PLSLivingPermissionCancelPermission,
		PLSUpdateLivingPermissionReject,
		PLSUpdateLiveInfoFailed,
		PLSFacebookNetworkError,
		PLSFacebookDeclined_60Days,
		PLSFacebookDeclined_100Followers,
	};

	static QString handleRequestFunctionType(PLSAPIFacebookType type);

	struct RequestError {
		PLSAPI requestType;
		QString message;
		bool isTimeout = false;
		QNetworkReply::NetworkError error = QNetworkReply::NetworkError::NoError;
		QByteArray data;
		int statusCode;
		PLSAPIFacebookType apiType = PLSAPIFacebookType::PLSFacebookFailed;
	};
};

#define FACEBOOK_API_ERROR_USER_TOO_MANY_CALLS 17
#define FACEBOOK_API_ERROR_PAGE_USER_TOKEN_LIMIT 32
#define FACEBOOK_API_ERROR_APPLICATION_LIMIT_REACHED 341
#define FACEBOOK_API_ERROR_CALLS_EXCEEDED_RATE_LIMIT 613
#define FACEBOOK_API_ERROR_PAGE_ACCESS_TOKEN_LIMIT 80001

using FacebookLiveInfoData = FacebookCommon::FacebookLiveInfoData;

} // namespace pls

#define FACEBOOK_ACCESS_TOKEN_KEY QStringLiteral("accessToken")
#define FACEBOOK_PROFILE_ID_KEY QStringLiteral("profileId")
#define FACEBOOK_MAIN_CHANNEL_ID QStringLiteral("facebook_main")

#endif // FACEBOOKCOMMON_H
