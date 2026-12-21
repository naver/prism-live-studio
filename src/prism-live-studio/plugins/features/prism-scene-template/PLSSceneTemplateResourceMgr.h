/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QSet>

#include "SceneTemplateModel.h"
#include "libresource.h"

constexpr int kSceneTemplateInitialVisibleItemCount = 12;

namespace scene_template {
inline constexpr char kDetailSceneThumbnailPrefix[] = "DetailSceneThumbnail_";
inline constexpr char kDetailThumbnailDirectory[] = "DetailSceneThumbnail_preview";
} // namespace scene_template

class CategorySceneTemplate : public QObject, public pls::rsm::ICategory {
	Q_OBJECT
public:
	PLS_RSM_CATEGORY(CategorySceneTemplate)

	QString categoryId(pls::rsm::IResourceManager *mgr) const override { return QStringLiteral("scene_templates"); }

	void jsonDownloadStarted(pls::rsm::IResourceManager *mgr, const QString &categoryId) override;
	void jsonDownloaded(pls::rsm::IResourceManager *mgr, const pls::rsm::DownloadResult &result) override;
	void jsonLoaded(pls::rsm::IResourceManager *mgr, pls::rsm::Category category) override;

	void getItemDownloadUrlAndHowSaves(pls::rsm::IResourceManager *mgr, std::list<pls::rsm::UrlAndHowSave> &urlAndHowSaves, pls::rsm::Item item,
					   pls::rsm::ResourceType resourceType) const override;
	void itemDownloaded(pls::rsm::IResourceManager *mgr, pls::rsm::Item item, bool ok, const std::list<pls::rsm::DownloadResult> &results) const override;
	void itemDownloaded(pls::rsm::IResourceManager *mgr, pls::rsm::Item item, pls::rsm::State state, const std::list<pls::rsm::DownloadResult> &results) const override;
	void itemDownloaded(pls::rsm::IResourceManager *mgr, pls::rsm::Item item, pls::rsm::ResourceType requestedFlags, pls::rsm::State state,
			    const std::list<pls::rsm::DownloadResult> &results) const override;
	void groupDownloaded(pls::rsm::IResourceManager *mgr, pls::rsm::Group group, bool ok, const std::list<pls::rsm::DownloadResult> &results) const override;
	void groupDownloaded(pls::rsm::IResourceManager *mgr, pls::rsm::Group group, pls::rsm::State state, const std::list<pls::rsm::DownloadResult> &results) const override;

	bool checkItem(pls::rsm::IResourceManager *mgr, pls::rsm::Item item) const override;

	void allDownload(pls::rsm::IResourceManager *mgr, pls::rsm::ResourceType resourceType, bool ok) override;
	void allDownload(pls::rsm::IResourceManager *mgr, pls::rsm::ResourceType resourceType, pls::rsm::State state) override;

	bool checkItem(const SceneTemplateItem &item) const;
	SceneTemplateItem makeItem(pls::rsm::Item item, bool resourceCheckSucceeded = false) const;
	bool takePrevalidatedThumbnailState(const SceneTemplateItem &item, pls::rsm::State &thumbnailState) const;

	int getOrder(const QString &groupId, const QString &itemId) const;

public slots:
	void findResource(SceneTemplateItem &item, bool forceRescan = false) const;

signals:
	void onJsonDownloaded() const;
	void onItemDownloaded(const SceneTemplateItem &item, bool ok) const;
	void onItemResourcesDownloaded(const SceneTemplateItem &item, pls::rsm::ResourceType resourceType, pls::rsm::State state) const;
	void onResourceSnapshotUpdated() const;
	void onGroupDownloadFailed(const QString &groupId) const;
	void onAllDownloaded(bool ok) const;

private:
	void requestResourceSnapshotCheck(const pls::rsm::Item &item) const;

	QMap<QPair<QString, QString>, int> m_mapOrder;
	mutable QMutex m_resourceSnapshotsMutex;
	mutable QHash<QString, SceneTemplateResourceSnapshot> m_resourceSnapshots;
	mutable QSet<QString> m_resourceSnapshotChecksInProgress;
	mutable QSet<QString> m_resourceSnapshotChecksCompleted;
	struct PrevalidatedThumbnailState {
		int version = 0;
		QString thumbnailUrl;
		pls::rsm::State thumbnailState = pls::rsm::State::Initialized;
	};
	mutable QMutex m_prevalidatedThumbnailStatesMutex;
	mutable QHash<QString, PrevalidatedThumbnailState> m_prevalidatedThumbnailStates;
};

class CategorySceneTemplateV2 : public CategorySceneTemplate {
public:
	PLS_RSM_CATEGORY(CategorySceneTemplateV2)

	QString categoryId(pls::rsm::IResourceManager *mgr) const override { return PLS_RSM_CID_SCENE_TEMPLATES_V2; }
	void getItemDownloadUrlAndHowSaves(pls::rsm::IResourceManager *mgr, std::list<pls::rsm::UrlAndHowSave> &urlAndHowSaves, pls::rsm::Item item,
					   pls::rsm::ResourceType resourceType) const override;
	bool checkItem(pls::rsm::IResourceManager *mgr, pls::rsm::Item item, pls::rsm::ResourceType resourceType) const override;
};

#define PLS_SCENE_TEMPLATE_RESOURCE_V1 CategorySceneTemplate::instance()
#define PLS_SCENE_TEMPLATE_RESOURCE_V2 CategorySceneTemplateV2::instance()
#define PLS_SCENE_TEMPLATE_RESOURCE PLS_SCENE_TEMPLATE_RESOURCE_V2
