/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef CHANNELDASHBOARD_H
#define CHANNELDASHBOARD_H

#include <functional>
#include <memory>
#include <optional>

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>

#include <obs-frontend-api.h>

#include <ICustomRtmpPlatform.h>
#include <IChannelDashboard.h>

#include "ChannelDashboardState.h"
#include "DashboardStateStore.h"
#include "GlobalDockStateHelper.h"

class ChannelDashboardView;
class QDockWidget;
class QMainWindow;
class QWidget;

class ChannelDashboard final : public QObject, public pls::IChannelDashboard {
	Q_OBJECT

public:
	enum class RemoveUi {
		No,      // Skip synchronization with the runtime Dashboard UI.
		IfReady, // Synchronize the runtime Dashboard UI only when it is ready.
	};
	Q_ENUM(RemoveUi)
	enum class InitState {
		NotInitialized,
		ModelReady,
		InitializingPlatforms,
		Ready,
	};
	Q_ENUM(InitState)

public:
	explicit ChannelDashboard(QObject *parent = nullptr);
	~ChannelDashboard() override;

	bool loadUI() override;
	void unloadUI() override;
	bool isUiLoaded() const override;
	bool isReady() const override;
	bool handlePlatformTokenExpired(pls::PlatformId platformId, pls::TokenExpiredSource source, QWidget *parent = nullptr) override;
	bool hasChannelView() const override;
	[[deprecated("Use activeChannelsV2 with an explicit scope")]]
	pls::ILiveChannels activeChannels(bool displayed = false, pls::DualOutput ouput = pls::DualOutput::All) const override;
	pls::ILiveChannels activeChannelsV2(ChannelScope scope, pls::DualOutput output = pls::DualOutput::All) const override;
	pls::DualOutput getDualOutput(const QString &channelUuid) const override;
	bool isDualOutputEnabled() const;
	bool isPlatformConnected(pls::PlatformId platformId) const override;
	bool refreshPlatformConnection(pls::PlatformId platformId) override;
	bool invalidatePlatformConnection(pls::PlatformId platformId) override;
	void storePlatformState(pls::PlatformId platformId, const pls::PlatformState &data) override;
	void updateChannelUI(const pls::ILiveChannelPtr &channel) override;
	void setDashboardVisible(bool visible, bool focus = false) override;
	bool isDashboardVisible() const override;
	void toggleVisible() override;
	void handleAppLogout() override;
	bool isExclusivePlatformSelect() const override;

	void frontendReady(QMainWindow *mainWindow);
	void connectDualOutputProvider();
	bool updateDashboardContent();
	void refreshDashboardLiveState();
	void shutdownBestEffort();
	bool isExclusiveChannel(const pls::ILiveChannelPtr &channel) const;
	static QString platformDisplayName(const pls::ILiveChannelPtr &channel);
	void showSimpleError(QWidget *parent, const QString &message) const override;

private:
	friend class ChannelDashboardView;

	using UiData = pls::IChannelDashboard::UiData;

	struct ChannelKey {
		pls::PlatformId platformId;
		QString channelId;
	};
private:
	static void dashboardFrontendEventCallback(enum obs_frontend_event event, void *context);
	void assertMainThread() const;
	bool isModelReady() const;
	bool registerDockShell();
	void destroyDashboardContent();
	void destroyDockShell();
	void syncDashboardSideBarChecked(bool visible);

	pls::ILivePlatformPtr platformId2Ptr(pls::PlatformId platformId) const;
	ChannelDashboardView *view() const;
	pls::PlatformState dashboardData(pls::PlatformId platformId) const;
	bool hasStoredDashboardPlatform(pls::PlatformId platformId) const;

	void restoreDashboardModel();
	void startFirstLoadUiPlatformInitialization();
	void initializePlatforms();
	void refreshOnePlatform(const pls::ILivePlatformPtr &platform);
	void handlePlatformRefreshSuccess(const pls::ILivePlatformPtr &platform, const pls::ILiveChannels &channels);
	void handlePlatformRefreshFailure(const pls::ILivePlatformPtr &platform, const pls::PlatformError &error);
	void finishPlatformInit(pls::PlatformId platformId);
	void finishFirstLoadUiPlatformInitialization();
	void logInitializedPlatformChannels(const pls::ILivePlatforms &platforms, const UiData &ui) const;
	void restoreSavedNonCustomPlatforms(const pls::ILivePlatforms &platforms);
	pls::ILivePlatforms appliedDashboardPlatforms() const;
	UiData mergeDashboardUiData(bool fullCheck = false, bool isDefaultActive = false);
	void selectNewExclusiveChannel(const UiData &before, UiData &after);
	void setDashboardSideBarEnabled(bool enabled);
	bool removeDashboardPlatform(pls::PlatformId platformId, RemoveUi removeUi);
	void finishDashboardPlatformRemoval(pls::PlatformId platformId, const pls::ILivePlatformPtr &platform, RemoveUi removeUi, bool callLogout);
	int maxActiveDashboardChannels(pls::DualOutput direction = pls::All) const;
	void loginDashboard(pls::PlatformId platformId, QWidget *parent, std::function<void(bool success)> &&callback);
	void disconnectDashboardPlatform(pls::PlatformId platformId);
	void addCustomChannel(const QJsonObject &raw, std::function<void(bool success)> &&callback);
	void editCustomChannel(const QString &channelId);
	UiData dashboardUiData() const;
	void saveDashboardUiData(const UiData &data, pls::SaveMode mode = pls::SaveMode::Deferred);
	void emitDashboardActiveDiff(const UiData &before, const UiData &after) const;
	void refreshChannelUi();
	void onDualOutputStateChanged(bool enabled);

	bool beginPlatformDisconnect(pls::PlatformId platformId);
	void showLoginError(QWidget *parent, const pls::PlatformLoginError &error) const;
	bool commitDashboardLoginResult(const pls::ILivePlatformPtr &platform, const pls::PlatformLoginResult &result, QWidget *errorParent, bool showErrors, bool activateNewChannels);
	void savePlatformExtensionState(const pls::ILivePlatformPtr &platform);
	void showSimpleError(QWidget *parent, const pls::PlatformError &error) const;
	void flushRefreshErrors();

	using CustomCompletion = std::function<void(bool)>;
	using CustomOperation = std::function<void(std::function<void()> &&, std::function<void()> &&, std::function<void(pls::PlatformOperationError)> &&)>;
	void finishCustomAction(const pls::ICustomRtmpPlatformPtr &custom, CustomCompletion completion, bool activateNewChannels);
	void runCustomOperation(CustomCompletion callback, const CustomOperation &operation, bool activateNewChannels = false);

	std::unique_ptr<DashboardStateStore> m_stateStore;
	QPointer<ChannelDashboardView> m_view;
	QPointer<QDockWidget> m_dock;
	QSet<pls::PlatformId> m_disconnectingPlatforms;
	QSet<pls::PlatformId> m_pendingTokenExpiredRemovals;

	QSet<pls::PlatformId> m_pendingInitPlatforms;
	QList<pls::PlatformError> m_pendingRefreshWarnings;
	std::optional<pls::PlatformError> m_pendingRefreshError;
	InitState m_initState = InitState::NotInitialized;
	GlobalDockStateHelper m_globalDockStateHelper;
	void *m_dualOutputConnection = nullptr;
};

// Returns the application-lifetime ChannelDashboard owned by prism-platform.
// Callers should keep the result local and must not use it to manage lifetime.
std::shared_ptr<ChannelDashboard> queryChannelDashboard();

#endif // CHANNELDASHBOARD_H
