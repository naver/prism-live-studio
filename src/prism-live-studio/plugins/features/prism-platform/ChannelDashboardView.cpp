/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "ChannelDashboardView.h"

#include "ChannelDashboard.h"
#include "ComplexHeaderIcon.h"

#include <algorithm>
#include <memory>
#include <utility>

#include <QByteArray>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

#include <EventBus.h>
#include <ICustomRtmpPlatform.h>
#include <FrontendStreamingState.h>
#include <InstanceManager.h>
#include <liblog.h>
#include <libprism.h>
#include <libutils-api.h>
#include <obs-frontend-api.h>
#include <obs-module.h>

#include "PLSChannelsArea.h"
#include "PlatformLocale.h"
#include "PlatformCatalog.h"

namespace {

const pls::IChannelDashboard::ChannelUiData *findUiChannel(const pls::IChannelDashboard::UiData &data, pls::PlatformId platformId, const QString &channelId)
{
	const auto found =
		std::find_if(data.channels.cbegin(), data.channels.cend(), [platformId, &channelId](const auto &item) { return item.platformId == platformId && item.channelId == channelId; });
	return found == data.channels.cend() ? nullptr : &*found;
}

} // namespace

ChannelDashboardView::ChannelDashboardView(ChannelDashboard &owner, QWidget *parent) : QFrame(parent), m_owner(owner)
{
	buildUi();
}

ChannelDashboardView::~ChannelDashboardView() = default;

void ChannelDashboardView::buildUi()
{
	qRegisterMetaType<pls::ILiveChannelPtr>("pls::ILiveChannelPtr");
	setMinimumWidth(0);
	setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
	auto *dashboardLayout = new QVBoxLayout(this);
	dashboardLayout->setContentsMargins(0, 0, 0, 0);
	dashboardLayout->setSpacing(0);
	m_channelsArea = new PLSChannelsArea(this);
	dashboardLayout->addWidget(m_channelsArea);

	connect(m_channelsArea, &PLSChannelsArea::loginRequested, this, [this](const pls::ILivePlatformPtr &platformValue) {
		if (!platformValue)
			return;
		loginDashboardPlatform(platformValue->id());
	});
	connect(m_channelsArea, &PLSChannelsArea::customRtmpRequested, this, [this](const QJsonObject &raw) { m_owner.addCustomChannel(raw, [](bool) {}); });
	connect(m_channelsArea, &PLSChannelsArea::activeChanged, this, &ChannelDashboardView::handleActiveChanged);
	connect(m_channelsArea, &PLSChannelsArea::directionChanged, this, &ChannelDashboardView::handleDirectionChanged);
	connect(m_channelsArea, &PLSChannelsArea::disconnectRequested, this, &ChannelDashboardView::handleDisconnectRequested, Qt::QueuedConnection);
	connect(m_channelsArea, &PLSChannelsArea::showLiveInfoRequested, this, [this](const pls::ILiveChannelPtr &channel) {
		if (!channel || !channel->platform())
			return;
		if (channel->platform()->id() == pls::PlatformId::CustomRtmp) {
			m_owner.editCustomChannel(channel->id());
			return;
		}
	});
}

void ChannelDashboardView::loginDashboardPlatform(pls::PlatformId platformId, std::function<void(bool)> callback)
{
	QPointer<ChannelDashboardView> guard(this);
	auto *mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	m_owner.loginDashboard(platformId, mainWindow ? mainWindow : this, [guard, platformId, callback = std::move(callback)](bool success) mutable {
		if (!guard)
			return;
		if (callback)
			callback(success);
	});
}

void ChannelDashboardView::initializeDashboard(const pls::ILivePlatforms &platforms, const pls::IChannelDashboard::UiData &uiData)
{
	m_channelsArea->closeChannelPopups();
	m_platforms = platforms;
	m_availablePlatforms.clear();
	for (const auto &platformValue : pls_query_instances<pls::ILivePlatform>(pls::IID::LivePlatform)) {
		if (platformValue)
			m_availablePlatforms.append(platformValue);
	}
	m_uiData = uiData;
	rebuildEntries();
	// Reuse existing capsules while rebinding every channel and applying its latest state.
	refreshArea();
	applyActiveLimit();
}

void ChannelDashboardView::refreshDirectionStates(const pls::IChannelDashboard::UiData &uiData)
{
	m_uiData = uiData;
	for (const auto &item : m_uiData.channels) {
		if (auto *entry = findEntry(pls_platform_id_name(item.platformId) + QLatin1Char('-') + item.channelId)) {
			entry->visible = item.visible;
			entry->active = item.active;
			entry->direction = item.dualOutput;
		}
	}
	refreshArea();
}

void ChannelDashboardView::updateChannelUI(const pls::ILiveChannelPtr &channel)
{
	if (!channel || !m_channelsArea)
		return;

	auto *entry = findEntry(channel->uuid());
	if (!entry)
		return;
	entry->channelName = channel->name();

	m_channelsArea->updateChannelUI(channel);
}

void ChannelDashboardView::setLiveChannels(const pls::ILiveChannels &channels)
{
	if (QThread::currentThread() != thread()) {
		pls_async_call_mt(this, [this, channels]() { setLiveChannels(channels); });
		return;
	}

	for (auto &entry : m_entriesByUuid) {
		entry.liveSessionMember = false;
		entry.liveEnabled = true;
		entry.liveState = pls::dashboard::LiveState::Live;
	}
	for (const auto &channel : channels) {
		if (!channel)
			continue;
		if (auto *entry = findEntry(channel->uuid()); entry) {
			entry->liveSessionMember = true;
			entry->liveEnabled = true;
			entry->liveState = pls::dashboard::LiveState::Loading;
		}
	}
	refreshArea();
}

void ChannelDashboardView::clearLiveChannels()
{
	if (QThread::currentThread() != thread()) {
		pls_async_call_mt(this, [this]() { clearLiveChannels(); });
		return;
	}

	syncActiveState(m_owner.dashboardUiData());
	for (auto &entry : m_entriesByUuid) {
		entry.liveSessionMember = false;
		entry.liveEnabled = true;
		entry.liveState = pls::dashboard::LiveState::Live;
	}
	refreshArea();
	ComplexHeaderIcon::clearLoadingCache();
}

void ChannelDashboardView::setLiveChannelEnabled(const pls::ILiveChannelPtr &channel, bool enabled)
{
	if (QThread::currentThread() != thread()) {
		pls_async_call_mt(this, [this, channel, enabled]() { setLiveChannelEnabled(channel, enabled); });
		return;
	}
	if (!channel)
		return;
	auto *entry = findEntry(channel->uuid());
	if (!entry || !entry->liveSessionMember || entry->liveEnabled == enabled)
		return;
	entry->liveEnabled = enabled;
	syncActiveState(m_owner.dashboardUiData());
	refreshLiveSessionArea();
	emit pls_event_bus() -> liveChannelEnabledChanged(entry->platformId, entry->channelId, enabled);
}

void ChannelDashboardView::setLiveChannelState(const QString &uuid, pls::dashboard::LiveState state)
{
	if (QThread::currentThread() != thread()) {
		pls_async_call_mt(this, [this, uuid, state]() { setLiveChannelState(uuid, state); });
		return;
	}

	auto *entry = findEntry(uuid);
	if (!entry || entry->liveState == state)
		return;
	entry->liveState = state;
	if (m_channelsArea)
		m_channelsArea->setLiveChannelState(uuid, state);
}

pls::IChannelDashboard::UiData ChannelDashboardView::updatePlatformChannels(const pls::ILivePlatformPtr &platformValue, const pls::IChannelDashboard::UiData &currentUiData,
									    pls::IChannelDashboard::UpdateReason reason)
{
	if (!platformValue)
		return currentUiData;
	m_uiData = currentUiData;
	const auto channels = platformValue->getChannels();
	if (channels.isEmpty())
		m_platforms.removeAll(platformValue);
	else if (!m_platforms.contains(platformValue))
		m_platforms.append(platformValue);
	if (!m_availablePlatforms.contains(platformValue))
		m_availablePlatforms.append(platformValue);

	pls::IChannelDashboard::UiData updated;
	for (const auto &item : m_uiData.channels) {
		if (item.platformId == platformValue->id()) {
			continue;
		}
		updated.channels.append(item);
	}
	for (const auto &channel : channels) {
		if (!channel)
			continue;
		if (const auto *existing = findUiChannel(m_uiData, platformValue->id(), channel->id()); existing)
			updated.channels.append(*existing);
		else
			updated.channels.append({platformValue->id(), channel->id(), reason == pls::IChannelDashboard::UpdateReason::Restore, false});
	}
	m_uiData = updated;
	rebuildEntries();
	refreshArea();
	Q_UNUSED(reason);
	return m_uiData;
}

void ChannelDashboardView::clearDashboardRuntime()
{
	if (m_channelsArea)
		m_channelsArea->clearRuntime();
	m_platforms.clear();
	m_availablePlatforms.clear();
	m_uiData = {};
	m_entriesByUuid.clear();
	m_orderedUuids.clear();
	m_orderIndex.clear();
	if (m_channelsArea)
		m_channelsArea->setLiveState(m_isLive);
}

void ChannelDashboardView::showGlobalLoading(bool visible)
{
	m_channelsArea->setLoading(visible);
}

void ChannelDashboardView::rebuildEntries()
{
	m_entriesByUuid.clear();
	m_orderedUuids.clear();
	m_orderIndex.clear();
	for (const auto &platformValue : m_platforms) {
		if (!platformValue)
			continue;
		for (const auto &channel : platformValue->getChannels()) {
			if (!channel)
				continue;
			const auto *uiChannel = findUiChannel(m_uiData, platformValue->id(), channel->id());
			if (!uiChannel)
				continue;
			ChannelEntry entry{platformValue->id(),
					   channel->id(),
					   channel->name(),
					   entryPlatformOrderKey(platformValue, channel),
					   uiChannel->visible,
					   uiChannel->active,
					   false,
					   true,
					   pls::dashboard::LiveState::Live,
					   uiChannel->dualOutput};
			m_entriesByUuid.insert(entry.uuid(), entry);
			m_orderedUuids.append(entry.uuid());
		}
	}
	sortChannelEntries();
}

void ChannelDashboardView::refreshArea()
{
	m_channelsArea->setPlatforms(m_availablePlatforms);
	const auto channels = orderedChannels();
	PLSChannelsArea::ChannelStates states;
	states.reserve(channels.size());
	for (const auto &channel : channels) {
		const auto entry = m_entriesByUuid.constFind(channel->uuid());
		if (entry == m_entriesByUuid.cend())
			continue;
		states.append({channel->uuid(), entry->visible, entry->active, entry->liveSessionMember, entry->liveEnabled, entry->liveState});
	}
	m_channelsArea->setChannels(channels, states, m_isLive);
}

void ChannelDashboardView::refreshLiveSessionArea()
{
	PLSChannelsArea::ChannelStates states;
	states.reserve(m_orderedUuids.size());
	for (const auto &uuid : m_orderedUuids) {
		const auto entry = m_entriesByUuid.constFind(uuid);
		if (entry == m_entriesByUuid.cend() || !entry->liveSessionMember)
			continue;
		states.append({uuid, entry->visible, entry->active, entry->liveSessionMember, entry->liveEnabled, entry->liveState});
	}
	m_channelsArea->updateChannelStates(states);
}

pls::ILiveChannels ChannelDashboardView::orderedChannels() const
{
	pls::ILiveChannels channels;
	for (const auto &uuid : m_orderedUuids) {
		const auto entry = m_entriesByUuid.constFind(uuid);
		if (entry == m_entriesByUuid.constEnd())
			continue;
		if (const auto platformValue = platform(entry->platformId); platformValue) {
			if (const auto channel = platformValue->getChannelById(entry->channelId); channel)
				channels.append(channel);
		}
	}
	return channels;
}

pls::ILiveChannels ChannelDashboardView::channelsInDisplayOrder(const pls::ILiveChannels &channels) const
{
	if (channels.size() < 2 || m_orderedUuids.isEmpty())
		return channels;

	QHash<QString, int> inputIndexByUuid;
	inputIndexByUuid.reserve(channels.size());
	for (int index = 0; index < channels.size(); ++index) {
		const auto &channel = channels.at(index);
		if (channel && !inputIndexByUuid.contains(channel->uuid()))
			inputIndexByUuid.insert(channel->uuid(), index);
	}

	QSet<int> usedIndexes;
	pls::ILiveChannels ordered;
	ordered.reserve(channels.size());
	for (const auto &uuid : m_orderedUuids) {
		const auto found = inputIndexByUuid.constFind(uuid);
		if (found == inputIndexByUuid.constEnd() || usedIndexes.contains(found.value()))
			continue;
		ordered.append(channels.at(found.value()));
		usedIndexes.insert(found.value());
	}
	for (int index = 0; index < channels.size(); ++index) {
		if (!usedIndexes.contains(index))
			ordered.append(channels.at(index));
	}
	return ordered;
}

ChannelEntry *ChannelDashboardView::findEntry(const QString &uuid)
{
	const auto found = m_entriesByUuid.find(uuid);
	return found == m_entriesByUuid.end() ? nullptr : &found.value();
}

const ChannelEntry *ChannelDashboardView::findEntry(const QString &uuid) const
{
	const auto found = m_entriesByUuid.constFind(uuid);
	return found == m_entriesByUuid.constEnd() ? nullptr : &found.value();
}

pls::ILivePlatformPtr ChannelDashboardView::platform(pls::PlatformId id) const
{
	const auto found = std::find_if(m_platforms.cbegin(), m_platforms.cend(), [id](const auto &platformValue) { return platformValue && platformValue->id() == id; });
	return found == m_platforms.cend() ? pls::ILivePlatformPtr{} : *found;
}

pls::ILivePlatformPtr ChannelDashboardView::availablePlatform(pls::PlatformId id) const
{
	const auto found = std::find_if(m_availablePlatforms.cbegin(), m_availablePlatforms.cend(), [id](const auto &platformValue) { return platformValue && platformValue->id() == id; });
	return found == m_availablePlatforms.cend() ? pls::ILivePlatformPtr{} : *found;
}

QString ChannelDashboardView::entryPlatformOrderKey(const pls::ILivePlatformPtr &platformValue, const pls::ILiveChannelPtr &channel) const
{
	if (!platformValue)
		return {};
	if (const auto custom = std::dynamic_pointer_cast<pls::ICustomRtmpPlatform>(platformValue); custom && channel) {
		if (custom->channelName(channel).trimmed().compare(pls::ICustomRtmpPlatform::INSTAGRAM_CHANNEL_NAME, Qt::CaseInsensitive) == 0)
			return pls::ICustomRtmpPlatform::INSTAGRAM_CHANNEL_NAME;
	}
	const auto order = PlatformCatalog::instance().order();
	for (const QString &key : order) {
		for (const QString &alias : platformValue->syncName()) {
			if (alias.compare(key, Qt::CaseInsensitive) == 0)
				return key;
		}
	}
	return platformValue->syncName().value(0).trimmed();
}

void ChannelDashboardView::refreshEntryPlatformOrderKeys()
{
	for (auto it = m_entriesByUuid.begin(); it != m_entriesByUuid.end(); ++it) {
		const auto platformValue = platform(it->platformId);
		const auto channel = platformValue ? platformValue->getChannelById(it->channelId) : pls::ILiveChannelPtr{};
		it->platformOrderKey = entryPlatformOrderKey(platformValue, channel);
	}
}

int ChannelDashboardView::platformOrderIndex(const QString &platformOrderKey)
{
	if (m_orderIndex.isEmpty()) {
		const QStringList order = PlatformCatalog::instance().order();
		for (int i = 0; i < order.size(); ++i)
			m_orderIndex.insert(order.at(i).toLower(), i);
	}
	return m_orderIndex.value(platformOrderKey.toLower(), m_orderIndex.size());
}

void ChannelDashboardView::sortChannelEntries()
{
	// Preserve each platform's channel order within a group (Custom RTMP: newest first).
	std::stable_sort(m_orderedUuids.begin(), m_orderedUuids.end(), [this](const QString &leftUuid, const QString &rightUuid) {
		const auto &left = m_entriesByUuid[leftUuid];
		const auto &right = m_entriesByUuid[rightUuid];
		const int leftIndex = platformOrderIndex(left.platformOrderKey);
		const int rightIndex = platformOrderIndex(right.platformOrderKey);
		if (leftIndex != rightIndex)
			return leftIndex < rightIndex;
		return false;
	});
}

void ChannelDashboardView::refreshSessionPhase()
{
	const auto phase = pls::frontendStreamingEvent();
	m_channelsArea->setInteractionBlocked(phase == OBS_FRONTEND_EVENT_STREAMING_STARTING || phase == OBS_FRONTEND_EVENT_STREAMING_STOPPING);
	m_channelsArea->refreshSessionPhase();
	if (phase == OBS_FRONTEND_EVENT_STREAMING_STARTED)
		m_isLive = true;
	else if (phase == OBS_FRONTEND_EVENT_STREAMING_STOPPED)
		m_isLive = false;
	m_channelsArea->setLiveState(m_isLive);
}

pls::DashboardActivationPolicy ChannelDashboardView::activePolicy(const ChannelEntry &entry) const
{
	if (const auto platformValue = platform(entry.platformId); platformValue) {
		return platformValue->dashboardChannelActivePolicy(platformValue->getChannelById(entry.channelId));
	}
	return {};
}

QList<ChannelEntry *> ChannelDashboardView::activeEntriesForPlatform(pls::PlatformId platformId, const QString &exceptChannelId)
{
	QList<ChannelEntry *> result;
	for (const auto &uuid : m_orderedUuids) {
		auto *entry = findEntry(uuid);
		if (entry && entry->platformId == platformId && entry->channelId != exceptChannelId && entry->active)
			result.append(entry);
	}
	return result;
}

ChannelEntry *ChannelDashboardView::firstActiveExclusiveEntry()
{
	for (const auto &uuid : m_orderedUuids) {
		auto *entry = findEntry(uuid);
		if (entry && entry->active && activePolicy(*entry).exclusiveAcrossDashboard)
			return entry;
	}
	return nullptr;
}

int ChannelDashboardView::activeChannelCount() const
{
	return static_cast<int>(std::count_if(m_entriesByUuid.cbegin(), m_entriesByUuid.cend(), [](const auto &entry) { return entry.active; }));
}

int ChannelDashboardView::liveEnabledChannelCount() const
{
	return static_cast<int>(std::count_if(m_entriesByUuid.cbegin(), m_entriesByUuid.cend(), [](const auto &entry) { return entry.liveSessionMember && entry.liveEnabled; }));
}

int ChannelDashboardView::maxActiveDashboardChannels() const
{
	return m_owner.maxActiveDashboardChannels();
}

void ChannelDashboardView::setEntryActive(ChannelEntry &entry, bool active)
{
	entry.active = active;
	for (auto &item : m_uiData.channels) {
		if (item.platformId == entry.platformId && item.channelId == entry.channelId) {
			item.active = active;
			item.visible = entry.visible;
			break;
		}
	}
}

bool ChannelDashboardView::confirmAlert(const QString &message, const QString &title)
{
	const auto alertTitle = title.isEmpty() ? platformTr("Alert.Title") : title;
	return pls_alert_view(this, alertTitle, message, {{QDialogButtonBox::Ok, platformTr("OK")}, {QDialogButtonBox::Cancel, platformTr("Cancel")}}, QDialogButtonBox::Cancel) ==
	       QDialogButtonBox::Ok;
}

void ChannelDashboardView::showAlert(const QString &messageKey)
{
	pls_alert_view(this, platformTr("Alert.Title"), platformTr(messageKey), {{QDialogButtonBox::Ok, platformTr("OK")}}, QDialogButtonBox::Ok);
}

void ChannelDashboardView::restoreActiveSwitch(const ChannelEntry &entry)
{
	m_channelsArea->setChannelState(entry.uuid(), entry.visible, entry.active);
}

void ChannelDashboardView::restoreLiveSwitch(const ChannelEntry &entry)
{
	m_channelsArea->setLiveChannelAvailability(entry.uuid(), entry.liveSessionMember, entry.liveEnabled);
}

void ChannelDashboardView::syncActiveState(const pls::IChannelDashboard::UiData &uiData)
{
	m_uiData = uiData;
	for (const auto &item : m_uiData.channels) {
		const QString uuid = pls_platform_id_name(item.platformId) + QLatin1Char('-') + item.channelId;
		if (auto *entry = findEntry(uuid); entry) {
			entry->visible = item.visible;
			entry->active = item.active;
		}
	}
}

void ChannelDashboardView::handleActiveChanged(const QString &uuid, bool requestedActive)
{
	auto *target = findEntry(uuid);
	if (!target)
		return;
	const auto direction = target->direction;
	const auto rejectActiveChange = [this, uuid]() {
		if (const auto *current = findEntry(uuid); current)
			restoreActiveSwitch(*current);
	};
	if (m_isLive) {
		restoreLiveSwitch(*target);
		return;
	}

	if (!requestedActive) {
		if (!target->active) {
			rejectActiveChange();
			return;
		}
		commitActiveChanges({{uuid, false}}, pls::SaveMode::Immediate);
		return;
	}

	const auto &targetPolicy = activePolicy(*target);
	if (m_owner.isDualOutputEnabled() && targetPolicy.exclusiveAcrossDashboard && showLimitedAlert(target, targetPolicy, requestedActive, direction)) {
		rejectActiveChange();
		return;
	}
	if (auto *oldExclusive = firstActiveExclusiveEntry()) {
		const auto oldExclusiveUuid = oldExclusive->uuid();
		const auto oldPlatform = platform(oldExclusive->platformId);
		const auto oldChannel = oldPlatform ? oldPlatform->getChannelById(oldExclusive->channelId) : nullptr;
		const bool samePlatformChildSwitch = oldExclusive->platformId == target->platformId && targetPolicy.singleActiveWithinPlatform;
		const auto warningChannel = samePlatformChildSwitch && oldPlatform ? oldPlatform->getChannelById(target->channelId) : oldChannel;
		const char *warningKey = samePlatformChildSwitch ? "Channels.ChildDisableWarning" : "Channels.NowDisableWarning";
		if (!confirmAlert(platformTr(warningKey).arg(ChannelDashboard::platformDisplayName(warningChannel)))) {
			rejectActiveChange();
			return;
		}
		if (!findEntry(uuid) || !findEntry(oldExclusiveUuid)) {
			rejectActiveChange();
			return;
		}
		commitActiveChanges({{oldExclusiveUuid, false}, {uuid, requestedActive}}, pls::SaveMode::Immediate);
		return;
	}

	if (!m_owner.isDualOutputEnabled() && targetPolicy.exclusiveAcrossDashboard) {
		QList<ActiveChange> changes;
		for (const auto &activeUuid : m_orderedUuids) {
			if (activeUuid != uuid) {
				const auto *activeEntry = findEntry(activeUuid);
				if (activeEntry && activeEntry->active)
					changes.append({activeUuid, false});
			}
		}
		changes.append({uuid, true});
		commitActiveChanges(changes, pls::SaveMode::Immediate);
		return;
	}

	if (showLimitedAlert(target, targetPolicy, requestedActive, direction)) {
		rejectActiveChange();
		return;
	}

	if (targetPolicy.singleActiveWithinPlatform) {
		const auto siblings = activeEntriesForPlatform(target->platformId, target->channelId);
		if (!siblings.isEmpty()) {
			const auto targetPlatform = platform(target->platformId);
			const auto targetChannel = targetPlatform ? targetPlatform->getChannelById(target->channelId) : nullptr;
			QList<ActiveChange> changes;
			for (const auto *sibling : siblings)
				changes.append({sibling->uuid(), false});
			changes.append({uuid, true});
			if (!confirmAlert(platformTr("Channels.ChildDisableWarning").arg(ChannelDashboard::platformDisplayName(targetChannel)))) {
				rejectActiveChange();
				return;
			}
			if (!findEntry(uuid)) {
				rejectActiveChange();
				return;
			}
			commitActiveChanges(changes, pls::SaveMode::Immediate);
			return;
		}
	}

	commitActiveChanges({{uuid, requestedActive}}, pls::SaveMode::Immediate);
}

void ChannelDashboardView::handleDirectionChanged(const QString &uuid, pls::DualOutput direction)
{
	if (direction != pls::Horizontal && direction != pls::Vertical)
		return;
	auto *target = findEntry(uuid);
	if (!target || target->direction == direction)
		return;
	if (showLimitedAlert(target, activePolicy(*target), target->active, direction))
		return;

	for (auto &item : m_uiData.channels) {
		if (item.platformId == target->platformId && item.channelId == target->channelId) {
			item.dualOutput = direction;
			m_owner.saveDashboardUiData(m_uiData, pls::SaveMode::Immediate);
			refreshDirectionStates(m_owner.dashboardUiData());
			return;
		}
	}
}

bool ChannelDashboardView::showLimitedAlert(ChannelEntry *entry, const pls::DashboardActivationPolicy &policy, bool requestedActive, pls::DualOutput direction)
{
	if (!entry || !requestedActive)
		return false;
	const int activeCount = activeChannelCount();
	const int totalLimit = m_owner.maxActiveDashboardChannels();
	if (m_owner.isDualOutputEnabled() && (direction == pls::Horizontal || direction == pls::Vertical)) {
		if (policy.exclusiveAcrossDashboard) {
			const auto platformValue = platform(entry->platformId);
			const auto channel = platformValue ? platformValue->getChannelById(entry->channelId) : nullptr;
			m_owner.showSimpleError(this, platformTr(QStringLiteral("Channels.Dont.Use.DualOutput")).arg(ChannelDashboard::platformDisplayName(channel)));
			return true;
		}

		if (!entry->active && activeCount >= totalLimit) {
			m_owner.showSimpleError(this, platformTr(QStringLiteral("Channels.info.selectedLimited")));
			return true;
		}
		return false;
	}

	if (!entry->active && activeCount >= totalLimit) {
		m_owner.showSimpleError(this, platformTr(QStringLiteral("Channels.info.selectedLimited")));
		return true;
	}
	return false;
}
void ChannelDashboardView::commitActiveChanges(const QList<ActiveChange> &changes, pls::SaveMode mode)
{
	const auto before = m_uiData;
	for (const auto &change : changes) {
		for (auto &item : m_uiData.channels) {
			const QString uuid = pls_platform_id_name(item.platformId) + QLatin1Char('-') + item.channelId;
			if (uuid == change.uuid) {
				item.active = change.active;
				break;
			}
		}
	}
	m_owner.saveDashboardUiData(m_uiData, mode);

	m_uiData = m_owner.dashboardUiData();
	for (const auto &change : changes) {
		auto *entry = findEntry(change.uuid);
		if (!entry)
			continue;
		const auto *item = findUiChannel(m_uiData, entry->platformId, entry->channelId);
		if (!item)
			continue;
		entry->visible = item->visible;
		entry->active = item->active;
		entry->direction = item->dualOutput;
		m_channelsArea->setChannelState(change.uuid, entry->visible, entry->active);
		const auto *previous = findUiChannel(before, entry->platformId, entry->channelId);
		if (previous && previous->active != item->active) {
			PLS_INFO("ChannelDashboard", "[channelActiveChanged] platform=%s channel=%s active=%s", qUtf8Printable(pls_platform_id_name(entry->platformId)),
				 qUtf8Printable(pls_masking_person_info(entry->channelName)), pls_bool_2_string(item->active));
			emit pls_event_bus() -> channelActiveChanged(entry->platformId, entry->channelId, item->active);
		}
	}
}

void ChannelDashboardView::applyActiveLimit()
{
	const int totalLimit = maxActiveDashboardChannels();
	const int horizontalLimit = m_owner.maxActiveDashboardChannels(pls::Horizontal);
	const int verticalLimit = m_owner.maxActiveDashboardChannels(pls::Vertical);
	QList<ActiveChange> changes;
	int activeCount = 0;
	int horizontalCount = 0;
	int verticalCount = 0;
	for (const auto &uuid : m_orderedUuids) {
		const auto *entry = findEntry(uuid);
		if (!entry || !entry->active)
			continue;
		const auto direction = m_owner.getDualOutput(uuid);
		const bool overTotalLimit = activeCount >= totalLimit;
		const bool overDirectionLimit = (direction == pls::Horizontal && horizontalCount >= horizontalLimit) || (direction == pls::Vertical && verticalCount >= verticalLimit);
		if (overTotalLimit || overDirectionLimit) {
			changes.append({uuid, false});
			continue;
		}
		++activeCount;
		if (direction == pls::Horizontal)
			++horizontalCount;
		else if (direction == pls::Vertical)
			++verticalCount;
	}
	if (changes.isEmpty())
		return;
	commitActiveChanges(changes, pls::SaveMode::Immediate);
}

void ChannelDashboardView::handleDisconnectRequested(const pls::ILiveChannelPtr &channel)
{
	if (!channel || !channel->platform() || m_isLive)
		return;
	const auto platformId = channel->platform()->id();
	const auto channelId = channel->id();
	const auto channelUuid = channel->uuid();

	if (!confirmAlert(platformTr("Channels.DisconnectWarning").arg(channel->platform()->displayName()), platformTr("Channels.Confirm")))
		return;
	const auto *currentEntry = findEntry(channelUuid);
	if (m_isLive || !currentEntry || currentEntry->platformId != platformId || currentEntry->channelId != channelId)
		return;

	if (platformId == pls::PlatformId::CustomRtmp) {
		PLS_INFO("ChannelDashboard", "[disconnectDashboardPlatform] removing custom channel: %s", qUtf8Printable(channelId));
		auto actionCB = [channelId](auto &&started, auto &&ok, auto &&failed) {
			const auto custom = pls_query_instance<pls::ICustomRtmpPlatform>(pls::IID::LivePlatform, pls::PlatformId::CustomRtmp);
			custom->removeCustomChannel(channelId, nullptr, std::move(started), std::move(ok), std::move(failed));
		};
		m_owner.runCustomOperation([](bool) {}, actionCB);
		return;
	}
	showGlobalLoading(true);

	pls_async_call_mt(this, [this, platformId]() {
		m_owner.disconnectDashboardPlatform(platformId);
		showGlobalLoading(false);
	});
}
