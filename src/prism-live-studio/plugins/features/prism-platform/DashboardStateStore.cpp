/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "DashboardStateStore.h"

#include <algorithm>

#include <QByteArray>
#include <QCborValue>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSaveFile>
#include <QSet>
#include <QUuid>

#include <liblog.h>
#include <libutils-api.h>
#include <obs-module.h>
#include <util/bmem.h>

namespace {
constexpr int kDashboardUiSaveDelayMs = 30 * 1000;
const QString kDashboardKey = QStringLiteral("dashboard");
constexpr auto kDashboardPlatformExtensionsKey = "dashboardPlatformExtensions";
constexpr auto kLinkedLoginIdentitiesKey = "linkedLoginIdentities";
constexpr auto kAutoConnectSuppressedKey = "autoConnectSuppressed";

QString moduleConfigFile(const char *name)
{
	char *path = obs_module_config_path(name);
	if (!path)
		return {};
	const QString result = QString::fromUtf8(path);
	bfree(path);
	return result;
}

QJsonObject readJsonObject(const QString &path)
{
	if (path.isEmpty() || !QFile::exists(path))
		return {};

	QJsonObject obj;
	if (pls_read_json_cbor(obj, path))
		return obj;

	if (pls_read_json(obj, path))
		return obj;

	PLS_ERROR("DashboardStateStore", "invalid or corrupted state file: %s", qUtf8Printable(path));
	return {};
}

QJsonObject channelToJson(const pls::PlatformChannelData &channel)
{
	return {{QStringLiteral("id"), channel.id}, {QStringLiteral("name"), channel.name}, {QStringLiteral("raw"), channel.raw}};
}

QJsonObject platformStateToJson(const pls::PlatformState &state)
{
	QJsonArray channels;
	for (const auto &channel : state.channels)
		channels.append(channelToJson(channel));
	return {{QStringLiteral("token"), state.token}, {QStringLiteral("channels"), channels}};
}

QJsonObject withPlatformState(QJsonObject root, pls::PlatformId platformId, const pls::PlatformState &state)
{
	QJsonObject dashboardRoot = root.value(kDashboardKey).toObject();
	const QString key = pls_platform_id_name(platformId);
	if (state.channels.isEmpty())
		dashboardRoot.remove(key);
	else
		dashboardRoot.insert(key, platformStateToJson(state));
	root.insert(kDashboardKey, dashboardRoot);
	return root;
}

bool backupUnreadablePlatformState(const QString &source, const QString &destination)
{
#ifdef Q_OS_WIN
	// A damaged legacy file can still contain readable credentials. Protect its exact bytes, including empty files.
	QFile file(source);
	if (!file.open(QIODevice::ReadOnly))
		return false;
	QByteArray bytes = file.readAll();
	if (file.error() != QFileDevice::NoError) {
		pls::clearPlatformStateBytes(bytes);
		return false;
	}
	const QJsonObject backup{{QStringLiteral("originalBytesBase64"), QString::fromLatin1(bytes.toBase64())}};
	pls::clearPlatformStateBytes(bytes);
	return pls::writePlatformStateFile(destination, backup);
#else
	return QFile::copy(source, destination);
#endif
}

pls::PlatformState platformStateFromJson(const QJsonObject &object)
{
	pls::PlatformState state;
	if (object.value(QStringLiteral("token")).isObject())
		state.token = object.value(QStringLiteral("token")).toObject();
	const auto channelsValue = object.value(QStringLiteral("channels"));
	if (!channelsValue.isArray())
		return state;

	QHash<QString, int> indexes;
	for (const auto &value : channelsValue.toArray()) {
		if (!value.isObject())
			continue;
		const auto channelObject = value.toObject();
		const QString id = channelObject.value(QStringLiteral("id")).toString();
		const QString name = channelObject.value(QStringLiteral("name")).toString();
		if (id.isEmpty() || name.isEmpty())
			continue;
		pls::PlatformChannelData channel{id, name, channelObject.value(QStringLiteral("raw")).toObject()};
		const auto duplicate = indexes.constFind(id);
		if (duplicate == indexes.constEnd()) {
			indexes.insert(id, state.channels.size());
			state.channels.append(channel);
		} else {
			state.channels[duplicate.value()] = channel;
		}
	}
	return state;
}

QString dashboardChannelKey(pls::PlatformId platformId, const QString &channelId)
{
	return pls_platform_id_name(platformId) + QLatin1Char('\n') + channelId;
}

QJsonObject uiDataToJson(const pls::IChannelDashboard::UiData &data)
{
	QJsonArray channels;
	for (const auto &channel : data.channels) {
		channels.append(QJsonObject{{QStringLiteral("platformId"), pls_platform_id_name(channel.platformId)},
					    {QStringLiteral("channelId"), channel.channelId},
					    {QStringLiteral("visible"), channel.visible},
					    {QStringLiteral("active"), channel.active},
					    {QStringLiteral("dualOutput"), static_cast<int>(channel.dualOutput)}});
	}
	return {{QStringLiteral("channels"), channels}};
}
} // namespace

DashboardStateStore::DashboardStateStore(QObject *parent)
	: QObject(parent), m_platformStatePath(moduleConfigFile("platform_state.json")), m_dashboardUiStatePath(moduleConfigFile("dashboard_ui_state.json"))
{
	for (const auto &path : {m_platformStatePath, m_dashboardUiStatePath}) {
		if (!path.isEmpty())
			QDir().mkpath(QFileInfo(path).absolutePath());
	}
	m_uiSaveTimer.setSingleShot(true);
	connect(&m_uiSaveTimer, &QTimer::timeout, this, &DashboardStateStore::flushDashboardUiBestEffort);
}

DashboardStateStore::~DashboardStateStore()
{
	flushAllBestEffort();
}

void DashboardStateStore::load()
{
	m_saveSuppressed = false;
	loadPlatformState();
	loadDashboardUiState();
	flushPlatformStateBestEffort();
}

pls::PlatformState DashboardStateStore::platformState(pls::PlatformId platformId) const
{
	return platformStateFromJson(platformStateJson(platformId));
}

QJsonObject DashboardStateStore::platformStateJson(pls::PlatformId platformId) const
{
	const auto dashboardValue = m_platformRoot.value(kDashboardKey);
	if (!dashboardValue.isObject())
		return {};
	const auto platformValue = dashboardValue.toObject().value(pls_platform_id_name(platformId));
	return platformValue.isObject() ? platformValue.toObject() : QJsonObject{};
}

void DashboardStateStore::setPlatformState(pls::PlatformId platformId, const pls::PlatformState &state)
{
	m_platformRoot = withPlatformState(m_platformRoot, platformId, state);
}

bool DashboardStateStore::saveUserLogin(pls::PlatformId platformId, const pls::PlatformState &state)
{
	if (m_saveSuppressed)
		return false;

	QJsonObject root = m_platformRoot;
	QString backupPath;
	if (m_platformFileFormat == pls::PlatformStateFormat::Unreadable) {
		// The file may have been locked at startup. Keep any accounts we can now read.
		QJsonObject recovered;
		if (pls::readPlatformStateFile(m_platformStatePath, recovered) == pls::PlatformStateFormat::Unreadable) {
			backupPath = m_platformStatePath + QStringLiteral(".unreadable-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
			if (!backupUnreadablePlatformState(m_platformStatePath, backupPath))
				return false;
		} else if (!recovered.isEmpty()) {
			root = recovered;
		}
	}
	root = withPlatformState(root, platformId, state);
	if (!pls::writePlatformStateFile(m_platformStatePath, root)) {
		// QSaveFile leaves the original in place when the replacement fails.
		if (!backupPath.isEmpty())
			QFile::remove(backupPath);
		return false;
	}
	m_platformFileFormat = pls::PlatformStateFormat::Current;
	m_platformRoot = root;
	m_savedPlatformRoot = root;
	return true;
}

QJsonObject DashboardStateStore::platformExtensionState(pls::PlatformId platformId) const
{
	const auto extensionsValue = m_platformRoot.value(QLatin1String(kDashboardPlatformExtensionsKey));
	if (!extensionsValue.isObject())
		return {};
	const auto platformValue = extensionsValue.toObject().value(pls_platform_id_name(platformId));
	return platformValue.isObject() ? platformValue.toObject() : QJsonObject{};
}

void DashboardStateStore::setPlatformExtensionState(pls::PlatformId platformId, const QJsonObject &state)
{
	QJsonObject extensions = m_platformRoot.value(QLatin1String(kDashboardPlatformExtensionsKey)).toObject();
	const QString key = pls_platform_id_name(platformId);
	if (state.isEmpty())
		extensions.remove(key);
	else
		extensions.insert(key, state);
	if (extensions.isEmpty())
		m_platformRoot.remove(QLatin1String(kDashboardPlatformExtensionsKey));
	else
		m_platformRoot.insert(QLatin1String(kDashboardPlatformExtensionsKey), extensions);
}

QList<QPair<pls::PlatformId, QString>> DashboardStateStore::channelKeys() const
{
	QList<QPair<pls::PlatformId, QString>> result;
	const auto dashboardValue = m_platformRoot.value(kDashboardKey);
	if (!dashboardValue.isObject())
		return result;
	const auto dashboardRoot = dashboardValue.toObject();
	for (auto it = dashboardRoot.constBegin(); it != dashboardRoot.constEnd(); ++it) {
		bool ok = false;
		const auto platformId = pls_platform_id_from_name(it.key(), &ok);
		if (!ok || !it.value().isObject())
			continue;
		for (const auto &channel : platformStateFromJson(it.value().toObject()).channels)
			result.append({platformId, channel.id});
	}
	return result;
}

DashboardStateStore::OrderedUiData DashboardStateStore::orderedUiData(bool isDefaultActive) const
{
	OrderedUiData result;
	const auto currentKeys = channelKeys();

	QSet<QString> currentKeySet;
	for (const auto &key : currentKeys)
		currentKeySet.insert(dashboardChannelKey(key.first, key.second));

	QSet<QString> addedKeySet;
	for (const auto &saved : m_uiData.channels) {
		const QString key = dashboardChannelKey(saved.platformId, saved.channelId);
		if (!currentKeySet.contains(key) || addedKeySet.contains(key))
			continue;
		result.data.channels.append(saved);
		result.isNew.append(false);
		addedKeySet.insert(key);
	}

	QList<QPair<pls::PlatformId, QString>> newCustomRtmpKeys;
	for (const auto &key : currentKeys) {
		const QString channelKey = dashboardChannelKey(key.first, key.second);
		if (addedKeySet.contains(channelKey))
			continue;
		if (key.first == pls::PlatformId::CustomRtmp) {
			newCustomRtmpKeys.append(key);
			continue;
		}
		result.data.channels.append({key.first, key.second, true, isDefaultActive, pls::Horizontal});
		result.isNew.append(true);
		addedKeySet.insert(channelKey);
	}

	for (const auto &key : newCustomRtmpKeys) {
		const QString channelKey = dashboardChannelKey(key.first, key.second);
		result.data.channels.append({key.first, key.second, true, isDefaultActive, pls::Horizontal});
		result.isNew.append(true);
		addedKeySet.insert(channelKey);
	}

	return result;
}

pls::IChannelDashboard::UiData &DashboardStateStore::uiData()
{
	return m_uiData;
}

const pls::IChannelDashboard::UiData &DashboardStateStore::uiData() const
{
	return m_uiData;
}

void DashboardStateStore::saveUiData(const pls::IChannelDashboard::UiData &data, pls::SaveMode mode)
{
	m_uiData = data;
	if (mode == pls::SaveMode::Immediate) {
		m_uiSaveTimer.stop();
		flushDashboardUiBestEffort();
		return;
	}
	if (!m_uiSaveTimer.isActive())
		m_uiSaveTimer.start(kDashboardUiSaveDelayMs);
}

void DashboardStateStore::flushPlatformStateBestEffort()
{
	if (m_saveSuppressed || m_platformFileFormat == pls::PlatformStateFormat::Unreadable)
		return;
	if (m_platformFileFormat == pls::PlatformStateFormat::Current && m_platformRoot == m_savedPlatformRoot)
		return;
	if (!pls::writePlatformStateFile(m_platformStatePath, m_platformRoot)) {
		PLS_ERROR("DashboardStateStore", "save platform_state.json failed");
		return;
	}
	m_savedPlatformRoot = m_platformRoot;
	m_platformFileFormat = pls::PlatformStateFormat::Current;
}

void DashboardStateStore::flushDashboardUiBestEffort()
{
	if (m_saveSuppressed)
		return;
	const QJsonObject root = uiDataToJson(m_uiData);
	if (root == m_savedUiRoot)
		return;
	if (writeJsonWithQSaveFile(m_dashboardUiStatePath, root)) {
		m_savedUiRoot = root;
		return;
	}
	PLS_ERROR("DashboardStateStore", "save dashboard_ui_state.json failed");
	if (!m_uiSaveTimer.isActive())
		m_uiSaveTimer.start(kDashboardUiSaveDelayMs);
}

void DashboardStateStore::flushAllBestEffort()
{
	m_uiSaveTimer.stop();
	flushPlatformStateBestEffort();
	flushDashboardUiBestEffort();
}

void DashboardStateStore::resetOnAppLogout()
{
	m_saveSuppressed = true;
	m_uiSaveTimer.stop();

	m_platformRoot = {};
	m_savedPlatformRoot = {};
	m_uiData = {};
	m_savedUiRoot = {};

	if (!m_platformStatePath.isEmpty() && QFile::exists(m_platformStatePath)) {
		if (!QFile::remove(m_platformStatePath)) {
			PLS_ERROR("DashboardStateStore", "failed to remove platform state file on logout: %s", qUtf8Printable(m_platformStatePath));
		}
	}
	if (!m_dashboardUiStatePath.isEmpty() && QFile::exists(m_dashboardUiStatePath)) {
		if (!QFile::remove(m_dashboardUiStatePath)) {
			PLS_ERROR("DashboardStateStore", "failed to remove dashboard ui state file on logout: %s", qUtf8Printable(m_dashboardUiStatePath));
		}
	}
}

void DashboardStateStore::loadPlatformState()
{
	m_platformFileFormat = pls::readPlatformStateFile(m_platformStatePath, m_platformRoot);
	if (m_platformFileFormat == pls::PlatformStateFormat::Unreadable)
		PLS_ERROR("DashboardStateStore", "Unable to read platform state; preserving the existing file");
	m_savedPlatformRoot = m_platformRoot;
	m_platformRoot.remove(QLatin1String(kLinkedLoginIdentitiesKey));
	m_platformRoot.remove(QLatin1String(kAutoConnectSuppressedKey));
}

void DashboardStateStore::loadDashboardUiState()
{
	m_uiData = {};
	const QJsonObject root = readJsonObject(m_dashboardUiStatePath);
	const auto value = root.value(QStringLiteral("channels"));
	if (!value.isArray()) {
		m_savedUiRoot = uiDataToJson(m_uiData);
		return;
	}

	QHash<QString, int> indexes;
	for (const auto &itemValue : value.toArray()) {
		if (!itemValue.isObject())
			continue;
		const QJsonObject item = itemValue.toObject();
		if (!item.value(QStringLiteral("platformId")).isString() || !item.value(QStringLiteral("channelId")).isString() || !item.value(QStringLiteral("visible")).isBool() ||
		    !item.value(QStringLiteral("active")).isBool()) {
			continue;
		}
		bool ok = false;
		const auto platformId = pls_platform_id_from_name(item.value(QStringLiteral("platformId")).toString(), &ok);
		const QString channelId = item.value(QStringLiteral("channelId")).toString();
		if (!ok || channelId.isEmpty())
			continue;
		const auto directionValue = item.value(QStringLiteral("dualOutput"));
		const int direction = directionValue.isDouble() ? directionValue.toInt(static_cast<int>(pls::Horizontal)) : static_cast<int>(pls::Horizontal);
		const auto dualOutput = direction >= static_cast<int>(pls::Horizontal) && direction <= static_cast<int>(pls::Vertical) ? static_cast<pls::DualOutput>(direction) : pls::Horizontal;
		// 6.x displays every channel; ignore the obsolete 5.x hidden state.
		pls::IChannelDashboard::ChannelUiData channel{platformId, channelId, true, item.value(QStringLiteral("active")).toBool(), dualOutput};
		const QString key = dashboardChannelKey(platformId, channelId);
		const auto duplicate = indexes.constFind(key);
		if (duplicate == indexes.constEnd()) {
			indexes.insert(key, m_uiData.channels.size());
			m_uiData.channels.append(channel);
		} else {
			m_uiData.channels[duplicate.value()] = channel;
		}
	}
	m_savedUiRoot = uiDataToJson(m_uiData);
}

bool DashboardStateStore::writeJsonWithQSaveFile(const QString &path, const QJsonObject &root) const
{
	if (path.isEmpty())
		return false;

	const QFileInfo pathInfo(path);
	const QString fileName = pathInfo.fileName();
	if (!QDir().mkpath(pathInfo.absolutePath())) {
		PLS_ERROR("DashboardStateStore", "failed to create state directory for %s", qUtf8Printable(fileName));
		return false;
	}

	const QByteArray data = QCborValue::fromJsonValue(root).toCbor();
	QSaveFile file(path);
	if (!file.open(QIODevice::WriteOnly)) {
		PLS_ERROR("DashboardStateStore", "failed to open state file for writing %s: %s", qUtf8Printable(fileName), qUtf8Printable(file.errorString()));
		return false;
	}
	if (file.write(data) != data.size()) {
		PLS_ERROR("DashboardStateStore", "failed to write state file %s: %s", qUtf8Printable(fileName), qUtf8Printable(file.errorString()));
		return false;
	}
	if (!file.commit()) {
		PLS_ERROR("DashboardStateStore", "failed to commit state file %s: %s", qUtf8Printable(fileName), qUtf8Printable(file.errorString()));
		return false;
	}

	return true;
}
