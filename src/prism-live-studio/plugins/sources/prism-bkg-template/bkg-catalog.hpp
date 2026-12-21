/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QHash>
#include <QImage>
#include <QObject>
#include <QList>
#include <QString>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonValue>
#include <QVariantHash>

#include "bkg-tab-rules.hpp"

#include "libresource.h"

#include <QStringList>

// Only the two local buckets are named here. The server-served groups (PRISM, FREE, anything
// added later) are never referenced by id: they are discovered through serverGroupIds().
// Keep both spellings in step with bkg::kMyGroupId / bkg::kRecentGroupId, which is what keeps a
// server group of the same id from shadowing a local tab (bkg-tab-rules.hpp).
#define BKG_GROUP_MY QStringLiteral("MY")
#define BKG_GROUP_RECENT QStringLiteral("RECENT")

struct BackgroundTemplateItem {
	QString itemId;
	QString title;
	QString groupId;
	int itemType = 0;
	bool canDelete = false;
	bool remote = false;

	QString thumbnailPath;
	QString filePath;
	QString imageFilePath;
	QImage thumbnailImage;
	qreal thumbnailDevicePixelRatio = 0.0;

	bool isMotion() const { return itemType == 1; }
	bool isRemote() const { return remote; }
	bool isValid() const { return !itemId.isEmpty() && !thumbnailPath.isEmpty(); }
	bool isDisplayable() const { return !itemId.isEmpty() && (!thumbnailPath.isEmpty() || !thumbnailImage.isNull()); }
	bool isDownloaded() const;
};

class BackgroundTemplateCategory : public QObject, public pls::rsm::ICategory {
	Q_OBJECT
public:
	// Download state for the server-served lists, driving the picker's loading/retry UI.
	enum class DownloadState { NotStarted, Downloading, Ready, Failed };

	PLS_RSM_CATEGORY(BackgroundTemplateCategory)

	QString categoryId(pls::rsm::IResourceManager *mgr) const override;
	void getItemDownloadUrlAndHowSaves(pls::rsm::IResourceManager *mgr, std::list<pls::rsm::UrlAndHowSave> &urlAndHowSaves, pls::rsm::Item item,
					      pls::rsm::ResourceType resourceType) const override;
	bool groupNeedLoad(pls::rsm::IResourceManager *mgr, pls::rsm::Group group) const override;
	bool groupNeedDownload(pls::rsm::IResourceManager *mgr, pls::rsm::Group group) const override;
	bool checkItem(pls::rsm::IResourceManager *mgr, pls::rsm::Item item) const override;
	bool checkItem(pls::rsm::IResourceManager *mgr, pls::rsm::Item item, pls::rsm::ResourceType resourceType) const override;
	void itemDownloaded(pls::rsm::IResourceManager *mgr, pls::rsm::Item item, bool ok, const std::list<pls::rsm::DownloadResult> &results) const override;
	size_t useMaxCount(pls::rsm::IResourceManager *mgr) const override;
	void allDownload(pls::rsm::IResourceManager *mgr, pls::rsm::ResourceType resourceType, bool ok) override;
	void jsonLoaded(pls::rsm::IResourceManager *mgr, pls::rsm::Category category) override;

	// MY items are local user imports that exist nowhere but on this machine, so they must be
	// archived: libresource only writes custom groups/items to customGroups.json/customItems.json
	// when they are flagged archive, and every properties-dialog open re-downloads virtual_bg.json,
	// which replaces the whole in-memory category and restores custom content from those two files
	// alone. Leaving archive at the base-class default (false) drops the MY list on the next open.
	void getCustomGroupExtras(qsizetype &pos, bool &archive, pls::rsm::IResourceManager *mgr, pls::rsm::Group group) const override;
	void getCustomItemExtras(qsizetype &pos, bool &archive, pls::rsm::IResourceManager *mgr, pls::rsm::Item item) const override;

	void ensureDownloaded();
	void downloadItem(const QString &itemId, pls::rsm::ResourceType resourceType) const;
	DownloadState downloadState() const { return m_downloadState; }
	bool isJsonLoaded() const { return m_jsonLoadedEver; }

	// The groups the picker turns into server tabs, in the order the category json declares
	// them (bkg::is_server_tab_group). Empty until the category has been loaded.
	QStringList serverGroupIds() const;

	QList<BackgroundTemplateItem> itemsForGroup(const QString &groupId) const;
	QList<BackgroundTemplateItem> recentItems() const;
	QList<BackgroundTemplateItem> myItems() const;

	BackgroundTemplateItem findById(const QString &itemId) const;
	void cacheThumbnail(const QString &itemId, const QImage &thumbnail, qreal devicePixelRatio);
	void clearThumbnailCache();

	void recordRecent(const QString &itemId);

	// Removes only the RECENT-tab usage record for itemId; unlike removeMyItem(), this must
	// never delete the underlying resource (which may belong to PRISM/FREE/MY) nor touch any
	// source currently applying it.
	void removeRecentItem(const QString &itemId);

	void removeMyItem(const QString &itemId);

	bool addMyItem(const QString &itemId, const QVariantHash &customAttr);

signals:
	void onJsonLoaded() const;
	void onItemDownloaded(const QString &itemId, bool ok) const;
	void onResourcesReady(bool ok) const;
	void onMyItemsChanged() const;

private:
	pls::rsm::Item rawItem(const QString &itemId) const;
	pls::rsm::Item rawMyItem(const QString &itemId) const;
	BackgroundTemplateItem toItem(const pls::rsm::Item &item) const;
	void ensureLocalCacheLoaded() const;
	BackgroundTemplateItem localItem(const QJsonObject &item, const QString &groupId) const;
	void loadFallbackMyItems() const;
	bool saveFallbackMyItems() const;
	void loadFallbackRecentItems() const;
	bool saveFallbackRecentItems() const;
	BackgroundTemplateItem fallbackItem(const QString &itemId, const QVariantHash &attrs) const;
	BackgroundTemplateItem findFallbackItem(const QString &itemId) const;
	void flushFallbackMyItems();
	void flushFallbackRecentItems();

	bool m_jsonLoadedEver = false;
	DownloadState m_downloadState = DownloadState::NotStarted;
	mutable QHash<QString, QImage> m_thumbnailCache;
	mutable QHash<QString, qreal> m_thumbnailCacheDevicePixelRatio;
	mutable bool m_localCacheLoaded = false;
	mutable QStringList m_localServerGroupIds;
	mutable QHash<QString, QList<BackgroundTemplateItem>> m_localServerItems;
	mutable bool m_fallbackMyItemsLoaded = false;
	mutable QHash<QString, QVariantHash> m_fallbackMyItems;
	mutable bool m_fallbackRecentItemsLoaded = false;
	mutable QStringList m_fallbackRecentItemIds;
};

#define BKG_TEMPLATE_CATEGORY BackgroundTemplateCategory::instance()
