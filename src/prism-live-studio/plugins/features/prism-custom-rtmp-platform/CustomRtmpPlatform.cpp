/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "CustomRtmpPlatform.h"

#include "CustomRtmpChannel.h"
#include "CustomRtmpData.h"
#include "CustomRtmpLocale.h"
#include "CustomRtmpServerUtils.h"
#include "IOutputSettingGuide.h"
#include "PLSRtmpDialog.h"

#include <EventBus.h>
#include <InstanceManager.h>
#include <QApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMessageBox>
#include <qnetworkreply.h>
#include <QUuid>
#include <algorithm>
#include <liblog.h>
#include <libutils-api.h>
#include <pls-net-url.hpp>

namespace {
constexpr auto LogModule = "CustomRtmpPlatform";
constexpr int RtmpDataType = 3;
constexpr int SrtDataType = 4;
constexpr int RistDataType = 5;
constexpr int MaxDashboardChannels = 100;

pls::PlatformError localError()
{
	pls::PlatformError error;
	error.message = customRtmpTr("Common.Unknown.Error");
	return error;
}

pls::PlatformOperationError canceledOperation()
{
	pls::PlatformOperationError result;
	result.canceled = true;
	return result;
}

pls::PlatformOperationError failedOperation(const pls::PlatformError &error)
{
	return {false, error};
}

CustomRtmpCheckResult checkResultFromError(const pls::PlatformError &error)
{
	return {false, error.type == pls::PlatformError::Type::TokenExpired, error.message};
}

pls::PlatformOperationError operationFromCheckResult(const CustomRtmpCheckResult &result)
{
	pls::PlatformError error = localError();
	error.type = result.isTokenExpired ? pls::PlatformError::Type::TokenExpired : pls::PlatformError::Type::Other;
	if (!result.errorMessage.isEmpty())
		error.message = result.errorMessage;
	return failedOperation(error);
}

QJsonObject requestCustomData(QJsonObject customData)
{
	for (const auto &key : {QStringLiteral("displayOrder"), QStringLiteral("display_order"), QStringLiteral("visible"), QStringLiteral("active")})
		customData.remove(key);
	customData.insert(QStringLiteral("resolution"), QStringLiteral("720"));
	customData.insert(QStringLiteral("bitrate"), QStringLiteral("2000"));
	customData.insert(QStringLiteral("framerate"), QStringLiteral("30"));
	customData.insert(QStringLiteral("interval"), 2);
	return customData;
}

pls::PlatformChannelData channelDataFromRaw(const QJsonObject &raw)
{
	const QJsonObject customData = raw.value(QStringLiteral("customData")).toObject();
	pls::PlatformChannelData channel;
	channel.id = customData.value(QStringLiteral("channel_uuid")).toString().trimmed();
	channel.name = customData.value(QStringLiteral("display_name")).toString().trimmed();
	channel.raw = raw;
	return channel;
}

static void sortCustomChannelData(QList<pls::PlatformChannelData> &channels)
{
	std::stable_sort(channels.begin(), channels.end(), [](const auto &left, const auto &right) {
		const auto createdAt = [](const pls::PlatformChannelData &channel) {
			return QDateTime::fromString(channel.raw.value(QStringLiteral("customData")).toObject().value(QStringLiteral("created_at")).toString(), Qt::ISODateWithMs);
		};
		const auto leftTime = createdAt(left);
		const auto rightTime = createdAt(right);
		if (leftTime.isValid() != rightTime.isValid())
			return leftTime.isValid();
		if (leftTime.isValid() && leftTime != rightTime)
			return leftTime > rightTime;
		const int nameOrder = QString::compare(left.name, right.name, Qt::CaseInsensitive);
		return nameOrder == 0 ? left.id < right.id : nameOrder < 0;
	});
}

CustomRtmpChannelData viewDataFromPlatformChannel(const pls::PlatformChannelData &channel)
{
	const QJsonObject customData = channel.raw.value(QStringLiteral("customData")).toObject();
	CustomRtmpChannelData result;
	result.channelUUID = channel.id;
	result.isUpdated = true;
	result.dataType = static_cast<CustomRtmpChannelData::DataType>(customData.value(QStringLiteral("data_type")).toInt(RtmpDataType));
	result.nickName = customData.value(QStringLiteral("display_name")).toString();
	result.channelRtmpUrl = customData.value(QStringLiteral("rtmp_url")).toString();
	result.streamKey = customData.value(QStringLiteral("stream_key")).toString();
	result.rtmpUserID = customData.value(QStringLiteral("user_id")).toString();
	result.password = customData.value(QStringLiteral("password")).toString();
	result.platformName = customData.value(QStringLiteral("channel_name")).toString();
	result.isTwitchRtmpServerAuto = customData.value(QStringLiteral("isTwitchRtmp_ServerAuto")).toBool(false);
	return result;
}

bool knownViewFieldsEqualImpl(const CustomRtmpChannelData &left, const CustomRtmpChannelData &right)
{
	return left.platformName == right.platformName && left.dataType == right.dataType && left.nickName == right.nickName && left.channelRtmpUrl == right.channelRtmpUrl &&
	       left.streamKey == right.streamKey && left.rtmpUserID == right.rtmpUserID && left.password == right.password;
}

QString channelCreatedAtFromRaw(const pls::PlatformChannelData &channel)
{
	return channel.raw.value(QStringLiteral("customData")).toObject().value(QStringLiteral("created_at")).toString();
}

CustomRtmpChannelData presetViewData(const QString &presetName)
{
	CustomRtmpChannelData result;
	result.nickName = presetName;
	result.platformName = presetName;
	return result;
}

QJsonObject customDataFromViewData(const CustomRtmpChannelData &data, const QJsonObject &baseCustomData = {})
{
	QJsonObject customData = baseCustomData;
	customData.insert(QStringLiteral("data_type"), static_cast<int>(data.dataType));
	customData.insert(QStringLiteral("display_name"), data.nickName);
	customData.insert(QStringLiteral("channel_name"), data.platformName.isEmpty() ? QStringLiteral("Custom RTMP") : data.platformName);
	customData.insert(QStringLiteral("display_line1"), data.nickName);
	customData.insert(QStringLiteral("rtmp_url"), data.channelRtmpUrl);
	customData.insert(QStringLiteral("stream_key"), data.streamKey);
	customData.insert(QStringLiteral("user_id"), data.rtmpUserID);
	customData.insert(QStringLiteral("password"), data.password);
	if (data.platformName.compare(QStringLiteral("Twitch"), Qt::CaseInsensitive) == 0)
		customData.insert(QStringLiteral("isTwitchRtmp_ServerAuto"), data.isTwitchRtmpServerAuto);
	if (!customData.contains(QStringLiteral("user_name")))
		customData.insert(QStringLiteral("user_name"), QStringLiteral("Select"));
	if (!customData.contains(QStringLiteral("channel_status")))
		customData.insert(QStringLiteral("channel_status"), QStringLiteral("7"));
	customData.insert(QStringLiteral("fix_platform_name"), QStringLiteral("Custom RTMP"));
	if (!customData.contains(QStringLiteral("isPresetRTMP")))
		customData.insert(QStringLiteral("isPresetRTMP"), false);
	if (!customData.contains(QStringLiteral("is_leader")))
		customData.insert(QStringLiteral("is_leader"), true);
	return requestCustomData(customData);
}

int totalDashboardChannelCount()
{
	int count = 0;
	for (const auto &platform : pls_query_instances<pls::ILivePlatform>(pls::IID::LivePlatform)) {
		if (platform)
			count += platform->getChannels().size();
	}
	return count;
}
} // namespace

CustomRtmpChannelData CustomRtmpPlatform::viewDataFromChannel(const pls::PlatformChannelData &channel)
{
	return viewDataFromPlatformChannel(channel);
}

bool CustomRtmpPlatform::knownViewFieldsEqual(const CustomRtmpChannelData &left, const CustomRtmpChannelData &right)
{
	return knownViewFieldsEqualImpl(left, right);
}

pls::PlatformId CustomRtmpPlatform::id() const
{
	return pls::PlatformId::CustomRtmp;
}

QString CustomRtmpPlatform::displayName() const
{
	return QStringLiteral("Custom RTMP");
}

QString CustomRtmpPlatform::channelName(const pls::ILiveChannelPtr &channel) const
{
	const auto customChannel = std::dynamic_pointer_cast<CustomRtmpChannel>(channel);
	return customChannel ? customChannel->channelName() : QString{};
}

QStringList CustomRtmpPlatform::syncName() const
{
	return {getEnumName(), QStringLiteral("Custom RTMP")};
}

QString CustomRtmpPlatform::addChannelCardIcon(const QString &platformKey, pls::IOBSThemeAPIPtr theme) const
{
	const bool isLight = theme && theme->isLight();
	if (platformKey.compare(QStringLiteral("Kick"), Qt::CaseInsensitive) == 0)
		return QStringLiteral("prism-custom-rtmp-platform:images/Dark/channel/btn_addch_kick_on.svg");
	if (platformKey.compare(pls::ICustomRtmpPlatform::INSTAGRAM_CHANNEL_NAME, Qt::CaseInsensitive) == 0)
		return isLight ? QStringLiteral("prism-custom-rtmp-platform:images/Light/btn_addch_instagram_on.svg") : QStringLiteral("prism-custom-rtmp-platform:images/Dark/btn_addch_instagram_on.svg");
	return isLight ? QStringLiteral("prism-custom-rtmp-platform:images/Light/btn_addch_custom_on.svg") : QStringLiteral("prism-custom-rtmp-platform:images/Dark/btn_addch_custom_on.svg");
}

QIcon CustomRtmpPlatform::channelIcon(bool isError) const
{
	return QIcon(isError ? QStringLiteral("prism-custom-rtmp-platform:images/Dark/channel/ic_logo_rtmp_error.svg") : QStringLiteral("prism-custom-rtmp-platform:images/Dark/channel/ic_logo_rtmp.svg"));
}

void CustomRtmpPlatform::logout()
{
	deactivateAppliedData();
}

bool CustomRtmpPlatform::apply(const pls::PlatformState &data)
{
	QList<pls::PlatformChannelData> nextData;
	QHash<QString, pls::ILiveChannelPtr> nextChannels;
	QSet<QString> ids;

	for (const auto &saved : data.channels) {
		auto channel = channelDataFromRaw(saved.raw);
		if (channel.id.isEmpty() || channel.name.isEmpty() || ids.contains(channel.id)) {
			PLS_ERROR(LogModule, "apply rejected invalid or duplicate custom channel");
			continue;
		}
		ids.insert(channel.id);
		nextData.append(channel);
	}
	sortCustomChannelData(nextData);
	const std::weak_ptr<CustomRtmpPlatform> weakPlatform = weak_from_this();
	for (const auto &channel : nextData)
		nextChannels.insert(channel.id, std::make_shared<CustomRtmpChannel>(weakPlatform, channel));

	m_channelData.swap(nextData);
	m_channelsById.swap(nextChannels);
	return true;
}

pls::PlatformState CustomRtmpPlatform::save() const
{
	pls::PlatformState result;
	result.channels = m_channelData;
	return result;
}

pls::ILiveChannels CustomRtmpPlatform::getChannels() const
{
	pls::ILiveChannels channels;
	channels.reserve(m_channelData.size());
	for (const auto &data : m_channelData) {
		if (const auto channel = m_channelsById.value(data.id))
			channels.append(channel);
	}
	return channels;
}

pls::ILiveChannelPtr CustomRtmpPlatform::getChannelById(const QString &channelId) const
{
	return m_channelsById.value(channelId);
}

void CustomRtmpPlatform::refreshChannels(std::function<void(const pls::ILiveChannels &)> &&ok, std::function<void(const pls::PlatformError &)> &&failed)
{
	refreshChannels(std::move(ok), std::move(failed), {});
}

void CustomRtmpPlatform::refreshChannels(std::function<void(const pls::ILiveChannels &)> &&ok, std::function<void(const pls::PlatformError &)> &&failed,
					 std::function<void(const pls::PlatformRefreshWarnings &warnings)> &&warnings)
{
	pls_invoke_safe(warnings, pls::PlatformRefreshWarnings{});
	pls_invoke_safe(ok, getChannels());
}

pls::DashboardActivationPolicy CustomRtmpPlatform::dashboardChannelActivePolicy(const pls::ILiveChannelPtr &channel) const
{
	pls::DashboardActivationPolicy policy;
	policy.singleActiveWithinPlatform = false;
	const auto customChannel = std::dynamic_pointer_cast<CustomRtmpChannel>(channel);
	if (!customChannel)
		return policy;

	const auto dataType = customChannel->dataType();
	policy.exclusiveAcrossDashboard = dataType == CustomRtmpChannelData::SRTType || dataType == CustomRtmpChannelData::RISTType;
	return policy;
}

void CustomRtmpPlatform::resetTemporaryDataForChannelRefresh() {}

void CustomRtmpPlatform::deactivateAppliedData()
{
	m_channelData.clear();
	m_channelsById.clear();
	m_pendingLiveInfoData.clear();
}

bool CustomRtmpPlatform::isDisplayNameAvailable(const QString &name, const QString &excludedChannelId, QString *errorText) const
{
	for (const auto &platform : pls_query_instances<pls::ILivePlatform>(pls::IID::LivePlatform)) {
		if (!platform)
			continue;
		for (const auto &channel : platform->getChannels()) {
			if (!channel)
				continue;
			if (platform->id() == pls::PlatformId::CustomRtmp && channel->id() == excludedChannelId)
				continue;
			if (QString::compare(channel->name(), name, Qt::CaseInsensitive) == 0) {
				if (errorText)
					*errorText = customRtmpTr("setting.channel.rtmp.existname");
				return false;
			}
		}
	}
	return true;
}

void CustomRtmpPlatform::setPendingLiveInfoData(const QString &channelId, const CustomRtmpChannelData &data)
{
	if (!channelId.trimmed().isEmpty())
		m_pendingLiveInfoData.insert(channelId, data);
}

void CustomRtmpPlatform::clearPendingLiveInfoData()
{
	m_pendingLiveInfoData.clear();
}

bool CustomRtmpPlatform::isLiveInfoDisplayNameAvailable(const QString &name, const QString &excludedChannelId, QString *errorText) const
{
	for (const auto &platform : pls_query_instances<pls::ILivePlatform>(pls::IID::LivePlatform)) {
		if (!platform)
			continue;
		for (const auto &channel : platform->getChannels()) {
			if (!channel)
				continue;
			if (platform->id() == pls::PlatformId::CustomRtmp && (channel->id() == excludedChannelId || m_pendingLiveInfoData.contains(channel->id())))
				continue;
			if (QString::compare(channel->name(), name, Qt::CaseInsensitive) == 0) {
				if (errorText)
					*errorText = customRtmpTr("setting.channel.rtmp.existname");
				return false;
			}
		}
	}

	for (auto it = m_pendingLiveInfoData.cbegin(); it != m_pendingLiveInfoData.cend(); ++it) {
		if (it.key() == excludedChannelId)
			continue;
		if (QString::compare(it.value().nickName, name, Qt::CaseInsensitive) == 0) {
			if (errorText)
				*errorText = customRtmpTr("setting.channel.rtmp.existname");
			return false;
		}
	}

	return true;
}

bool CustomRtmpPlatform::replaceChannelData(const pls::PlatformChannelData &channel, bool append)
{
	if (channel.id.trimmed().isEmpty() || channel.name.trimmed().isEmpty())
		return false;

	pls::PlatformState next = save();
	if (append) {
		next.channels.append(channel);
	} else {
		auto it = std::find_if(next.channels.begin(), next.channels.end(), [&channel](const auto &current) { return current.id == channel.id; });
		if (it == next.channels.end())
			return false;
		*it = channel;
	}
	return apply(next);
}

void CustomRtmpPlatform::addCustomChannel(const QJsonObject &raw, QWidget *parent, std::function<void()> &&started, std::function<void()> &&ok,
					  std::function<void(pls::PlatformOperationError)> &&failed)
{
	if (totalDashboardChannelCount() >= MaxDashboardChannels) {
		if (failed)
			failed(failedOperation(localError()));
		return;
	}

	QString presetName;
	if (!raw.isEmpty()) {
		const QJsonValue nameValue = raw.value(QStringLiteral("name"));
		presetName = nameValue.isString() ? nameValue.toString().trimmed() : QString{};
		if (!presetName.isEmpty()) {
			const auto presets = CustomRtmpServerUtils::rtmpPresets();
			const auto match = std::find_if(presets.cbegin(), presets.cend(), [&presetName](const auto &preset) {
				return preset.first.compare(presetName, Qt::CaseInsensitive) == 0;
			});
			presetName = match != presets.cend() ? match->first : QString{};
		}
	}

	PLSRtmpDialog dialog(CustomRtmpDialogMode::Add, presetViewData(presetName), presetName, parent);
	dialog.setNameValidator([this](const QString &name, QString *errorText) { return isDisplayNameAvailable(name, {}, errorText); });
	if (dialog.exec() != QDialog::Accepted) {
		if (failed)
			failed(canceledOperation());
		return;
	}

	auto input = dialog.data();
	input.channelUUID = QUuid::createUuid().toString();
	QJsonObject customData = customDataFromViewData(input);
	customData.insert(QStringLiteral("channel_uuid"), input.channelUUID);
	customData.insert(QStringLiteral("created_at"), QDateTime::currentDateTime().toString(Qt::ISODateWithMs));
	pls_invoke_safe(started);
	const auto channel = channelDataFromRaw(QJsonObject{{QStringLiteral("customData"), customData}});
	if (replaceChannelData(channel, true))
		pls_invoke_safe(ok);
	else
		pls_invoke_safe(failed, failedOperation(localError()));
}

void CustomRtmpPlatform::updateCustomChannelData(const QString &channelId, const CustomRtmpChannelData &viewData, std::function<void()> &&started,
						 std::function<void(const CustomRtmpCheckResult &)> &&finished)
{
	const auto currentIt = std::find_if(m_channelData.cbegin(), m_channelData.cend(), [&channelId](const auto &channel) { return channel.id == channelId; });
	if (currentIt == m_channelData.cend()) {
		if (finished)
			finished(checkResultFromError(localError()));
		return;
	}
	updateCustomChannelData(*currentIt, viewData, std::move(started), std::move(finished));
}

void CustomRtmpPlatform::updateCustomChannelData(const pls::PlatformChannelData &current, const CustomRtmpChannelData &viewData, std::function<void()> &&started,
						 std::function<void(const CustomRtmpCheckResult &)> &&finished)
{
	const auto currentData = current;
	QJsonObject customData = customDataFromViewData(viewData, currentData.raw.value(QStringLiteral("customData")).toObject());
	customData.insert(QStringLiteral("channel_uuid"), currentData.id);
	customData.insert(QStringLiteral("created_at"), channelCreatedAtFromRaw(currentData));
	pls_invoke_safe(started);
	auto raw = currentData.raw;
	raw.insert(QStringLiteral("customData"), customData);
	const auto channel = channelDataFromRaw(raw);
	if (replaceChannelData(channel, false))
		pls_invoke_safe(finished, CustomRtmpCheckResult{true, false, {}});
	else
		pls_invoke_safe(finished, checkResultFromError(localError()));
}

void CustomRtmpPlatform::editCustomChannel(const QString &channelId, QWidget *parent, std::function<void()> &&started, std::function<void()> &&ok,
					   std::function<void(pls::PlatformOperationError)> &&failed)
{
	const auto currentIt = std::find_if(m_channelData.cbegin(), m_channelData.cend(), [&channelId](const auto &channel) { return channel.id == channelId; });
	if (currentIt == m_channelData.cend()) {
		if (failed)
			failed(failedOperation(localError()));
		return;
	}
	const auto current = *currentIt;
	const auto source = viewDataFromChannel(current);
	PLSRtmpDialog dialog(CustomRtmpDialogMode::Edit, source, {}, parent);
	dialog.setNameValidator([this, channelId](const QString &name, QString *errorText) { return isDisplayNameAvailable(name, channelId, errorText); });
	if (dialog.exec() != QDialog::Accepted) {
		if (failed)
			failed(canceledOperation());
		return;
	}
	const auto input = dialog.data();
	if (knownViewFieldsEqual(source, input)) {
		if (failed)
			failed(canceledOperation());
		return;
	}

	const auto completion = [ok = std::move(ok), failed = std::move(failed)](const CustomRtmpCheckResult &result) mutable {
		if (result.success) {
			if (ok)
				ok();
		} else if (failed) {
			failed(operationFromCheckResult(result));
		}
	};
	updateCustomChannelData(current, input, std::move(started), std::move(completion));
}

void CustomRtmpPlatform::removeCustomChannel(const QString &channelId, QWidget *parent, std::function<void()> &&started, std::function<void()> &&ok,
					     std::function<void(pls::PlatformOperationError)> &&failed)
{
	const auto channel = getChannelById(channelId);
	auto currentIt = std::find_if(m_channelData.cbegin(), m_channelData.cend(), [&channelId](const auto &data) { return data.id == channelId; });
	if (!channel || currentIt == m_channelData.cend()) {
		if (failed)
			failed(failedOperation(localError()));
		return;
	}
	pls_invoke_safe(started);
	auto next = save();
	next.channels.erase(std::remove_if(next.channels.begin(), next.channels.end(), [&channelId](const auto &data) { return data.id == channelId; }), next.channels.end());
	if (!apply(next)) {
		pls_invoke_safe(failed, failedOperation(localError()));
		return;
	}
	emit pls_event_bus()->platformConnectionChanged(pls::PlatformId::CustomRtmp, false);
	pls_invoke_safe(ok);
}
