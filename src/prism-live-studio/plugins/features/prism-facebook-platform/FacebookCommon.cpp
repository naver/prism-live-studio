/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <FrontendStreamingState.h>
#include "FacebookCommon.h"

#include <libprism.h>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <QStringList>

namespace pls {

QString moduleText(const char *key, const char *fallback)
{
	const char *value = obs_module_text(key);
	return value ? QString::fromUtf8(value) : fallback;
}

QPair<QString, QString> splitFacebookStreamUrl(const QString &streamUrl)
{
	QStringList urlParts = streamUrl.split(QStringLiteral("/"));
	if (urlParts.isEmpty())
		return {streamUrl, {}};

	const QString streamKey = urlParts.takeLast();
	return {urlParts.join(QStringLiteral("/")), streamKey};
}

QString facebookTimelineObjectFlags()
{
	return moduleText("facebook.channel.type.timeline", "Timeline");
}

QString facebookPageObjectFlags()
{
	return moduleText("facebook.channel.type.page", "Page");
}

QString facebookPageComboxDefaultText()
{
	return moduleText("facebook.liveinfo.Select.Page", "Select page");
}

QString facebookTimelinePublicName()
{
	return moduleText("facebook.privacy.type.all", "Public");
}

QString facebookTimelineFriendsName()
{
	return moduleText("facebook.privacy.type.all.friends", "Friends");
}

QString facebookTimelineSelfName()
{
	return moduleText("facebook.privacy.type.self", "Only me");
}

bool FacebookCommon::isLiving()
{
	return frontendStreamingEvent() == OBS_FRONTEND_EVENT_STREAMING_STARTED;
}

QString FacebookCommon::handleRequestFunctionType(FacebookCommon::PLSAPIFacebookType type)
{
	switch (type) {
	case PLSAPIFacebookType::PLSFacebookInvalidAccessToken:
		return moduleText("facebook.liveinfo.login.token.expired", "Your Facebook channel authentication has expired. Please reconnect your channel.");
	case PLSAPIFacebookType::PLSRequestPermissionReject:
		return moduleText("facebook.liveinfo.request.permission.refused", "You can no longer broadcast to this channel as you do not have permission. Please check the Facebook service page.");
	case PLSAPIFacebookType::PLSLivingPermissionCancelPermission:
		return moduleText("facebook.liveinfo.request.permission.cancel",
				  "Facebook Live permission was not granted.\nTo use Facebook Live, please allow permission on the Facebook page, then try again.");
	case PLSAPIFacebookType::PLSLivingPermissionReject:
		return moduleText("facebook.liveinfo.living.permission.refused",
				  "Required permissions for Facebook streaming are missing. Reconnect your Facebook channel and allow the required permissions, or check your timeline/page permissions, then try again.");
	case PLSAPIFacebookType::PLSUpdateLiveInfoFailed:
		return moduleText("LiveInfo.live.common.error", "Failed to update the live information.");
	case PLSAPIFacebookType::PLSUpdateLivingPermissionReject:
		return moduleText("facebook.living.no.living.permissions", "Failed to update live information. Add PRISM via Facebook app and website settings, and try again.");
	case PLSAPIFacebookType::PLSFacebookNetworkError:
		return moduleText("facebook.network.error", "A network error occurred while communicating with Facebook.");
	case PLSAPIFacebookType::PLSFacebookDeclined_60Days:
		return moduleText("facebook.living.permissions.60Days", "You're not eligible to go live. Your profile needs to be at least 60 days old before you can go live on Facebook.");
	case PLSAPIFacebookType::PLSFacebookDeclined_100Followers:
		return moduleText("facebook.living.permissions.100Followers", "You're not eligible to go live. You need at least 100 followers before you can go live from your profile.");
	default:
		return {};
	}
}

} // namespace pls
