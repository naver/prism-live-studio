/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef ENUMS_H
#define ENUMS_H

#include <qobject.h>

#include "Enums_c.h"
#include "libprism-globals.h"

namespace pls {
Q_NAMESPACE_EXPORT(LIBPRISM_API)

enum class IID {
	StartupExecutor = PLS_IID_StartupExecutor,
	ChannelDashboard = PLS_IID_ChannelDashboard,
	LiveChannel = PLS_IID_LiveChannel,
	LivePlatform = PLS_IID_LivePlatform,
	SideBar = PLS_IID_SideBar,
	SideBarButton = PLS_IID_SideBarButton,
	OutputSettingGuide = PLS_IID_OutputSettingGuide,
	UpgradeNotice = PLS_IID_UpgradeNotice,
	PrismInfo = PLS_IID_PrismInfo,
	PrismInfoButtonBadge = PLS_IID_PrismInfoButtonBadge,
	PrismInfoMenuItems = PLS_IID_PrismInfoMenuItems,
	OBSBasicAPI = PLS_IID_OBSBasicAPI,
	OBSThemeAPI = PLS_IID_OBSThemeAPI,
	OBSAppAPI = PLS_IID_OBSAppAPI,
};

enum class StartupExecutorIndex {
	Notice,
	Upgrade,
};

enum class SideBarButtonPosition {
	Top,
	Bottom,
};

enum class SideBarButtonIndex {
	UserInfo,
	ChannelDashboard,
	DualOutput,
	Separator1 = 5,
	SceneTemplate,
	BackgroundTemplate,
	Separator2 = 9,
	Sticker = 11,
	AudioVisualizer,
	Separator3,
	Separator4 = 18,
	PRISMInfo = 20,
};

enum class PrismInfoButtonBadgeId {
	UpgradeAndNotice,
};

enum class PrismInfoMenuItemId {
	UserGuide,
	PrismFAQ,
	ContactUs,
	NoticesAndUpdates,
	PrismWebsite,
	PrismDiscord,
	PrismPolicy,
	OpenSourceLicense,
	ProgramInfo,
};

enum class PlatformId {
	YouTube,
	Twitch,
	Facebook,
	CustomRtmp,
	Band,
	Soop = 5,
	Chzzk = 6,
	Kick = 9,
};
Q_ENUM_NS(PlatformId)
}

#endif // ENUMS_H
