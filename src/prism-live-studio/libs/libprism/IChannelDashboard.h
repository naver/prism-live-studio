/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef ICHANNELDASHBOARD_H
#define ICHANNELDASHBOARD_H

#include <memory>
#include <QList>
#include <QString>

#include "IInterface.h"
#include "ILivePlatform.h"
#include "InstanceManager.h"

class QWidget;

namespace pls {
enum class SaveMode {
	Deferred,
	Immediate,
};

enum class TokenExpiredSource { StreamStatus, RefreshChannel, ClickGoLive, EditLiveInfo, LoginChannel, Other };

struct IChannelDashboard;
using IChannelDashboardPtr = std::shared_ptr<IChannelDashboard>;
using IChannelDashboards = QList<IChannelDashboardPtr>;

struct IChannelDashboard : public IInterface {
	ENABLE_SHARED_FROM_THIS(IChannelDashboard)

	struct ChannelUiData {
		PlatformId platformId;
		QString channelId;
		bool visible = false;
		bool active = false;
		DualOutput dualOutput = Horizontal;
	};

	struct UiData {
		QList<ChannelUiData> channels;
	};

	enum class ChannelScope {
		/// Session channels in Loading or Live state.
		Living,
		/// All channels participating in this session, including failed, stopped and ended channels.
		All,
	};

	enum class UpdateReason {
		Restore,
		Login,
		Refresh,
		CustomMutation,
		Disconnect,
	};

	~IChannelDashboard() override = default;

	inline static constexpr char CHANNEL_DOCK_TITLE[] = "Channels";

	IID iid() const override { return IID::ChannelDashboard; }

	// Returns whether the load request was accepted; startup UI creation may be deferred.
	virtual bool loadUI() = 0;
	virtual void unloadUI() = 0;
	// Reports actual UI creation and completed platform initialization, respectively.
	virtual bool isUiLoaded() const = 0;
	virtual bool isReady() const = 0;
	virtual bool handlePlatformTokenExpired(PlatformId platformId, TokenExpiredSource source, QWidget *parent = nullptr) = 0;
	[[deprecated("Use activeChannelsV2 with an explicit scope")]]
	virtual ILiveChannels activeChannels(bool displayed = false, pls::DualOutput ouput = pls::DualOutput::All) const = 0;
	virtual pls::DualOutput getDualOutput(const QString &channelUuid) const = 0;
	virtual bool isPlatformConnected(PlatformId platformId) const = 0;
	virtual void storePlatformState(PlatformId platformId, const PlatformState &state) = 0;
	virtual void setDashboardVisible(bool visible, bool focus = false) = 0;
	virtual bool isDashboardVisible() const = 0;
	virtual void toggleVisible() = 0;
	virtual bool hasChannelView() const = 0;
	virtual void handleAppLogout() = 0;
	virtual bool isExclusivePlatformSelect() const = 0;
	virtual void showSimpleError(QWidget *parent, const QString &message) const = 0;

	virtual void updateChannelUI(const ILiveChannelPtr &channel) = 0;
	virtual pls::ILivePlatforms appliedDashboardPlatforms() const = 0;
	/// The native OBS stream has no per-dashboard channel association.
	virtual ILiveChannels activeChannelsV2(ChannelScope scope, pls::DualOutput output = pls::DualOutput::All) const = 0;
	virtual bool refreshPlatformConnection(PlatformId) { return false; }
	virtual bool invalidatePlatformConnection(PlatformId) { return false; }
};

inline bool hasChannelView()
{
	const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard);
	return dashboard && dashboard->hasChannelView();
}

}

#endif // ICHANNELDASHBOARD_H
