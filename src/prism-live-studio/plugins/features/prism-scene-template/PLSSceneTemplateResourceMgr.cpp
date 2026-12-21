/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSSceneTemplateResourceMgr.h"
#include "scene-template-utils.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QRegularExpression>
#include <QThreadPool>

#include <algorithm>
#include <limits>

#include "liblog.h"
#include "libutils-api.h"

constexpr auto Config_Json = "config.json";
constexpr auto Main_Scene_Image_Name = "MainSceneImage";
constexpr auto Main_Scene_Video_Name = "MainSceneVideo";
constexpr auto Main_Scene_Thumbnail_1_Name = "MainSceneThumbnail_1";
constexpr auto Main_Scene_Thumbnail_2_Name = "MainSceneThumbnail_2";
constexpr auto Main_Thumbnail_Dir_Name = "MainThumbnail";
constexpr auto Detail_Preview_Dir_Name = "DetailSceneThumbnail";
constexpr auto Install_Resource_Dir_Name = "Resource";
constexpr auto Detail_Resource_Count_Attr = "detailResourceCount";

using namespace std;

namespace {

QSet<QString> detailResourceNames(const QStringList &files, pls::rsm::ResourceType resourceType)
{
	const QRegularExpression pattern(resourceType == pls::rsm::ResourceType::DetailThumbnails ? QStringLiteral("^DetailSceneThumbnail_[1-9][0-9]*\\.png$")
												  : QStringLiteral("^DetailSceneThumbnail_[1-9][0-9]*\\.(png|jpg|bmp|mp4|webm)$"));
	QSet<QString> names;
	for (const auto &path : files) {
		const QFileInfo file(path);
		if (pattern.match(file.fileName()).hasMatch())
			names.insert(file.completeBaseName());
	}
	return names;
}

void appendPackageDownload(std::list<pls::rsm::UrlAndHowSave> &urlAndHowSaves, pls::rsm::Item item, const QString &urlField, pls::rsm::ResourceType resourceType, const QString &subdirectory, bool archive = true)
{
	const QUrl url(item.attr(urlField).toString(), QUrl::StrictMode);
	const auto digest = scene_template::packageDigest(url);
	urlAndHowSaves.push_back(pls::rsm::UrlAndHowSave() //
					 .names({urlField})
					 .url(digest.isEmpty() ? QUrl{} : url)
					 .resourceType(resourceType)
					 .fileName(pls::rsm::FileName::FromUrl)
					 .emptyUrlState(pls::rsm::State::Failed)
					 .needDecompress(true)
					 .decompress([subdirectory, item, resourceType, digest, archive](const auto &, const auto &filePath) {
						 QStringList files;
						 if (!scene_template::publishPackage(item, digest, filePath, subdirectory, archive, files))
							 return false;
						 if (resourceType != pls::rsm::ResourceType::DetailThumbnails && resourceType != pls::rsm::ResourceType::DetailPreviewResources)
							 return true;
#if defined(Q_OS_MACOS)
						 // The macOS unzip backend does not return an entry list.
						 if (files.isEmpty())
							 return true;
#endif
						 const int count = static_cast<int>(detailResourceNames(files, resourceType).size());
						 if (count <= 0)
							 return false;
						 // Queue the count on the resource worker before download completion queues its content check.
						 pls::rsm::getResourceManager()->getItem(PLS_RSM_CID_SCENE_TEMPLATES_V2, item.itemId(), [item, resourceType, count](pls::rsm::Item current) {
							 if (!current || !(current == item))
								 return;
							 current.customAttr(QString::fromLatin1(Detail_Resource_Count_Attr), count);
							 PLS_INFO("prism-scene-template", "scene template detail resource count updated: item=%s, resourceType=%s, count=%d",
								  qUtf8Printable(current.itemId()), pls_enum_2_string(resourceType).constData(), count);
						 });
						 return true;
					 }));
}

QByteArray resourceTypeTextFromResults(const std::list<pls::rsm::DownloadResult> &results)
{
	if (results.empty())
		return QByteArrayLiteral("Unknown");

	const auto resourceType = results.front().m_urlAndHowSave.resourceType();
	for (const auto &result : results) {
		if (result.m_urlAndHowSave.resourceType() != resourceType)
			return QByteArrayLiteral("Mixed");
	}
	return pls_enum_2_string(resourceType);
}

bool hasResourceDownload(const pls::rsm::Item &item)
{
	const auto urlAndHowSaves = item.urlAndHowSaves();
	return std::any_of(urlAndHowSaves.cbegin(), urlAndHowSaves.cend(), [](const auto &urlAndHowSave) { return urlAndHowSave.resourceType() == pls::rsm::ResourceType::Resource; });
}

void logDownloadResultDetails(const char *module, const char *callbackName, const char *objectName, const QString &objectId, const std::list<pls::rsm::DownloadResult> &results)
{
	int resultIndex = 0;
	for (const auto &result : results) {
		const auto resourceTypeText = pls_enum_2_string(result.m_urlAndHowSave.resourceType());
		const auto stateText = pls_enum_2_string(result.m_state);
		PLS_DEBUG(module, "scene template %s result: %s=%s, index=%d, resourceType=%s, result=%s, state=%s, pathFrom=%d, hasFilePath=%d, decompressOk=%d, timeout=%d, statusCode=%d",
			  callbackName, objectName, qUtf8Printable(objectId), resultIndex++, resourceTypeText.constData(), result.isOk() ? "success" : "failed", stateText.constData(),
			  static_cast<int>(result.m_pathFrom), result.hasFilePath(), result.decompressOk(), result.timeout(), result.statusCode());
	}
}

bool isSnapshotComplete(const SceneTemplateResourceSnapshot &snapshot)
{
	return !snapshot.mainSceneImagePath.isEmpty() && !snapshot.mainSceneThumbnail_1.isEmpty() && !snapshot.mainSceneThumbnail_2.isEmpty() &&
	       !snapshot.detailSceneThumbnailPaths.isEmpty();
}

bool snapshotFilesExist(const SceneTemplateResourceSnapshot &snapshot)
{
	const auto pathExistsIfPresent = [](const QString &path) { return path.isEmpty() || QFile::exists(path); };
	if (!pathExistsIfPresent(snapshot.configJsonPath) || !pathExistsIfPresent(snapshot.mainSceneImagePath) || !pathExistsIfPresent(snapshot.mainSceneVideoPath) ||
	    !pathExistsIfPresent(snapshot.mainSceneThumbnail_1) || !pathExistsIfPresent(snapshot.mainSceneThumbnail_2))
		return false;
	return std::all_of(snapshot.detailSceneThumbnailPaths.cbegin(), snapshot.detailSceneThumbnailPaths.cend(), [](const auto &path) { return QFile::exists(path); }) &&
	       std::all_of(snapshot.detailPreviewResourcePaths.cbegin(), snapshot.detailPreviewResourcePaths.cend(), [](const auto &path) { return QFile::exists(path); });
}

bool sameSnapshot(const SceneTemplateResourceSnapshot &left, const SceneTemplateResourceSnapshot &right)
{
	return left.configJsonPath == right.configJsonPath && left.mainSceneImagePath == right.mainSceneImagePath && left.mainSceneVideoPath == right.mainSceneVideoPath &&
	       left.mainSceneThumbnail_1 == right.mainSceneThumbnail_1 && left.mainSceneThumbnail_2 == right.mainSceneThumbnail_2 &&
	       left.detailSceneThumbnailPaths == right.detailSceneThumbnailPaths && left.detailPreviewResourcePaths == right.detailPreviewResourcePaths;
}

SceneTemplateResourceSnapshot scanResourceSnapshot(const QString &resourcePath)
{
	SceneTemplateResourceSnapshot snapshot;
	if (resourcePath.isEmpty())
		return snapshot;
	const auto itemDir = QDir(resourcePath);
	auto configDir = pls_find_subdir_contains_spec_file(itemDir.filePath(QString::fromLatin1(Install_Resource_Dir_Name)), Config_Json);
	const auto mainThumbnailDir = itemDir.filePath(QString::fromLatin1(Main_Thumbnail_Dir_Name));
	const auto detailThumbnailDir = itemDir.filePath(QString::fromLatin1(scene_template::kDetailThumbnailDirectory));
	const auto detailPreviewDir = itemDir.filePath(QString::fromLatin1(Detail_Preview_Dir_Name));

	auto scanFiles = [&snapshot](const QString &dirPath, bool scanMain, bool scanDetailThumbnails, bool scanDetailPreviews) {
		const QFileInfoList fileInfoList = QDir(dirPath).entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
		for (const auto &fileInfo : fileInfoList) {
			const QString fileName = fileInfo.baseName();
			if (scanMain && fileName == Main_Scene_Image_Name) {
				snapshot.mainSceneImagePath = fileInfo.absoluteFilePath();
			} else if (scanMain && fileName == Main_Scene_Video_Name) {
				snapshot.mainSceneVideoPath = fileInfo.absoluteFilePath();
			} else if (scanMain && fileName == Main_Scene_Thumbnail_1_Name) {
				snapshot.mainSceneThumbnail_1 = fileInfo.absoluteFilePath();
			} else if (scanMain && fileName == Main_Scene_Thumbnail_2_Name) {
				snapshot.mainSceneThumbnail_2 = fileInfo.absoluteFilePath();
			} else if (scanDetailThumbnails && fileName.startsWith(scene_template::kDetailSceneThumbnailPrefix)) {
				snapshot.detailSceneThumbnailPaths.append(fileInfo.absoluteFilePath());
			} else if (scanDetailPreviews && fileName.startsWith(scene_template::kDetailSceneThumbnailPrefix)) {
				snapshot.detailPreviewResourcePaths.append(fileInfo.absoluteFilePath());
			}
		}
	};

	if (configDir) {
		snapshot.configJsonPath = QDir(configDir.value()).filePath(QString::fromLatin1(Config_Json));
		scanFiles(configDir.value(), true, !QDir(detailThumbnailDir).exists(), !QDir(detailPreviewDir).exists());
	}
	if (QDir(mainThumbnailDir).exists())
		scanFiles(mainThumbnailDir, true, false, false);
	if (QDir(detailThumbnailDir).exists())
		scanFiles(detailThumbnailDir, false, true, false);
	if (QDir(detailPreviewDir).exists())
		scanFiles(detailPreviewDir, false, false, true);
	return snapshot;
}

} // namespace

void CategorySceneTemplateV2::getItemDownloadUrlAndHowSaves(pls::rsm::IResourceManager *mgr, std::list<pls::rsm::UrlAndHowSave> &urlAndHowSaves,
								    pls::rsm::Item item, pls::rsm::ResourceType resourceType) const
{
	const auto resourceTypeText = pls_enum_2_string(resourceType);
	PLS_INFO("prism-scene-template", "scene template v2 getItemDownloadUrlAndHowSaves callback: item=%s, resourceType=%s", qUtf8Printable(item.itemId()), resourceTypeText.constData());

	if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::Resource))
		appendPackageDownload(urlAndHowSaves, item, QStringLiteral("resourceUrl"), pls::rsm::ResourceType::Resource, QString::fromLatin1(Install_Resource_Dir_Name));
	if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::Thumbnail))
		appendPackageDownload(urlAndHowSaves, item, QStringLiteral("thumbnailUrl"), pls::rsm::ResourceType::Thumbnail, QString::fromLatin1(Main_Thumbnail_Dir_Name));
	if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::DetailThumbnails))
		appendPackageDownload(urlAndHowSaves, item, QStringLiteral("detailThumbnailUrl"), pls::rsm::ResourceType::DetailThumbnails,
					QString::fromLatin1(scene_template::kDetailThumbnailDirectory));
	if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::DetailPreviewResources))
		appendPackageDownload(urlAndHowSaves, item, QStringLiteral("detailPreviewUrl"), pls::rsm::ResourceType::DetailPreviewResources, QString::fromLatin1(Detail_Preview_Dir_Name));

	PLS_INFO("prism-scene-template", "scene template v2 item download prepared: item=%s, resourceType=%s, resultCount=%zu", qUtf8Printable(item.itemId()), resourceTypeText.constData(),
		 urlAndHowSaves.size());
}

bool CategorySceneTemplateV2::checkItem(pls::rsm::IResourceManager *mgr, pls::rsm::Item item, pls::rsm::ResourceType resourceType) const
{
	SceneTemplateItem sceneTemplateItem(item);
	const bool forceRescan = pls::rsm::contains(resourceType, pls::rsm::ResourceType::Resource) || pls::rsm::contains(resourceType, pls::rsm::ResourceType::DetailThumbnails) ||
				 pls::rsm::contains(resourceType, pls::rsm::ResourceType::DetailPreviewResources);
	findResource(sceneTemplateItem, forceRescan);
	const auto &resource = sceneTemplateItem.resource;
	const auto fileExists = [](const QString &path) { return !path.isEmpty() && QFile::exists(path); };
	const auto allFilesExist = [&fileExists](const QStringList &paths) { return !paths.isEmpty() && std::all_of(paths.cbegin(), paths.cend(), fileExists); };
	const int detailResourceCount = item.customAttr(QString::fromLatin1(Detail_Resource_Count_Attr)).toInt();
	const auto detailFilesExist = [&](const QStringList &paths, pls::rsm::ResourceType type) {
		if (!allFilesExist(paths))
			return false;
		const auto names = detailResourceNames(paths, type);
		for (int i = 0; i < detailResourceCount; ++i) {
			const auto name = QString::fromLatin1(scene_template::kDetailSceneThumbnailPrefix) + QString::number(i + 1);
			if (!names.contains(name)) {
				PLS_WARN("prism-scene-template", "scene template detail resource missing: item=%s, resourceType=%s, name=%s, expected_count=%d", qUtf8Printable(item.itemId()),
					 pls_enum_2_string(type).constData(), qUtf8Printable(name), detailResourceCount);
				return false;
			}
		}
		return true;
	};

	if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::Resource) && !fileExists(resource.configJsonPath()))
		return false;
	if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::Thumbnail) &&
	    (!fileExists(resource.mainSceneImagePath()) || !fileExists(resource.mainSceneThumbnail_1()) || !fileExists(resource.mainSceneThumbnail_2())))
		return false;
	if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::DetailThumbnails) && !detailFilesExist(resource.detailSceneThumbnailPathList(), pls::rsm::ResourceType::DetailThumbnails))
		return false;
	if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::DetailPreviewResources) &&
	    !detailFilesExist(resource.detailPreviewResourcePathList(), pls::rsm::ResourceType::DetailPreviewResources))
		return false;
	return true;
}

void CategorySceneTemplate::jsonDownloadStarted(pls::rsm::IResourceManager *mgr, const QString &categoryId)
{
	PLS_INFO(moduleName(), "scene template jsonDownloadStarted callback: category=%s", qUtf8Printable(categoryId));
}

void CategorySceneTemplate::jsonDownloaded(pls::rsm::IResourceManager *mgr, const pls::rsm::DownloadResult &result)
{
	const auto resourceTypeText = pls_enum_2_string(result.m_urlAndHowSave.resourceType());
	const auto stateText = pls_enum_2_string(result.m_state);
	PLS_INFO(moduleName(), "scene template jsonDownloaded callback: resourceType=%s, result=%s, state=%s, pathFrom=%d, hasFilePath=%d, timeout=%d, statusCode=%d", resourceTypeText.constData(),
		 result.isOk() ? "success" : "failed", stateText.constData(), static_cast<int>(result.m_pathFrom), result.hasFilePath(), result.timeout(), result.statusCode());
}

void CategorySceneTemplate::jsonLoaded(pls::rsm::IResourceManager *mgr, pls::rsm::Category category)
{
	m_mapOrder.clear();

	const auto groups = category.json()[QStringLiteral("group")].toArray();
	for (const auto &groupValue : groups) {
		const auto group = groupValue.toObject();
		const auto groupId = group[QStringLiteral("groupId")].toString();

		const auto items = group[QStringLiteral("items")].toArray();
		for (const auto &itemValue : items) {
			const auto item = itemValue.toObject();
			const auto itemId = item[QStringLiteral("itemId")].toString();
			const auto order = JSON_getInt(item[QStringLiteral("properties")].toObject(), itemNo);

			m_mapOrder.insert(qMakePair(groupId, itemId), order);
		}
	}

	PLS_INFO(moduleName(), "scene template jsonLoaded callback: category=%s, result=success, groupCount=%d, itemCount=%d", qUtf8Printable(category.categoryId()), static_cast<int>(groups.size()),
		 static_cast<int>(m_mapOrder.size()));
	emit onJsonDownloaded();
}

int CategorySceneTemplate::getOrder(const QString &groupId, const QString &itemId) const
{
	const auto key = qMakePair(groupId, itemId);
	const auto it = m_mapOrder.constFind(key);
	return it == m_mapOrder.constEnd() ? std::numeric_limits<int>::max() : it.value();
}

void CategorySceneTemplate::getItemDownloadUrlAndHowSaves(pls::rsm::IResourceManager *mgr, std::list<pls::rsm::UrlAndHowSave> &urlAndHowSaves, pls::rsm::Item item,
							  pls::rsm::ResourceType resourceType) const
{
	const auto resourceTypeText = pls_enum_2_string(resourceType);
	PLS_INFO(moduleName(), "scene template getItemDownloadUrlAndHowSaves callback: item=%s, resourceType=%s", qUtf8Printable(item.itemId()), resourceTypeText.constData());

	if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::Resource))
		appendPackageDownload(urlAndHowSaves, item, QStringLiteral("resourceUrl"), pls::rsm::ResourceType::Resource, QString::fromLatin1(Install_Resource_Dir_Name));

	if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::Thumbnail) && !item.attr(QStringLiteral("thumbnailUrl")).toString().isEmpty())
		appendPackageDownload(urlAndHowSaves, item, QStringLiteral("thumbnailUrl"), pls::rsm::ResourceType::Thumbnail, QString::fromLatin1(Main_Thumbnail_Dir_Name), false);

	PLS_INFO(moduleName(), "scene template item download prepared: item=%s, resourceType=%s, resultCount=%zu", qUtf8Printable(item.itemId()), resourceTypeText.constData(), urlAndHowSaves.size());
}

void CategorySceneTemplate::itemDownloaded(pls::rsm::IResourceManager *mgr, pls::rsm::Item item, bool ok, const std::list<pls::rsm::DownloadResult> &results) const
{
	const auto resourceTypeText = resourceTypeTextFromResults(results);
	PLS_INFO(moduleName(), "scene template itemDownloaded callback: item=%s, resourceType=%s, result=%s, resultCount=%zu", qUtf8Printable(item.itemId()), resourceTypeText.constData(),
		 ok ? "success" : "failed", results.size());
	logDownloadResultDetails(moduleName(), "itemDownloaded", "item", item.itemId(), results);

	SceneTemplateItem _item(item);
	// forceRescan=true: this is the authoritative post-download signal, so always re-scan disk
	// even if an earlier checkItem() poll (which can run before the download finishes) already
	// cached image/thumbnail paths -- otherwise findResource()'s "already found" guard below
	// would skip re-scanning and a file that only finished extracting after that earlier poll
	// (e.g. MainSceneVideo, on a slower/larger download) would never get discovered.
	findResource(_item, /*forceRescan=*/true);

	emit onItemDownloaded(_item, ok);
}

void CategorySceneTemplate::itemDownloaded(pls::rsm::IResourceManager *mgr, pls::rsm::Item item, pls::rsm::State state, const std::list<pls::rsm::DownloadResult> &results) const
{
	const auto stateText = pls_enum_2_string(state);
	PLS_INFO(moduleName(), "scene template itemDownloaded state callback: item=%s, result=%s, state=%s, resultCount=%zu", qUtf8Printable(item.itemId()),
		 state == pls::rsm::State::Ok ? "success" : "failed", stateText.constData(), results.size());
}

void CategorySceneTemplate::itemDownloaded(pls::rsm::IResourceManager *mgr, pls::rsm::Item item, pls::rsm::ResourceType requestedFlags, pls::rsm::State state,
							  const std::list<pls::rsm::DownloadResult> &results) const
{
	const auto requestedFlagsText = pls_enum_2_string(requestedFlags);
	PLS_INFO(moduleName(), "scene template itemDownloaded flags callback: item=%s, requestedFlags=%s", qUtf8Printable(item.itemId()), requestedFlagsText.constData());
	if (categoryId(mgr) == PLS_RSM_CID_SCENE_TEMPLATES_V2 && requestedFlags == pls::rsm::ResourceType::Thumbnail) {
		QMutexLocker locker(&m_prevalidatedThumbnailStatesMutex);
		if (state == pls::rsm::State::Ok) {
			PrevalidatedThumbnailState cached;
			cached.version = item.version();
			cached.thumbnailUrl = item.attr(QStringLiteral("thumbnailUrl")).toString();
			// Do not read Item::state() here: resource-state propagation is queued by libresource.
			cached.thumbnailState = pls::rsm::State::Ok;
			m_prevalidatedThumbnailStates.insert(item.itemId(), cached);
		} else {
			m_prevalidatedThumbnailStates.remove(item.itemId());
		}
	}
	itemDownloaded(mgr, item, state == pls::rsm::State::Ok, results);
	itemDownloaded(mgr, item, state, results);
	emit onItemResourcesDownloaded(makeItem(item, true), requestedFlags, state);
}

bool CategorySceneTemplate::takePrevalidatedThumbnailState(const SceneTemplateItem &item, pls::rsm::State &thumbnailState) const
{
	QMutexLocker locker(&m_prevalidatedThumbnailStatesMutex);
	auto iter = m_prevalidatedThumbnailStates.find(item.itemId());
	if (iter == m_prevalidatedThumbnailStates.end())
		return false;

	const auto cached = iter.value();
	m_prevalidatedThumbnailStates.erase(iter);
	if (cached.version != item.version() || cached.thumbnailUrl != item.thumbnailUrl())
		return false;

	thumbnailState = cached.thumbnailState;
	return true;
}

void CategorySceneTemplate::groupDownloaded(pls::rsm::IResourceManager *mgr, pls::rsm::Group group, bool ok, const std::list<pls::rsm::DownloadResult> &results) const
{
	const auto resourceTypeText = resourceTypeTextFromResults(results);
	PLS_INFO(moduleName(), "scene template groupDownloaded callback: group=%s, resourceType=%s, result=%s, resultCount=%zu", qUtf8Printable(group.groupId()), resourceTypeText.constData(),
		 ok ? "success" : "failed", results.size());
	logDownloadResultDetails(moduleName(), "groupDownloaded", "group", group.groupId(), results);
	if (!ok) {
		PLS_WARN(moduleName(), "scene template group download failed: group=%s", qUtf8Printable(group.groupId()));
		emit onGroupDownloadFailed(group.groupId());
	}
}

void CategorySceneTemplate::groupDownloaded(pls::rsm::IResourceManager *mgr, pls::rsm::Group group, pls::rsm::State state, const std::list<pls::rsm::DownloadResult> &results) const
{
	const auto stateText = pls_enum_2_string(state);
	PLS_INFO(moduleName(), "scene template groupDownloaded state callback: group=%s, result=%s, partialFailed=%s, state=%s, resultCount=%zu", qUtf8Printable(group.groupId()),
		 state == pls::rsm::State::Ok ? "success" : "failed", state == pls::rsm::State::PartialFailed ? "true" : "false", stateText.constData(), results.size());
}

bool CategorySceneTemplate::checkItem(pls::rsm::IResourceManager *mgr, pls::rsm::Item item) const
{
	if (!hasResourceDownload(item))
		return true;

	SceneTemplateItem _item(item);

	findResource(_item);

	return checkItem(_item);
}

bool CategorySceneTemplate::checkItem(const SceneTemplateItem &item) const
{
	auto configJsonPath = item.resource.configJsonPath();
	auto mainSceneImagePath = item.resource.mainSceneImagePath();
	auto mainSceneThumbnail_1 = item.resource.mainSceneThumbnail_1();
	auto mainSceneThumbnail_2 = item.resource.mainSceneThumbnail_2();

	return (!configJsonPath.isEmpty() && QFile::exists(configJsonPath)) && (!mainSceneImagePath.isEmpty() && QFile::exists(mainSceneImagePath)) &&
	       (!mainSceneThumbnail_1.isEmpty() && QFile::exists(mainSceneThumbnail_1)) && (!mainSceneThumbnail_2.isEmpty() && QFile::exists(mainSceneThumbnail_2));
}

SceneTemplateItem CategorySceneTemplate::makeItem(pls::rsm::Item item, bool resourceCheckSucceeded) const
{
	const auto root = scene_template::verifiedPackageRoot(item);
	SceneTemplateResourceSnapshot snapshot;
	{
		QMutexLocker locker(&m_resourceSnapshotsMutex);
		snapshot = m_resourceSnapshots.value(root);
	}
	SceneTemplateItem result(item, snapshot);

	// A successful libresource check already called findResource() and validated the cached paths.
	if (hasResourceDownload(item) && !resourceCheckSucceeded)
		requestResourceSnapshotCheck(item);

	return result;
}

void CategorySceneTemplate::requestResourceSnapshotCheck(const pls::rsm::Item &item) const
{
	const auto resourcePath = scene_template::verifiedPackageRoot(item);
	if (resourcePath.isEmpty())
		return;
	SceneTemplateResourceSnapshot cachedSnapshot;
	{
		QMutexLocker locker(&m_resourceSnapshotsMutex);
		if (m_resourceSnapshotChecksInProgress.contains(resourcePath))
			return;
		cachedSnapshot = m_resourceSnapshots.value(resourcePath);
		if (m_resourceSnapshotChecksCompleted.contains(resourcePath) && !isSnapshotComplete(cachedSnapshot))
			return;
		m_resourceSnapshotChecksInProgress.insert(resourcePath);
	}

	QPointer<CategorySceneTemplate> self(const_cast<CategorySceneTemplate *>(this));
	QThreadPool::globalInstance()->start([self, resourcePath, cachedSnapshot]() {
		const bool needsRescan = !isSnapshotComplete(cachedSnapshot) || !snapshotFilesExist(cachedSnapshot);
		const SceneTemplateResourceSnapshot scannedSnapshot = needsRescan ? scanResourceSnapshot(resourcePath) : cachedSnapshot;
		if (!self)
			return;

		QMetaObject::invokeMethod(self.data(), [self, resourcePath, cachedSnapshot, scannedSnapshot, needsRescan]() {
			if (!self)
				return;

			bool snapshotUpdated = false;
			{
				QMutexLocker locker(&self->m_resourceSnapshotsMutex);
				self->m_resourceSnapshotChecksInProgress.remove(resourcePath);
				auto current = self->m_resourceSnapshots.value(resourcePath);
				if (needsRescan && isSnapshotComplete(scannedSnapshot) && sameSnapshot(current, cachedSnapshot) && !sameSnapshot(current, scannedSnapshot)) {
					self->m_resourceSnapshots.insert(resourcePath, scannedSnapshot);
					current = scannedSnapshot;
					snapshotUpdated = true;
				}
				if (isSnapshotComplete(current))
					self->m_resourceSnapshotChecksCompleted.remove(resourcePath);
				else
					self->m_resourceSnapshotChecksCompleted.insert(resourcePath);
			}
			if (snapshotUpdated)
				emit self->onResourceSnapshotUpdated();
		}, Qt::QueuedConnection);
	});
}

void CategorySceneTemplate::allDownload(pls::rsm::IResourceManager *mgr, pls::rsm::ResourceType resourceType, bool ok)
{
	const auto resourceTypeText = pls_enum_2_string(resourceType);
	PLS_INFO(moduleName(), "scene template allDownload callback: resourceType=%s, result=%s", resourceTypeText.constData(), ok ? "success" : "failed");
	emit onAllDownloaded(ok);
}

void CategorySceneTemplate::allDownload(pls::rsm::IResourceManager *mgr, pls::rsm::ResourceType resourceType, pls::rsm::State state)
{
	const auto resourceTypeText = pls_enum_2_string(resourceType);
	const auto stateText = pls_enum_2_string(state);
	PLS_INFO(moduleName(), "scene template allDownload state callback: resourceType=%s, result=%s, partialFailed=%s, state=%s", resourceTypeText.constData(),
		 state == pls::rsm::State::Ok ? "success" : "failed", state == pls::rsm::State::PartialFailed ? "true" : "false", stateText.constData());
}

void CategorySceneTemplate::findResource(SceneTemplateItem &item, bool forceRescan) const
{
	const auto root = item.resourcePath();
	if (root.isEmpty()) {
		item.resource.setSnapshot({});
		return;
	}
	SceneTemplateResourceSnapshot cachedSnapshot;
	{
		QMutexLocker locker(&m_resourceSnapshotsMutex);
		cachedSnapshot = m_resourceSnapshots.value(root);
	}

	if (!forceRescan && isSnapshotComplete(cachedSnapshot) && snapshotFilesExist(cachedSnapshot)) {
		QMutexLocker locker(&m_resourceSnapshotsMutex);
		const auto current = m_resourceSnapshots.value(root);
		if (sameSnapshot(current, cachedSnapshot)) {
			item.resource.setSnapshot(cachedSnapshot);
			return;
		}
	}

	// The cache may change while file existence is being checked, so continue with the existing scan path.
	const SceneTemplateResourceSnapshot snapshot = scanResourceSnapshot(root);
	SceneTemplateResourceSnapshot snapshotToUse = snapshot;

	{
		QMutexLocker locker(&m_resourceSnapshotsMutex);
		const auto current = m_resourceSnapshots.value(root);
		if (!forceRescan && !sameSnapshot(current, cachedSnapshot)) {
			item.resource.setSnapshot(current);
			return;
		}
		if (!forceRescan && shouldPreserveCurrentSceneTemplateSnapshot(isSnapshotComplete(current), isSnapshotComplete(snapshot))) {
			snapshotToUse = current;
		} else {
			m_resourceSnapshots.insert(root, snapshot);
		}
		if (isSnapshotComplete(snapshotToUse))
			m_resourceSnapshotChecksCompleted.remove(root);
	}
	item.resource.setSnapshot(snapshotToUse);
}
