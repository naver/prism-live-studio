/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QObject>
#include <QList>
#include <QFileInfo>
#include "SceneTemplatePackages.h"

struct SceneTemplateResourceSnapshot {
	QString configJsonPath;
	QString mainSceneImagePath;
	QString mainSceneVideoPath;
	QString mainSceneThumbnail_1;
	QString mainSceneThumbnail_2;
	QStringList detailSceneThumbnailPaths;
	QStringList detailPreviewResourcePaths;
};

class SceneTemplateResource {
public:
	SceneTemplateResource() = default;
	SceneTemplateResource(const SceneTemplateResourceSnapshot &snapshot) : snapshot(snapshot) {}

	void setSnapshot(const SceneTemplateResourceSnapshot &value) { snapshot = value; }

	QString configJsonPath() const { return snapshot.configJsonPath; }

	QString mainSceneImagePath() const { return snapshot.mainSceneImagePath; }

	QString mainSceneVideoPath() const { return snapshot.mainSceneVideoPath; }

	QString mainSceneThumbnail_1() const { return snapshot.mainSceneThumbnail_1; }

	QString mainSceneThumbnail_2() const { return snapshot.mainSceneThumbnail_2; }

	QStringList detailSceneThumbnailPathList() const { return snapshot.detailSceneThumbnailPaths; }
	QStringList detailPreviewResourcePathList() const { return snapshot.detailPreviewResourcePaths; }

private:
	SceneTemplateResourceSnapshot snapshot;
};

class SceneTemplateItem {
public:
	SceneTemplateItem() : SceneTemplateItem(pls::rsm::Item{}) {}
	SceneTemplateItem(pls::rsm::Item _item) : item(_item) {}
	SceneTemplateItem(pls::rsm::Item _item, const SceneTemplateResourceSnapshot &snapshot) : item(_item), resource(snapshot) {}

	QString itemId() const { return item ? item.itemId() : QString(); }
	std::list<pls::rsm::Group> groups() const { return item ? item.groups() : std::list<pls::rsm::Group>{}; }
	int version() const { return item ? item.version() : 0; }
	QString thumbnailUrl() const { return item ? item.attr("thumbnailUrl").toString() : QString(); }
	int scenesNumber() const { return item ? item.attr({"properties", "scenesNumber"}).toInt() : 0; }
	int width() const { return item ? item.attr({"properties", "width"}).toInt() : 0; }
	int height() const { return item ? item.attr({"properties", "height"}).toInt() : 0; }
	bool isAI() const { return item ? item.attr({"properties", "ai"}).toBool() : false; }
	QString title() const { return item ? item.attr({"properties", "title"}).toString() : QString(); }
	QString resourceUrl() const { return item ? item.attr("resourceUrl").toString() : QString(); }
	QString versionLimit() const { return item ? item.attr({"properties", "versionLimit"}).toString() : QString(); }
	QString resourcePath() const { return scene_template::verifiedPackageRoot(item); }
	void keepInstalledPackages() const { scene_template::keepInstalledPackages(item); }
	QString detailPreviewPathForThumbnail(const QString &thumbnailPath) const
	{
		const auto thumbnailBaseName = QFileInfo(thumbnailPath).completeBaseName();
		for (const auto &path : resource.detailPreviewResourcePathList()) {
			if (QFileInfo(path).completeBaseName() == thumbnailBaseName)
				return path;
		}
		return {};
	}
	pls::rsm::State status() const { return item ? item.state(pls::rsm::ResourceType::Thumbnail) : pls::rsm::State::Initialized; }

	SceneTemplateResource resource;

private:
	pls::rsm::Item item;
};
