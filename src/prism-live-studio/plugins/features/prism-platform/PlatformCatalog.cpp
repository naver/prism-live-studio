/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PlatformCatalog.h"

#include <QGuiApplication>
#include <QPixmapCache>
#include <QThread>

#include <algorithm>

#include <libprism.h>
#include <ICustomRtmpPlatform.h>
#include <liblog.h>
#include <libutils-api.h>
#include <obs-module.h>

namespace {

const QJsonObject &supportedPlatformsMap()
{
	static const QJsonObject map{
		{QStringLiteral("Twitch"), QJsonObject{}},
		{QStringLiteral("YouTube"), QJsonObject{}},
		{QStringLiteral("Facebook"), QJsonObject{}},
		{QStringLiteral("Band"), QJsonObject{}},
		{QStringLiteral("Soop"), QJsonObject{}},
		{QStringLiteral("Kick"), QJsonObject{}},
		{pls::ICustomRtmpPlatform::INSTAGRAM_CHANNEL_NAME,
		 QJsonObject{{QStringLiteral("platform"), QStringLiteral("Custom RTMP")}, {QStringLiteral("name"), pls::ICustomRtmpPlatform::INSTAGRAM_CHANNEL_NAME}}},
		{QStringLiteral("CustomRtmp"), QJsonObject{}},
	};
	return map;
}

QString policyName(const QJsonObject &rawValue)
{
	const QJsonValue value = rawValue.value(QStringLiteral("name"));
	if (value.isString())
		return value.toString().trimmed();
	if (!value.isObject())
		return {};

	const QJsonObject names = value.toObject();
	const QString language = pls_get_current_language_short_str().trimmed().toUpper();
	QString result = names.value(language).toString().trimmed();
	if (result.isEmpty())
		result = names.value(QStringLiteral("EN")).toString().trimmed();
	return result;
}

} // namespace

PlatformCatalog &PlatformCatalog::instance()
{
	static PlatformCatalog catalog;
	return catalog;
}

QStringList PlatformCatalog::order() const
{
	static const QStringList platforms{
		QStringLiteral("YouTube"),                        //
		QStringLiteral("Facebook"),                       //
		QStringLiteral("Twitch"),                         //
		QStringLiteral("Kick"),                           //
		QStringLiteral("Band"),                           //
		QStringLiteral("Soop"),                           //
		pls::ICustomRtmpPlatform::INSTAGRAM_CHANNEL_NAME, //
		QStringLiteral("CustomRtmp"),                     //
	};
	return platforms;
}

bool PlatformCatalog::isSupportPlatform(const pls::ILivePlatformPtr &platform) const
{
	if (!platform)
		return false;

	const QStringList aliases = platform->syncName();
	if (aliases.isEmpty())
		return false;

	const QStringList supportedPlatforms = order();
	return std::any_of(aliases.cbegin(), aliases.cend(), [&supportedPlatforms](const QString &alias) {
		return std::any_of(supportedPlatforms.cbegin(), supportedPlatforms.cend(), [&alias](const QString &supported) { return alias.compare(supported, Qt::CaseInsensitive) == 0; });
	});
}

QJsonObject PlatformCatalog::raw(const QString &key) const
{
	return supportedPlatformsMap().value(key).toObject();
}

QString PlatformCatalog::name(const QString &key, const QJsonObject &rawValue, const pls::ILivePlatformPtr &platform) const
{
	if (const QString result = policyName(rawValue); !result.isEmpty())
		return result;
	if (platform) {
		const QString result = platform->displayName().trimmed();
		if (!result.isEmpty())
			return result;
	}
	return key;
}

QString PlatformCatalog::route(const QString &key, const QJsonObject &rawValue) const
{
	const QString value = rawValue.value(QStringLiteral("platform")).toString().trimmed();
	return value.isEmpty() ? key : value;
}

QVector<PlatformCatalog::ResolvedEntry> PlatformCatalog::resolveEntries(const pls::ILivePlatforms &platforms) const
{
	const auto matchPlatform = [&platforms](const QString &key, const QString &route) {
		pls::ILivePlatforms matches;
		for (const auto &platform : platforms) {
			if (!platform)
				continue;
			const QStringList aliases = platform->syncName();
			if (std::any_of(aliases.cbegin(), aliases.cend(), [&key](const QString &alias) { return alias.compare(key, Qt::CaseInsensitive) == 0; }))
				matches.append(platform);
		}
		if (matches.isEmpty()) {
			for (const auto &platform : platforms) {
				if (!platform)
					continue;
				const QStringList aliases = platform->syncName();
				if (std::any_of(aliases.cbegin(), aliases.cend(), [&route](const QString &alias) { return alias.compare(route, Qt::CaseInsensitive) == 0; }))
					matches.append(platform);
			}
		}
		if (matches.size() > 1)
			PLS_ERROR("PlatformCatalog", "multiple plugins match supported platform '%s'", key.toUtf8().constData());
		return matches.isEmpty() ? pls::ILivePlatformPtr{} : matches.first();
	};

	QVector<ResolvedEntry> entries;
	for (const QString &key : order()) {
		ResolvedEntry entry;
		entry.key = key;
		entry.raw = raw(key);
		const QString resolvedRoute = route(key, entry.raw);
		entry.platform = matchPlatform(entry.key, resolvedRoute);
		if (!entry.platform) {
			continue;
		}
		entry.name = name(entry.key, entry.raw, entry.platform);
		if (entry.platform->id() == pls::PlatformId::CustomRtmp) {
			entry.connected = false;
		} else {
			entry.connected = entry.platform && !entry.platform->getChannels().isEmpty();
		}
		entries.append(entry);
	}
	return entries;
}

QIcon PlatformCatalog::addChannelCardIcon(const QString &key, const pls::ILivePlatformPtr &platform, pls::IOBSThemeAPIPtr theme) const
{
	QIcon icon;
	const QString normalPath = platform ? platform->addChannelCardIcon(key, theme).trimmed() : QString();
	if (!normalPath.isEmpty()) {
		icon.addFile(normalPath, QSize(), QIcon::Normal);
		icon.addFile(normalPath, QSize(), QIcon::Disabled);
	}
	return icon;
}

QPixmap PlatformCatalog::channelBadge(const pls::ILiveChannelPtr &channel, const QSize &size)
{
	if (!channel)
		return {};
	const auto platform = channel->platform();
	if (!platform)
		return {};
	if (const auto *badgeProvider = dynamic_cast<const pls::IChannelBadgeProvider *>(channel.get())) {
		if (const auto icon = badgeProvider->channelBadgeIcon(); !icon.isNull())
			return icon.pixmap(size);
	}

	Q_ASSERT(qGuiApp && QThread::currentThread() == qGuiApp->thread());
	const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	// Normal badges use fixed per-platform assets and can be shared across channels.
	const QString cacheKey = QStringLiteral("prism-platform/channel-badge/normal/%1/%2x%3/dpr=%4/theme=%5")
					 .arg(pls_platform_id_name(platform->id()))
					 .arg(size.width())
					 .arg(size.height())
					 .arg(qGuiApp->devicePixelRatio(), 0, 'g', 17)
					 .arg(theme ? theme->id() : QString{});
	QPixmap badge;
	if (QPixmapCache::find(cacheKey, &badge))
		return badge;

	if (const auto icon = platform->channelIcon(false); !icon.isNull()) {
		badge = icon.pixmap(size);
		if (!badge.isNull())
			QPixmapCache::insert(cacheKey, badge);
	}

	return badge;
}
