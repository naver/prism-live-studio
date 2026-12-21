/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef YOUTUBEPLATFORM_H
#define YOUTUBEPLATFORM_H

#include <optional>

#include <QPixmap>
#include <QMap>
#include <QNetworkReply>
#include <vector>

#include <ILivePlatform.h>
#include "PLSYoutubeHelper.h"
#include "PLSAPICommon.h"

class QJsonDocument;

extern const QString kDefaultCategoryID;
extern const QString s_latencyLow;
extern const QString s_latencyNormal;
extern const QString s_latencyUltraLow;
extern const QString s_closed_captions_type;
extern const QString s_youtube_private_en;

struct PLSYoutubeCategory {
	QString _id;
	QString title;
};

struct PLSYoutubeStart {
	bool enableAutoStart = true;
	bool enableAutoStop = true;
	bool enableMonitorStream = false;
	inline bool operator==(const PLSYoutubeStart &rhs) const
	{
		return enableAutoStart == rhs.enableAutoStart && enableAutoStop == rhs.enableAutoStop && enableMonitorStream == rhs.enableMonitorStream;
	}
	inline bool operator!=(const PLSYoutubeStart &rhs) const { return !(*this == rhs); }
	inline bool isCanRehearsal() const { return !enableAutoStart && !enableAutoStop && enableMonitorStream; }
};

struct PLSYoutubeLiveinfoData {
	Q_GADGET
public:
	enum class Latency { Low = 0, Normal = 1, UltraLow = 2 };
	Q_ENUM(Latency)

	enum class IngestionType { Rtmps = 1, Hls = 2 };
	Q_ENUM(IngestionType)

	PLSYoutubeLiveinfoData() = default;
	explicit PLSYoutubeLiveinfoData(const QJsonObject &data);
	PLSYoutubeLiveinfoData(PLSYoutubeLiveinfoData const &) = default;
	PLSYoutubeLiveinfoData(PLSYoutubeLiveinfoData &&) noexcept = default;
	PLSYoutubeLiveinfoData &operator=(PLSYoutubeLiveinfoData const &) = default;
	PLSYoutubeLiveinfoData &operator=(PLSYoutubeLiveinfoData &&) noexcept = default;

	void setStatusAndSnippetData(const QJsonObject &data);
	void updateOriginThumUrl(const QJsonObject &snippet);

	QString boundStreamId;
	QString _id;
	QString title = "";
	QString description;
	QString startTimeOrigin;
	QString startTimeUTC;
	QString startTimeShort; //show in popup button right label
	QString liveChatId;
	QString privacyStatus;
	QString categoryID;
	QString channelID;
	QString streamKey;
	QString streamUrl;
	QString ingestionType;
	long timeStamp = 0;

	bool isNormalLive = true; //true is live now , false is scheduled live.
	bool isForKids = false;
	bool isCaptions = false;

	PLSYoutubeStart startData;

	//schedule parameter
	QJsonObject livebroadcastAPIData; //saved for rehearsal recovery
	QJsonObject streamAPIData;        //saved for rehearsal recovery
	QJsonObject statusData{};         //get in the video api, not need in resume
	QJsonObject snippetData{};        //get in the video api, not need in resume

	Latency latency = Latency::Normal;

	QString thumbnailUrl{};
	QPixmap pixMap;
};

struct PLSYoutubeThum {
	QPixmap pix;
	QString hashs;
};

inline constexpr int k_refreshDiff = 60 * 3;

struct YouTubeAuthState {
	QString accessToken;
	QString refreshToken;
	qint64 validUntilMs = 0;
};

using LiveInfoResultCallback = std::function<void(YoutubeErrorHandle::InfoResult result)>;
using LiveInfoDataCallback = std::function<void(YoutubeErrorHandle::InfoResult result, PLSYoutubeLiveinfoData data)>;

enum class YouTubeLoginError {
	SnsLoginUnsupported,
	LoginServiceUnavailable,
	LoginCanceled,
	OAuthCallbackNoCode,
	NoAccessToken,
	NoRefreshToken,
	ChannelResponseInvalid,
	ChannelApplyFailed,
	TokenExpired,
	EmptyChannel,
	Other
};

class YouTubePlatform : public QObject, public pls::ILivePlatform {
	Q_OBJECT
	ENABLE_SHARED_FROM_THIS(YouTubePlatform)

public:
	YouTubePlatform();
	~YouTubePlatform() override;

	pls::PlatformId id() const override;
	QString displayName() const override;
	QStringList syncName() const override;

	void login(pls::PlatformLoginSource source, QWidget *parent, std::function<void()> &&onChannelListLoading, std::function<void(pls::PlatformLoginResult)> &&ok,
		   std::function<void(pls::PlatformLoginError)> &&failed) override;
	void logout() override;
	bool apply(const pls::PlatformState &data) override;
	pls::PlatformState save() const override;

	pls::ILiveChannels getChannels() const override;
	pls::ILiveChannelPtr getChannelById(const QString &channelId) const override;
	void refreshChannels(std::function<void(const pls::ILiveChannels &channels)> &&ok, std::function<void(const pls::PlatformError &err)> &&failed) override;

	pls::DashboardActivationPolicy dashboardChannelActivePolicy(const pls::ILiveChannelPtr &channel) const override;
	void resetTemporaryDataForChannelRefresh() override;
	void deactivateAppliedData() override;
	bool checkLiveInfoOperation(QWidget *parent);

	QIcon channelIcon(bool isError = false) const override;
	QString addChannelCardIcon(const QString &platformKey, pls::IOBSThemeAPIPtr theme) const override;

	const PLSYoutubeLiveinfoData &getTrySaveDataData() const { return m_trySaveData; }

	QString accessToken() const { return m_auth.accessToken; }
	QString refreshToken() const { return m_auth.refreshToken; }
	QString tokenType() const { return QStringLiteral("Bearer"); }
	bool isAccessTokenValid() const;

	void updateTokenFromResponse(const QJsonObject &obj);
	void liveInfoIsShowing();
	void reInitLiveInfo();
	void resetLiveInfoWithData();
	void createNewNormalData();
	void setSelectData(PLSYoutubeLiveinfoData data);
	QString getSelectID() const;

	std::vector<QString> getPrivacyDatas() const;
	std::vector<QString> getPrivacyEnglishDatas() const;
	const std::vector<PLSYoutubeCategory> &getCategoryDatas() const;
	const std::vector<PLSYoutubeLiveinfoData> &getScheduleDatas() const;
	const PLSYoutubeLiveinfoData &getNormalLiveData() const;

	const PLSYoutubeLiveinfoData &getTempSelectData();
	PLSYoutubeLiveinfoData &getTempSelectDataRef();
	const PLSYoutubeLiveinfoData &getSelectData() const;
	QJsonObject getResumeStreamingParams() const;
	bool setResumeStreamingParams(const QJsonObject &params);
	PLSYoutubeLiveinfoData::IngestionType getSettingIngestionType() const;
	bool isRestoringRehearsalSettings() const { return m_isRestoringRehearsalSettings; }
	void prepareLive(const std::function<void(bool)> &onNext, QObject *receiver);
	void onYoutubeLiveStarted();
	void onYoutubeLiveStartFailed(bool recovery);
	void onYoutubeLiveStoped();
	void requestStopLive(const std::function<void()> &onNext);
	void showAutoStartGuideIfNeeded() const;

	void updateScheduleListAndSort();

	bool isModifiedWithNewData(int categoryIndex, int privacyIndex, bool isKidSelect, bool isNotKidSelect, PLSYoutubeLiveinfoData *uiData);

	void saveSettings(const LiveInfoResultCallback &onNext, bool isNeedUpdate, bool isThumbnailChanged, const PLSYoutubeLiveinfoData &uiData, QObject *receiver, bool isPrepareLive);
	void requestUploadImage(const QPixmap &pixmap, const LiveInfoResultCallback &onNext, QObject *receiver);
	void requestCurrentSelectData(const LiveInfoResultCallback &onNext, QWidget *widget);
	// Loads a schedule snapshot; the caller commits it only if the switch is still current.
	void requestScheduleLiveInfoData(PLSYoutubeLiveinfoData data, const LiveInfoDataCallback &onNext, QObject *receiver);
	void dealCurrentSelectDataSucceed(const QByteArray &data, const LiveInfoResultCallback &onNext, QWidget *widget);
	void requestCategoryID(const LiveInfoResultCallback &onNext, const QString &searchID, QObject *widget);
	void dealCategoriesRequestDatas(const LiveInfoResultCallback &onNext, const QString &searchID, const QByteArray &data);
	void requestCategoryList(const LiveInfoResultCallback &onNext, QWidget *widget);
	void dealCategoriesSucceed(const QByteArray &data);

	void requestScheduleList(const LiveInfoResultCallback &onNext, QObject *widget);
	void dealScheduleListSucceed(const QByteArray &data, const LiveInfoResultCallback &onNext, QObject *widget);

	void requestStartToInsertLiveBroadcasts(const LiveInfoResultCallback &onNext, QObject *receiver);
	void requestStartToInsertLiveStreams(const LiveInfoResultCallback &onNext, QObject *receiver, bool bindAfterInsert = true,
					     PLSAPICommon::RefreshType refreshType = PLSAPICommon::RefreshType::CheckRefresh);
	void requestStartToBindTwo(const LiveInfoResultCallback &onNext, QObject *receiver);
	void requestUnBindStream(const std::function<void(bool)> &onNext, QObject *receiver);

	YouTubePlatform &setTempSelectID(const QString value)
	{
		m_bTempSelectID = value;
		return *this;
	}
	QString getTempSelectID() const { return m_bTempSelectID; }

	PLSYoutubeLiveinfoData &getTempNormalData() { return m_tempNormalData; };
	PLSYoutubeLiveinfoData &getTrySaveDataData() { return m_trySaveData; };

	void downloadThumImage(const std::function<void()> &onNext, const QString &url, QObject *receiver, bool notShowThisPix = false);
	pls::UpdateTypes getUpdateFailedTypes() const override { return m_failedTypes; };

private:
	static YouTubeAuthState parseAuthState(const QJsonObject &token, const std::optional<YouTubeAuthState> &fallback = std::nullopt);
	static QJsonObject authStateToJson(const YouTubeAuthState &auth);
	static std::optional<QList<pls::PlatformChannelData>> parseChannelCandidates(const QJsonDocument &document);
	bool commitAuthAndChannelsAtomically(const YouTubeAuthState &auth, const QList<pls::PlatformChannelData> &channels);
	void clearTemporaryLiveInfoData();
	void showAlert(const YoutubeErrorHandle::InfoResult &result, bool async = false);
	void restoreRehearsalScheduleSettings(const LiveInfoResultCallback &onNext);
	void cleanupFailedLiveStartResources();
	bool applyDownloadedThumbnail(PLSYoutubeLiveinfoData &data, const QString &imagePath, bool notShowThisPix = false);

	pls::ILiveChannels m_channels;
	YouTubeAuthState m_auth;
	quint64 m_requestGeneration = 0;
	PLSYoutubeLiveinfoData m_trySaveData;
	bool m_bindMayHaveSucceeded = false;

	std::vector<QString> m_vecLocalPrivacy;
	std::vector<QString> m_vecEnglishPrivacy;
	std::vector<PLSYoutubeCategory> m_vecCategories;
	std::vector<PLSYoutubeLiveinfoData> m_vecSchedules;

	//normal live data
	PLSYoutubeLiveinfoData m_normalData;

	PLSYoutubeLiveinfoData m_tempNormalData;
	//finish selected data when click ok
	PLSYoutubeLiveinfoData m_selectData;

	//temp data
	QString m_bTempSelectID;

	qint64 m_iContext = 0;

	QTimer *m_statusTimer = nullptr;
	int m_requestStatusCount = 0;
	bool m_isCallTested = false;
	std::atomic_bool m_isRehearsalToLived = false;
	PLSYoutubeStart m_rehearsalSavedData;
	bool m_rehearsalScheduleSettingsUpdateAttempted = false;
	bool m_isRestoringRehearsalSettings = false;
	bool m_isIgnoreAlert = false;
	bool m_isRehearsal = false;

	QMap<QString, PLSYoutubeThum> m_thumMaps;

	bool m_isUploadedImage = false;
	bool m_isThumbnailChanged = false;
	bool m_isPrepareLive = false;

	PLSYoutubeLiveinfoData::IngestionType m_ingestionType = PLSYoutubeLiveinfoData::IngestionType::Rtmps;

	void requestStartTest();
	void requestLiveStreamKey(const LiveInfoResultCallback &onNext, QObject *receiver);
	void dealStreamKeySucceed(const QJsonDocument &doc, const LiveInfoResultCallback &onNext);
	void requestUpdateVideoData(const LiveInfoResultCallback &onNext, const PLSYoutubeLiveinfoData &infoData, QObject *receiver, pls::UpdateTypes requestValues = pls::UpdateType::None);
	void requestLiveBroadcastsUpdate(const PLSYoutubeStart &startData, const LiveInfoResultCallback &onNext, pls::UpdateTypes requestValues);

	void dealLiveBroadcastsUpdateSucceed(const QByteArray &data, const LiveInfoResultCallback &onNext);


	bool getIsContainSameStream() const;
	void checkDuplicateStreamKey(const LiveInfoResultCallback &onNext, QObject *receiver);
	void checkIngestionTypeNext(const LiveInfoResultCallback &onNext, QObject *receiver);

	void saveTheScheduleSetting(const LiveInfoResultCallback &onNext, bool isNeedUpdate, QObject *receiver);
	bool isNeedCallUpdateBroadcastAPIWhenSchedule(const PLSYoutubeLiveinfoData &tryData, pls::UpdateTypes &requestValues) const;
	bool isNeedCallUpdateVideoAPIWhenSchedule(const PLSYoutubeLiveinfoData &tryData, pls::UpdateTypes &requestValues) const;

	bool isValidDownloadUrl(const QString &url);
	QString getStreamUrlFromJson(const QJsonObject &obj);
	void rehearsalSwitchToLive();

	void requestLiveBroadcastStatus();
	void requestLiveStreamStatus(bool isToCheckHealth);
	void dealLiveStreamStatusSucceed(const QByteArray &data, bool isToCheckHealth);
	void checkLiveStatus(const QString &lifeCycleStatus);

	pls::UpdateTypes m_failedTypes = pls::UpdateType::None;
	void appendUpdateFailedTypes(pls::UpdateTypes values) { m_failedTypes |= values; };
};

#endif // YOUTUBEPLATFORM_H
