/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "CustomRtmpServerUtils.h"

#include "CustomRtmpLocale.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <liblog.h>
#include <libprism.h>
#include <libutils-api.h>
#include <obs.hpp>
#include <QUrl>

bool CustomRtmpServerUtils::g_isUsingTwitchIngestServers = false;

namespace {
constexpr auto LogModule = "CustomRtmpServerUtils";

QJsonObject twitchIngestObject()
{
	QJsonObject object;
	const auto servicePath = pls_get_app_user_data_file_path_pn(QStringLiteral("/plugin_config/rtmp-services/twitch_ingests.json"), false);
	if (!os_file_exists(servicePath.toUtf8().constData())) {
		return {};
	}

	QString error;
	if (!pls_read_json(object, servicePath, &error)) {
		object = {};
		PLS_ERROR(LogModule, "Failed to read Twitch ingest cache: path=%s, error=%s", servicePath.toUtf8().constData(), error.toUtf8().constData());
	}
	return object;
}

} // namespace

namespace CustomRtmpServerUtils {

QList<QPair<QString, QString>> twitchIngestServers()
{
	static QList<QPair<QString, QString>> s_servers{};
	if (!s_servers.isEmpty()) {
		return s_servers;
	}
	QList<QPair<QString, QString>> servers;
	const auto ingests = twitchIngestObject().value(QStringLiteral("ingests")).toArray();
	for (const auto &ingest : ingests) {
		const auto ingestObject = ingest.toObject();
		const auto name = ingestObject.value(QStringLiteral("name")).toString();
		auto server = ingestObject.value(QStringLiteral("url_template")).toString();
		const auto lastSlash = server.lastIndexOf('/');
		if (lastSlash >= 0)
			server = server.left(lastSlash);
		if (!name.isEmpty() && !server.isEmpty())
			servers.append({name, server});
	}
	if (!servers.isEmpty())
		servers.first().first = customRtmpTr("setting.output.server.auto");

	s_servers = servers;
	g_isUsingTwitchIngestServers = !s_servers.isEmpty();
	return servers;
}

QList<QPair<QString, QString>> obsServiceServers(const QString &serviceName)
{
	QList<QPair<QString, QString>> servers;
	auto *properties = obs_get_service_properties("rtmp_common");
	if (!properties)
		return servers;

	auto *settings = obs_data_create();
	auto *services = obs_properties_get(properties, "service");
	if (!settings || !services) {
		if (settings)
			obs_data_release(settings);
		obs_properties_destroy(properties);
		return servers;
	}

	obs_data_set_string(settings, "service", serviceName.toUtf8().constData());
	obs_property_modified(services, settings);
	auto *serverList = obs_properties_get(properties, "server");
	if (serverList) {
		const auto count = obs_property_list_item_count(serverList);
		for (size_t index = 0; index < count; ++index) {
			const auto *name = obs_property_list_item_name(serverList, index);
			const auto *server = obs_property_list_item_string(serverList, index);
			if (name && *name && server && *server)
				servers.append({QString::fromUtf8(name), QString::fromUtf8(server)});
		}
	}

	obs_data_release(settings);
	obs_properties_destroy(properties);
	return servers;
}

QList<QPair<QString, QString>> rtmpPresets()
{
	QList<QPair<QString, QString>> presets;
	auto *module = obs_get_module("rtmp-services");
	if (!module)
		return presets;
	const BPtr<char> path = obs_find_module_file(module, "services.json");
	QJsonObject catalog;
	if (!path.Get() || !pls_read_json(catalog, QString::fromUtf8(path.Get())))
		return presets;

	static const QMap<QString, QString> displayNames{{QStringLiteral("Twitch"), QStringLiteral("Twitch")},
						  {QStringLiteral("YouTube - RTMPS"), QStringLiteral("YouTube")},
						  {QStringLiteral("Facebook Live"), QStringLiteral("Facebook")},
						  {QStringLiteral("KakaoTV"), QStringLiteral("kakaoTV")},
						  {QStringLiteral("Kick"), QStringLiteral("Kick")},
						  {QStringLiteral("DLive"), QStringLiteral("DLive")},
						  {QStringLiteral("Instagram"), QStringLiteral("Instagram")}};
	for (const auto &entry : catalog.value(QStringLiteral("services")).toArray()) {
		const auto service = entry.toObject();
		const auto name = displayNames.value(service.value(QStringLiteral("name")).toString());
		if (name.isEmpty())
			continue;
		for (const auto &server : service.value(QStringLiteral("servers")).toArray()) {
			const auto url = server.toObject().value(QStringLiteral("url")).toString();
			const QUrl address(url);
			if (!address.isValid() || address.host().isEmpty() || (address.scheme() != QStringLiteral("rtmp") && address.scheme() != QStringLiteral("rtmps")))
				continue;
			presets.append({name, url});
			break;
		}
	}
	return presets;
}

QList<QPair<QString, QString>> initTwitchServer()
{
	auto servers = twitchIngestServers();
	if (!servers.isEmpty())
		return servers;

	servers = obsServiceServers(QStringLiteral("Twitch"));
	if (!servers.isEmpty() && servers.first().second == QStringLiteral("auto"))
		servers.removeFirst();
	return servers;
}

} // namespace CustomRtmpServerUtils
