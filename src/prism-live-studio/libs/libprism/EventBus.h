/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef EVENTBUS_H
#define EVENTBUS_H

#include <qobject.h>
#include <QString>

#include "Enums.h"
#include "libprism-globals.h"

namespace pls {
class LIBPRISM_API EventBus : public QObject {
	Q_OBJECT

public:
	EventBus() = default;
	~EventBus() override = default;

signals:
	void syncServerUpdated(bool ok);


	// All platforms' refreshChannels() calls kicked off by one refresh round (e.g.
	// ChannelDashboard::initWithPlatforms) have all finished, success or failure.
	void channelRefreshCompleted();
	void chatCapabilityChanged();
	void platformConnectionChanged(pls::PlatformId platformId, bool connected);
	void channelActiveChanged(pls::PlatformId platformId, const QString &channelId, bool active);
	void liveChannelEnabledChanged(pls::PlatformId platformId, const QString &channelId, bool enabled);
	void dashboardUiLoadedChanged(bool loaded);
	void prismDocksReset();

	// Dashboard-managed live lifecycle. Receivers that freeze channel operations
	// must handle prismLivePreparing synchronously on the application thread.
	void prismLivePreparing();
	void prismLiveStartFailed(bool recovery = false);
	void prismLiveStarted(bool rehearsal = false, bool recovery = false);
	void prismLiveRehearsalSwitchedToLive();
	void prismLiveEnded();
	void remoteLiveEnded(pls::PlatformId platformId, const QString &channelId);
	void themeChanging();
	void themeChanged(const QString &name, bool dark);
};
}

LIBPRISM_API pls::EventBus *pls_event_bus();

#endif // EVENTBUS_H
