/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "bkg-catalog.hpp"

#include "bkg-compat.hpp"

#include <obs.h>
#include <libutils-api.h>

#include <QDir>
#include <QFileInfo>

#include <algorithm>

namespace {
constexpr size_t kMaxRecentCount = 30;

void clear_background_template_source_settings(obs_data_t *settings, bool clearItemId)
{
	if (clearItemId) {
		obs_data_set_string(settings, "item_id", "");
	}
	obs_data_set_int(settings, "item_type", 0);
	obs_data_set_bool(settings, "prism_resource", false);
	obs_data_set_bool(settings, "motion_enabled", true);
	obs_data_set_string(settings, "file_path", "");
	obs_data_set_string(settings, "image_file_path", "");
	obs_data_set_string(settings, "thumbnail_file_path", "");
}

void apply_background_template_item_settings(obs_data_t *settings, const BackgroundTemplateItem &item)
{
	obs_data_set_int(settings, "item_type", item.itemType);
	obs_data_set_bool(settings, "prism_resource", item.isRemote());
	obs_data_set_string(settings, "file_path", item.filePath.toUtf8().constData());
	obs_data_set_string(settings, "image_file_path", item.imageFilePath.toUtf8().constData());
	obs_data_set_string(settings, "thumbnail_file_path", item.thumbnailPath.toUtf8().constData());
}

bool background_template_item_settings_changed(obs_data_t *settings, const BackgroundTemplateItem &item)
{
	return obs_data_get_int(settings, "item_type") != item.itemType || obs_data_get_bool(settings, "prism_resource") != item.isRemote() ||
	       QString::fromUtf8(obs_data_get_string(settings, "file_path")) != item.filePath ||
	       QString::fromUtf8(obs_data_get_string(settings, "image_file_path")) != item.imageFilePath ||
	       QString::fromUtf8(obs_data_get_string(settings, "thumbnail_file_path")) != item.thumbnailPath;
}

// A local (MY / RECENT) entry stays listed while its media file is on disk. The cached
// thumbnail is regenerable picker chrome, so it must not gate the entry -- requiring it made a
// renamed/deleted thumb.png drop the whole item from MY. This matches the
// media-only check the picker already applies when such a cell is clicked.
bool isLocalItemValid(const BackgroundTemplateItem &item)
{
	return QFileInfo(item.filePath).isFile();
}

bool background_template_item_resource_missing(const BackgroundTemplateItem &item)
{
	if (item.itemId.isEmpty() || !QFileInfo(item.filePath).isFile()) {
		return true;
	}
	return item.isMotion() && !QFileInfo(item.imageFilePath).isFile();
}

QString findFile(const QString &dir, const QString &prefix)
{
	if (dir.isEmpty()) {
		return {};
	}
	return pls_find_subdir_contains_spec_filename(dir, prefix).value_or(QString());
}

QString findMotionFile(const QString &dir)
{
	QString path = findFile(dir, QStringLiteral("background_motion"));
	if (path.isEmpty()) {
		path = findFile(dir, QStringLiteral("video"));
	}
	return path;
}

QString findStaticFile(const QString &dir)
{
	QString path = findFile(dir, QStringLiteral("background_static"));
	if (path.isEmpty()) {
		path = findFile(dir, QStringLiteral("static"));
	}
	return path;
}

QString localItemDir(const QString &itemId)
{
	return pls::rsm::getAppDataPath(QStringLiteral("virtual_bg/") + itemId);
}

// Every group the server serves is downloadable, whichever ids it happens to declare; the local
// buckets (MY, and RECENT once an item is used) are not. Same predicate the picker builds its
// server tabs from, so a newly served group downloads and lists without any code change.
bool isDownloadableGroup(const pls::rsm::Group &group)
{
	const QByteArray id = group.groupId().toUtf8();
	return bkg::is_server_tab_group({std::string_view(id.constData(), static_cast<size_t>(id.size())), group.isCustom()});
}

int motionTypeFromString(const QString &type)
{
	if (type.compare(QStringLiteral("motion"), Qt::CaseInsensitive) == 0) {
		return 1;
	}
	if (type.compare(QStringLiteral("static"), Qt::CaseInsensitive) == 0) {
		return 2;
	}
	return 0;
}

constexpr bool hasRequiredRemoteFiles(int itemType, bool hasThumbnail, bool hasResource, bool hasStaticImage)
{
	if (!hasThumbnail || !hasResource) {
		return false;
	}
	if (itemType == 1) {
		return hasStaticImage;
	}
	return itemType == 2;
}

static_assert(hasRequiredRemoteFiles(2, true, true, true));
static_assert(!hasRequiredRemoteFiles(2, false, true, true));
static_assert(!hasRequiredRemoteFiles(2, true, false, true));
static_assert(hasRequiredRemoteFiles(1, true, true, true));
static_assert(!hasRequiredRemoteFiles(1, true, true, false));
static_assert(!hasRequiredRemoteFiles(0, true, true, true));

}

bool BackgroundTemplateItem::isDownloaded() const
{
	const bool hasThumbnail = QFileInfo(thumbnailPath).isFile();
	const bool hasResource = QFileInfo(filePath).isFile();
	const bool hasStaticImage = QFileInfo(imageFilePath).isFile();
	return hasRequiredRemoteFiles(itemType, hasThumbnail, hasResource, hasStaticImage);
}

QString BackgroundTemplateCategory::categoryId(pls::rsm::IResourceManager *) const
{
	return PLS_RSM_CID_VIRTUAL_BG;
}

void BackgroundTemplateCategory::getItemDownloadUrlAndHowSaves(pls::rsm::IResourceManager *, std::list<pls::rsm::UrlAndHowSave> &urlAndHowSaves, pls::rsm::Item item,
								    pls::rsm::ResourceType resourceType) const
{
	if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::Resource)) {
		urlAndHowSaves.push_back(
			pls::rsm::UrlAndHowSave().names({QStringLiteral("resourceUrl")}).resourceType(pls::rsm::ResourceType::Resource).fileName(pls::rsm::FileName::FromUrl).needDecompress(true).decompress([](const auto &, const QString &filePath) {
			QDir dstDir = QFileInfo(filePath).dir();
			return pls::rsm::unzip(filePath, dstDir.absolutePath(), false);
			}));
	}
	if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::Thumbnail)) {
		if (!item.attr(QStringLiteral("thumbnailUrl")).toString().isEmpty()) {
			urlAndHowSaves.push_back(pls::rsm::UrlAndHowSave().names({QStringLiteral("thumbnailUrl")}).resourceType(pls::rsm::ResourceType::Thumbnail).fileName(pls::rsm::FileName::FromUrl));
		}
	}
}

bool BackgroundTemplateCategory::groupNeedLoad(pls::rsm::IResourceManager *, pls::rsm::Group group) const
{
	return isDownloadableGroup(group);
}

bool BackgroundTemplateCategory::groupNeedDownload(pls::rsm::IResourceManager *, pls::rsm::Group group) const
{
	return isDownloadableGroup(group);
}

bool BackgroundTemplateCategory::checkItem(pls::rsm::IResourceManager *mgr, pls::rsm::Item item) const
{
	return checkItem(mgr, item, pls::rsm::ResourceType::Both);
}

bool BackgroundTemplateCategory::checkItem(pls::rsm::IResourceManager *, pls::rsm::Item item, pls::rsm::ResourceType resourceType) const
{
	if (!item)
		return false;

	const QString dir = item.dir();
	if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::Thumbnail) && !QFileInfo(findFile(dir, QStringLiteral("thumbnail"))).isFile())
		return false;
	if (!pls::rsm::contains(resourceType, pls::rsm::ResourceType::Resource))
		return true;

	const int itemType = motionTypeFromString(item.attr(QStringLiteral("type")).toString());
	const bool hasResource = QFileInfo(itemType == 1 ? findMotionFile(dir) : findStaticFile(dir)).isFile();
	const bool hasStaticImage = QFileInfo(findStaticFile(dir)).isFile();
	return hasRequiredRemoteFiles(itemType, true, hasResource, hasStaticImage);
}

void BackgroundTemplateCategory::itemDownloaded(pls::rsm::IResourceManager *, pls::rsm::Item item, bool ok, const std::list<pls::rsm::DownloadResult> &) const
{
	emit onItemDownloaded(item.itemId(), ok);
}

size_t BackgroundTemplateCategory::useMaxCount(pls::rsm::IResourceManager *) const
{
	return kMaxRecentCount;
}

namespace {
static void validate_background_template_sources_against_category(const pls::rsm::Category &category)
{
	obs_enum_sources(
		[](void *param, obs_source_t *source) {
			if (!source) {
				return true;
			}
			if (strcmp(obs_source_get_id(source), "prism_background_template_source") != 0) {
				return true;
			}
			obs_data_t *s = obs_source_get_settings(source);
			const char *itemIdCStr = obs_data_get_string(s, "item_id");
			const bool prismResource = obs_data_get_bool(s, "prism_resource");
			if (itemIdCStr && itemIdCStr[0] != '\0') {
				const QString itemId = QString::fromUtf8(itemIdCStr);
				auto *catPtr = static_cast<const pls::rsm::Category *>(param);

				bool found = false;
				if (catPtr && *catPtr) {
					for (const auto &group : catPtr->groups()) {
						for (const auto &item : group.items()) {
							if (item.itemId() == itemId) {
								found = true;
								break;
							}
						}
						if (found) {
							break;
						}
					}
				}

				const auto resolved = BKG_TEMPLATE_CATEGORY->findById(itemId);
				const bool itemMissing = prismResource ? !found : resolved.itemId.isEmpty();
				const bool resourceMissing = itemMissing || background_template_item_resource_missing(resolved);
				if (resourceMissing) {
					clear_background_template_source_settings(s, true);
					obs_source_update(source, s);
				} else if (background_template_item_settings_changed(s, resolved)) {
					apply_background_template_item_settings(s, resolved);
					obs_source_update(source, s);
				}
			}
			obs_data_release(s);
			return true;
		},
		const_cast<pls::rsm::Category *>(&category));
}

static void validate_background_template_sources()
{
	obs_enum_sources(
		[](void *, obs_source_t *source) {
			if (!source) {
				return true;
			}
			if (strcmp(obs_source_get_id(source), "prism_background_template_source") != 0) {
				return true;
			}
			obs_data_t *s = obs_source_get_settings(source);
			const char *itemIdCStr = obs_data_get_string(s, "item_id");
			if (itemIdCStr && itemIdCStr[0] != '\0') {
				const QString itemId = QString::fromUtf8(itemIdCStr);
				const auto item = BKG_TEMPLATE_CATEGORY->findById(itemId);
				if (background_template_item_resource_missing(item)) {
					clear_background_template_source_settings(s, true);
					obs_source_update(source, s);
				} else if (background_template_item_settings_changed(s, item)) {
					apply_background_template_item_settings(s, item);
					obs_source_update(source, s);
				}
			}
			obs_data_release(s);
			return true;
		},
		nullptr);
}

static void schedule_validate_background_template_sources_against_category(pls::rsm::Category category)
{
	pls_async_call_mt(BKG_TEMPLATE_CATEGORY, [category](BackgroundTemplateCategory *) { validate_background_template_sources_against_category(category); });
}

static void schedule_validate_background_template_sources()
{
	pls_async_call_mt(BKG_TEMPLATE_CATEGORY, [](BackgroundTemplateCategory *) { validate_background_template_sources(); });
}
} // namespace

void BackgroundTemplateCategory::jsonLoaded(pls::rsm::IResourceManager *mgr, pls::rsm::Category category)
{
	ICategory::jsonLoaded(mgr, category);
	m_jsonLoadedEver = true;
	emit onJsonLoaded();
	schedule_validate_background_template_sources_against_category(category);
}

void BackgroundTemplateCategory::allDownload(pls::rsm::IResourceManager *, pls::rsm::ResourceType, bool ok)
{
	m_downloadState = ok ? DownloadState::Ready : DownloadState::Failed;
	if (ok) {
		m_localServerGroupIds.clear();
		m_localServerItems.clear();
		m_localCacheLoaded = true;
		schedule_validate_background_template_sources();
		pls_async_call_mt(BKG_TEMPLATE_CATEGORY, [](BackgroundTemplateCategory *catalog) {
			catalog->flushFallbackMyItems();
			catalog->flushFallbackRecentItems();
		});
	}
	emit onResourcesReady(ok);
}

void BackgroundTemplateCategory::getCustomGroupExtras(qsizetype &pos, bool &archive, pls::rsm::IResourceManager *, pls::rsm::Group) const
{
	pos = -1; // append, keeping the group order the category json established
	archive = true;
}

void BackgroundTemplateCategory::getCustomItemExtras(qsizetype &pos, bool &archive, pls::rsm::IResourceManager *, pls::rsm::Item) const
{
	pos = -1; // append, so the MY list keeps import order
	archive = true;
}

void BackgroundTemplateCategory::ensureDownloaded()
{
	if (m_downloadState == DownloadState::Downloading) {
		return;
	}
	m_downloadState = DownloadState::Downloading;
	download(pls::rsm::ResourceType::Thumbnail);
}

void BackgroundTemplateCategory::downloadItem(const QString &itemId, pls::rsm::ResourceType resourceType) const
{
	ICategory::downloadItem(itemId, resourceType);
}

BackgroundTemplateItem BackgroundTemplateCategory::toItem(const pls::rsm::Item &item) const
{
	BackgroundTemplateItem out;
	out.itemId = item.itemId();

	if (item.isCustom()) {
		out.title = item.customAttr(QStringLiteral("title")).toString();
		out.groupId = item.customAttr(QStringLiteral("groupId")).toString();
		out.itemType = item.customAttr(QStringLiteral("type")).toInt();
		out.canDelete = true;
		out.thumbnailPath = item.customAttr(QStringLiteral("thumbnailPath")).toString();
		out.filePath = item.customAttr(QStringLiteral("resourcePath")).toString();
		out.imageFilePath = item.customAttr(QStringLiteral("staticImgPath")).toString();
		out.thumbnailImage = m_thumbnailCache.value(out.itemId);
		out.thumbnailDevicePixelRatio = m_thumbnailCacheDevicePixelRatio.value(out.itemId);
		return out;
	}

	out.remote = true;
	out.title = item.attr(QStringLiteral("title")).toString();
	out.itemType = motionTypeFromString(item.attr(QStringLiteral("type")).toString());
	if (auto groups = item.groups(); !groups.empty()) {
		out.groupId = groups.front().groupId();
	}

	const QString dir = item.dir();
	out.thumbnailPath = findFile(dir, QStringLiteral("thumbnail"));
	out.thumbnailImage = m_thumbnailCache.value(out.itemId);
	out.thumbnailDevicePixelRatio = m_thumbnailCacheDevicePixelRatio.value(out.itemId);
	if (out.itemType == 1) {
		out.filePath = findMotionFile(dir);
		out.imageFilePath = findStaticFile(dir);
	} else if (out.itemType == 2) {
		out.filePath = out.imageFilePath = findStaticFile(dir);
	}
	return out;
}

QStringList BackgroundTemplateCategory::serverGroupIds() const
{
	if (!m_jsonLoadedEver) {
		return {};
	}
	QStringList ids;
	for (const pls::rsm::Group &group : getGroups()) {
		if (!group) {
			continue;
		}
		if (isDownloadableGroup(group) && !ids.contains(group.groupId())) {
			ids.append(group.groupId());
		}
	}
	if (!ids.isEmpty()) {
		return ids;
	}

	ensureLocalCacheLoaded();
	return m_localServerGroupIds;
}

void BackgroundTemplateCategory::ensureLocalCacheLoaded() const
{
	if (m_localCacheLoaded) {
		return;
	}
	m_localCacheLoaded = true;

	const QString path = pls::rsm::getAppDataPath(QStringLiteral("virtual_bg/virtual_bg.json"));
	QJsonObject root;
	if (!QFileInfo(path).isFile() || (!pls_decrypt_json(root, path) && !pls_read_json(root, path))) {
		return;
	}

	for (const QJsonValue &value : root.value(QStringLiteral("group")).toArray()) {
		const QJsonObject group = value.toObject();
		const QString groupId = group.value(QStringLiteral("groupId")).toString();
		if (groupId.isEmpty() || !bkg::is_server_tab_group({groupId.toStdString(), false})) {
			continue;
		}

		QList<BackgroundTemplateItem> items;
		for (const QJsonValue &itemValue : group.value(QStringLiteral("items")).toArray()) {
			const BackgroundTemplateItem item = localItem(itemValue.toObject(), groupId);
			if (item.isDisplayable()) {
				items.append(item);
			}
		}
		m_localServerGroupIds.append(groupId);
		m_localServerItems.insert(groupId, items);
	}
}

BackgroundTemplateItem BackgroundTemplateCategory::localItem(const QJsonObject &item, const QString &groupId) const
{
	BackgroundTemplateItem out;
	out.itemId = item.value(QStringLiteral("itemId")).toString();
	out.title = item.value(QStringLiteral("title")).toString();
	out.groupId = groupId;
	out.itemType = motionTypeFromString(item.value(QStringLiteral("type")).toString());
	out.remote = true;

	const QString dir = localItemDir(out.itemId);
	out.thumbnailPath = findFile(dir, QStringLiteral("thumbnail"));
	if (out.itemType == 1) {
		out.filePath = findMotionFile(dir);
		out.imageFilePath = findStaticFile(dir);
	} else if (out.itemType == 2) {
		out.filePath = out.imageFilePath = findStaticFile(dir);
	}
	return out;
}

void BackgroundTemplateCategory::loadFallbackMyItems() const
{
	if (m_fallbackMyItemsLoaded) {
		return;
	}
	m_fallbackMyItemsLoaded = true;

	const QString path = pls::rsm::getAppDataPath(QStringLiteral("virtual_bg/pluginMyItems.json"));
	const QString customItemsPath = pls::rsm::getAppDataPath(QStringLiteral("virtual_bg/customItems.json"));

	QJsonArray customItems;
	if (pls_read_json(customItems, customItemsPath)) {
		for (const QJsonValue &value : customItems) {
			const QJsonObject object = value.toObject();
			const QString itemId = object.value(QStringLiteral("id")).toString();
			const QStringList groups = pls_to_string_list(object.value(QStringLiteral("groups")).toArray());
			if (itemId.isEmpty() || !groups.contains(BKG_GROUP_MY)) {
				continue;
			}

			m_fallbackMyItems.insert(itemId, object.value(QStringLiteral("customAttrs")).toObject().toVariantHash());
		}
	}

	QJsonArray array;
	if (!pls_read_json(array, path)) {
		return;
	}

	for (const QJsonValue &value : array) {
		const QJsonObject object = value.toObject();
		const QString itemId = object.value(QStringLiteral("id")).toString();
		if (itemId.isEmpty()) {
			continue;
		}
		m_fallbackMyItems.insert(itemId, object.value(QStringLiteral("attrs")).toObject().toVariantHash());
	}
}

bool BackgroundTemplateCategory::saveFallbackMyItems() const
{
	const QString path = pls::rsm::getAppDataPath(QStringLiteral("virtual_bg/pluginMyItems.json"));
	QJsonArray array;
	for (auto it = m_fallbackMyItems.cbegin(); it != m_fallbackMyItems.cend(); ++it) {
		QJsonObject object;
		object[QStringLiteral("id")] = it.key();
		object[QStringLiteral("attrs")] = QJsonObject::fromVariantHash(it.value());
		array.append(object);
	}

	if (array.isEmpty()) {
		if (!QFileInfo::exists(path)) {
			return true;
		}
		QString error;
		if (!pls_remove_file(path, &error)) {
			PLS_PLUGIN_WARN("failed to remove fallback MY items: %s", error.toUtf8().constData());
			return false;
		}
		return true;
	}

	QString error;
	if (!pls_write_json(path, array, &error)) {
		PLS_PLUGIN_WARN("failed to save fallback MY items: %s", error.toUtf8().constData());
		return false;
	}
	return true;
}

void BackgroundTemplateCategory::loadFallbackRecentItems() const
{
	if (m_fallbackRecentItemsLoaded) {
		return;
	}
	m_fallbackRecentItemsLoaded = true;

	const QString path = pls::rsm::getAppDataPath(QStringLiteral("virtual_bg/pluginRecentItems.json"));
	QJsonArray array;
	if (!pls_read_json(array, path)) {
		return;
	}
	for (const QJsonValue &value : array) {
		const QString itemId = value.toString();
		if (!itemId.isEmpty() && !m_fallbackRecentItemIds.contains(itemId)) {
			m_fallbackRecentItemIds.append(itemId);
		}
	}
}

bool BackgroundTemplateCategory::saveFallbackRecentItems() const
{
	const QString path = pls::rsm::getAppDataPath(QStringLiteral("virtual_bg/pluginRecentItems.json"));
	if (m_fallbackRecentItemIds.isEmpty()) {
		if (!QFileInfo::exists(path)) {
			return true;
		}
		QString error;
		if (!pls_remove_file(path, &error)) {
			PLS_PLUGIN_WARN("failed to remove fallback Recent items: %s", error.toUtf8().constData());
			return false;
		}
		return true;
	}

	QString error;
	if (!pls_write_json(path, QJsonArray::fromStringList(m_fallbackRecentItemIds), &error)) {
		PLS_PLUGIN_WARN("failed to save fallback Recent items: %s", error.toUtf8().constData());
		return false;
	}
	return true;
}

BackgroundTemplateItem BackgroundTemplateCategory::fallbackItem(const QString &itemId, const QVariantHash &attrs) const
{
	BackgroundTemplateItem item;
	item.itemId = itemId;
	item.thumbnailImage = m_thumbnailCache.value(itemId);
	item.thumbnailDevicePixelRatio = m_thumbnailCacheDevicePixelRatio.value(itemId);
	item.title = attrs.value(QStringLiteral("title")).toString();
	item.groupId = BKG_GROUP_MY;
	item.itemType = attrs.value(QStringLiteral("type")).toInt();
	item.thumbnailPath = attrs.value(QStringLiteral("thumbnailPath")).toString();
	item.filePath = attrs.value(QStringLiteral("resourcePath")).toString();
	item.imageFilePath = attrs.value(QStringLiteral("staticImgPath")).toString();
	item.canDelete = true;
	return item;
}

BackgroundTemplateItem BackgroundTemplateCategory::findFallbackItem(const QString &itemId) const
{
	loadFallbackMyItems();
	const auto it = m_fallbackMyItems.constFind(itemId);
	return it == m_fallbackMyItems.cend() ? BackgroundTemplateItem() : fallbackItem(itemId, it.value());
}

void BackgroundTemplateCategory::flushFallbackMyItems()
{
	loadFallbackMyItems();
	if (m_fallbackMyItems.isEmpty()) {
		return;
	}

	QHash<QString, QVariantHash> remaining;
	for (auto it = m_fallbackMyItems.cbegin(); it != m_fallbackMyItems.cend(); ++it) {
		if (rawMyItem(it.key())) {
			continue;
		}
		const auto [group, item] = addCustomItem(BKG_GROUP_MY, it.key(), QVariantHash(), it.value());
		if (!group || !item) {
			remaining.insert(it.key(), it.value());
		}
	}
	m_fallbackMyItems = remaining;
	saveFallbackMyItems();
	emit onMyItemsChanged();
}

void BackgroundTemplateCategory::flushFallbackRecentItems()
{
	loadFallbackRecentItems();
	if (m_fallbackRecentItemIds.isEmpty()) {
		return;
	}

	QStringList remaining;
	for (const QString &itemId : m_fallbackRecentItemIds) {
		if (pls::rsm::Item item = rawMyItem(itemId); item) {
			useItem(BKG_GROUP_RECENT, item);
		} else {
			remaining.append(itemId);
		}
	}
	m_fallbackRecentItemIds = remaining;
	saveFallbackRecentItems();
	emit onMyItemsChanged();
}

QList<BackgroundTemplateItem> BackgroundTemplateCategory::itemsForGroup(const QString &groupId) const
{
	QList<BackgroundTemplateItem> result;
	bool foundGroup = false;
	for (const pls::rsm::Group &group : getGroups()) {
		if (group.groupId() != groupId) {
			continue;
		}
		foundGroup = true;
		for (const pls::rsm::Item &item : group.items()) {
			if (!item) {
				continue;
			}
			BackgroundTemplateItem out = toItem(item);
			// JSON metadata is enough to create a server cell. A missing thumbnail
			// is represented by the cell's placeholder while the thumbnail download
			// runs; only local/custom entries require a displayable cached file.
			if (out.remote ? !out.itemId.isEmpty() : out.isDisplayable()) {
				result.append(out);
			}
		}
	}

	if (foundGroup) {
		return result;
	}

	ensureLocalCacheLoaded();
	return m_localServerItems.value(groupId);
}

QList<BackgroundTemplateItem> BackgroundTemplateCategory::recentItems() const
{
	QList<BackgroundTemplateItem> result;
	for (const pls::rsm::Item &item : getUsedItems(BKG_GROUP_RECENT)) {
		if (!item) {
			continue;
		}
		BackgroundTemplateItem out = toItem(item);
		out.groupId = BKG_GROUP_RECENT;
		out.canDelete = true;
		if (out.isRemote() ? out.isDisplayable() : (out.isValid() && isLocalItemValid(out))) {
			result.append(out);
		}
	}
	loadFallbackRecentItems();
	for (const QString &itemId : m_fallbackRecentItemIds) {
		if (std::any_of(result.cbegin(), result.cend(), [&](const BackgroundTemplateItem &item) { return item.itemId == itemId; })) {
			continue;
		}
		BackgroundTemplateItem out = findFallbackItem(itemId);
		if (!out.itemId.isEmpty() && isLocalItemValid(out)) {
			out.groupId = BKG_GROUP_RECENT;
			out.canDelete = true;
			result.append(out);
		}
	}
	return result;
}

QList<BackgroundTemplateItem> BackgroundTemplateCategory::myItems() const
{
	QList<BackgroundTemplateItem> result;
	// Load the plugin-local snapshot first. During a weak-network startup the resource
	// category may still be empty when the picker builds its first MY page.
	loadFallbackMyItems();

	for (const BackgroundTemplateItem &item : itemsForGroup(BKG_GROUP_MY)) {
		if (isLocalItemValid(item)) {
			result.append(item);
		}
	}
	for (auto it = m_fallbackMyItems.cbegin(); it != m_fallbackMyItems.cend(); ++it) {
		if (std::any_of(result.cbegin(), result.cend(), [&](const BackgroundTemplateItem &item) { return item.itemId == it.key(); })) {
			continue;
		}
		const BackgroundTemplateItem item = fallbackItem(it.key(), it.value());
		if (isLocalItemValid(item)) {
			result.append(item);
		}
	}
	return result;
}

pls::rsm::Item BackgroundTemplateCategory::rawItem(const QString &itemId) const
{
	for (const pls::rsm::Group &group : getGroups()) {
		for (const pls::rsm::Item &item : group.items()) {
			if (item && item.itemId() == itemId) {
				return item;
			}
		}
	}
	return {};
}

pls::rsm::Item BackgroundTemplateCategory::rawMyItem(const QString &itemId) const
{
	for (const pls::rsm::Group &group : getGroups()) {
		if (group.groupId() != BKG_GROUP_MY) {
			continue;
		}
		for (const pls::rsm::Item &item : group.items()) {
			if (item && item.itemId() == itemId) {
				return item;
			}
		}
	}
	return {};
}

BackgroundTemplateItem BackgroundTemplateCategory::findById(const QString &itemId) const
{
	if (pls::rsm::Item item = rawItem(itemId); item) {
		return toItem(item);
	}
	ensureLocalCacheLoaded();
	for (const QList<BackgroundTemplateItem> &items : m_localServerItems) {
		for (const BackgroundTemplateItem &item : items) {
			if (item.itemId == itemId) {
				return item;
			}
		}
	}
	return findFallbackItem(itemId);
}

void BackgroundTemplateCategory::cacheThumbnail(const QString &itemId, const QImage &thumbnail, qreal devicePixelRatio)
{
	if (!itemId.isEmpty() && !thumbnail.isNull()) {
		if (m_thumbnailCacheDevicePixelRatio.value(itemId) > devicePixelRatio) {
			return;
		}
		m_thumbnailCache.insert(itemId, thumbnail);
		m_thumbnailCacheDevicePixelRatio.insert(itemId, devicePixelRatio);
	}
}

void BackgroundTemplateCategory::clearThumbnailCache()
{
	m_thumbnailCache.clear();
	m_thumbnailCacheDevicePixelRatio.clear();
}

void BackgroundTemplateCategory::recordRecent(const QString &itemId)
{
	if (pls::rsm::Item item = rawMyItem(itemId); item) {
		useItem(BKG_GROUP_RECENT, item);
		return;
	}

	loadFallbackMyItems();
	if (!m_fallbackMyItems.contains(itemId)) {
		if (pls::rsm::Item item = rawItem(itemId); item) {
			useItem(BKG_GROUP_RECENT, item);
		}
		return;
	}
	loadFallbackRecentItems();
	m_fallbackRecentItemIds.removeAll(itemId);
	m_fallbackRecentItemIds.prepend(itemId);
	while (m_fallbackRecentItemIds.size() > static_cast<qsizetype>(kMaxRecentCount)) {
		m_fallbackRecentItemIds.removeLast();
	}
	if (saveFallbackRecentItems()) {
		emit onMyItemsChanged();
	}
}

void BackgroundTemplateCategory::removeRecentItem(const QString &itemId)
{
	if (pls::rsm::Item item = rawItem(itemId); item) {
		removeUsedItem(BKG_GROUP_RECENT, item);
	}
	loadFallbackRecentItems();
	if (m_fallbackRecentItemIds.removeAll(itemId) > 0) {
		saveFallbackRecentItems();
		emit onMyItemsChanged();
	}
}

void BackgroundTemplateCategory::removeMyItem(const QString &itemId)
{
	m_thumbnailCache.remove(itemId);
	m_thumbnailCacheDevicePixelRatio.remove(itemId);
	if (pls::rsm::Item item = rawItem(itemId); item) {
		removeUsedItem(BKG_GROUP_RECENT, item);
	}
	removeCustomItem(BKG_GROUP_MY, itemId);
	loadFallbackMyItems();
	if (m_fallbackMyItems.remove(itemId) > 0) {
		saveFallbackMyItems();
	}
	loadFallbackRecentItems();
	if (m_fallbackRecentItemIds.removeAll(itemId) > 0) {
		saveFallbackRecentItems();
	}
	emit onMyItemsChanged();
}

bool BackgroundTemplateCategory::addMyItem(const QString &itemId, const QVariantHash &customAttr)
{
	const auto [group, item] = addCustomItem(BKG_GROUP_MY, itemId, QVariantHash(), customAttr);
	if (!group || !item) {
		loadFallbackMyItems();
		m_fallbackMyItems.insert(itemId, customAttr);
		if (!saveFallbackMyItems()) {
			return false;
		}
		emit onMyItemsChanged();
		return true;
	}
	emit onMyItemsChanged();
	return true;
}
