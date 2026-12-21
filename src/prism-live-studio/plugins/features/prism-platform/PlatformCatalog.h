/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLATFORMCATALOG_H
#define PLATFORMCATALOG_H

#include <QIcon>
#include <QJsonObject>
#include <QPixmap>
#include <QSize>
#include <QStringList>
#include <QVector>

#include <ILivePlatform.h>

class PlatformCatalog final {
public:
	struct ResolvedEntry {
		QString key;
		QJsonObject raw;
		QString name;
		pls::ILivePlatformPtr platform;
		bool connected = false;
	};

	static PlatformCatalog &instance();

	QStringList order() const;
	QJsonObject raw(const QString &key) const;
	QString name(const QString &key, const QJsonObject &raw, const pls::ILivePlatformPtr &platform) const;
	QString route(const QString &key, const QJsonObject &raw) const;
	QIcon addChannelCardIcon(const QString &key, const pls::ILivePlatformPtr &platform, pls::IOBSThemeAPIPtr theme) const;
	QVector<ResolvedEntry> resolveEntries(const pls::ILivePlatforms &platforms) const;
	QPixmap channelBadge(const pls::ILiveChannelPtr &channel, const QSize &size);
	bool isSupportPlatform(const pls::ILivePlatformPtr &platform) const;

private:
	PlatformCatalog() = default;
};

#endif // PLATFORMCATALOG_H
