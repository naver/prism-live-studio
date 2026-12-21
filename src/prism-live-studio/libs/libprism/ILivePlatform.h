/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef ILIVEPLATFORM_H
#define ILIVEPLATFORM_H

#include <cstdint>
#include <functional>
#include <memory>
#include <utility>

#include <QIcon>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMetaEnum>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QtGlobal>
#include <QVariant>
#include <qdialogbuttonbox.h>

class QWidget;
class PLSLiveInfo;

#include "IInterface.h"
#include "IOBSThemeAPI.h"
#include "libprism-globals.h"

// Platform ID <-> string conversion helpers (inline; rely on Q_NAMESPACE_EXPORT in Enums.h).
// Declared here, before namespace pls, so ILivePlatform::getEnumName() below (an inline member
// function body, resolved at the point of its class's closing brace) can see pls_platform_id_name
// -- MSVC only reliably finds a free function used inside an inline member body when it's already
// declared earlier in the translation unit, not merely later in the same header.
inline QString pls_platform_id_name(pls::PlatformId id)
{
	const auto *key = QMetaEnum::fromType<pls::PlatformId>().valueToKey(static_cast<int>(id));
	return key ? QLatin1String(key) : QString::number(static_cast<int>(id));
}
inline pls::PlatformId pls_platform_id_from_name(const QString &name, bool *ok = nullptr)
{
	const auto meta = QMetaEnum::fromType<pls::PlatformId>();
	int val = meta.keyToValue(name.toUtf8().constData(), ok);
	return ok && !*ok ? pls::PlatformId::YouTube : static_cast<pls::PlatformId>(val);
}

namespace pls {


struct LIBPRISM_API PlatformError {
	Q_GADGET

public:
	struct Button {
		QMap<QDialogButtonBox::StandardButton, QString> btns;
		std::optional<QDialogButtonBox::StandardButton> defaultBtn = std::nullopt;
		QMap<QDialogButtonBox::StandardButton, std::function<void(void)>> act;
	};

	enum class Type {
		Other,
		EmptyChannel,
		TokenExpired,
	};
	Q_ENUM(Type)
	Type type = Type::Other;
	QString message;
	bool handledByPlatform = false;
	[[deprecated("Do not set for new platforms; retained for compatibility.")]] QString prismCode;
	[[deprecated("Do not set for new platforms; retained for compatibility.")]] QString operation;
	std::optional<Button> btn = std::nullopt;
};

using PlatformRefreshWarnings = QList<PlatformError>;

struct PlatformLoginError {
	bool canceled = false;
	PlatformError error;
};

struct PlatformChannelData {
	QString id;
	QString name;
	QJsonObject raw;
};

struct PlatformLoginResult {
	QJsonObject token;
	QList<PlatformChannelData> channels;
};

struct PlatformState {
	QJsonObject token;
	QList<PlatformChannelData> channels;
};

enum class PlatformLoginSource {
	User,
	Sns,
};

struct DashboardActivationPolicy {
	bool singleActiveWithinPlatform = true;
	bool exclusiveAcrossDashboard = false;
};

enum UpdateType { None = 0x00, Thum = 0x01, Category = 0x01 << 1, Kids = 0x01 << 2, Title = 0x01 << 3, PrivacyStatus = 0x01 << 4, Description = 0x01 << 5, Latency = 0x01 << 6 };
Q_DECLARE_FLAGS(UpdateTypes, UpdateType)
Q_DECLARE_OPERATORS_FOR_FLAGS(UpdateTypes)

struct ILiveChannel;
struct ILivePlatform;
using ILiveChannelPtr = std::shared_ptr<ILiveChannel>;
using ILiveChannels = QList<ILiveChannelPtr>;
using ILivePlatformPtr = std::shared_ptr<ILivePlatform>;
using ILivePlatforms = QList<ILivePlatformPtr>;

// Optional card image extension without changing the ILiveChannel virtual interface.
struct IChannelBadgeProvider {
	virtual ~IChannelBadgeProvider() = default;
	virtual QIcon channelBadgeIcon() const = 0;
};

// One platform-specific action in a card's hover "…" menu, listed below the fixed Disconnect item.
// Element type of ILiveChannel::extraMenuActions().
struct ChannelMenuAction {
	QString text;                 // menu item label, e.g. "Go To YouTube Control"
	std::function<void()> action; // invoked on click
};

enum DualOutput {
	All = -1, //only for get all list
	Horizontal = 1,
	Vertical,
};

struct ILiveChannel : public IInterface {
	ENABLE_SHARED_FROM_THIS(ILiveChannel)

	~ILiveChannel() override = default;

	IID iid() const override { return IID::LiveChannel; }

	virtual QString id() const = 0; // channel id / sub channel id
	virtual QString name() const = 0;
	virtual ILivePlatformPtr platform() const = 0;
	bool isCustomRtmp() const;

	// platform + '-' + channel id; default impl covers most cases, subclass may override
	virtual QString uuid() const;

	// Creates an embeddable live information view owned by the specified QWidget parent.
	virtual PLSLiveInfo *createLiveInfo(QWidget *parent) = 0;

	// Validates the committed live information used by the next streaming session.
	// This check must be synchronous and must not open UI or issue network requests.
	virtual bool validateLiveInfo() const { return true; }

	// Error text shown on the card instead of normal content/stats when non-empty. Default empty.
	virtual QString errorString() const { return {}; }

	// Extra "…" menu items appended below the fixed Disconnect entry. Default empty.
	virtual QList<ChannelMenuAction> extraMenuActions() const { return {}; }

	virtual QString sharedUrl() const = 0;
	// Whether this channel can expose and handle the rehearsal workflow.
	// When rehearsalOnly is non-null, implementations must set it to true when the
	// current broadcast can only be started as a rehearsal.
	virtual bool supportsRehearsal(bool *rehearsalOnly = nullptr) const
	{
		if (rehearsalOnly)
			*rehearsalOnly = false;
		return false;
	}

	// Prepares this channel's live target without showing LiveInfo. Implementations must
	// complete exactly once on the application thread.
	virtual void onPrepareLive(std::function<void(bool)> &&callback) = 0;

	// Reports this attempt's startup result once. On failure, recovery must preserve
	// existing remote resources. Start asynchronous work and return immediately.
	virtual void onLiveStarted(bool success, bool recovery = false) {}

	// Optional platform lifecycle hook. Implementations must start asynchronous work
	// and return immediately. Do not block or synchronously wait for network completion.
	virtual void onLiveEnded() {}

	virtual QString getStreamProtocol() const = 0;
	virtual QString getStreamUrl() const = 0;
	virtual QString getStreamKey() const = 0;
	virtual QString getServiceLiveLink() const { return {}; }

	// Returns all channel-owned state required to resume an interrupted live session, including
	// the stream destination and any platform-specific temporary parameters. Implementations
	// must not issue network requests or include state that is not needed for local recovery.
	virtual QJsonObject getResumeStreamingParams() const { return {}; }

	// Applies all channel-owned state loaded from a crash-recovery snapshot, including the stream
	// destination. The operation must be synchronous and leave the channel unchanged on failure.
	// Platforms without recoverable state remain compatible through the default empty-object
	// implementation.
	virtual bool setResumeStreamingParams(const QJsonObject &params) { return params.isEmpty(); }

	virtual QString getTitle() const = 0;
	virtual bool isSupportedVideoCodec(const QString &codec) const = 0;
	virtual bool isSupportedAudioCodec(const QString &codec) const = 0;
	// Channels override isSupportedResolutionFps() when their publish policy requires validation.
	virtual bool isSupportedResolutionFps() const { return true; }
	// Channels override isSupportedVideoBitrate() when their publish policy requires validation.
	virtual bool isSupportedVideoBitrate(int, int &maximumBitrate) const
	{
		maximumBitrate = 0;
		return true;
	}

	// Only NAVER channels override isSupportedAudioBitrate() to apply their publish policy.
	virtual bool isSupportedAudioBitrate(int, int &maximumBitrate) const
	{
		maximumBitrate = 0;
		return true;
	}

	// Checks synchronously before opening LiveInfo. Return false after showing any
	// platform-specific alert when the operation is blocked.
	virtual bool checkLiveInfoOperation(QWidget *) { return true; }

};

struct ILivePlatform : public IInterface {
	ENABLE_SHARED_FROM_THIS(ILivePlatform)

	~ILivePlatform() override = default;

	IID iid() const override { return IID::LivePlatform; }

	virtual PlatformId id() const = 0;

	// Stable enum name for JSON persistence keys, sorting (vs getSupportedPlatformOrder), and
	// ILiveChannel::uuid(). Value = QVariant::fromValue(id()).toString(), e.g. "YouTube". Not localized.
	QString getEnumName() const { return pls_platform_id_name(id()); };

	// Human-readable name for UI display (e.g. the Setting dialog's filter combo). May be localized.
	virtual QString displayName() const = 0;

	// Platform aliases matched case-insensitively against the add-channel catalog.
	virtual QStringList syncName() const = 0;

	virtual void login(PlatformLoginSource source, QWidget *parent, std::function<void()> &&onChannelListLoading, std::function<void(PlatformLoginResult)> &&ok,
			   std::function<void(PlatformLoginError)> &&failed) = 0;
	virtual void logout() = 0;
	virtual bool apply(const PlatformState &data) = 0;
	virtual PlatformState save() const = 0;

	virtual ILiveChannels getChannels() const = 0;
	virtual ILiveChannelPtr getChannelById(const QString &channelId) const = 0;

	// failed: platform-side implementation calls this on 401 / network error, with the error
	// already classified so the caller can branch token-expired vs. other failures
	// without re-parsing raw responses.
	virtual void refreshChannels(std::function<void(const ILiveChannels &channels)> &&ok, std::function<void(const PlatformError &err)> &&failed) = 0;
	virtual void refreshChannels(std::function<void(const ILiveChannels &channels)> &&ok, std::function<void(const PlatformError &err)> &&failed,
				     std::function<void(const PlatformRefreshWarnings &warnings)> &&warnings)
	{
		refreshChannels(std::move(ok), std::move(failed));
	}

	virtual DashboardActivationPolicy dashboardChannelActivePolicy(const ILiveChannelPtr &) const { return {}; }

	virtual void resetTemporaryDataForChannelRefresh() {}
	virtual void deactivateAppliedData() = 0; // TODO: Move this cleanup into logout.

	// Keep newly added virtuals after the original interface slots instead of
	// moving existing slots. All modules using ILivePlatform must be rebuilt
	// together when this virtual interface changes.
	virtual bool needsLogin(PlatformLoginSource source) const
	{
		Q_UNUSED(source)
		return false;
	}
	virtual void restoreDashboardExtensionState(const QJsonObject &state) { Q_UNUSED(state) }
	virtual QJsonObject saveDashboardExtensionState() const { return {}; }
	virtual void disconnect(std::function<void()> &&completed)
	{
		logout();
		if (completed)
			completed();
	}
	virtual QIcon channelIcon(bool isError = false) const
	{
		Q_UNUSED(isError)
		return {};
	}
	virtual pls::UpdateTypes getUpdateFailedTypes() const { return pls::UpdateType::None; }
	virtual QString addChannelCardIcon(const QString &platformKey, IOBSThemeAPIPtr theme) const = 0;
};

inline bool ILiveChannel::isCustomRtmp() const
{
	const auto livePlatform = platform();
	return livePlatform && livePlatform->id() == PlatformId::CustomRtmp;
}

inline QString ILiveChannel::uuid() const
{
	auto p = platform();
	return p ? p->getEnumName() + QLatin1Char('-') + id() : id();
}
} // namespace pls

Q_DECLARE_METATYPE(pls::ILiveChannelPtr)

#endif // ILIVEPLATFORM_H
