/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "libresource.h"
#include "resource-path.h"
#include "resource-state.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <shared_mutex>

#include <qurl.h>
#include <qdir.h>
#include <liblog.h>
#include <prism-version.h>

#if defined(Q_OS_WIN)
#include <Windows.h>
#include "WindowsUnzip/unzip.h"
#include "WindowsUnzip/zip.h"
#endif

namespace pls {
namespace rsm {

constexpr auto LIBRESOURCE_MODULE = "libresource";
const QString CATEGORY_DOT_JSON = "category.json";

const QString DOWNLOAD_JSON = "downloadJson";
const QString DOWNLOAD_ALL = "downloadAll";
const QString DOWNLOAD_CATEGORY = "downloadCategory/";
const QString DOWNLOAD_CATEGORY_GROUP = "downloadCategoryGroup/";
const QString DOWNLOAD_CATEGORY_ITEM = "downloadCategoryItem/";

static bool isHttpsResourceUrl(const QUrl &url)
{
	return url.isValid() && !url.host().isEmpty() && url.scheme() == QStringLiteral("https");
}

static QString resourceTypeKey(ResourceType resourceType)
{
	if (resourceType == ResourceType::Resource)
		return QStringLiteral("/resource");
	if (resourceType == ResourceType::Thumbnail)
		return QStringLiteral("/thumbnail");
	if (resourceType == ResourceType::Both)
		return QStringLiteral("/both");
	return QStringLiteral("/flags-%1").arg(static_cast<quint32>(resourceType), 0, 16);
}
static bool matchesResourceType(ResourceType filter, const UrlAndHowSave &urlAndHowSave)
{
	return isValidResourceTypeFlags(filter) && isAtomicResourceType(urlAndHowSave.resourceType()) && contains(filter, urlAndHowSave.resourceType());
}
static const QString &appResourceRoot()
{
	static const QString root = rsm::getAppDataPath();
	return root;
}
static QString canonicalAppResourceRoot()
{
	static const QString root = detail::resolvedPath(appResourceRoot());
	return root.isEmpty() ? detail::resolvedPath(appResourceRoot()) : root;
}
static bool isResourceFilePathWithinAppRoot(const QString &path)
{
	return detail::isResourceFilePathWithinRoot(appResourceRoot(), path, canonicalAppResourceRoot());
}
static QString resourceHomeDir(const QString &categoryId, const QString &resourceId)
{
	if (!detail::isSafeResourceId(categoryId) || !detail::isSafeResourceId(resourceId))
		return {};

	const auto &resourceRoot = appResourceRoot();
	const auto homeDir = rsm::getAppDataPath(categoryId + '/' + resourceId);
	return detail::isResourcePathWithinRoot(resourceRoot, homeDir, canonicalAppResourceRoot()) ? homeDir : QString();
}

namespace {

constexpr ResourceType kAtomicResourceTypes[] = {ResourceType::Resource, ResourceType::Thumbnail, ResourceType::DetailThumbnails,
							 ResourceType::DetailPreviewResources};

bool hasNewResourceType(ResourceType resourceType)
{
	return contains(resourceType, ResourceType::DetailThumbnails) || contains(resourceType, ResourceType::DetailPreviewResources);
}

} // namespace

#define CB_Get_UrlAndHowSave_FilePath [](const UrlAndHowSave &v) { return v.savedFilePath(); }
#define CB_IsEqual_UrlAndHowSave_Names [names](const UrlAndHowSave &v) { return pls_is_equal(v.names(), names); }
#define optionalSetValueRet(variable, newValue) \
	variable = newValue;                    \
	return *this
#define optionalSetValueRet2(variable1, newValue1, variable2, newValue2) \
	variable1 = newValue1;                                           \
	variable2 = newValue2;                                           \
	return *this
#define optionalGetValueChkRet(variable, defaultValue) \
	if (variable)                                  \
		return variable.value();               \
	return defaultValue
#define mapAddValue(variable, name, value) \
	variable.insert(name, value);      \
	return *this
#define CallMgrMethod(return, method, ...) \
	auto mgr = getResourceManager();   \
	return mgr->method(this->categoryId(mgr) __VA_ARGS__)

State loadState(State state)
{
	return (state != State::Downloading) ? state : State::Failed;
}
bool setState(State &state1, State &state2, State value, bool retval)
{
	state2 = state2 = value;
	return retval;
}
struct UrlAndHowSaveImpl {
	bool m_noCache = false;
	bool m_forceDownload = false;
	bool m_needDecompress = false;
	bool m_defaultFileIsEncrypted = false;
	bool m_encryptJson = false;
	int m_timeout = 60000; // 60s
	State m_emptyUrlState = State::Failed;
	bool m_emptyUrlStateExplicit = false;
	ResourceType m_resourceType = ResourceType::Resource;
	QString m_keyPrefix;
	std::optional<QStringList> m_names = std::nullopt;
	std::optional<QUrl> m_url = std::nullopt;
	std::optional<QString> m_saveDir = std::nullopt;
	std::optional<FileName> m_fileName = std::nullopt;
	std::optional<QString> m_specFileName = std::nullopt;
	std::optional<QString> m_filePath = std::nullopt;
	std::optional<QString> m_defaultFilePath = std::nullopt;
	mutable std::mutex m_savedFilePathMutex;
	std::optional<QString> m_savedFilePath = std::nullopt;
	std::optional<std::chrono::seconds> m_expired = std::nullopt;
	QVariantHash m_customAttrs;
	FnCheck m_check = nullptr;
	FnDecompress m_decompress = nullptr;
	FnDone m_done = nullptr;

	QString key() const
	{
		if (m_names.has_value())
			return m_keyPrefix + m_names.value().join('/');
		return m_keyPrefix;
	}
	bool hasUrl() const { return m_url ? m_url.value().isValid() : false; }
	QString url() const { return m_url ? m_url.value().toString() : QString(); }
	QString saveDir() const
	{
		if (m_saveDir.has_value())
			return m_saveDir.value();
		return rsm::getAppDataPath(QStringLiteral("cache"));
	}
	QString namesDir() const
	{
		if (!m_names)
			return {};
		else if (auto dir = m_names.value().join('/'); !dir.isEmpty())
			return '/' + dir;
		return {};
	}
	std::optional<QString> fileName() const
	{
		switch (m_fileName.value_or(FileName::Uuid)) {
		case FileName::Uuid:
		default:
			return std::nullopt;
		case FileName::FromUrl:
			if (m_url.has_value())
				return m_url.value().fileName();
			return std::nullopt;
		case FileName::Spec:
			if (m_specFileName.has_value())
				return m_specFileName.value();
			return std::nullopt;
		}
	}
	qint64 expired() const
	{
		if (m_expired)
			return m_expired.value().count();
		return -1;
	}
	bool check(UrlAndHowSave urlAndHowSave, const QString &filePath) const { return pls_invoke_safe(true, m_check, urlAndHowSave, filePath); }
	std::optional<QString> savedFilePath() const
	{
		std::lock_guard guard(m_savedFilePathMutex);
		return m_savedFilePath;
	}
	void setSavedFilePath(const QString &filePath)
	{
		std::lock_guard guard(m_savedFilePathMutex);
		m_savedFilePath = filePath;
	}
	void clearSavedFilePath()
	{
		std::lock_guard guard(m_savedFilePathMutex);
		m_savedFilePath.reset();
	}
	bool decompress(UrlAndHowSave urlAndHowSave) const
	{
		const auto filePath = savedFilePath();
		if (!m_needDecompress || !m_decompress || !filePath)
			return false;
		else if (auto fileNameUtf8 = pls_get_path_file_name(filePath.value()).toUtf8(); m_decompress(urlAndHowSave, filePath.value())) {
			PLS_INFO(LIBRESOURCE_MODULE, "decompress file %s ok.", fileNameUtf8.constData());
			return true;
		} else {
			PLS_LOG(PLS_LOG_ERROR, LIBRESOURCE_MODULE, "decompress file %s failed.", fileNameUtf8.constData());
			return false;
		}
	}
	void done(UrlAndHowSave urlAndHowSave, bool ok, const QString &filePath, PathFrom pathFrom, bool decompressOk) const
	{
		pls_invoke_safe(m_done, urlAndHowSave, ok, filePath, pathFrom, decompressOk);
	}
};

UrlAndHowSave::UrlAndHowSave() : UrlAndHowSave(std::make_shared<UrlAndHowSaveImpl>()) {}
UrlAndHowSave::UrlAndHowSave(UrlAndHowSaveImplPtr urlAndHowSaveImpl) : m_impl(urlAndHowSaveImpl) {}

UrlAndHowSaveImpl *UrlAndHowSave::operator->() const
{
	return m_impl.operator->();
}

QString UrlAndHowSave::keyPrefix() const
{
	return m_impl->m_keyPrefix;
}
UrlAndHowSave &UrlAndHowSave::keyPrefix(const QString &keyPrefix)
{
	optionalSetValueRet(m_impl->m_keyPrefix, keyPrefix);
}

QStringList UrlAndHowSave::names() const
{
	optionalGetValueChkRet(m_impl->m_names, {});
}
UrlAndHowSave &UrlAndHowSave::names(const QStringList &names)
{
	optionalSetValueRet(m_impl->m_names, names);
}

QUrl UrlAndHowSave::url() const
{
	optionalGetValueChkRet(m_impl->m_url, {});
}
UrlAndHowSave &UrlAndHowSave::url(const QUrl &url)
{
	optionalSetValueRet(m_impl->m_url, url);
}


State UrlAndHowSave::emptyUrlState() const
{
	return m_impl->m_emptyUrlState;
}
UrlAndHowSave &UrlAndHowSave::emptyUrlState(State emptyUrlState)
{
	m_impl->m_emptyUrlState = emptyUrlState;
	m_impl->m_emptyUrlStateExplicit = true;
	return *this;
}

bool UrlAndHowSave::noCache() const
{
	return m_impl->m_noCache;
}
UrlAndHowSave &UrlAndHowSave::noCache(bool noCache)
{
	optionalSetValueRet(m_impl->m_noCache, noCache);
}

bool UrlAndHowSave::forceDownload() const
{
	return m_impl->m_forceDownload;
}
UrlAndHowSave &UrlAndHowSave::forceDownload(bool forceDownload)
{
	optionalSetValueRet(m_impl->m_forceDownload, forceDownload);
}

QString UrlAndHowSave::saveDir() const
{
	optionalGetValueChkRet(m_impl->m_saveDir, {});
}
UrlAndHowSave &UrlAndHowSave::saveDir(const QString &saveDir)
{
	optionalSetValueRet(m_impl->m_saveDir, saveDir);
}

ResourceType UrlAndHowSave::resourceType() const
{
	return m_impl->m_resourceType;
}
UrlAndHowSave &UrlAndHowSave::resourceType(ResourceType resourceType)
{
	optionalSetValueRet(m_impl->m_resourceType, resourceType);
}

QString UrlAndHowSave::fileName() const
{
	optionalGetValueChkRet(m_impl->m_specFileName, {});
}
UrlAndHowSave &UrlAndHowSave::fileName(const QString &fileName)
{
	optionalSetValueRet2(m_impl->m_fileName, FileName::Spec, m_impl->m_specFileName, fileName);
}
UrlAndHowSave &UrlAndHowSave::fileName(FileName fileName)
{
	optionalSetValueRet2(m_impl->m_fileName, fileName, m_impl->m_specFileName, std::nullopt);
}

QString UrlAndHowSave::filePath() const
{
	optionalGetValueChkRet(m_impl->m_filePath, {});
}
UrlAndHowSave &UrlAndHowSave::filePath(const QString &filePath)
{
	optionalSetValueRet(m_impl->m_filePath, filePath);
}

QString UrlAndHowSave::defaultFilePath() const
{
	optionalGetValueChkRet(m_impl->m_defaultFilePath, {});
}
UrlAndHowSave &UrlAndHowSave::defaultFilePath(const QString &defaultFilePath, bool encrypted)
{
	optionalSetValueRet2(m_impl->m_defaultFilePath, defaultFilePath, m_impl->m_defaultFileIsEncrypted, encrypted);
}

bool UrlAndHowSave::encryptJson() const
{
	return m_impl->m_encryptJson;
}
UrlAndHowSave &UrlAndHowSave::encryptJson(bool encryptJson)
{
	optionalSetValueRet(m_impl->m_encryptJson, encryptJson);
}

QString UrlAndHowSave::savedFilePath() const
{
	const auto filePath = m_impl->savedFilePath();
	optionalGetValueChkRet(filePath, {});
}

bool UrlAndHowSave::needDecompress() const
{
	return m_impl->m_needDecompress;
}
UrlAndHowSave &UrlAndHowSave::needDecompress(bool needDecompress)
{
	optionalSetValueRet(m_impl->m_needDecompress, needDecompress);
}

int UrlAndHowSave::timeout() const
{
	return m_impl->m_timeout;
}
UrlAndHowSave &UrlAndHowSave::timeout(int timeout)
{
	optionalSetValueRet(m_impl->m_timeout, timeout);
}

// seconds default not expired
UrlAndHowSave &UrlAndHowSave::expired(std::chrono::seconds expired)
{
	optionalSetValueRet(m_impl->m_expired, expired);
}
UrlAndHowSave &UrlAndHowSave::expired(std::chrono::minutes expired)
{
	optionalSetValueRet(m_impl->m_expired, std::chrono::duration_cast<std::chrono::seconds>(expired));
}
UrlAndHowSave &UrlAndHowSave::expired(std::chrono::hours expired)
{
	optionalSetValueRet(m_impl->m_expired, std::chrono::duration_cast<std::chrono::seconds>(expired));
}

QVariant UrlAndHowSave::customAttr(const QString &name, const QVariant &defval) const
{
	return m_impl->m_customAttrs.value(name, defval);
}
UrlAndHowSave &UrlAndHowSave::customAttr(const QString &name, const QVariant &value)
{
	mapAddValue(m_impl->m_customAttrs, name, value);
}
UrlAndHowSave &UrlAndHowSave::check(FnCheck &&check)
{
	optionalSetValueRet(m_impl->m_check, std::move(check));
}
UrlAndHowSave &UrlAndHowSave::decompress(FnDecompress &&decompress)
{
	optionalSetValueRet(m_impl->m_decompress, std::move(decompress));
}
UrlAndHowSave &UrlAndHowSave::done(FnDone &&done)
{
	optionalSetValueRet(m_impl->m_done, std::move(done));
}

struct CategoryImpl {
	int m_version;
	QString m_categoryId;
	QStringList m_groups;
	QStringList m_items;
	QByteArray m_categoryIdUtf8;
	QJsonObject m_json;

	std::map<QString, GroupImplPtr> m_allGroups;
	std::map<QString, ItemImplPtr> m_allItems;

	FnLessGroup m_lessGroup;
	FnLessItem m_lessItem;

	explicit CategoryImpl(int version, const QString &categoryId, const QJsonObject &json, FnLessGroup &&lessGroup, FnLessItem &&lessItem)
		: m_version(version), m_categoryId(categoryId), m_categoryIdUtf8(categoryId.toUtf8()), m_json(json), m_lessGroup(std::move(lessGroup)), m_lessItem(std::move(lessItem))
	{
	}

	std::list<Group> groups() const { return groups(m_groups); }
	std::list<Group> groups(const QStringList &groupIds) const
	{
		std::list<Group> groups;
		if (!m_lessGroup) {
			for (const auto &groupId : groupIds)
				if (auto group = findGroup(groupId); group)
					groups.push_back(group);
		} else {
			getSortedGroups(groups, groupIds);
		}
		return groups;
	}
	void getSortedGroups(std::list<Group> &groups, const QStringList &groupIds) const
	{
		int index = 0;
		std::list<std::pair<int, Group>> unsortedGroups;
		for (const auto &groupId : groupIds)
			if (auto group = findGroup(groupId); group)
				unsortedGroups.push_back({++index, group});

		if (unsortedGroups.empty())
			return;

		unsortedGroups.sort([this](const std::pair<int, Group> &a, const std::pair<int, Group> &b) { return m_lessGroup(a.second, b.second).value_or(a.first < b.first); });

		for (auto unsortedGroup : unsortedGroups)
			groups.push_back(unsortedGroup.second);
	}
	std::list<Item> items() const { return items(m_items); }
	std::list<Item> items(const QStringList &itemIds) const
	{
		std::list<Item> items;
		if (!m_lessItem) {
			for (const auto &itemId : itemIds)
				if (auto item = findItem(itemId); item)
					items.push_back(item);
		} else {
			getSortedItems(items, itemIds);
		}
		return items;
	}
	void getSortedItems(std::list<Item> &items, const QStringList &itemIds) const
	{
		int index = 0;
		std::list<std::pair<int, Item>> unsortedItems;
		for (const auto &itemId : itemIds)
			if (auto item = findItem(itemId); item)
				unsortedItems.push_back({++index, item});

		if (unsortedItems.empty())
			return;

		unsortedItems.sort([this](const std::pair<int, Item> &a, const std::pair<int, Item> &b) { return m_lessItem(a.second, b.second).value_or(a.first < b.first); });

		for (auto unsortedItem : unsortedItems)
			items.push_back(unsortedItem.second);
	}

	GroupImplPtr findGroup(const QString &groupId) const { return pls_get_value(m_allGroups, groupId, nullptr); }
	ItemImplPtr findItem(const QString &itemId) const { return pls_get_value(m_allItems, itemId, nullptr); }
	GroupImplPtr findGroup(const UniqueId &uniqueId) const
	{
		for (const auto &[groupId, groupImpl] : m_allGroups)
			if (Group group = groupImpl; group.isUniqueId(uniqueId))
				return groupImpl;
		return nullptr;
	}
	ItemImplPtr findItem(const UniqueId &uniqueId) const
	{
		for (const auto &[itemId, itemImpl] : m_allItems)
			if (Item item = itemImpl; item.isUniqueId(uniqueId))
				return itemImpl;
		return nullptr;
	}
	void insertGroup(qsizetype pos, const QString &groupId)
	{
		if (m_groups.contains(groupId))
			return;
		else if (pos >= 0 && pos < m_groups.size())
			m_groups.insert(pos, groupId);
		else
			m_groups.append(groupId);
	}
};

////////////////////////////////////////////////////////////////////////////////
// struct Category
Category::Category(CategoryImplPtr categoryImpl) : m_impl(categoryImpl) {}

Category::operator bool() const
{
	return m_impl.operator bool();
}
Category &Category::operator=(std::nullptr_t)
{
	optionalSetValueRet(m_impl, nullptr);
}
Category &Category::operator=(CategoryImplPtr categoryImpl)
{
	optionalSetValueRet(m_impl, categoryImpl);
}
Category &Category::operator=(Category category)
{
	optionalSetValueRet(m_impl, category.m_impl);
}
CategoryImpl *Category::operator->() const
{
	return m_impl.operator->();
}

const QJsonObject &Category::json() const
{
	return m_impl->m_json;
}
int Category::version() const
{
	return m_impl->m_version;
}
QString Category::categoryId() const
{
	return m_impl->m_categoryId;
}
std::list<Group> Category::groups() const
{
	return m_impl->groups();
}
std::list<Item> Category::items() const
{
	return m_impl->items();
}

Group Category::getGroup(const QString &groupId) const
{
	return m_impl->findGroup(groupId);
}
Group Category::getGroup(const UniqueId &uniqueId) const
{
	return m_impl->findGroup(uniqueId);
}
Item Category::getItem(const QString &itemId) const
{
	return m_impl->findItem(itemId);
}
Item Category::getItem(const UniqueId &uniqueId) const
{
	return m_impl->findItem(uniqueId);
}

struct GroupImpl {
	bool m_custom = false;
	bool m_archive = false;
	QString m_uniqueId;
	QString m_groupId;
	QString m_homeDir;
	QVariantHash m_attrs;
	QVariantHash m_customAttrs;
	std::list<UrlAndHowSave> m_urlAndHowSaves;
	QStringList m_items;
	CategoryImplWeakPtr m_category;
	QByteArray m_groupIdUtf8;

	GroupImpl(const QString &groupId, const QVariantHash &attrs, bool custom = false) : m_custom(custom), m_groupId(groupId), m_attrs(attrs), m_groupIdUtf8(groupId.toUtf8()) {}

	const QString &id() const { return m_groupId; }
	const QByteArray &idUtf8() const { return m_groupIdUtf8; }
	std::optional<QUrl> url(const QStringList &names) const { return pls_get_attr(m_attrs, names, PLS_GET_ATTR_STRING_CB(QUrl)); }

	std::optional<QVariant> attr(const QString &name) const { return pls_get_attr(m_attrs, name); }
	std::optional<QVariant> attr(const QStringList &names) const { return pls_get_attr(m_attrs, names); }

	void addItem(const QString &itemId)
	{
		if (!m_items.contains(itemId))
			m_items.push_back(itemId);
	}
	void insertItem(qsizetype pos, const QString &itemId)
	{
		if (m_items.contains(itemId))
			return;
		else if (pos >= 0 && pos < m_items.size())
			m_items.insert(pos, itemId);
		else
			m_items.append(itemId);
	}
};

Group::Group(GroupImplPtr groupImpl) : m_impl(groupImpl) {}

Group::operator bool() const
{
	return m_impl.operator bool();
}
Group &Group::operator=(std::nullptr_t)
{
	optionalSetValueRet(m_impl, nullptr);
}
Group &Group::operator=(GroupImplPtr groupImpl)
{
	optionalSetValueRet(m_impl, groupImpl);
}
Group &Group::operator=(Group group)
{
	optionalSetValueRet(m_impl, group.m_impl);
}
GroupImpl *Group::operator->() const
{
	return m_impl.operator->();
}

QString Group::groupId() const
{
	return m_impl->m_groupId;
}

bool Group::isCustom() const
{
	return m_impl->m_custom;
}
State Group::state(ResourceType resourceType) const
{
	if (auto category = m_impl->m_category.lock(); category)
		return getResourceManager()->getGroupState(category->m_categoryId, groupId(), resourceType);
	return State::Initialized;
}

QString Group::dir() const
{
	return m_impl->m_homeDir;
}
QString Group::filePath(const QString &subpath) const
{
	if (subpath.isEmpty())
		return m_impl->m_homeDir;
	else if (auto front = subpath.front(); front == '/' || front == '\\')
		return m_impl->m_homeDir + subpath;
	else
		return m_impl->m_homeDir + '/' + subpath;
}

int Group::itemCount() const
{
	return (int)m_impl->m_items.count();
}
Item Group::item(const QString &itemId) const
{
	if (!m_impl->m_items.contains(itemId))
		return {};
	else if (auto category = m_impl->m_category.lock(); category)
		return category->findItem(itemId);
	return {};
}
std::list<Item> Group::items() const
{
	if (auto category = m_impl->m_category.lock(); category)
		return category->items(m_impl->m_items);
	return {};
}

QVariant Group::attr(const QString &name, const QVariant &defval) const
{
	return getAttr(name).value_or(defval);
}
QVariant Group::attr(const QStringList &names, const QVariant &defval) const
{
	return getAttr(names).value_or(defval);
}

std::optional<QVariant> Group::getAttr(const QString &name) const
{
	return m_impl->attr(name);
}
std::optional<QVariant> Group::getAttr(const QStringList &names) const
{
	return m_impl->attr(names);
}

bool Group::isUniqueId(const UniqueId &uniqueId) const
{
	return m_impl->m_uniqueId == uniqueId.m_id;
}
UniqueId Group::uniqueId() const
{
	return UniqueId(m_impl->m_uniqueId);
}
void Group::setUniqueId(const QString &uniqueId)
{
	m_impl->m_uniqueId = uniqueId;
}
void Group::setUniqueId(const UniqueId &uniqueId)
{
	setUniqueId(uniqueId.m_id);
}

QVariant Group::customAttr(const QString &name, const QVariant &defval) const
{
	return m_impl->m_customAttrs.value(name, defval);
}
void Group::customAttr(const QString &name, const QVariant &value)
{
	m_impl->m_customAttrs.insert(name, value);
}

std::list<UrlAndHowSave> Group::urlAndHowSaves() const
{
	return m_impl->m_urlAndHowSaves;
}
size_t Group::fileCount() const
{
	return m_impl->m_urlAndHowSaves.size();
}
QString Group::file(size_t index) const
{
	return pls_get_value<QString>(m_impl->m_urlAndHowSaves, index, CB_Get_UrlAndHowSave_FilePath);
}
QString Group::file(const QString &name) const
{
	return file(name.split('/', Qt::SkipEmptyParts));
}
QString Group::file(const QStringList &names) const
{
	return pls_get_value<QString>(m_impl->m_urlAndHowSaves, CB_IsEqual_UrlAndHowSave_Names, CB_Get_UrlAndHowSave_FilePath);
}

struct ItemImpl {
	bool m_custom = false;
	bool m_archive = false;
	int m_version = 0;
	QString m_uniqueId;
	QString m_itemId;
	QString m_homeDir;
	QVariantHash m_attrs;
	QVariantHash m_customAttrs;
	std::list<UrlAndHowSave> m_urlAndHowSaves;
	QStringList m_groups;
	CategoryImplWeakPtr m_category;
	QByteArray m_itemIdUtf8;

	ItemImpl(int version, const QString &itemId, const QVariantHash &attrs, bool custom = false)
		: m_custom(custom), m_version(version), m_itemId(itemId), m_attrs(attrs), m_itemIdUtf8(itemId.toUtf8())
	{
	}

	const QString &id() const { return m_itemId; }
	const QByteArray &idUtf8() const { return m_itemIdUtf8; }
	std::optional<QUrl> url(const QStringList &names) const { return pls_get_attr(m_attrs, names, PLS_GET_ATTR_STRING_CB(QUrl)); }

	std::optional<QVariant> attr(const QString &name) const { return pls_get_attr(m_attrs, name); }
	std::optional<QVariant> attr(const QStringList &names) const { return pls_get_attr(m_attrs, names); }
};

Item::Item(ItemImplPtr itemImpl) : m_impl(itemImpl) {}

Item::operator bool() const
{
	if (m_impl)
		return true;
	return false;
}
bool Item::operator==(Item item) const
{
	return m_impl == item.m_impl;
}
Item &Item::operator=(std::nullptr_t)
{
	optionalSetValueRet(m_impl, nullptr);
}
Item &Item::operator=(ItemImplPtr itemImpl)
{
	optionalSetValueRet(m_impl, itemImpl);
}
Item &Item::operator=(Item item)
{
	optionalSetValueRet(m_impl, item.m_impl);
}
ItemImpl *Item::operator->() const
{
	return m_impl.operator->();
}

QString Item::itemId() const
{
	return m_impl->m_itemId;
}
int Item::version() const
{
	return m_impl->m_version;
}

bool Item::isCustom() const
{
	return m_impl->m_custom;
}
State Item::state(ResourceType resourceType) const
{
	if (auto category = m_impl->m_category.lock(); category)
		return getResourceManager()->getItemState(category->m_categoryId, itemId(), resourceType);
	return State::Initialized;
}

QString Item::dir() const
{
	return m_impl->m_homeDir;
}
QString Item::filePath(const QString &subpath) const
{
	if (subpath.isEmpty())
		return m_impl->m_homeDir;
	else if (auto front = subpath.front(); front == '/' || front == '\\')
		return m_impl->m_homeDir + subpath;
	else
		return m_impl->m_homeDir + '/' + subpath;
}

std::list<Group> Item::groups() const
{
	if (auto category = m_impl->m_category.lock(); category)
		return category->groups(m_impl->m_groups);
	return {};
}

QVariant Item::attr(const QString &name, const QVariant &defval) const
{
	return getAttr(name).value_or(defval);
}
QVariant Item::attr(const QStringList &names, const QVariant &defval) const
{
	return getAttr(names).value_or(defval);
}

std::optional<QVariant> Item::getAttr(const QString &name) const
{
	return m_impl->attr(name);
}
std::optional<QVariant> Item::getAttr(const QStringList &names) const
{
	return m_impl->attr(names);
}

bool Item::isUniqueId(const UniqueId &uniqueId) const
{
	return m_impl->m_uniqueId == uniqueId.m_id;
}
UniqueId Item::uniqueId() const
{
	return UniqueId(m_impl->m_uniqueId);
}
void Item::setUniqueId(const QString &uniqueId)
{
	m_impl->m_uniqueId = uniqueId;
}
void Item::setUniqueId(const UniqueId &uniqueId)
{
	setUniqueId(uniqueId.m_id);
}

QVariant Item::customAttr(const QString &name, const QVariant &defval) const
{
	return m_impl->m_customAttrs.value(name, defval);
}
void Item::customAttr(const QString &name, const QVariant &value)
{
	m_impl->m_customAttrs.insert(name, value);
}

std::list<UrlAndHowSave> Item::urlAndHowSaves() const
{
	return m_impl->m_urlAndHowSaves;
}

size_t Item::fileCount() const
{
	return m_impl->m_urlAndHowSaves.size();
}
QString Item::file(size_t index) const
{
	return pls_get_value<QString>(m_impl->m_urlAndHowSaves, index, CB_Get_UrlAndHowSave_FilePath);
}
QString Item::file(const QString &name) const
{
	return file(name.split('/', Qt::SkipEmptyParts));
}
QString Item::file(const QStringList &names) const
{
	return pls_get_value<QString>(m_impl->m_urlAndHowSaves, CB_IsEqual_UrlAndHowSave_Names, CB_Get_UrlAndHowSave_FilePath);
}

const char *ICategory::moduleName() const
{
	CallMgrMethod(return, moduleName, .toUtf8());
}

void ICategory::download(ResourceType resourceType) const // download category resource
{
	CallMgrMethod(, downloadCategory, , resourceType);
}
void ICategory::downloadGroup(const QString &groupId, ResourceType resourceType) const // download category group resource
{
	CallMgrMethod(, downloadCategoryGroup, , groupId, resourceType);
}
void ICategory::downloadItem(const QString &itemId, ResourceType resourceType) const // download category item resource
{
	CallMgrMethod(, downloadCategoryItem, , itemId, resourceType);
}
void ICategory::downloadItem(const QString &itemId, ResourceType resourceType, QPointer<QObject> receiver, std::function<void(Item item, State state)> &&result) const
{
	CallMgrMethod(, downloadCategoryItem, , itemId, resourceType, receiver, std::move(result));
}

State ICategory::getJsonState() const
{
	CallMgrMethod(return, getJsonState);
}
State ICategory::getState(ResourceType resourceType) const
{
	CallMgrMethod(return, getCategoryState, , resourceType);
}
State ICategory::getGroupState(const QString &groupId, ResourceType resourceType) const
{
	CallMgrMethod(return, getGroupState, , groupId, resourceType);
}
State ICategory::getItemState(const QString &itemId, ResourceType resourceType) const
{
	CallMgrMethod(return, getItemState, , itemId, resourceType);
}
Category ICategory::getCategory() const
{
	CallMgrMethod(return, getCategory);
}
void ICategory::getCategory(std::function<void(Category category)> &&result) const
{
	CallMgrMethod(, getCategory, , std::move(result));
}
void ICategory::getCategory(QPointer<QObject> receiver, std::function<void(Category category)> &&result) const
{
	CallMgrMethod(, getCategory, , receiver, std::move(result));
}

std::list<Group> ICategory::getGroups() const
{
	CallMgrMethod(return, getGroups);
}
void ICategory::getGroups(std::function<void(const std::list<Group> &groups)> &&result) const
{
	CallMgrMethod(, getGroups, , std::move(result));
}
void ICategory::getGroups(QPointer<QObject> receiver, std::function<void(const std::list<Group> &groups)> &&result) const
{
	CallMgrMethod(, getGroups, , receiver, std::move(result));
}
std::list<Item> ICategory::getItems() const
{
	CallMgrMethod(return, getItems);
}
void ICategory::getItems(std::function<void(const std::list<Item> &items)> &&result) const
{
	CallMgrMethod(, getItems, , std::move(result));
}
void ICategory::getItems(QPointer<QObject> receiver, std::function<void(const std::list<Item> &items)> &&result) const
{
	CallMgrMethod(, getItems, , receiver, std::move(result));
}

Group ICategory::getGroup(const QString &groupId) const
{
	CallMgrMethod(return, getGroup, , groupId);
}
void ICategory::getGroup(const QString &groupId, std::function<void(Group group)> &&result) const
{
	CallMgrMethod(, getGroup, , groupId, std::move(result));
}
void ICategory::getGroup(const QString &groupId, QPointer<QObject> receiver, std::function<void(Group group)> &&result) const
{
	CallMgrMethod(, getGroup, , groupId, receiver, std::move(result));
}

std::pair<Group, Item> ICategory::getGroupItem(const QString &groupId, const QString &itemId) const
{
	CallMgrMethod(return, getGroupItem, , groupId, itemId);
}
void ICategory::getGroupItem(const QString &groupId, const QString &itemId, std::function<void(Group group, Item item)> &&result) const
{
	CallMgrMethod(, getGroupItem, , groupId, itemId, std::move(result));
}
void ICategory::getGroupItem(const QString &groupId, const QString &itemId, QPointer<QObject> receiver, std::function<void(Group group, Item item)> &&result) const
{
	CallMgrMethod(, getGroupItem, , groupId, itemId, receiver, std::move(result));
}
Item ICategory::getItem(const QString &itemId) const
{
	CallMgrMethod(return, getItem, , itemId);
}
void ICategory::getItem(const QString &itemId, std::function<void(Item item)> &&result) const
{
	CallMgrMethod(, getItem, , itemId, std::move(result));
}
void ICategory::getItem(const QString &itemId, QPointer<QObject> receiver, std::function<void(Item item)> &&result) const
{
	CallMgrMethod(, getItem, , itemId, receiver, std::move(result));
}

Group ICategory::getGroup(const UniqueId &uniqueId) const
{
	CallMgrMethod(return, getGroup, , uniqueId);
}
void ICategory::getGroup(const UniqueId &uniqueId, std::function<void(Group group)> &&result) const
{
	CallMgrMethod(, getGroup, , uniqueId, std::move(result));
}
void ICategory::getGroup(const UniqueId &uniqueId, QPointer<QObject> receiver, std::function<void(Group group)> &&result) const
{
	CallMgrMethod(, getGroup, , uniqueId, receiver, std::move(result));
}

Item ICategory::getItem(const UniqueId &uniqueId) const
{
	CallMgrMethod(return, getItem, , uniqueId);
}
void ICategory::getItem(const UniqueId &uniqueId, std::function<void(Item item)> &&result) const
{
	CallMgrMethod(, getItem, , uniqueId, std::move(result));
}
void ICategory::getItem(const UniqueId &uniqueId, QPointer<QObject> receiver, std::function<void(Item item)> &&result) const
{
	CallMgrMethod(, getItem, , uniqueId, receiver, std::move(result));
}

std::pair<Category, bool> ICategory::check() const
{
	CallMgrMethod(return, checkCategory);
}
void ICategory::check(std::function<void(Category category, bool ok)> &&result) const
{
	CallMgrMethod(, checkCategory, , std::move(result));
}
void ICategory::check(QPointer<QObject> receiver, std::function<void(Category category, bool ok)> &&result) const
{
	CallMgrMethod(, checkCategory, , receiver, std::move(result));
}
std::pair<Group, bool> ICategory::checkGroup(const QString &groupId) const
{
	CallMgrMethod(return, checkGroup, , groupId);
}
void ICategory::checkGroup(const QString &groupId, std::function<void(Group group, bool ok)> &&result) const
{
	CallMgrMethod(, checkGroup, , groupId, std::move(result));
}
void ICategory::checkGroup(const QString &groupId, QPointer<QObject> receiver, std::function<void(Group group, bool ok)> &&result) const
{
	CallMgrMethod(, checkGroup, , groupId, receiver, std::move(result));
}
std::pair<Item, bool> ICategory::checkItem(const QString &itemId, ResourceType resourceType) const
{
	CallMgrMethod(return, checkItem, , itemId, resourceType);
}
void ICategory::checkItem(const QString &itemId, std::function<void(Item item, bool ok)> &&result, ResourceType resourceType) const
{
	CallMgrMethod(, checkItem, , itemId, std::move(result), resourceType);
}
void ICategory::checkItem(const QString &itemId, QPointer<QObject> receiver, std::function<void(Item item, bool ok)> &&result, ResourceType resourceType) const
{
	CallMgrMethod(, checkItem, , itemId, receiver, std::move(result), resourceType);
}

// custom group/items
std::pair<Group, Item> ICategory::addCustomItem(const QString &groupId, Item item) const
{
	CallMgrMethod(return, addCustomItem, , groupId, item);
}
void ICategory::addCustomItem(const QString &groupId, Item item, std::function<void(Group group, Item item)> &&result) const
{
	CallMgrMethod(, addCustomItem, , groupId, item, std::move(result));
}
void ICategory::addCustomItem(const QString &groupId, Item item, QPointer<QObject> receiver, std::function<void(Group group, Item item)> &&result) const
{
	CallMgrMethod(, addCustomItem, , groupId, item, receiver, std::move(result));
}
std::pair<Group, Item> ICategory::addCustomItem(const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs, Item item) const
{
	CallMgrMethod(return, addCustomItem, , groupId, groupAttrs, groupCustomAttrs, item);
}
void ICategory::addCustomItem(const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs, Item item, std::function<void(Group group, Item item)> &&result) const
{
	CallMgrMethod(, addCustomItem, , groupId, groupAttrs, groupCustomAttrs, item, std::move(result));
}
void ICategory::addCustomItem(const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs, Item item, QPointer<QObject> receiver,
			      std::function<void(Group group, Item item)> &&result) const
{
	CallMgrMethod(, addCustomItem, , groupId, groupAttrs, groupCustomAttrs, item, receiver, std::move(result));
}
std::pair<Group, Item> ICategory::addCustomItem(const QString &groupId, const QString &itemId, const QVariantHash &itemAttrs, const QVariantHash &itemCustomAttrs) const
{
	CallMgrMethod(return, addCustomItem, , groupId, itemId, itemAttrs, itemCustomAttrs);
}
void ICategory::addCustomItem(const QString &groupId, const QString &itemId, const QVariantHash &itemAttrs, const QVariantHash &itemCustomAttrs,
			      std::function<void(Group group, Item item)> &&result) const
{
	CallMgrMethod(, addCustomItem, , groupId, itemId, itemAttrs, itemCustomAttrs, std::move(result));
}
void ICategory::addCustomItem(const QString &groupId, const QString &itemId, const QVariantHash &itemAttrs, const QVariantHash &itemCustomAttrs, QPointer<QObject> receiver,
			      std::function<void(Group group, Item item)> &&result) const
{
	CallMgrMethod(, addCustomItem, , groupId, itemId, itemAttrs, itemCustomAttrs, receiver, std::move(result));
}
std::pair<Group, Item> ICategory::addCustomItem(const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs, const QString &itemId, const QVariantHash &itemAttrs,
						const QVariantHash &itemCustomAttrs) const
{
	CallMgrMethod(return, addCustomItem, , groupId, groupAttrs, groupCustomAttrs, itemId, itemAttrs, itemCustomAttrs);
}
void ICategory::addCustomItem(const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs, const QString &itemId, const QVariantHash &itemAttrs,
			      const QVariantHash &itemCustomAttrs, std::function<void(Group group, Item item)> &&result) const
{
	CallMgrMethod(, addCustomItem, , groupId, groupAttrs, groupCustomAttrs, itemId, itemAttrs, itemCustomAttrs, std::move(result));
}
void ICategory::addCustomItem(const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs, const QString &itemId, const QVariantHash &itemAttrs,
			      const QVariantHash &itemCustomAttrs, QPointer<QObject> receiver, std::function<void(Group group, Item item)> &&result) const
{
	CallMgrMethod(, addCustomItem, , groupId, groupAttrs, groupCustomAttrs, itemId, itemAttrs, itemCustomAttrs, receiver, std::move(result));
}
void ICategory::removeCustomItems(const QString &groupId, bool async) const
{
	CallMgrMethod(, removeCustomItems, , groupId, async);
}
void ICategory::removeCustomItem(const QString &groupId, const QString &itemId, bool async) const
{
	CallMgrMethod(, removeCustomItem, , groupId, itemId, async);
}
void ICategory::removeCustomItem(const QString &itemId, bool async) const
{
	CallMgrMethod(, removeCustomItem, , itemId, async);
}

// recent items
void ICategory::useItem(const QString &group, Item item, bool async) const
{
	CallMgrMethod(, useItem, , group, item, async);
}
std::list<Item> ICategory::getUsedItems(const QString &group) const
{
	CallMgrMethod(return, getUsedItems, , group);
}
void ICategory::getUsedItems(const QString &group, std::function<void(const std::list<Item> &items)> &&result) const
{
	CallMgrMethod(, getUsedItems, , group, std::move(result));
}
void ICategory::getUsedItems(const QString &group, QPointer<QObject> receiver, std::function<void(const std::list<Item> &items)> &&result) const
{
	CallMgrMethod(, getUsedItems, , group, receiver, std::move(result));
}
void ICategory::listenUsedItems(const QString &group, std::function<void(const QString &group, const std::list<Item> &items)> &&result) const
{
	CallMgrMethod(, listenUsedItems, , group, std::move(result));
}
void ICategory::removeUsedItem(const QString &group, Item item, bool async) const
{
	CallMgrMethod(, removeUsedItem, , group, item, async);
}
void ICategory::removeAllUsedItems(const QString &group, bool async) const
{
	CallMgrMethod(, removeAllUsedItems, , group, async);
}
void ICategory::removeAllUsedItems(bool async) const
{
	CallMgrMethod(, removeAllUsedItems, , async);
}

QString ICategory::defaultJsonPath(IResourceManager *mgr) const
{
	return pls_get_app_data_path_pn("libprism/public-resources/%1.json").arg(categoryId(mgr));
}

size_t ICategory::useMaxCount(IResourceManager *mgr) const
{
	return 30;
}
bool ICategory::needSaveUsedItems(IResourceManager *mgr) const
{
	return true;
}

// json download start
void ICategory::jsonDownloadStarted(IResourceManager *mgr, const QString &categoryId) {}

// json downloaded
void ICategory::jsonDownloaded(IResourceManager *mgr, const DownloadResult &result) {}

bool ICategory::groupNeedLoad(IResourceManager *mgr, Group group) const
{
	return true;
}
bool ICategory::itemNeedLoad(IResourceManager *mgr, Item item) const
{
	return true;
}

bool ICategory::itemFilterServiceList(IResourceManager *mgr, Item item) const
{
	auto serviceList = item.getAttr("serviceList");
	if (!serviceList.has_value()) {
		return true;
	}
	auto serviceListValue = serviceList.value().toJsonArray();
	for (const auto &service : serviceListValue) {
		if (pls_is_equal(service.toString(), "prism", Qt::CaseInsensitive)) {
			return true;
		}
	}
	return false;
}

// download ok, load json
// download failed, load default json
void ICategory::jsonLoaded(IResourceManager *mgr, Category category) {}

// check manual download
bool ICategory::groupManualDownload(IResourceManager *mgr, Group group) const
{
	return false;
}
bool ICategory::itemManualDownload(IResourceManager *mgr, Item item) const
{
	return false;
}

bool ICategory::groupNeedDownload(IResourceManager *mgr, Group group) const
{
	return true;
}
bool ICategory::checkGroup(IResourceManager *mgr, Group group) const
{
	return true;
}
UniqueId ICategory::getGroupUniqueId(IResourceManager *mgr, Group group) const
{
	return {};
}
QString ICategory::getGroupHomeDir(IResourceManager *mgr, Group group) const
{
	if (auto category = group->m_category.lock(); category)
		return resourceHomeDir(category->m_categoryId, group->id());
	return {};
}
void ICategory::getGroupDownloadUrlAndHowSaves(IResourceManager *mgr, std::list<UrlAndHowSave> &urlAndHowSaves, Group group) const {}
void ICategory::groupDownloaded(IResourceManager *mgr, Group group, bool ok, const std::list<DownloadResult> &results) const {}
void ICategory::groupDownloaded(IResourceManager *mgr, Group group, State state, const std::list<DownloadResult> &results) const {}
void ICategory::getCustomGroupExtras(qsizetype &pos, bool &archive, IResourceManager *mgr, Group group) const
{
	pos = -1;
	archive = false;
}
FnLessGroup ICategory::getLessGroup(IResourceManager *mgr) const
{
	return nullptr;
}

bool ICategory::itemNeedDownload(IResourceManager *mgr, Item item) const
{
	return true;
}
bool ICategory::checkItem(IResourceManager *mgr, Item item) const
{
	return true;
}
bool ICategory::checkItem(IResourceManager *mgr, Item item, ResourceType resourceType) const
{
	Q_UNUSED(resourceType);
	return checkItem(mgr, item);
}

UniqueId ICategory::getItemUniqueId(IResourceManager *mgr, Item item) const
{
	return {};
}
QString ICategory::getItemHomeDir(IResourceManager *mgr, Item item) const
{
	if (auto category = item->m_category.lock(); category)
		return resourceHomeDir(category->m_categoryId, item->id());
	return {};
}
void ICategory::getItemDownloadUrlAndHowSaves(IResourceManager *mgr, std::list<UrlAndHowSave> &urlAndHowSaves, Item item, ResourceType resourceType) const {}
void ICategory::itemDownloadStarted(IResourceManager *mgr, Item item, ResourceType resourceType) const {}
void ICategory::itemDownloaded(IResourceManager *mgr, Item item, bool ok, const std::list<DownloadResult> &results) const {}
void ICategory::itemDownloaded(IResourceManager *mgr, Item item, State state, const std::list<DownloadResult> &results) const {}
void ICategory::itemDownloaded(IResourceManager *mgr, Item item, ResourceType requestedFlags, State state, const std::list<DownloadResult> &results) const
{
	Q_UNUSED(requestedFlags);
	itemDownloaded(mgr, item, state == State::Ok, results);
	itemDownloaded(mgr, item, state, results);
}
void ICategory::getCustomItemExtras(qsizetype &pos, bool &archive, IResourceManager *mgr, Item item) const
{
	pos = -1;
	archive = false;
}
FnLessItem ICategory::getLessItem(IResourceManager *mgr) const
{
	return [](Item itema, Item itemb) -> std::optional<bool> {
		if (auto itemNoA = itema.getAttr({QStringLiteral("properties"), QStringLiteral("itemNo")}); !itemNoA)
			return std::nullopt;
		else if (auto itemNoB = itemb.getAttr({QStringLiteral("properties"), QStringLiteral("itemNo")}); !itemNoB)
			return std::nullopt;
		else
			return itemNoA.value().toString().toInt() < itemNoB.value().toString().toInt();
	};
}

void ICategory::allDownload(IResourceManager *mgr, ResourceType resourceType, bool ok) {}
void ICategory::allDownload(IResourceManager *mgr, ResourceType resourceType, State state) {}

DownloadResult::DownloadResult(const UrlAndHowSave &urlAndHowSave, State state) //
	: m_urlAndHowSave(urlAndHowSave), m_state(state)
{
}
DownloadResult::DownloadResult(const UrlAndHowSave &urlAndHowSave, State state, PathFrom pathFrom, bool decompressOk)
	: m_urlAndHowSave(urlAndHowSave), m_state(state), m_pathFrom(pathFrom), m_decompressOk(decompressOk)
{
}
DownloadResult::DownloadResult(const UrlAndHowSave &urlAndHowSave, State state, bool timeout, int statusCode)
	: m_urlAndHowSave(urlAndHowSave), m_state(state), m_timeout(timeout), m_statusCode(statusCode)
{
}

static bool readJson(QJsonDocument &doc, bool encrypted, const QString &filePath, QString *error = nullptr)
{
	return encrypted ? pls_decrypt_json(doc, filePath, error) : pls_read_json(doc, filePath, error);
}
static bool readJson(QJsonObject &object, bool encrypted, const QString &filePath, QString *error = nullptr)
{
	if (QJsonDocument doc; !readJson(doc, encrypted, filePath, error)) {
		return false;
	} else if (doc.isObject()) {
		object = doc.object();
		return true;
	}
	return false;
}

bool DownloadResult::json(QJsonDocument &doc, QString *error) const
{
	switch (m_pathFrom) {
	case PathFrom::Downloaded:
		return readJson(doc, m_urlAndHowSave->m_encryptJson, filePath(), error);
	case PathFrom::UseCache:
		if (readJson(doc, m_urlAndHowSave->m_encryptJson, filePath(), error))
			return true;
		else if (m_urlAndHowSave->m_defaultFilePath)
			return readJson(doc, m_urlAndHowSave->m_defaultFileIsEncrypted, m_urlAndHowSave->m_defaultFilePath.value(), error);
		return false;
	case PathFrom::UseDefault:
		return readJson(doc, m_urlAndHowSave->m_defaultFileIsEncrypted, filePath(), error);
	case PathFrom::Invalid:
	default:
		pls_set_value(error, QStringLiteral("invalid path"));
		return false;
	}
}
bool DownloadResult::json(QJsonArray &array, QString *error) const
{
	if (QJsonDocument doc; !json(doc, error)) {
		return false;
	} else if (doc.isArray()) {
		array = doc.array();
		return true;
	}
	return false;
}
bool DownloadResult::json(QVariantList &list, QString *error) const
{
	if (QJsonArray array; json(array, error)) {
		list = array.toVariantList();
		return true;
	}
	return false;
}
bool DownloadResult::json(QJsonObject &object, QString *error) const
{
	if (QJsonDocument doc; !json(doc, error)) {
		return false;
	} else if (doc.isObject()) {
		object = doc.object();
		return true;
	}
	return false;
}
bool DownloadResult::json(QVariantMap &map, QString *error) const
{
	if (QJsonObject object; json(object, error)) {
		map = object.toVariantMap();
		return true;
	}
	return false;
}
bool DownloadResult::json(QVariantHash &hash, QString *error) const
{
	if (QJsonObject object; json(object, error)) {
		hash = object.toVariantHash();
		return true;
	}
	return false;
}

class Downloader : public IDownloader {
public:
	struct _FileState {
		mutable std::mutex m_mutex;
		State m_curState = State::Initialized;
		State m_state = State::Initialized;
		QString m_key;
		QString m_url;
		QString m_filePath;
		ResourceType m_resourceType = ResourceType::None;
		qint64 m_fileSize = -1;
		qint64 m_birthTime = -1;
		qint64 m_lastModified = -1;
		qint64 m_expired = -1;
		qint64 m_lastUsed = -1;

		_FileState() = default;
		explicit _FileState(const QString &key, const QString &url) : m_key(key), m_url(url) {}
		explicit _FileState(const QJsonObject &obj) { load(obj); }

		bool isOk(const QString &url, UrlAndHowSave urlAndHowSave, bool *downloading, QString *filePath, std::optional<State> curState = std::nullopt)
		{
			std::lock_guard guard(m_mutex);
			if (downloading)
				*downloading = (m_curState == State::Downloading) || (m_state == State::Downloading);
			if (filePath)
				*filePath = m_filePath;
			if (m_state != State::Ok || m_filePath.isEmpty())
				return false;
			else if (url != m_url)
				return rsm::setState(m_curState, m_state, State::Initialized, false);
			else if (!isResourceFilePathWithinAppRoot(m_filePath))
				return rsm::setState(m_curState, m_state, State::Initialized, false);
			else if (QFileInfo fi(m_filePath); !fi.isFile())
				return rsm::setState(m_curState, m_state, State::Initialized, false);
			else if ((m_fileSize <= 0) || (m_fileSize != fi.size()))
				return rsm::setState(m_curState, m_state, State::Initialized, false);
			else if ((m_birthTime <= 0) || (m_birthTime != fi.birthTime().toMSecsSinceEpoch()))
				return rsm::setState(m_curState, m_state, State::Initialized, false);
			else if ((m_lastModified <= 0) || (m_lastModified != fi.lastModified().toMSecsSinceEpoch()))
				return rsm::setState(m_curState, m_state, State::Initialized, false);
			else if (!urlAndHowSave->check(urlAndHowSave, m_filePath))
				return rsm::setState(m_curState, m_state, State::Initialized, false);
			if (curState.has_value())
				m_curState = curState.value();
			return true;
		}
		bool expired() const
		{
			std::lock_guard guard(m_mutex);
			return isExpired(m_expired);
		}
		bool isExpired(qint64 expired) const
		{
			if ((expired <= 0) || (m_lastUsed <= 0))
				return false;
			else if (auto used = QDateTime::currentSecsSinceEpoch() - m_lastUsed; used <= expired)
				return false;
			return true;
		}
		bool isDownloading() const
		{
			std::lock_guard guard(m_mutex);
			return (m_curState == State::Downloading) || (m_state == State::Downloading);
		}
		void startDownload(bool *downloading)
		{
			std::lock_guard guard(m_mutex);
			if (downloading)
				*downloading = (m_curState == State::Downloading) || (m_state == State::Downloading);
			m_curState = State::Downloading;
		}

		void load(const QJsonObject &obj)
		{
			std::lock_guard guard(m_mutex);
			m_curState = m_state = loadState(static_cast<State>(obj[QStringLiteral("state")].toInt()));
			m_key = obj[QStringLiteral("key")].toString();
			m_url = obj[QStringLiteral("url")].toString();
			m_filePath = obj[QStringLiteral("filePath")].toString();
			if (obj.contains(QStringLiteral("resourceType"))) {
				const auto type = static_cast<ResourceType>(static_cast<quint32>(obj[QStringLiteral("resourceType")].toInt()));
				m_resourceType = isAtomicResourceType(type) ? type : ResourceType::None;
			}
			m_fileSize = static_cast<qint64>(obj[QStringLiteral("fileSize")].toDouble());
			m_birthTime = static_cast<qint64>(obj[QStringLiteral("birthTime")].toDouble());
			m_lastModified = static_cast<qint64>(obj[QStringLiteral("lastModified")].toDouble());
			m_expired = static_cast<qint64>(obj[QStringLiteral("expired")].toDouble(-1));
			m_lastUsed = static_cast<qint64>(obj[QStringLiteral("lastUsed")].toDouble(-1));
		}
		QJsonObject save() const
		{
			std::lock_guard guard(m_mutex);
			QJsonObject obj;
			obj[QStringLiteral("state")] = static_cast<int>(m_state);
			obj[QStringLiteral("key")] = m_key;
			obj[QStringLiteral("url")] = m_url;
			obj[QStringLiteral("filePath")] = m_filePath;
			obj[QStringLiteral("resourceType")] = static_cast<int>(m_resourceType);
			obj[QStringLiteral("fileSize")] = m_fileSize;
			obj[QStringLiteral("birthTime")] = m_birthTime;
			obj[QStringLiteral("lastModified")] = m_lastModified;
			obj[QStringLiteral("expired")] = m_expired;
			obj[QStringLiteral("lastUsed")] = m_lastUsed;
			return obj;
		}
		ResourceType resourceType() const
		{
			std::lock_guard guard(m_mutex);
			return m_resourceType;
		}
		void setResourceType(ResourceType resourceType)
		{
			if (!isAtomicResourceType(resourceType))
				return;
			std::lock_guard guard(m_mutex);
			m_resourceType = resourceType;
		}

		void ok(const QString &url, const QString &filePath, qint64 fileSize, qint64 birthTime, qint64 lastModified, qint64 expired)
		{
			std::lock_guard guard(m_mutex);
			m_curState = m_state = State::Ok;
			m_url = url;
			m_filePath = filePath;
			m_fileSize = fileSize;
			m_birthTime = birthTime;
			m_lastModified = lastModified;
			m_expired = expired;
			m_lastUsed = QDateTime::currentSecsSinceEpoch();
		}
		void resetCurState()
		{
			std::lock_guard guard(m_mutex);
			m_curState = m_state;
		}
		void resetStates(QString *filePath)
		{
			std::lock_guard guard(m_mutex);
			m_curState = m_state = State::Initialized;
			if (filePath)
				*filePath = m_filePath;
		}
		void reuse(qint64 expired)
		{
			std::lock_guard guard(m_mutex);
			m_curState = m_state;
			m_expired = expired;
			m_lastUsed = QDateTime::currentSecsSinceEpoch();
		}
		void clear(qint64 expired = -1, State state = State::Failed, bool removeFile = true)
		{
			std::lock_guard guard(m_mutex);
			if (removeFile && !m_filePath.isEmpty() && isExpired(expired) && isResourceFilePathWithinAppRoot(m_filePath))
				pls_remove_file(m_filePath);

			m_curState = m_state = state;
			m_url.clear();
			m_filePath.clear();
			m_fileSize = -1;
			m_birthTime = -1;
			m_lastModified = -1;
			m_expired = expired;
			m_lastUsed = -1;
		}
	};
	struct _CacheFile {
		bool m_ok = false;
		bool m_downloading = false;
		QString m_filePath;

		explicit _CacheFile() {}
		explicit _CacheFile(bool downloading) : m_downloading(downloading) {}
		explicit _CacheFile(bool ok, bool downloading, const QString &filePath) : m_ok(ok), m_downloading(downloading), m_filePath(filePath) {}
	};

	using FileState = std::shared_ptr<_FileState>;

	mutable std::shared_mutex m_statesMutex;
	std::map<QString, FileState> m_states;

	mutable std::mutex m_statesSaveMutex;

	pls::http::ExclusiveWorker *m_worker = nullptr;

	static Downloader *instance()
	{
		static Downloader s_instance;
		return &s_instance;
	}

	FileState getState(const QString &key, const QString &url)
	{
		{
			std::shared_lock guard(m_statesMutex);
			if (auto iter = m_states.find(key); iter != m_states.end())
				return iter->second;
		}

		std::unique_lock guard(m_statesMutex);
		if (auto iter = m_states.find(key); iter != m_states.end())
			return iter->second;

		auto fs = std::make_shared<_FileState>(key, url);
		m_states[key] = fs;
		return fs;
	}
	void setState(const QString &key, FileState fs)
	{
		std::unique_lock guard(m_statesMutex);
		m_states[key] = fs;
	}
	QJsonArray getStateJsonArray() const
	{
		QJsonArray arr;
		std::shared_lock guard(m_statesMutex);
		for (const auto &[_, fs] : m_states)
			arr.append(fs->save());
		return arr;
	}

	void initialize()
	{
		m_worker = pls_new<pls::http::ExclusiveWorker>();

		if (QJsonArray arr; pls_read_json(arr, QDir(appResourceRoot()).filePath(QStringLiteral("cache/downloadStates.json")))) {
			bool saved = true;
			for (auto v : arr) {
				if (auto fs = std::make_shared<_FileState>(v.toObject()); !fs->expired() &&
				    (fs->m_filePath.isEmpty() || isResourceFilePathWithinAppRoot(fs->m_filePath))) {
					setState(fs->m_key, fs);
				} else {
					saved = false;
					const bool safePath = fs->m_filePath.isEmpty() || isResourceFilePathWithinAppRoot(fs->m_filePath);
					fs->clear(-1, State::Failed, safePath);
				}
			}

			if (!saved) {
				saveDownloadStates();
			}
		}
	}
	void cleanup()
	{
		if (m_worker) {
			m_worker->quitAndWait();
			pls_delete(m_worker, nullptr);
		}

		saveDownloadStates();

		std::unique_lock guard(m_statesMutex);
		m_states.clear();
	}

	void saveDownloadStates() const
	{
		std::lock_guard guard(m_statesSaveMutex);

		auto arr = getStateJsonArray();
		if (auto filePath = rsm::getAppDataPath(QStringLiteral("cache/downloadStates.json")); arr.isEmpty()) {
			pls_remove_file(filePath);
		} else if (QString error; !pls_write_json(filePath, arr, &error)) {
			PLS_LOG(PLS_LOG_ERROR, LIBRESOURCE_MODULE, "save download states failed.");
		}
	}

	_CacheFile startDownload(const QString &key, const QString &url, UrlAndHowSave urlAndHowSave)
	{
		if (urlAndHowSave->m_noCache || key.isEmpty()) {
			return _CacheFile{};
		}

		bool downloading = false;
		QString filePath;
		if (auto fs = getState(key, url); fs->isOk(url, urlAndHowSave, &downloading, &filePath)) {
			return _CacheFile{true, downloading, filePath};
		} else {
			fs->startDownload(&downloading);
			return _CacheFile{downloading};
		}
	}
	void endDownload(const UrlAndHowSave &urlAndHowSave, const QString &key, const QString &url, bool ok, const QString &filePath)
	{
		if (urlAndHowSave->m_noCache || key.isEmpty()) {
			return;
		}

		if (auto fs = getState(key, url); ok) {
			QFileInfo fi(filePath);
			fs->ok(url, filePath, fi.size(), fi.birthTime().toMSecsSinceEpoch(), fi.lastModified().toMSecsSinceEpoch(), urlAndHowSave->expired());
		} else if (!fs->isOk(url, urlAndHowSave, nullptr, nullptr)) {
			fs->clear(urlAndHowSave->expired());
		} else {
			fs->resetCurState();
		}

		saveDownloadStates();
	}
	void useCache(const QString &key, const QString &url, qint64 expired)
	{
		if (auto fs = getState(key, url); fs) {
			fs->reuse(expired);
			saveDownloadStates();
		}
	}
	void invalidateCache(const UrlAndHowSave &urlAndHowSave, const QString &key, const QString &url, const QString &filePath)
	{
		if (!urlAndHowSave->m_noCache && !key.isEmpty()) {
			getState(key, url)->clear(-1, State::Initialized, false);
			saveDownloadStates();
		}
		if (!filePath.isEmpty() && isResourceFilePathWithinAppRoot(filePath))
			pls_remove_file(filePath);
	}

	template<typename Fn> void asyncCall(Fn fn) const
	{
		if (QThread::currentThread() == m_worker) {
			fn();
		} else if (m_worker) {
			m_worker->asyncCall(fn);
		}
	}
	void asyncCall(const std::optional<QPointer<QObject>> &receiver, const ResultsCb &resultsCb, std::shared_ptr<std::list<DownloadResult>> results) const
	{
		if (receiver.has_value())
			pls_async_call(receiver.value(), [resultsCb, results]() { pls_invoke_safe(resultsCb, *results); });
		else
			pls_invoke_safe(resultsCb, *results);
	}
	void done(std::shared_ptr<std::list<DownloadResult>> results, UrlAndHowSave urlAndHowSave, State state) const
	{
		results->emplace_back(urlAndHowSave, state);
		urlAndHowSave->done(urlAndHowSave, false, QString(), PathFrom::Invalid, false);
	}
	void done(std::shared_ptr<std::list<DownloadResult>> results, UrlAndHowSave urlAndHowSave, const pls::http::Reply &reply) const
	{
		results->emplace_back(urlAndHowSave, State::Failed, reply.isTimeout(), reply.statusCode());
		urlAndHowSave->done(urlAndHowSave, false, QString(), PathFrom::Invalid, false);
	}
	void done(std::shared_ptr<std::list<DownloadResult>> results, UrlAndHowSave urlAndHowSave, const QString &filePath, State state, PathFrom pathFrom,
		  std::optional<bool> decompressOk = std::nullopt)
	{
		urlAndHowSave->setSavedFilePath(filePath);
		if (!decompressOk.has_value())
			decompressOk = urlAndHowSave->decompress(urlAndHowSave);
		if (state == State::Ok && urlAndHowSave.needDecompress() && !decompressOk.value()) {
			state = State::Failed;
			const auto key = urlAndHowSave->key();
			if (!urlAndHowSave->m_noCache && !key.isEmpty()) {
				if (auto fs = getState(key, urlAndHowSave.url().toString()); fs)
					fs->clear(urlAndHowSave->expired());
				saveDownloadStates();
			}
		}
		results->emplace_back(urlAndHowSave, state, pathFrom, decompressOk.value());
		urlAndHowSave->done(urlAndHowSave, state == State::Ok, filePath, pathFrom, decompressOk.value());
	}
	bool encryptJson(const QString &contentType, UrlAndHowSave urlAndHowSave, const QString &filePath) const
	{
		if (!urlAndHowSave->m_encryptJson)
			return true;
		else if (!contentType.contains(QStringLiteral("application/json"))) {
			PLS_ERROR(LIBRESOURCE_MODULE, "Encrypt JSON failed, invalid content type: %s", contentType.toUtf8().constData());
			return false;
		}

		QJsonDocument doc;
		if (QString error; !pls_read_json(doc, filePath, &error)) {
			PLS_ERROR(LIBRESOURCE_MODULE, "Encrypt JSON failed, parse JSON failed, error: %s", error.toUtf8().constData());
			return false;
		} else if (!pls_remove_file(filePath, &error)) {
			PLS_ERROR(LIBRESOURCE_MODULE, "Encrypt JSON failed, can't remove oringal file, error: %s", error.toUtf8().constData());
			return false;
		} else if (!pls_encrypt_json(filePath, doc, &error)) {
			PLS_ERROR(LIBRESOURCE_MODULE, "Encrypt JSON failed, error: %s", error.toUtf8().constData());
			return false;
		}
		return true;
	}

	void download(UrlAndHowSave urlAndHowSave, ResultCb &&resultCb) override { download(urlAndHowSave, std::nullopt, std::move(resultCb)); }
	void download(UrlAndHowSave urlAndHowSave, const std::optional<QPointer<QObject>> &receiver, ResultCb &&resultCb) override
	{
		download(std::list<UrlAndHowSave>{urlAndHowSave}, receiver, [resultCb](const auto &results) { pls_invoke_safe(resultCb, results.front()); });
	}
	void download(const std::list<UrlAndHowSave> &urlAndHowSaves, ResultsCb &&resultsCb) override { download(urlAndHowSaves, std::nullopt, std::move(resultsCb)); }
	void download(const std::list<UrlAndHowSave> &urlAndHowSaves, const std::optional<QPointer<QObject>> &receiver, ResultsCb &&resultsCb) override
	{
		auto downloadItems = urlAndHowSaves;
		auto callback = std::forward<ResultsCb>(resultsCb);
		asyncCall([this, downloadItems = std::move(downloadItems), receiver, callback = std::move(callback)]() mutable {
			downloadOnWorker(downloadItems, receiver, std::move(callback));
		});
	}
	void downloadOnWorker(const std::list<UrlAndHowSave> &urlAndHowSaves, const std::optional<QPointer<QObject>> &receiver, ResultsCb resultsCb)
	{
		pls::http::Requests requests;

		auto results = std::make_shared<std::list<DownloadResult>>();
		auto dones = std::make_shared<std::list<std::function<void()>>>();
		const auto &resourceRoot = appResourceRoot();
		const auto resolvedResourceRoot = canonicalAppResourceRoot();
		for (const auto &urlAndHowSave : urlAndHowSaves) {
			if (!urlAndHowSave->hasUrl()) {
				dones->emplace_back([results, urlAndHowSave, this]() { done(results, urlAndHowSave, urlAndHowSave->m_emptyUrlState); });
				continue;
			}

			QString cacheFilePath;
			auto key = urlAndHowSave->key();
			auto url = urlAndHowSave->url();
			if (!isHttpsResourceUrl(urlAndHowSave.url())) {
				PLS_WARN(LIBRESOURCE_MODULE, "reject resource download without an absolute HTTPS URL");
				endDownload(urlAndHowSave, key, url, false, QString());
				dones->emplace_back([results, urlAndHowSave, this]() {
					if (urlAndHowSave->m_defaultFilePath)
						done(results, urlAndHowSave, urlAndHowSave->m_defaultFilePath.value(), State::Failed, PathFrom::UseDefault);
					else
						done(results, urlAndHowSave, State::Failed);
				});
				continue;
			}
			const auto saveDir = urlAndHowSave->saveDir();
			const auto fileName = urlAndHowSave->fileName();
			QString resolvedSaveDir;
			QString resolvedFilePath;
			bool safeDownloadPath = false;
			if (urlAndHowSave->m_filePath) {
				if (auto paths = detail::resolveResourceDownloadPathsWithinRoot(resourceRoot, urlAndHowSave->m_filePath.value(), resolvedResourceRoot); paths) {
					resolvedFilePath = paths->filePath;
					safeDownloadPath = true;
				}
			} else if (fileName && !fileName->isEmpty()) {
				if (auto paths = detail::resolveResourceDownloadPathsWithinRoot(resourceRoot, QDir(saveDir).filePath(fileName.value()), resolvedResourceRoot); paths) {
					resolvedFilePath = paths->filePath;
					resolvedSaveDir = QFileInfo(resolvedFilePath).dir().absolutePath();
					safeDownloadPath = true;
				}
			} else {
				resolvedSaveDir = detail::resolveResourcePathWithinRoot(resourceRoot, saveDir, resolvedResourceRoot);
				safeDownloadPath = !resolvedSaveDir.isEmpty();
			}
			if (!safeDownloadPath) {
				PLS_WARN(LIBRESOURCE_MODULE, "reject resource download path outside resource root");
				endDownload(urlAndHowSave, key, url, false, QString());
				dones->emplace_back([results, urlAndHowSave, this]() { done(results, urlAndHowSave, State::Failed); });
				continue;
			}

			if (auto state = startDownload(key, url, urlAndHowSave); state.m_downloading) {
				dones->emplace_back([results, urlAndHowSave, this]() { done(results, urlAndHowSave, State::Downloading); });
				continue;
			} else if (state.m_ok) {
				cacheFilePath = state.m_filePath;
				if (!urlAndHowSave->m_forceDownload) {
					urlAndHowSave->setSavedFilePath(state.m_filePath);
					const bool needDecompress = urlAndHowSave.needDecompress();
					const bool decompressOk = needDecompress && urlAndHowSave->decompress(urlAndHowSave);
					if (!needDecompress || decompressOk) {
						dones->emplace_back([key, url, results, urlAndHowSave, filePath = state.m_filePath, decompressOk, this]() {
							useCache(key, url, urlAndHowSave->expired());
							done(results, urlAndHowSave, filePath, State::Ok, PathFrom::UseCache, decompressOk);
						});
						continue;
					}
					invalidateCache(urlAndHowSave, key, url, state.m_filePath);
					urlAndHowSave->clearSavedFilePath();
					cacheFilePath.clear();
					startDownload(key, url, urlAndHowSave);
				}
			}

			pls::http::Request request(pls::http::NoDefaultRequestHeaders);

			if (urlAndHowSave->m_filePath || (fileName && !fileName->isEmpty()))
				request.saveFilePath(resolvedFilePath);

			const QString resolvedDownloadParent = resolvedSaveDir.isEmpty() ? QFileInfo(resolvedFilePath).dir().absolutePath() : resolvedSaveDir;
			request.downloadPathValidator([resolvedResourceRoot, resolvedDownloadParent](const QString &filePath, const QString &tempFilePath) {
				return detail::isResourceDownloadPathsWithinResolvedParent(resolvedResourceRoot, resolvedDownloadParent, filePath, tempFilePath);
			});

			request.url(urlAndHowSave->m_url.value());

			requests.add(request                                                                                     //
					     .method(pls::http::Method::Get)                                                     //
					     .forDownload()                                                                      //
					     .saveDir(resolvedSaveDir.isEmpty() ? saveDir : resolvedSaveDir)                     //
					     .withLog()                                                                          //
					     .timeout(urlAndHowSave->m_timeout)                                                  //
					     .okResult([this, results, urlAndHowSave, key, url](const pls::http::Reply &reply) { //
						     auto filePath = reply.downloadFilePath();
						     if (!encryptJson(reply.contentType(), urlAndHowSave, filePath)) {
							     endDownload(urlAndHowSave, key, url, false, QString());
							     done(results, urlAndHowSave, State::Failed);
							     return;
						     }
						     endDownload(urlAndHowSave, key, url, true, filePath);
						     done(results, urlAndHowSave, filePath, State::Ok, PathFrom::Downloaded);
					     })
					     .failResult([this, results, urlAndHowSave, key, url, cacheFilePath](const pls::http::Reply &reply) {
						     auto statusCode = reply.statusCode();
						     auto error = reply.errors().toUtf8();
						     PLS_LOG(PLS_LOG_ERROR, LIBRESOURCE_MODULE, "download resource failed, status code: %d, error: %s", statusCode, error.constData());
						     endDownload(urlAndHowSave, key, url, false, QString());
						     if (!urlAndHowSave->m_noCache && !cacheFilePath.isEmpty()) {
							     done(results, urlAndHowSave, cacheFilePath, State::Failed, PathFrom::UseCache);
						     } else if (urlAndHowSave->m_defaultFilePath) {
							     done(results, urlAndHowSave, urlAndHowSave->m_defaultFilePath.value(), State::Failed, PathFrom::UseDefault);
						     } else {
							     done(results, urlAndHowSave, reply);
						     }
					     }));
		}

		if (requests.count() <= 0) {
			asyncCall([receiver, resultsCb, dones, results, this]() {
				for (const auto &done : *dones)
					done();
				asyncCall(receiver, resultsCb, results);
			});
			return;
		}

		pls::http::requests(requests                                                                                   //
					    .workInNewThread()                                                                 //
					    .results([this, receiver, resultsCb, dones, results](const pls::http::Replies &) { //
						    for (const auto &done : *dones)
							    done();
						    asyncCall(receiver, resultsCb, results);
					    }));
	}
};

struct ResourceManager : public IResourceManager {
	using FileState = Downloader::FileState;

	class DownloadingContext {
		using FinishedCb = std::function<void(State state, const std::list<DownloadResult> &results)>;

		QByteArray m_type;
		ResourceType m_resourceType;
		QStringList m_categories;
		QStringList m_groups;
		QStringList m_items;

		bool m_ok = true;
		bool m_partialOk = false;
		bool m_partialFailed = false;
		bool m_invoked = false;
		bool m_keepResults = false;
		std::list<DownloadResult> m_results;
		FinishedCb m_finishedCb;

		static std::list<std::shared_ptr<DownloadingContext>> &all()
		{
			static std::list<std::shared_ptr<DownloadingContext>> s_all;
			return s_all;
		}

	public:
		static std::shared_ptr<DownloadingContext> create(const QByteArray &type, ResourceType resourceType, const QStringList &categories, const QStringList &groups, const QStringList &items,
								  FinishedCb &&finishedCb)
		{
			auto context = std::make_shared<DownloadingContext>(type, resourceType, categories, groups, items, std::move(finishedCb));
			all().push_back(context);
			return context;
		}
		static std::shared_ptr<DownloadingContext> create(const QStringList &categories, ResourceType resourceType, FinishedCb &&finishedCb)
		{
			return create("categories", resourceType, categories, QStringList(), QStringList(), std::move(finishedCb));
		}
		static std::shared_ptr<DownloadingContext> create(CategoryImplPtr categoryImpl, ResourceType resourceType, FinishedCb &&finishedCb)
		{
			return create(categoryImpl->m_categoryIdUtf8, resourceType, QStringList(), categoryImpl->m_groups, categoryImpl->m_items, std::move(finishedCb));
		}
		static std::shared_ptr<DownloadingContext> create(GroupImplPtr groupImpl, ResourceType resourceType, FinishedCb &&finishedCb)
		{
			auto context = create(groupImpl->m_groupIdUtf8, resourceType, QStringList(), {groupImpl->m_groupId}, groupImpl->m_items, std::move(finishedCb));
			context->m_keepResults = true;
			return context;
		}
		static std::shared_ptr<DownloadingContext> create(ItemImplPtr itemImpl, ResourceType resourceType, FinishedCb &&finishedCb)
		{
			auto context = create(itemImpl->m_itemIdUtf8, resourceType, QStringList(), QStringList(), {itemImpl->m_itemId}, std::move(finishedCb));
			context->m_keepResults = true;
			return context;
		}

		void removeCategory(const QString &categoryId, State state) { remove(m_categories, categoryId, state, {}); }
		void removeGroup(const QString &groupId, State state, const std::list<DownloadResult> &results = {}) { remove(m_groups, groupId, state, results); }
		void removeItem(const QString &itemId, State state, const std::list<DownloadResult> &results = {}) { remove(m_items, itemId, state, results); }
		static void removeCategoryAll(const QString &categoryId, ResourceType resourceType, State state)
		{
			remove(categoryId, resourceType, state, {}, [](auto ctx) { return &ctx->m_categories; });
		}
		static void removeGroupAll(const QString &groupId, ResourceType resourceType, State state, const std::list<DownloadResult> &results)
		{
			remove(groupId, resourceType, state, results, [](auto ctx) { return &ctx->m_groups; });
		}
		static void removeItemAll(const QString &itemId, ResourceType resourceType, State state, const std::list<DownloadResult> &results)
		{
			remove(itemId, resourceType, state, results, [](auto ctx) { return &ctx->m_items; });
		}

		DownloadingContext(const QByteArray &type, ResourceType resourceType, const QStringList &categories, const QStringList &groups, const QStringList &items,
				   FinishedCb &&finishedCb) //
			: m_type(type), m_resourceType(resourceType), m_categories(categories), m_groups(groups), m_items(items), m_finishedCb(std::move(finishedCb))
		{
		}

		template<typename GetList> static void remove(const QString &id, ResourceType resourceType, State state, const std::list<DownloadResult> &results, GetList getList)
		{
			auto &dcs = all();
			dcs.remove_if([](auto dc) { return dc->m_invoked; });
			for (auto dc : pls_copy(dcs)) {
				if (dc->m_resourceType == resourceType)
					dc->remove(*getList(dc), id, state, results);
			}
		}
		void remove(QStringList &list, const QString &id, State state, const std::list<DownloadResult> &results)
		{
			if (auto ok = state == State::Ok; list.removeOne(id)) {
				if (m_ok && !ok)
					m_ok = false;
				if (!m_partialOk && ok)
					m_partialOk = true;
				if (state == State::PartialFailed)
					m_partialFailed = true;
				if (m_results.empty() && !results.empty() && (m_keepResults || !ok))
					m_results = results;
			}

			if (m_invoked || !m_categories.isEmpty() || !m_groups.isEmpty() || !m_items.isEmpty())
				return;

			PLS_LOG(m_ok ? PLS_LOG_INFO : PLS_LOG_ERROR, LIBRESOURCE_MODULE, "download context %s finished %s", m_type.constData(),
				  m_ok ? "ok" : (m_partialOk || m_partialFailed ? "partial failed" : "failed"));
			m_invoked = true;
			pls_invoke_safe(m_finishedCb, m_ok ? State::Ok : (m_partialOk || m_partialFailed ? State::PartialFailed : State::Failed), m_results);
		}
	};
	class DownloadAllContext {
		using FinishedCb = std::function<void()>;

		QStringList m_categories;

		bool m_invoked = false;
		FinishedCb m_finishedCb;

	public:
		DownloadAllContext(const QStringList &categories, FinishedCb &&finishedCb) //
			: m_categories(categories), m_finishedCb(std::move(finishedCb))
		{
		}

		void remove(const QString &categoryId)
		{
			m_categories.removeOne(categoryId);
			if (m_invoked || !m_categories.isEmpty())
				return;

			m_invoked = true;
			pls_invoke_safe(m_finishedCb);
		}
	};
	struct CategoryItem {
		struct _CigiState {
			std::map<ResourceType, State> m_states;
			QString m_id;
			QVariantHash m_attrs;
			std::map<QString, FileState> m_fileStates;

			_CigiState() = default;
			explicit _CigiState(const QString &id, const QVariantHash &attrs) : m_id(id), m_attrs(attrs) {}
			explicit _CigiState(const QJsonObject &obj) { load(obj); }

			void load(const QJsonObject &obj)
			{
				m_id = obj[QStringLiteral("id")].toString();
				m_attrs = obj[QStringLiteral("attrs")].toObject().toVariantHash();
				const auto resourceTypeFormatVersion = obj[QStringLiteral("resourceTypeFormatVersion")].toInt();
				auto states = obj[QStringLiteral("states")].toArray();
				if (!states.isEmpty()) {
					for (auto stateValue : states) {
						auto stateObject = stateValue.toObject();
						if (auto resourceType = detail::resourceTypeFromPersistedValue(stateObject[QStringLiteral("resourceType")].toInt(), resourceTypeFormatVersion))
							m_states[*resourceType] = loadState(static_cast<State>(stateObject[QStringLiteral("state")].toInt()));
					}
				}
				auto fss = obj[QStringLiteral("fileStates")].toArray();
				for (auto fsv : fss) {
					auto fs = std::make_shared<Downloader::_FileState>(fsv.toObject());
					m_fileStates[fs->m_key] = fs;
				}
			}
			QJsonObject save() const
			{
				QJsonObject obj;
				obj[QStringLiteral("id")] = m_id;
				obj[QStringLiteral("attrs")] = QJsonObject::fromVariantHash(m_attrs);
				obj[QStringLiteral("resourceTypeFormatVersion")] = detail::kResourceTypeFormatVersion;
				QJsonArray states;
				for (const auto &[resourceType, state] : m_states) {
					QJsonObject stateObject;
					stateObject[QStringLiteral("resourceType")] = static_cast<int>(resourceType);
					stateObject[QStringLiteral("state")] = static_cast<int>(state);
					states.append(stateObject);
				}
				obj[QStringLiteral("states")] = states;
				QJsonArray fss;
				for (const auto &[_, fs] : m_fileStates)
					fss.append(fs->save());
				obj[QStringLiteral("fileStates")] = fss;
				return obj;
			}
			State getResourceState(ResourceType resourceType) const
			{
				if (!isValidResourceTypeFlags(resourceType))
					return State::Failed;

				std::vector<State> states;
				bool hasInitializedState = false;
				for (const auto atomicType : kAtomicResourceTypes) {
					if (!contains(resourceType, atomicType))
						continue;
					auto iter = m_states.find(atomicType);
					if (iter == m_states.end() || iter->second == State::Initialized) {
						hasInitializedState = true;
						continue;
					}
					if (iter->second == State::Downloading)
						return State::Downloading;
					states.push_back(iter->second);
				}
				if (hasInitializedState)
					return State::Initialized;
				if (states.empty())
					return State::Initialized;
				return detail::aggregateResourceStates(states);
			}
			void setResourceState(ResourceType resourceType, State state)
			{
				if (isAtomicResourceType(resourceType))
					m_states[resourceType] = state;
			}
			void setResourceStates(ResourceType resourceType, State state)
			{
				if (!isValidResourceTypeFlags(resourceType))
					return;
				for (const auto atomicType : kAtomicResourceTypes)
					if (contains(resourceType, atomicType))
						setResourceState(atomicType, state);
			}

			bool checkAttrs(const QVariantHash &attrs) const { return pls_is_equal(m_attrs, attrs); }
		};
		using CigiState = std::shared_ptr<_CigiState>;

		QString m_categoryId;
		QString m_resourceUrl;
		CategoryImplPtr m_category;
		QByteArray m_categoryIdUtf8;

		std::map<QString, CigiState> m_groupStates;
		std::map<QString, CigiState> m_itemStates;
		std::map<QString, std::list<Item>> m_usedItems; // group -> items

		bool m_needSaveUsedItems = true;

		explicit CategoryItem(const QJsonObject &obj)
		{
			m_categoryId = obj[QStringLiteral("categoryId")].toString();
			m_resourceUrl = obj[QStringLiteral("resourceUrl")].toString();
			m_categoryIdUtf8 = m_categoryId.toUtf8();
		}

		bool isLoaded() const { return m_category ? true : false; }
		CategoryImplPtr category() const { return m_category; }
		void setCategory(ResourceManager *rm, ICategory *icategory, CategoryImplPtr category)
		{
			m_category = category;
			loadCustomItems(rm, icategory);
			loadCustomGroups(rm, icategory);
			loadGroupStates();
			loadItemStates();
			loadUsedItems();
		}

		std::list<Group> groups() const
		{
			if (m_category)
				return m_category->groups();
			return {};
		}
		std::list<Item> items() const
		{
			if (m_category)
				return m_category->items();
			return {};
		}

		GroupImplPtr findGroup(const QString &groupId) const { return m_category ? m_category->findGroup(groupId) : nullptr; }
		GroupImplPtr findGroup(const UniqueId &uniqueId) const { return m_category ? m_category->findGroup(uniqueId) : nullptr; }
		ItemImplPtr findItem(const QString &itemId) const { return m_category ? m_category->findItem(itemId) : nullptr; }
		ItemImplPtr findItem(const UniqueId &uniqueId) const { return m_category ? m_category->findItem(uniqueId) : nullptr; }

		static CigiState getState(std::map<QString, CigiState> &states, const QString &key, const QVariantHash &attrs)
		{
			if (auto iter = states.find(key); iter != states.end()) {
				auto cs = iter->second;
				cs->m_attrs = attrs;
				return cs;
			}

			auto cs = std::make_shared<_CigiState>(key, attrs);
			states[key] = cs;
			return cs;
		}
		static FileState getState(std::map<QString, FileState> &states, const QString &key, const QString &url)
		{
			if (auto iter = states.find(key); iter != states.end())
				return iter->second;

			auto fs = std::make_shared<Downloader::_FileState>(key, url);
			states[key] = fs;
			return fs;
		}
		static QString fileStateKey(const UrlAndHowSave &urlAndHowSave)
		{
			auto names = urlAndHowSave->m_names.value_or(QStringList()).join('/');
			return names;
		}
		static FileState getState(std::map<QString, FileState> &states, const UrlAndHowSave &urlAndHowSave)
		{
			auto state = getState(states, fileStateKey(urlAndHowSave), urlAndHowSave->url());
			state->setResourceType(urlAndHowSave.resourceType());
			return state;
		}
		static void resetFileStates(const std::vector<FileState> &fileStates)
		{
			for (const auto &fs : fileStates) {
				QString filePath;
				fs->resetStates(&filePath);
				if (!filePath.isEmpty()) {
					if (isResourceFilePathWithinAppRoot(filePath))
						pls_remove_file(filePath);
					else
						PLS_WARN(LIBRESOURCE_MODULE, "reject resource reset path outside resource root");
				}
			}
		}
		static void appendFileStates(std::vector<State> &states, const CigiState &cs, const std::list<UrlAndHowSave> &urlAndHowSaves, ResourceType resourceType,
					     bool requireSelectedTypes = true)
		{
			if (!isValidResourceTypeFlags(resourceType)) {
				states.push_back(State::Failed);
				return;
			}
			for (const auto atomicType : kAtomicResourceTypes) {
				if (!contains(resourceType, atomicType))
					continue;
				bool found = false;
				for (const auto &urlAndHowSave : urlAndHowSaves) {
					if (urlAndHowSave.resourceType() != atomicType)
						continue;
					found = true;
					states.push_back(cs ? fileState(cs, urlAndHowSave) : State::Failed);
				}
				if (!found && requireSelectedTypes && hasNewResourceType(atomicType))
					states.push_back(State::Failed);
			}
		}
		static bool hasRequestedResourceTypes(const std::list<UrlAndHowSave> &urlAndHowSaves, ResourceType resourceType, bool requireSelectedTypes = true)
		{
			if (!isValidResourceTypeFlags(resourceType))
				return false;
			for (const auto &urlAndHowSave : urlAndHowSaves)
				if (!isAtomicResourceType(urlAndHowSave.resourceType()))
					return false;
			for (const auto atomicType : kAtomicResourceTypes) {
				if (requireSelectedTypes && contains(resourceType, atomicType) && hasNewResourceType(atomicType) &&
				    std::none_of(urlAndHowSaves.begin(), urlAndHowSaves.end(), [atomicType](const auto &urlAndHowSave) { return urlAndHowSave.resourceType() == atomicType; }))
					return false;
			}
			return true;
		}

		static State aggregateStates(const std::vector<State> &states)
		{
			return detail::aggregateResourceStates(states);
		}
		static State aggregateFileStates(const CigiState &cs, const std::list<UrlAndHowSave> &urlAndHowSaves, ResourceType resourceType,
						 bool requireSelectedTypes = true)
		{
			std::vector<State> states;
			appendFileStates(states, cs, urlAndHowSaves, resourceType, requireSelectedTypes);
			return aggregateStates(states);
		}
		static void updateResourceStates(const CigiState &cs, const std::list<UrlAndHowSave> &urlAndHowSaves)
		{
			for (const auto atomicType : kAtomicResourceTypes) {
				if (std::any_of(urlAndHowSaves.begin(), urlAndHowSaves.end(), [atomicType](const auto &urlAndHowSave) { return urlAndHowSave.resourceType() == atomicType; }))
					cs->setResourceState(atomicType, aggregateFileStates(cs, urlAndHowSaves, atomicType));
			}
		}
		static State fileState(const CigiState &cs, const UrlAndHowSave &urlAndHowSave)
		{
			if (!urlAndHowSave->hasUrl())
				return urlAndHowSave.emptyUrlState();

			const auto url = urlAndHowSave->url();
			auto fs = getState(cs->m_fileStates, urlAndHowSave);
			if (fs->isDownloading())
				return State::Downloading;
			else if (fs->isOk(url, urlAndHowSave, nullptr, nullptr))
				return State::Ok;
			return State::Failed;
		}
		State groupState(const QString &groupId, ResourceType resourceType, const std::list<UrlAndHowSave> &urlAndHowSaves, const std::vector<State> &itemStates) const
		{
			std::vector<State> states;
			auto cs = pls_get_value(m_groupStates, groupId, nullptr);
			auto persisted = cs ? cs->getResourceState(resourceType) : State::Failed;
			const auto hasMatchingFiles =
				std::any_of(urlAndHowSaves.begin(), urlAndHowSaves.end(), [resourceType](const auto &urlAndHowSave) { return matchesResourceType(resourceType, urlAndHowSave); });
			if (persisted == State::Initialized || !hasMatchingFiles)
				appendFileStates(states, cs, urlAndHowSaves, resourceType, false);
			else
				states.push_back(persisted);
			if (cs && states.empty() && persisted == State::Downloading)
				return State::Downloading;
			states.insert(states.end(), itemStates.begin(), itemStates.end());
			if (states.empty()) {
				if (!cs)
					return State::Failed;
				return persisted == State::Initialized ? State::Ok : persisted;
			}
			return aggregateStates(states);
		}
		State check(ResourceManager *mgr, const ICategory *icategory, bool forDownload)
		{
			for (auto group : groups()) {
				if (auto state = checkGroup(mgr, icategory, group.m_impl, forDownload); state != State::Ok)
					return state;
				for (auto item : group.items())
					if (auto state = checkItem(mgr, icategory, item.m_impl, forDownload); state != State::Ok)
						return state;
			}
			for (auto item : items())
				if (auto state = checkItem(mgr, icategory, item.m_impl, forDownload); state != State::Ok)
					return state;
			return State::Ok;
		}
		State checkGroup(ResourceManager *mgr, const ICategory *icategory, GroupImplPtr groupImpl, bool forDownload, ResourceType resourceType = ResourceType::Both)
		{
			if (!hasRequestedResourceTypes(groupImpl->m_urlAndHowSaves, resourceType, false))
				return State::Failed;
			auto cs = getState(m_groupStates, groupImpl->m_groupId, groupImpl->m_attrs);
			if (forDownload && cs->getResourceState(resourceType) == State::Downloading) {
				PLS_INFO(LIBRESOURCE_MODULE, "download category [%s] group [%s] is in progress", m_categoryIdUtf8.constData(), groupImpl->m_groupIdUtf8.constData());
				return State::Downloading;
			}

			bool fssOk = true;
			std::vector<FileState> invalidFileStates;
			for (auto urlAndHowSave : groupImpl->m_urlAndHowSaves) {
				if (!matchesResourceType(resourceType, urlAndHowSave))
					continue;

				auto names = urlAndHowSave->m_names.value().join('/');
				auto url = urlAndHowSave->url();
				if (!urlAndHowSave->hasUrl()) {
					if (urlAndHowSave.emptyUrlState() != State::Ok) {
						PLS_WARN(LIBRESOURCE_MODULE, "category [%s] group [%s] file [%s] url invalid", m_categoryIdUtf8.constData(), groupImpl->m_groupIdUtf8.constData(),
							 names.toUtf8().constData());
						fssOk = false;
					}
					continue;
				}

				auto fs = getState(cs->m_fileStates, urlAndHowSave);
				if (QString filePath; fs->isOk(url, urlAndHowSave, nullptr, &filePath)) {
					PLS_INFO(LIBRESOURCE_MODULE, "category [%s] group [%s] file [%s] check ok", m_categoryIdUtf8.constData(), groupImpl->m_groupIdUtf8.constData(),
						 fs->m_key.toUtf8().constData());
					urlAndHowSave->setSavedFilePath(filePath);
				} else {
					if (!filePath.isEmpty())
						PLS_WARN(LIBRESOURCE_MODULE, "category [%s] group [%s] file [%s] check failed", m_categoryIdUtf8.constData(), groupImpl->m_groupIdUtf8.constData(),
							 fs->m_key.toUtf8().constData());
					fssOk = false;
					invalidFileStates.push_back(fs);
				}
			}

			if (fssOk && cs->checkAttrs(groupImpl->m_attrs) && icategory->checkGroup(mgr, groupImpl)) {
				if (cs->getResourceState(resourceType) != State::Ok) {
					cs->setResourceStates(resourceType, State::Ok);
					saveGroupStates();
				}
				PLS_INFO(LIBRESOURCE_MODULE, "category [%s] group [%s] check ok", m_categoryIdUtf8.constData(), groupImpl->m_groupIdUtf8.constData());
				return State::Ok;
			} else if (!forDownload) {
				PLS_WARN(LIBRESOURCE_MODULE, "category [%s] group [%s] check failed", m_categoryIdUtf8.constData(), groupImpl->m_groupIdUtf8.constData());
				return State::Failed;
			}

			PLS_INFO(LIBRESOURCE_MODULE, "downloading category [%s] group [%s]", m_categoryIdUtf8.constData(), groupImpl->m_groupIdUtf8.constData());
			cs->setResourceStates(resourceType, State::Downloading);
			resetFileStates(invalidFileStates);
			return State::Failed;
		}
		State endDownloadGroup(GroupImplPtr groupImpl, ResourceType resourceType, const std::list<DownloadResult> &results)
		{
			auto cs = getState(m_groupStates, groupImpl->m_groupId, groupImpl->m_attrs);

			for (const auto &result : results) {
				auto isOk = result.isOk();
				auto names = result.m_urlAndHowSave->m_names.value().join('/');
				auto namesUtf8 = names.toUtf8();
				auto url = result.m_urlAndHowSave->url();
				PLS_LOG(isOk ? PLS_LOG_INFO : PLS_LOG_ERROR, LIBRESOURCE_MODULE, "downloaded category [%s] group [%s] %s %s",
					  m_categoryIdUtf8.constData(), groupImpl->m_groupIdUtf8.constData(), namesUtf8.constData(), isOk ? "ok" : "failed");
				if (auto fs = getState(cs->m_fileStates, result.m_urlAndHowSave); isOk) {
					auto filePath = result.filePath();
					QFileInfo fi(filePath);
					fs->ok(url, filePath, fi.size(), fi.birthTime().toMSecsSinceEpoch(), fi.lastModified().toMSecsSinceEpoch(), -1);
				} else if (result.m_urlAndHowSave.needDecompress() && !result.decompressOk()) {
					fs->clear();
				} else if (!fs->isOk(url, result.m_urlAndHowSave, nullptr, nullptr)) {
					fs->clear();
				}
			}

			auto state = aggregateFileStates(cs, groupImpl->m_urlAndHowSaves, resourceType, false);
			auto ok = state == State::Ok;
			PLS_LOG(ok ? PLS_LOG_INFO : PLS_LOG_ERROR, LIBRESOURCE_MODULE, "downloaded category [%s] group [%s] %s", m_categoryIdUtf8.constData(), groupImpl->m_groupIdUtf8.constData(), ok ? "ok" : "failed");
			cs->m_attrs = groupImpl->m_attrs;
			updateResourceStates(cs, groupImpl->m_urlAndHowSaves);
			saveGroupStates();
			return state;
		}
		void loadGroupStates()
		{
			PLS_INFO(LIBRESOURCE_MODULE, "load category [%s] group state", m_categoryIdUtf8.constData());

			m_groupStates.clear();

			QJsonArray arr;
			if (pls_read_json(arr, rsm::getAppDataPath(m_categoryId + QStringLiteral("/groupStates.json")))) {
				for (auto v : arr) {
					auto cs = std::make_shared<_CigiState>(v.toObject());
					m_groupStates[cs->m_id] = cs;
				}
			}
		}
		void saveGroupStates() const
		{
			QJsonArray arr;
			for (const auto &[_, cs] : m_groupStates)
				arr.append(cs->save());
			if (auto filePath = rsm::getAppDataPath(m_categoryId + QStringLiteral("/groupStates.json")); arr.isEmpty()) {
				pls_remove_file(filePath);
			} else if (QString error; !pls_write_json(filePath, arr, &error)) {
				PLS_LOG(PLS_LOG_ERROR, LIBRESOURCE_MODULE, "save [%s] group states failed.", m_categoryIdUtf8.constData());
			}
		}
		State itemState(const QString &itemId, ResourceType resourceType, const std::list<UrlAndHowSave> &urlAndHowSaves) const
		{
			std::vector<State> states;
			auto cs = pls_get_value(m_itemStates, itemId, nullptr);
			if (!cs)
				return State::Failed;

			auto state = cs->getResourceState(resourceType);
			if (!hasNewResourceType(resourceType) && state != State::Initialized)
				return state;

			appendFileStates(states, cs, urlAndHowSaves, resourceType);
			if (!states.empty())
				return aggregateStates(states);

			return state == State::Initialized ? State::Ok : state;
		}
		State checkItem(ResourceManager *mgr, const ICategory *icategory, ItemImplPtr itemImpl, bool forDownload, ResourceType resourceType = ResourceType::Both,
				const std::list<UrlAndHowSave> *requestUrlAndHowSaves = nullptr)
		{
			const auto &urlAndHowSaves = requestUrlAndHowSaves ? *requestUrlAndHowSaves : itemImpl->m_urlAndHowSaves;
			if (!hasRequestedResourceTypes(urlAndHowSaves, resourceType))
				return State::Failed;
			auto cs = getState(m_itemStates, itemImpl->m_itemId, itemImpl->m_attrs);
			if (forDownload && cs->getResourceState(resourceType) == State::Downloading) {
				PLS_INFO(LIBRESOURCE_MODULE, "download category [%s] item [%s] is in progress", m_categoryIdUtf8.constData(), itemImpl->m_itemIdUtf8.constData());
				return State::Downloading;
			}

			bool fssOk = true;
			std::vector<FileState> invalidFileStates;
			for (auto urlAndHowSave : urlAndHowSaves) {
				if (!matchesResourceType(resourceType, urlAndHowSave))
					continue;
				auto names = urlAndHowSave->m_names.value().join('/');
				auto url = urlAndHowSave->url();
				if (!urlAndHowSave->hasUrl()) {
					if (urlAndHowSave.emptyUrlState() != State::Ok) {
						PLS_WARN(LIBRESOURCE_MODULE, "category [%s] item [%s] file [%s] url invalid", m_categoryIdUtf8.constData(), itemImpl->m_itemIdUtf8.constData(),
							 names.toUtf8().constData());
						fssOk = false;
					}
					continue;
				}

				auto fs = getState(cs->m_fileStates, urlAndHowSave);
				if (QString filePath; fs->isOk(url, urlAndHowSave, nullptr, &filePath)) {
					PLS_INFO(LIBRESOURCE_MODULE, "category [%s] item [%s] file [%s] check ok", m_categoryIdUtf8.constData(), itemImpl->m_itemIdUtf8.constData(),
						 names.toUtf8().constData());
					urlAndHowSave->setSavedFilePath(filePath);
				} else {
					if (!filePath.isEmpty())
						PLS_WARN(LIBRESOURCE_MODULE, "category [%s] item [%s] file [%s] check failed", m_categoryIdUtf8.constData(), itemImpl->m_itemIdUtf8.constData(),
							 fs->m_key.toUtf8().constData());
					fssOk = false;
					invalidFileStates.push_back(fs);
				}
			}

			const bool attrsOk = cs->checkAttrs(itemImpl->m_attrs);
			const bool resourceContentOk = fssOk && attrsOk && icategory->checkItem(mgr, itemImpl, resourceType);
			if (fssOk && attrsOk && resourceContentOk) {
				if (cs->getResourceState(resourceType) != State::Ok) {
					cs->setResourceStates(resourceType, State::Ok);
					saveItemStates();
				}
				PLS_INFO(LIBRESOURCE_MODULE, "category [%s] item [%s] check ok", m_categoryIdUtf8.constData(), itemImpl->m_itemIdUtf8.constData());
				return State::Ok;
			} else if (!forDownload) {
				PLS_WARN(LIBRESOURCE_MODULE, "category [%s] item [%s] check failed", m_categoryIdUtf8.constData(), itemImpl->m_itemIdUtf8.constData());
				return State::Failed;
			}

			PLS_INFO(LIBRESOURCE_MODULE, "downloading category [%s] item [%s]", m_categoryIdUtf8.constData(), itemImpl->m_itemIdUtf8.constData());
			cs->setResourceStates(resourceType, State::Downloading);
			if (fssOk && attrsOk && !resourceContentOk) {
				for (const auto &urlAndHowSave : urlAndHowSaves) {
					if (matchesResourceType(resourceType, urlAndHowSave))
						invalidFileStates.push_back(getState(cs->m_fileStates, urlAndHowSave));
				}
			}
			resetFileStates(invalidFileStates);
			return State::Failed;
		}
		void beginDownloadItem(ItemImplPtr itemImpl, ResourceType resourceType)
		{
			auto cs = getState(m_itemStates, itemImpl->m_itemId, itemImpl->m_attrs);
			cs->setResourceStates(resourceType, State::Downloading);
		}
		void setItemResourceState(ItemImplPtr itemImpl, ResourceType resourceType, State state)
		{
			auto cs = getState(m_itemStates, itemImpl->m_itemId, itemImpl->m_attrs);
			cs->setResourceStates(resourceType, state);
			saveItemStates();
		}
		State endDownloadItem(ItemImplPtr itemImpl, ResourceType resourceType, const std::list<DownloadResult> &results, const std::list<UrlAndHowSave> &requestUrlAndHowSaves)
		{
			auto cs = getState(m_itemStates, itemImpl->m_itemId, itemImpl->m_attrs);

			for (const auto &result : results) {
				auto isOk = result.isOk();
				auto names = result.m_urlAndHowSave->m_names.value().join('/');
				auto namesUtf8 = names.toUtf8();
				auto url = result.m_urlAndHowSave->url();
				PLS_LOG(isOk ? PLS_LOG_INFO : PLS_LOG_ERROR, LIBRESOURCE_MODULE, "downloaded category [%s] item [%s] %s %s",
					  m_categoryIdUtf8.constData(), itemImpl->m_itemIdUtf8.constData(), namesUtf8.constData(), isOk ? "ok" : "failed");
				if (auto fs = getState(cs->m_fileStates, result.m_urlAndHowSave); isOk) {
					auto filePath = result.filePath();
					QFileInfo fi(filePath);
					fs->ok(url, filePath, fi.size(), fi.birthTime().toMSecsSinceEpoch(), fi.lastModified().toMSecsSinceEpoch(), -1);
				} else if (result.m_urlAndHowSave.needDecompress() && !result.decompressOk()) {
					fs->clear();
				} else if (!fs->isOk(url, result.m_urlAndHowSave, nullptr, nullptr)) {
					fs->clear();
				}
			}

			auto state = aggregateFileStates(cs, requestUrlAndHowSaves, resourceType);
			auto ok = state == State::Ok;
			PLS_LOG(ok ? PLS_LOG_INFO : PLS_LOG_ERROR, LIBRESOURCE_MODULE, "downloaded category [%s] item [%s] %s", m_categoryIdUtf8.constData(), itemImpl->m_itemIdUtf8.constData(), ok ? "ok" : "failed");
			cs->m_attrs = itemImpl->m_attrs;
			updateResourceStates(cs, requestUrlAndHowSaves);
			saveItemStates();
			return state;
		}
		void hydrateItemUrlAndHowSaves()
		{
			if (!m_category)
				return;

			// Restore only the descriptors represented by persisted item state. The
			// category-specific download descriptors are rebuilt before download/check.
			for (const auto &[itemId, state] : m_itemStates) {
				auto itemImpl = findItem(itemId);
				if (!itemImpl)
					continue;

				itemImpl->m_urlAndHowSaves.clear();

				for (const auto &[key, fileState] : state->m_fileStates) {
					// Keep empty components to mirror fileStateKey()'s join('/') format.
					auto names = key.split('/', Qt::KeepEmptyParts);
					auto url = itemImpl->url(names);
					if (!url || !url->isValid())
						continue;

					const auto persistedResourceType = fileState->resourceType();
					const bool isThumbnail = names.contains(QStringLiteral("thumbnail")) || key == QStringLiteral("thumbnailUrl");
					const auto resourceType = isAtomicResourceType(persistedResourceType) ? persistedResourceType : (isThumbnail ? ResourceType::Thumbnail : ResourceType::Resource);
					auto urlAndHowSave = UrlAndHowSave().names(names).url(url.value()).resourceType(resourceType);
					QString savedUrl;
					QString filePath;
					State stateValue;
					{
						std::lock_guard guard(fileState->m_mutex);
						stateValue = fileState->m_state;
						savedUrl = fileState->m_url;
						filePath = fileState->m_filePath;
					}
					if (stateValue == State::Ok && savedUrl == url->toString() && QFileInfo(filePath).isFile())
						urlAndHowSave->setSavedFilePath(filePath);
					itemImpl->m_urlAndHowSaves.push_back(urlAndHowSave);
				}
			}
		}
		void loadItemStates()
		{
			PLS_INFO(LIBRESOURCE_MODULE, "load category [%s] item state", m_categoryIdUtf8.constData());

			m_itemStates.clear();
			if (QJsonArray arr; pls_read_json(arr, rsm::getAppDataPath(m_categoryId + QStringLiteral("/itemStates.json")))) {
				for (auto v : arr) {
					auto cs = std::make_shared<_CigiState>(v.toObject());
					m_itemStates[cs->m_id] = cs;
				}
			}
			hydrateItemUrlAndHowSaves();
		}
		void saveItemStates() const
		{
			QJsonArray arr;
			for (const auto &[_, cs] : m_itemStates)
				arr.append(cs->save());
			if (auto filePath = rsm::getAppDataPath(m_categoryId + QStringLiteral("/itemStates.json")); arr.isEmpty()) {
				pls_remove_file(filePath);
			} else if (QString error; !pls_write_json(filePath, arr, &error)) {
				PLS_LOG(PLS_LOG_ERROR, LIBRESOURCE_MODULE, "save [%s] item states failed.", m_categoryIdUtf8.constData());
			}
		}

		void loadCustomGroups(ResourceManager *rm, ICategory *icategory)
		{
			PLS_INFO(LIBRESOURCE_MODULE, "load category [%s] custom groups", m_categoryIdUtf8.constData());

			if (QJsonArray arr; pls_read_json(arr, rsm::getAppDataPath(m_categoryId + QStringLiteral("/customGroups.json")))) {
				for (auto v : arr) {
					auto obj = v.toObject();
					auto groupId = obj[QStringLiteral("id")].toString();
					auto custom = obj[QStringLiteral("custom")].toBool();
					auto groupImpl = findGroup(groupId);
					if (!custom && groupImpl) {
						groupImpl->m_customAttrs = obj[QStringLiteral("customAttrs")].toObject().toVariantHash();
						groupImpl->m_items = pls_to_string_list(obj[QStringLiteral("items")].toArray());
						groupImpl->m_archive = true;
					} else if (custom && !groupImpl) {
						groupImpl = std::make_shared<GroupImpl>(groupId, obj[QStringLiteral("attrs")].toObject().toVariantHash(), true);
						groupImpl->m_customAttrs = obj[QStringLiteral("customAttrs")].toObject().toVariantHash();
						groupImpl->m_items = pls_to_string_list(obj[QStringLiteral("items")].toArray());
						groupImpl->m_archive = true;
						groupImpl->m_category = m_category;
						m_category->m_allGroups[groupId] = groupImpl;

						qsizetype pos = -1;
						bool archive = false;
						icategory->getCustomGroupExtras(pos, archive, rm, groupImpl);
						m_category->insertGroup(pos, groupId);
						groupImpl->m_uniqueId = icategory->getGroupUniqueId(rm, groupImpl).m_id;
						groupImpl->m_homeDir = icategory->getGroupHomeDir(rm, groupImpl);
					}
				}
			}
		}
		void saveCustomGroups()
		{
			QJsonArray arr;
			for (const auto &[groupId, groupImpl] : m_category->m_allGroups) {
				if (groupImpl->m_archive) {
					QJsonObject obj;
					obj[QStringLiteral("id")] = groupId;
					obj[QStringLiteral("custom")] = groupImpl->m_custom;
					if (groupImpl->m_custom)
						obj[QStringLiteral("attrs")] = QJsonObject::fromVariantHash(groupImpl->m_attrs);
					obj[QStringLiteral("customAttrs")] = QJsonObject::fromVariantHash(groupImpl->m_customAttrs);
					obj[QStringLiteral("items")] = QJsonArray::fromStringList(groupImpl->m_items);
					arr.append(obj);
				}
			}

			if (auto filePath = rsm::getAppDataPath(m_categoryId + QStringLiteral("/customGroups.json")); arr.isEmpty()) {
				pls_remove_file(filePath);
			} else if (QString error; !pls_write_json(filePath, arr, &error)) {
				PLS_LOG(PLS_LOG_ERROR, LIBRESOURCE_MODULE, "save [%s] custom groups failed.", m_categoryIdUtf8.constData());
			}
		}
		void loadCustomItems(ResourceManager *rm, ICategory *icategory)
		{
			PLS_INFO(LIBRESOURCE_MODULE, "load category [%s] custom items", m_categoryIdUtf8.constData());

			QJsonArray arr;
			if (pls_read_json(arr, rsm::getAppDataPath(m_categoryId + QStringLiteral("/customItems.json")))) {
				for (auto v : arr) {
					auto obj = v.toObject();
					auto itemId = obj[QStringLiteral("id")].toString();
					auto custom = obj[QStringLiteral("custom")].toBool();
					if (auto itemImpl = findItem(itemId); !custom && itemImpl) {
						itemImpl->m_customAttrs = obj[QStringLiteral("customAttrs")].toObject().toVariantHash();
						itemImpl->m_groups = pls_to_string_list(obj[QStringLiteral("groups")].toArray());
						itemImpl->m_archive = true;
					} else if (custom && !itemImpl) {
						itemImpl = std::make_shared<ItemImpl>(0, itemId, obj[QStringLiteral("attrs")].toObject().toVariantHash(), true);
						itemImpl->m_customAttrs = obj[QStringLiteral("customAttrs")].toObject().toVariantHash();
						itemImpl->m_groups = pls_to_string_list(obj[QStringLiteral("groups")].toArray());
						itemImpl->m_archive = true;
						itemImpl->m_category = m_category;
						m_category->m_allItems[itemId] = itemImpl;
						itemImpl->m_uniqueId = icategory->getItemUniqueId(rm, itemImpl).m_id;
						itemImpl->m_homeDir = icategory->getItemHomeDir(rm, itemImpl);
					}
				}
			}
		}
		void saveCustomItems()
		{
			QJsonArray arr;
			for (const auto &[itemId, itemImpl] : m_category->m_allItems) {
				if (itemImpl->m_archive) {
					QJsonObject obj;
					obj[QStringLiteral("id")] = itemId;
					obj[QStringLiteral("custom")] = itemImpl->m_custom;
					if (itemImpl->m_custom)
						obj[QStringLiteral("attrs")] = QJsonObject::fromVariantHash(itemImpl->m_attrs);
					obj[QStringLiteral("customAttrs")] = QJsonObject::fromVariantHash(itemImpl->m_customAttrs);
					obj[QStringLiteral("groups")] = QJsonArray::fromStringList(itemImpl->m_groups);
					arr.append(obj);
				}
			}

			if (auto filePath = rsm::getAppDataPath(m_categoryId + QStringLiteral("/customItems.json")); arr.isEmpty()) {
				pls_remove_file(filePath);
			} else if (QString error; !pls_write_json(filePath, arr, &error)) {
				PLS_LOG(PLS_LOG_ERROR, LIBRESOURCE_MODULE, "save [%s] custom items failed.", m_categoryIdUtf8.constData());
			}
		}

		std::list<Item> usedItems(const QString &group) const
		{
			if (auto iter = m_usedItems.find(group); iter != m_usedItems.end())
				return iter->second;
			return {};
		}
		void useItem(const QString &group, Item item, size_t useMaxCount)
		{
			if (!useMaxCount) {
				return;
			}

			PLS_INFO(LIBRESOURCE_MODULE, "[%s] add used item [%s][%s]", m_categoryIdUtf8.constData(), group.toUtf8().constData(), item->m_itemIdUtf8.constData());

			auto &usedItems = m_usedItems[group];
			usedItems.remove(item);
			usedItems.push_front(item);
			if (usedItems.size() > useMaxCount)
				usedItems.pop_back();
			saveUsedItems();
		}
		void removeUsedItem(const QString &group, Item item)
		{
			PLS_INFO(LIBRESOURCE_MODULE, "[%s] remove used item [%s][%s]", m_categoryIdUtf8.constData(), group.toUtf8().constData(), item->m_itemIdUtf8.constData());

			auto &usedItems = m_usedItems[group];
			auto size = usedItems.size();
			usedItems.remove(item);
			if (size != usedItems.size()) {
				saveUsedItems();
			}
		}
		void removeUsedItem(const QString &itemId)
		{
			PLS_INFO(LIBRESOURCE_MODULE, "[%s] remove used item [%s]", m_categoryIdUtf8.constData(), itemId.toUtf8().constData());

			bool changed = false;
			for (auto &[group, usedItems] : m_usedItems) {
				auto size = usedItems.size();
				usedItems.remove_if([itemId](Item item) { return item->m_itemId == itemId; });
				if (!changed && size != usedItems.size()) {
					changed = true;
				}
			}

			if (changed) {
				saveUsedItems();
			}
		}
		void removeUsedItems(const QString &group)
		{
			PLS_INFO(LIBRESOURCE_MODULE, "[%s] remove used item group [%s]", m_categoryIdUtf8.constData(), group.toUtf8().constData());

			if (auto &usedItems = m_usedItems[group]; !usedItems.empty()) {
				usedItems.clear();
				saveUsedItems();
			}
		}
		void removeUsedItems()
		{
			PLS_INFO(LIBRESOURCE_MODULE, "[%s] remove all used items", m_categoryIdUtf8.constData());

			if (!m_usedItems.empty()) {
				m_usedItems.clear();
				saveUsedItems();
			}
		}
		void loadUsedItems()
		{
			PLS_INFO(LIBRESOURCE_MODULE, "load category %s used items", m_categoryIdUtf8.constData());

			m_usedItems.clear();

			if (!m_needSaveUsedItems)
				return;

			QJsonObject obj;
			if (!pls_read_json(obj, rsm::getAppDataPath(m_categoryId + QStringLiteral("/usedItems.json")))) {
				return;
			}

			bool changed = false;
			for (const auto &group : obj.keys()) {
				for (auto id : obj[group].toArray()) {
					if (auto item = m_category->findItem(id.toString()); item) {
						m_usedItems[group].push_back(item);
					} else if (!changed) {
						changed = true;
					}
				}
			}

			if (changed) {
				saveUsedItems();
			}
		}
		void saveUsedItems() const
		{
			if (!m_needSaveUsedItems)
				return;

			QJsonObject obj;
			for (const auto &[group, items] : m_usedItems) {
				QJsonArray arr;
				for (const auto &item : items)
					arr.append(item->id());
				obj[group] = arr;
			}
			if (auto filePath = rsm::getAppDataPath(m_categoryId + QStringLiteral("/usedItems.json")); obj.isEmpty()) {
				pls_remove_file(filePath);
			} else if (QString error; !pls_write_json(filePath, obj, &error)) {
				PLS_LOG(PLS_LOG_ERROR, LIBRESOURCE_MODULE, "save [%s] used items failed.", m_categoryIdUtf8.constData());
			}
		}
	};

	using CategoryItemPtr = std::shared_ptr<CategoryItem>;

	mutable std::shared_mutex m_moduleNamesMutex;
	mutable std::map<QByteArray, QByteArray> m_moduleNames;

	pls::http::ExclusiveWorker *m_worker = nullptr;
	std::map<QString, ICategory *> m_icategories;
	std::map<QString, CategoryItemPtr> m_categoryItems;
	std::map<QString, State> m_states;
	std::map<QString, std::list<std::function<void(State)>>> m_categoryItemDotJsonWaiters;
	std::map<QString, std::list<std::function<void(State)>>> m_downloadWaiters;
	std::map<QString, std::list<std::function<void()>>> m_pendingItemDownloads;
	std::map<QString, QString> m_activeItemDownloads;

public:
	static ResourceManager *instance()
	{
		static ResourceManager s_instance;
		return &s_instance;
	}

public:
	ResourceManager() = default;
	~ResourceManager() override = default;

	bool hasICategories() const { return !m_icategories.empty(); }
	ICategory *getICategory(const QString &categoryId) const { return pls_get_value(m_icategories, categoryId, nullptr); }

	bool hasCategoryItems() const { return !m_categoryItems.empty(); }
	CategoryItemPtr getCategoryItem(const QString &categoryId) const { return pls_get_value(m_categoryItems, categoryId, nullptr); }
	void addCategoryItem(CategoryItemPtr categoryItem)
	{
		PLS_INFO(LIBRESOURCE_MODULE, "add category: %s", categoryItem->m_categoryIdUtf8.constData());
		m_categoryItems[categoryItem->m_categoryId] = categoryItem;
	}

	template<typename Fn, typename... Args> void syncCall(Fn fn, Args &&...args) const
	{
		if (QThread::currentThread() == m_worker) {
			fn(std::forward<Args>(args)...);
		} else if (m_worker) {
			m_worker->syncCall([fn, args...]() { fn(args...); });
		}
	}
	template<typename R, typename Fn, typename... Args> void syncCall(R &rv, Fn fn, Args &&...args) const
	{
		if (QThread::currentThread() == m_worker) {
			rv = fn(std::forward<Args>(args)...);
		} else if (m_worker) {
			m_worker->syncCall([&rv, fn, args...]() { rv = fn(args...); });
		}
	}
	template<typename Fn, typename... Args> void asyncCall(Fn fn, Args &&...args) const
	{
		if (QThread::currentThread() == m_worker) {
			fn(std::forward<Args>(args)...);
		} else if (m_worker) {
			m_worker->asyncCall([fn, args...]() mutable { fn(args...); });
		}
	}

	bool isState(const QString &key, State state) const { return pls_get_value(m_states, key, State::Initialized) == state; }
	bool isResourceTypeDownloading(const QString &baseKey, ResourceType resourceType) const
	{
		if (!isValidResourceTypeFlags(resourceType))
			return false;
		if (isState(baseKey + resourceTypeKey(resourceType), State::Downloading))
			return true;
		for (const auto atomicType : kAtomicResourceTypes)
			if (contains(resourceType, atomicType) && isState(baseKey + resourceTypeKey(atomicType), State::Downloading))
				return true;
		return false;
	}
	bool startDownload(const QString &key)
	{
		if (isState(key, State::Downloading))
			return false;
		m_states[key] = State::Downloading;
		return true;
	}
	template<typename Fail, typename... Args> bool startDownload(const QString &key, Fail fail, Args &&...args)
	{
		if (startDownload(key))
			return true;
		fail(std::forward<Args>(args)...);
		return false;
	}
	bool startDownloadAndWait(const QString &key, std::function<void(State)> waiter)
	{
		if (startDownload(key))
			return true;
		m_downloadWaiters[key].emplace_back(std::move(waiter));
		return false;
	}
	void finishDownloadWaiters(const QString &key, State state) { finishStateWaiters(m_downloadWaiters, key, state); }
	void startPendingItemDownloads(const QString &itemKey)
	{
		auto iter = m_pendingItemDownloads.find(itemKey);
		if (iter == m_pendingItemDownloads.end())
			return;
		auto pending = std::move(iter->second);
		m_pendingItemDownloads.erase(iter);
		for (auto &download : pending)
			download();
	}
	void setState(const QString &key, State state)
	{
		asyncCall([this, key, state]() { m_states[key] = state; });
	}
	void setResourceOperationState(const QString &baseKey, ResourceType resourceType, State state)
	{
		if (!isValidResourceTypeFlags(resourceType))
			return;
		setState(baseKey + resourceTypeKey(resourceType), state);
		for (const auto atomicType : kAtomicResourceTypes)
			if (contains(resourceType, atomicType))
				setState(baseKey + resourceTypeKey(atomicType), state);
	}
	template<typename Fn, typename... Args> void setState(const QString &key, State state, Fn fn, Args &&...args)
	{
		setState(key, state);
		asyncCall(fn, std::forward<Args>(args)...);
	}

	const char *moduleName(const QByteArray &submodule) const override
	{
		{
			std::shared_lock lock(m_moduleNamesMutex);
			if (auto iter = m_moduleNames.find(submodule); iter != m_moduleNames.end())
				return iter->second.constData();
		}

		std::unique_lock lock(m_moduleNamesMutex);
		if (auto iter = m_moduleNames.find(submodule); iter != m_moduleNames.end())
			return iter->second.constData();

		auto &moduleName = m_moduleNames[submodule];
		moduleName = "libresource-" + submodule;
		return moduleName.constData();
	}

	void registerCategory(ICategory *icategory) override { m_icategories[icategory->categoryId(this)] = icategory; }
	void unregisterCategory(ICategory *icategory) override { m_icategories.erase(icategory->categoryId(this)); }

	void initialize() { m_worker = pls_new<pls::http::ExclusiveWorker>(); }
	void cleanup()
	{
		if (m_worker) {
			m_worker->quitAndWait();
			pls_delete(m_worker, nullptr);
		}

		for (const auto &[_, categoryItem] : m_categoryItems) {
			if (categoryItem->m_category) {
				categoryItem->saveGroupStates();
				categoryItem->saveItemStates();
				categoryItem->saveUsedItems();
			}
		}

		m_icategories.clear();
		m_categoryItems.clear();
		m_states.clear();
		m_categoryItemDotJsonWaiters.clear();
		m_downloadWaiters.clear();
		m_pendingItemDownloads.clear();
		m_activeItemDownloads.clear();
	}

	void downloadJson()
	{
		asyncCall([this]() {
			PLS_INFO(LIBRESOURCE_MODULE, "download json");

			if (!startDownload(DOWNLOAD_JSON)) {
				PLS_WARN(LIBRESOURCE_MODULE, "download json is in progress");
				return;
			}

			downloadCategoryDotJson([this](bool ok) {
				if (!ok) {
					setState(DOWNLOAD_JSON, State::Failed);
					return;
				}

				QStringList categoryIds;
				for (const auto &[categoryId, _] : m_categoryItems) {
					if (getICategory(categoryId)) {
						categoryIds.push_back(categoryId);
					} else {
						PLS_INFO(LIBRESOURCE_MODULE, "skip unregistered category [%s] json", categoryId.toUtf8().constData());
					}
				}

				if (categoryIds.isEmpty()) {
					PLS_INFO(LIBRESOURCE_MODULE, "download json finished ok, no registered category found");
					setState(DOWNLOAD_JSON, State::Ok);
					return;
				}

				auto context = std::make_shared<DownloadingContext>(
					DOWNLOAD_JSON.toUtf8(), ResourceType::Both, categoryIds, QStringList(), QStringList(), [this](State state, const std::list<DownloadResult> &) {
						auto ok1 = state == State::Ok;
						PLS_LOG(ok1 ? PLS_LOG_INFO : PLS_LOG_ERROR, LIBRESOURCE_MODULE, "download json finished %s",
							  ok1 ? "ok" : (state == State::PartialFailed ? "partial failed" : "failed"));
						setState(DOWNLOAD_JSON, state);
					});

				for (const auto &categoryId : categoryIds) {
					auto categoryItem = getCategoryItem(categoryId);
					auto icategory = getICategory(categoryId);
					downloadCategoryItemDotJson(categoryItem, icategory, [context, categoryId](State state) { context->removeCategory(categoryId, state); });
				}
			});
		});
	}

	void downloadAll(const std::function<void()> &complete, ResourceType resourceType) // download all resource
	{
		asyncCall([this, complete, resourceType]() {
			PLS_INFO(LIBRESOURCE_MODULE, "download all");

			auto key = DOWNLOAD_ALL + resourceTypeKey(resourceType);
			if (!startDownload(key)) {
				PLS_WARN(LIBRESOURCE_MODULE, "download all is in progress");
				pls_invoke_safe(complete);
				return;
			}

			downloadCategoryDotJson([this, complete, resourceType, key](bool ok) {
				if (ok) {
					auto dc = DownloadingContext::create(pls_get_keys<QList>(m_categoryItems), resourceType, [this, key](State state, const std::list<DownloadResult> &) {
						auto ok1 = state == State::Ok;
						PLS_LOG(ok1 ? PLS_LOG_INFO : PLS_LOG_ERROR, LIBRESOURCE_MODULE, "download all finished %s", ok1 ? "ok" : "failed");
						setState(key, state);
					});
					auto dac = std::make_shared<DownloadAllContext>(pls_get_keys<QList>(m_categoryItems), [complete]() {
						PLS_LOG(PLS_LOG_INFO, LIBRESOURCE_MODULE, "download all json download finished");
						pls_invoke_safe(complete);
					});
					for (const auto &[_, categoryItem] : m_categoryItems) {
						if (auto icategory = getICategory(categoryItem->m_categoryId); icategory) {
							downloadCategoryItem(
								categoryItem, icategory, false, resourceType,
								[categoryItem, dc](State state) { dc->removeCategory(categoryItem->m_categoryId, state); }, dac);
						} else {
							dc->removeCategory(categoryItem->m_categoryId, State::Ok);
							dac->remove(categoryItem->m_categoryId);
						}
					}
				} else {
					setState(key, State::Failed);
					pls_invoke_safe(complete);
				}
			});
		});
	}
	void downloadCategory(const QString &categoryId, ResourceType resourceType) override // download category resource
	{
		if (categoryId.isEmpty())
			return;
		else if (auto icategory = getICategory(categoryId); !icategory)
			PLS_WARN(LIBRESOURCE_MODULE, "ICategory [%s] is't registered", categoryId.toUtf8().constData());
		else {
			asyncCall([this, categoryId, icategory, resourceType]() {
				PLS_INFO(LIBRESOURCE_MODULE, "download category %s", categoryId.toUtf8().constData());

				auto key = DOWNLOAD_CATEGORY + categoryId + resourceTypeKey(resourceType);
				if (!startDownload(key)) {
					PLS_INFO(LIBRESOURCE_MODULE, "download category %s is in progress", categoryId.toUtf8().constData());
					return;
				}

				// false: do not re-fetch category.json and replace all CategoryItems (see downloadCategoryGroup).
				downloadCategoryDotJson([this, categoryId, icategory, key, resourceType](bool ok) {
					if (ok) {
						downloadCategoryItem(categoryId, icategory, true, resourceType, [this, key](State state) { setState(key, state); });
					} else {
						setState(key, State::Failed);
						setResourceOperationState(categoryId, resourceType, State::Failed);
						// -- ai generated begin
						icategory->allDownload(this, resourceType, false);
						icategory->allDownload(this, resourceType, State::Failed);
						// -- ai generated end
					}
				});
			});
		}
	}
	void loadCategoryMetadata(const QString &categoryId, QPointer<QObject> receiver, std::function<void(bool)> &&result) override
	{
		asyncCall([this, categoryId, receiver, result]() {
			auto icategory = getICategory(categoryId);
			if (categoryId.isEmpty() || !icategory) {
				pls_async_call(receiver, [result]() { pls_invoke_safe(result, false); });
				return;
			}

			downloadCategoryDotJson([this, categoryId, icategory, receiver, result](bool categoryIndexOk) {
				auto categoryItem = categoryIndexOk ? getCategoryItem(categoryId) : nullptr;
				if (!categoryItem) {
					pls_async_call(receiver, [result]() { pls_invoke_safe(result, false); });
					return;
				}

				downloadCategoryItemDotJson(categoryItem, icategory, [receiver, result](State state) {
					pls_async_call(receiver, [result, ok = state == State::Ok]() { pls_invoke_safe(result, ok); });
				});
			});
		});
	}
	void downloadCategoryGroup(const QString &categoryId, const QString &groupId, ResourceType resourceType) override // download category group resource
	{
		if (categoryId.isEmpty() || groupId.isEmpty())
			return;

		asyncCall([this, categoryId, groupId, resourceType]() {
			const auto resourceTypeText = pls_enum_2_string(resourceType);
			PLS_INFO(LIBRESOURCE_MODULE, "download category %s group %s, resource type %s", categoryId.toUtf8().constData(), groupId.toUtf8().constData(), resourceTypeText.constData());

			auto key = DOWNLOAD_CATEGORY_GROUP + categoryId + '/' + groupId + resourceTypeKey(resourceType);
			if (!startDownload(key)) {
				PLS_WARN(LIBRESOURCE_MODULE, "download category %s group %s is in progress", categoryId.toUtf8().constData(), groupId.toUtf8().constData());
				return;
			}

			downloadCategoryDotJson([this, categoryId, groupId, key, resourceType](bool ok) {
				if (!ok) {
					setState(key, State::Failed);
				} else if (auto icategory = getICategory(categoryId); !icategory) {
					setState(key, State::Failed);
				} else if (auto categoryItem = getCategoryItem(categoryId); !categoryItem) {
					setState(key, State::Failed);
				} else if (auto group = categoryItem->findGroup(groupId); group) {
					downloadCategoryItemGroup(categoryItem, icategory, group, true, resourceType, [this, key](State state) { setState(key, state); });
				} else {
					setState(key, State::Failed);
				}
			});
		});
	}
	void downloadCategoryItem(const QString &categoryId, const QString &itemId, ResourceType resourceType) override // download category item resource
	{
		if (categoryId.isEmpty() || itemId.isEmpty())
			return;

		asyncCall([this, categoryId, itemId, resourceType]() {
			const auto resourceTypeText = pls_enum_2_string(resourceType);
			PLS_INFO(LIBRESOURCE_MODULE, "download category %s item %s, resource type %s", categoryId.toUtf8().constData(), itemId.toUtf8().constData(), resourceTypeText.constData());

			auto key = DOWNLOAD_CATEGORY_ITEM + categoryId + '/' + itemId + resourceTypeKey(resourceType);
			if (!startDownload(key)) {
				PLS_WARN(LIBRESOURCE_MODULE, "download category %s item %s is in progress", categoryId.toUtf8().constData(), itemId.toUtf8().constData());
				return;
			}

			downloadCategoryDotJson([this, categoryId, itemId, key, resourceType](bool ok) {
				if (!ok) {
					setState(key, State::Failed);
				} else if (auto icategory = getICategory(categoryId); !icategory) {
					setState(key, State::Failed);
				} else if (auto categoryItem = getCategoryItem(categoryId); !categoryItem) {
					setState(key, State::Failed);
				} else if (auto item = categoryItem->findItem(itemId); item) {
					downloadCategoryItemItem(categoryItem, icategory, item, true, resourceType, [this, key](State state) { setState(key, state); });
				} else {
					setState(key, State::Failed);
				}
			});
		});
	}
	void downloadCategoryItem(const QString &categoryId, const QString &itemId, ResourceType resourceType, QPointer<QObject> receiver,
				  std::function<void(Item item, State state)> &&result) override
	{
		asyncCall([this, categoryId, itemId, resourceType, receiver, result = std::move(result)]() mutable {
			auto categoryItem = getCategoryItem(categoryId);
			auto icategory = getICategory(categoryId);
			auto item = categoryItem ? categoryItem->findItem(itemId) : ItemImplPtr{};
			auto complete = [receiver, result = std::move(result), item](State state) mutable {
				const Item completedItem = item;
				pls_async_call(receiver, [result = std::move(result), completedItem, state]() mutable { pls_invoke_safe(result, completedItem, state); });
			};
			if (!icategory || !categoryItem || !item) {
				complete(State::Failed);
				return;
			}
			downloadCategoryItemItem(categoryItem, icategory, item, true, resourceType, std::move(complete));
		});
	}

	State getJsonState(const QString &categoryId) const override
	{
		State state = State::Failed;
		syncCall([this, categoryId, &state]() {
			if (auto categoryItem = getCategoryItem(categoryId); categoryItem) {
				const auto jsonState = pls_get_value(m_states, categoryId + QStringLiteral(".json"), State::Initialized);
				state = jsonState == State::Initialized && categoryItem->isLoaded() ? State::Ok : jsonState;
			}
		});
		return state;
	}
	State getCategoryState(const QString &categoryId, ResourceType resourceType) const override
	{
		State state = State::Failed;
		syncCall([this, categoryId, resourceType, &state]() {
			if (auto categoryItem = getCategoryItem(categoryId); categoryItem) {
				state = categoryOperationState(categoryItem->m_categoryId, resourceType);
			}
		});
		return state;
	}
	State categoryOperationState(const QString &categoryId, ResourceType resourceType) const
	{
		if (!isValidResourceTypeFlags(resourceType))
			return State::Failed;
		if (isResourceTypeDownloading(categoryId, resourceType))
			return State::Downloading;
		const auto state = pls_get_value(m_states, categoryId + resourceTypeKey(resourceType), State::Initialized);
		if (state != State::Initialized)
			return state;
		std::vector<State> states;
		for (const auto atomicType : kAtomicResourceTypes)
			if (contains(resourceType, atomicType))
				states.push_back(pls_get_value(m_states, categoryId + resourceTypeKey(atomicType), State::Failed));
		return CategoryItem::aggregateStates(states);
	}

private:
	State resolveItemState(CategoryItemPtr categoryItem, ICategory *icategory, ItemImplPtr item, ResourceType resourceType, bool forDownload = false, bool manualDownload = true) const
	{
		if (!isValidResourceTypeFlags(resourceType))
			return State::Failed;
		if (forDownload) {
			if (!icategory->itemFilterServiceList(pls_ptr(this), item) || !icategory->itemNeedDownload(pls_ptr(this), item))
				return State::Ok;
			if (!manualDownload && icategory->itemManualDownload(pls_ptr(this), item))
				return State::Failed;
		}
		if (isResourceTypeDownloading(categoryItem->m_categoryId + '/' + item->m_itemId, resourceType))
			return State::Downloading;
		if (!hasNewResourceType(resourceType)) {
			if (auto cs = pls_get_value(categoryItem->m_itemStates, item->m_itemId, nullptr)) {
				const auto state = cs->getResourceState(resourceType);
				if (state != State::Initialized) {
					if (state == State::Ok && !icategory->checkItem(pls_ptr(this), item, resourceType)) {
						categoryItem->setItemResourceState(item, resourceType, State::Failed);
						return State::Failed;
					}
					return state;
				}
			}
		}

		std::list<UrlAndHowSave> urlAndHowSaves;
		icategory->getItemDownloadUrlAndHowSaves(pls_ptr(this), urlAndHowSaves, item, resourceType);
		initUrlAndHowSaves(urlAndHowSaves, categoryItem, item);
		if (hasNewResourceType(resourceType)) {
			ResourceType missingTypes = ResourceType::None;
			for (const auto atomicType : kAtomicResourceTypes) {
				if (contains(resourceType, atomicType) && hasNewResourceType(atomicType) &&
				    std::none_of(urlAndHowSaves.begin(), urlAndHowSaves.end(), [atomicType](const auto &urlAndHowSave) {
					    return urlAndHowSave.resourceType() == atomicType && urlAndHowSave->hasUrl();
				    }))
					missingTypes = missingTypes | atomicType;
			}
			if (missingTypes != ResourceType::None) {
				std::vector<State> states;
				for (const auto atomicType : kAtomicResourceTypes) {
					if (contains(resourceType, atomicType))
						states.push_back(contains(missingTypes, atomicType) ? State::Failed : categoryItem->itemState(item->m_itemId, atomicType, urlAndHowSaves));
				}
				return CategoryItem::aggregateStates(states);
			}
		}
		const auto state = categoryItem->itemState(item->m_itemId, resourceType, urlAndHowSaves);
		if (state == State::Ok && hasNewResourceType(resourceType) && !icategory->checkItem(pls_ptr(this), item, resourceType))
			return State::Failed;
		return state;
	}
	State resolveGroupState(CategoryItemPtr categoryItem, ICategory *icategory, GroupImplPtr group, ResourceType resourceType, bool forDownload = false, bool manualDownload = true) const
	{
		if (forDownload) {
			if (!icategory->groupNeedDownload(pls_ptr(this), group))
				return State::Ok;
			if (!manualDownload && icategory->groupManualDownload(pls_ptr(this), group))
				return State::Failed;
		}
		if (isResourceTypeDownloading(categoryItem->m_categoryId + '/' + group->m_groupId, resourceType))
			return State::Downloading;

		std::list<UrlAndHowSave> groupUrls;
		icategory->getGroupDownloadUrlAndHowSaves(pls_ptr(this), groupUrls, group);
		initUrlAndHowSaves(groupUrls, categoryItem, group);

		std::vector<State> itemStates;
		for (const auto &itemId : group->m_items) {
			if (auto item = categoryItem->findItem(itemId); item)
				itemStates.push_back(resolveItemState(categoryItem, icategory, item, resourceType, forDownload, manualDownload));
		}
		return categoryItem->groupState(group->m_groupId, resourceType, groupUrls, itemStates);
	}
	State resolveCategoryState(CategoryItemPtr categoryItem, ICategory *icategory, ResourceType resourceType, bool manualDownload) const
	{
		std::vector<State> states;
		for (const auto &groupId : categoryItem->m_category->m_groups) {
			if (auto group = categoryItem->findGroup(groupId); group)
				states.push_back(resolveGroupState(categoryItem, icategory, group, resourceType, true, manualDownload));
		}
		for (const auto &itemId : categoryItem->m_category->m_items) {
			if (auto item = categoryItem->findItem(itemId); item)
				states.push_back(resolveItemState(categoryItem, icategory, item, resourceType, true, manualDownload));
		}
		return CategoryItem::aggregateStates(states);
	}

public:
	State getGroupState(const QString &categoryId, const QString &groupId, ResourceType resourceType) const override
	{
		State state = State::Failed;
		syncCall([this, categoryId, groupId, resourceType, &state]() {
			if (auto categoryItem = getCategoryItem(categoryId); categoryItem) {
				auto icategory = getICategory(categoryId);
				auto group = categoryItem->findGroup(groupId);
				if (icategory && group)
					state = resolveGroupState(categoryItem, icategory, group, resourceType);
			}
		});
		return state;
	}
	State getItemState(const QString &categoryId, const QString &itemId, ResourceType resourceType) const override
	{
		State state = State::Failed;
		syncCall([this, categoryId, itemId, resourceType, &state]() {
			if (auto categoryItem = getCategoryItem(categoryId); categoryItem) {
				auto icategory = getICategory(categoryId);
				auto item = categoryItem->findItem(itemId);
				if (!icategory || !item) {
					state = State::Failed;
					return;
				}
				state = resolveItemState(categoryItem, icategory, item, resourceType);
			}
		});
		return state;
	}
	void mergeItemUrlAndHowSavesByType(ItemImplPtr itemImpl, std::list<UrlAndHowSave> urlAndHowSaves, ResourceType resourceType) const
	{
		for (const auto &urlAndHowSave : itemImpl->m_urlAndHowSaves)
			if (!matchesResourceType(resourceType, urlAndHowSave))
				urlAndHowSaves.push_back(urlAndHowSave);
		itemImpl->m_urlAndHowSaves = std::move(urlAndHowSaves);
	}

	void syncFindCategory(const QString &categoryId, std::function<void(ICategory *icategory, CategoryItemPtr categoryItem)> &&result) const
	{
		syncCall([this, categoryId, result]() { pls_invoke_safe(result, getICategory(categoryId), getCategoryItem(categoryId)); });
	}
	void asyncFindCategory(const QString &categoryId, std::function<void(ICategory *icategory, CategoryItemPtr categoryItem)> &&result) const
	{
		asyncCall([this, categoryId, result]() { pls_invoke_safe(result, getICategory(categoryId), getCategoryItem(categoryId)); });
	}

	void syncFindGroup(const QString &categoryId, const QString &groupId, std::function<void(ICategory *icategory, CategoryItemPtr categoryItem, Group group)> &&result) const
	{
		syncFindCategory(categoryId, [this, groupId, result](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (icategory && categoryItem) {
				pls_invoke_safe(result, icategory, categoryItem, categoryItem->findGroup(groupId));
			} else {
				pls_invoke_safe(result, icategory, categoryItem, nullptr);
			}
		});
	}
	void asyncFindGroup(const QString &categoryId, const QString &groupId, std::function<void(ICategory *icategory, CategoryItemPtr categoryItem, Group group)> &&result) const
	{
		asyncFindCategory(categoryId, [this, groupId, result](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (icategory && categoryItem) {
				pls_invoke_safe(result, icategory, categoryItem, categoryItem->findGroup(groupId));
			} else {
				pls_invoke_safe(result, icategory, categoryItem, nullptr);
			}
		});
	}

	Category getDefaultCategory(const QString &categoryId) const override
	{
		if (auto icategory = getICategory(categoryId); !icategory)
			return nullptr;
		else if (auto defaultJsonPath = icategory->defaultJsonPath(pls_ptr(this)); defaultJsonPath.isEmpty())
			return nullptr;
		else if (QJsonObject obj; readJson(obj, false, defaultJsonPath))
			return from(icategory, obj, categoryId);
		else
			return nullptr;
	}

	Category getCategory(const QString &categoryId) const override
	{
		CategoryItemPtr categoryItem = nullptr;
		syncCall(categoryItem, [this, categoryId]() { return getCategoryItem(categoryId); });
		return categoryItem ? categoryItem->category() : nullptr;
	}
	void getCategory(const QString &categoryId, std::function<void(Category category)> &&result) const override
	{
		asyncCall([this, categoryId, result]() {
			auto categoryItem = getCategoryItem(categoryId);
			pls_invoke_safe(result, categoryItem ? categoryItem->category() : nullptr);
		});
	}
	void getCategory(const QString &categoryId, QPointer<QObject> receiver, std::function<void(Category category)> &&result) const override
	{
		getCategory(categoryId, [this, categoryId, receiver, result](Category category) { pls_async_call(receiver, [category, result]() { pls_invoke_safe(result, category); }); });
	}

	void getGroups(bool async, const QString &categoryId, std::function<void(const std::list<Group> &groups)> &&result) const
	{
		auto findCategory = async ? &ResourceManager::asyncFindCategory : &ResourceManager::syncFindCategory;
		(this->*findCategory)(categoryId, [this, result](ICategory *icategory, CategoryItemPtr categoryItem) {
			std::list<Group> groups;
			if (icategory && categoryItem)
				groups = categoryItem->groups();
			pls_invoke_safe(result, groups);
		});
	}
	std::list<Group> getGroups(const QString &categoryId) const override
	{
		std::list<Group> result;
		getGroups(false, categoryId, [&result](const std::list<Group> &groups) { result = groups; });
		return result;
	}
	void getGroups(const QString &categoryId, std::function<void(const std::list<Group> &groups)> &&result) const override { getGroups(true, categoryId, std::move(result)); }
	void getGroups(const QString &categoryId, QPointer<QObject> receiver, std::function<void(const std::list<Group> &groups)> &&result) const override
	{
		getGroups(categoryId, [receiver, result](const std::list<Group> &groups) { pls_async_call(receiver, [groups, result]() { pls_invoke_safe(result, groups); }); });
	}

	void getItems(bool async, const QString &categoryId, std::function<void(const std::list<Item> &items)> &&result) const
	{
		auto findCategory = async ? &ResourceManager::asyncFindCategory : &ResourceManager::syncFindCategory;
		(this->*findCategory)(categoryId, [this, result](ICategory *icategory, CategoryItemPtr categoryItem) {
			std::list<Item> items;
			if (icategory && categoryItem)
				items = categoryItem->items();
			pls_invoke_safe(result, items);
		});
	}
	std::list<Item> getItems(const QString &categoryId) const override
	{
		std::list<Item> result;
		getItems(false, categoryId, [&result](const std::list<Item> &items) { result = items; });
		return result;
	}
	void getItems(const QString &categoryId, std::function<void(const std::list<Item> &items)> &&result) const override { getItems(true, categoryId, std::move(result)); }
	void getItems(const QString &categoryId, QPointer<QObject> receiver, std::function<void(const std::list<Item> &items)> &&result) const override
	{
		getItems(categoryId, [receiver, result](const std::list<Item> &items) { pls_async_call(receiver, [items, result]() { pls_invoke_safe(result, items); }); });
	}

	void getGroup(bool async, const QString &categoryId, const QString &groupId, std::function<void(Group group)> &&result) const
	{
		auto findGroup = async ? &ResourceManager::asyncFindGroup : &ResourceManager::syncFindGroup;
		(this->*findGroup)(categoryId, groupId, [result](ICategory *icategory, CategoryItemPtr categoryItem, Group group) {
			if (icategory && categoryItem && group) {
				pls_invoke_safe(result, group);
			} else {
				pls_invoke_safe(result, nullptr);
			}
		});
	}
	Group getGroup(const QString &categoryId, const QString &groupId) const override
	{
		Group result;
		getGroup(false, categoryId, groupId, [&result](Group group) { result = group; });
		return result;
	}
	void getGroup(const QString &categoryId, const QString &groupId, std::function<void(Group group)> &&result) const override { getGroup(true, categoryId, groupId, std::move(result)); }
	void getGroup(const QString &categoryId, const QString &groupId, QPointer<QObject> receiver, std::function<void(Group group)> &&result) const override
	{
		getGroup(categoryId, groupId, [receiver, result](Group group) { pls_async_call(receiver, [group, result]() { pls_invoke_safe(result, group); }); });
	}

	void getGroupItem(bool async, const QString &categoryId, const QString &groupId, const QString &itemId, std::function<void(Group group, Item item)> &&result) const
	{
		auto findGroup = async ? &ResourceManager::asyncFindGroup : &ResourceManager::syncFindGroup;
		(this->*findGroup)(categoryId, groupId, [this, itemId, result](ICategory *icategory, CategoryItemPtr categoryItem, Group group) {
			if (!icategory || !categoryItem || !group) {
				pls_invoke_safe(result, nullptr, nullptr);
			} else if (group->m_items.contains(itemId)) {
				pls_invoke_safe(result, group, categoryItem->findItem(itemId));
			} else {
				pls_invoke_safe(result, group, nullptr);
			}
		});
	}
	std::pair<Group, Item> getGroupItem(const QString &categoryId, const QString &groupId, const QString &itemId) const
	{
		std::pair<Group, Item> result{nullptr, nullptr};
		getGroupItem(false, categoryId, groupId, itemId, [&result](Group group, Item item) { result = {group, item}; });
		return result;
	}
	void getGroupItem(const QString &categoryId, const QString &groupId, const QString &itemId, std::function<void(Group group, Item item)> &&result) const override
	{
		getGroupItem(true, categoryId, groupId, itemId, std::move(result));
	}
	void getGroupItem(const QString &categoryId, const QString &groupId, const QString &itemId, QPointer<QObject> receiver, std::function<void(Group group, Item item)> &&result) const override
	{
		getGroupItem(categoryId, groupId, itemId, [receiver, result](Group group, Item item) { pls_async_call(receiver, [group, item, result]() { pls_invoke_safe(result, group, item); }); });
	}

	void getItem(bool async, const QString &categoryId, const QString &itemId, std::function<void(Item item)> &&result) const
	{
		auto findCategory = async ? &ResourceManager::asyncFindCategory : &ResourceManager::syncFindCategory;
		(this->*findCategory)(categoryId, [this, itemId, result](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (icategory && categoryItem) {
				pls_invoke_safe(result, categoryItem->findItem(itemId));
			} else {
				pls_invoke_safe(result, nullptr);
			}
		});
	}
	Item getItem(const QString &categoryId, const QString &itemId) const override
	{
		Item result = nullptr;
		getItem(false, categoryId, itemId, [&result](Item item) { result = item; });
		return result;
	}
	void getItem(const QString &categoryId, const QString &itemId, std::function<void(Item item)> &&result) const override { getItem(true, categoryId, itemId, std::move(result)); }
	void getItem(const QString &categoryId, const QString &itemId, QPointer<QObject> receiver, std::function<void(Item item)> &&result) const override
	{
		getItem(categoryId, itemId, [receiver, result](Item item) { pls_async_call(receiver, [item, result]() { pls_invoke_safe(result, item); }); });
	}

	void getGroup(bool async, const QString &categoryId, const UniqueId &uniqueId, std::function<void(Group group)> &&result) const
	{
		auto findCategory = async ? &ResourceManager::asyncFindCategory : &ResourceManager::syncFindCategory;
		(this->*findCategory)(categoryId, [this, uniqueId, result](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (icategory && categoryItem) {
				pls_invoke_safe(result, categoryItem->findGroup(uniqueId));
			} else {
				pls_invoke_safe(result, nullptr);
			}
		});
	}
	Group getGroup(const QString &categoryId, const UniqueId &uniqueId) const override
	{
		Group result;
		getGroup(false, categoryId, uniqueId, [&result](Group group) { result = group; });
		return result;
	}
	void getGroup(const QString &categoryId, const UniqueId &uniqueId, std::function<void(Group group)> &&result) const override { getGroup(true, categoryId, uniqueId, std::move(result)); }
	void getGroup(const QString &categoryId, const UniqueId &uniqueId, QPointer<QObject> receiver, std::function<void(Group group)> &&result) const override
	{
		getGroup(categoryId, uniqueId, [receiver, result](Group group) { pls_async_call(receiver, [group, result]() { pls_invoke_safe(result, group); }); });
	}

	void getItem(bool async, const QString &categoryId, const UniqueId &uniqueId, std::function<void(Item item)> &&result) const
	{
		auto findCategory = async ? &ResourceManager::asyncFindCategory : &ResourceManager::syncFindCategory;
		(this->*findCategory)(categoryId, [this, uniqueId, result](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (icategory && categoryItem) {
				pls_invoke_safe(result, categoryItem->findItem(uniqueId));
			} else {
				pls_invoke_safe(result, nullptr);
			}
		});
	}
	Item getItem(const QString &categoryId, const UniqueId &uniqueId) const override
	{
		Item result = nullptr;
		getItem(false, categoryId, uniqueId, [&result](Item item) { result = item; });
		return result;
	}
	void getItem(const QString &categoryId, const UniqueId &uniqueId, std::function<void(Item item)> &&result) const override { getItem(true, categoryId, uniqueId, std::move(result)); }
	void getItem(const QString &categoryId, const UniqueId &uniqueId, QPointer<QObject> receiver, std::function<void(Item item)> &&result) const override
	{
		getItem(categoryId, uniqueId, [receiver, result](Item item) { pls_async_call(receiver, [item, result]() { pls_invoke_safe(result, item); }); });
	}

	void checkCategory(bool async, const QString &categoryId, std::function<void(Category category, bool ok)> &&result) const
	{
		auto findCategory = async ? &ResourceManager::asyncFindCategory : &ResourceManager::syncFindCategory;
		(this->*findCategory)(categoryId, [this, result](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (icategory && categoryItem) {
				pls_invoke_safe(result, categoryItem->m_category, categoryItem->check(pls_ptr(this), icategory, false) == State::Ok);
			} else {
				pls_invoke_safe(result, nullptr, false);
			}
		});
	}
	std::pair<Category, bool> checkCategory(const QString &categoryId) const override
	{
		std::pair<Category, bool> result{nullptr, false};
		checkCategory(false, categoryId, [&result](Category category, bool ok) { result = {category, ok}; });
		return result;
	}
	void checkCategory(const QString &categoryId, std::function<void(Category category, bool ok)> &&result) const override { checkCategory(true, categoryId, std::move(result)); }
	void checkCategory(const QString &categoryId, QPointer<QObject> receiver, std::function<void(Category category, bool ok)> &&result) const override
	{
		checkCategory(categoryId, [receiver, result](Category category, bool ok) { pls_async_call(receiver, [category, ok, result]() { pls_invoke_safe(result, category, ok); }); });
	}

	void checkGroup(bool async, const QString &categoryId, const QString &groupId, std::function<void(Group group, bool ok)> &&result) const
	{
		auto findCategory = async ? &ResourceManager::asyncFindCategory : &ResourceManager::syncFindCategory;
		(this->*findCategory)(categoryId, [this, groupId, result](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (!icategory || !categoryItem) {
				pls_invoke_safe(result, nullptr, false);
			} else if (auto group = categoryItem->findGroup(groupId); group) {
				pls_invoke_safe(result, group, categoryItem->checkGroup(pls_ptr(this), icategory, group, false) == State::Ok);
			} else {
				pls_invoke_safe(result, nullptr, false);
			}
		});
	}
	std::pair<Group, bool> checkGroup(const QString &categoryId, const QString &groupId) const override
	{
		std::pair<Group, bool> result{nullptr, false};
		checkGroup(false, categoryId, groupId, [&result](Group group, bool ok) { result = {group, ok}; });
		return result;
	}
	void checkGroup(const QString &categoryId, const QString &groupId, std::function<void(Group group, bool ok)> &&result) const override
	{
		checkGroup(true, categoryId, groupId, std::move(result));
	}
	void checkGroup(const QString &categoryId, const QString &groupId, QPointer<QObject> receiver, std::function<void(Group group, bool ok)> &&result) const override
	{
		checkGroup(categoryId, groupId, [receiver, result](Group group, bool ok) { pls_async_call(receiver, [group, ok, result]() { pls_invoke_safe(result, group, ok); }); });
	}

	void checkItem(bool async, const QString &categoryId, const QString &itemId, ResourceType resourceType, std::function<void(Item item, bool ok)> &&result) const
	{
		auto findCategory = async ? &ResourceManager::asyncFindCategory : &ResourceManager::syncFindCategory;
		(this->*findCategory)(categoryId, [this, itemId, resourceType, result](const ICategory *icategory, CategoryItemPtr categoryItem) {
			if (!icategory || !categoryItem) {
				pls_invoke_safe(result, nullptr, false);
			} else if (auto item = categoryItem->findItem(itemId); item) {
				std::list<UrlAndHowSave> urlAndHowSaves;
				icategory->getItemDownloadUrlAndHowSaves(pls_ptr(this), urlAndHowSaves, item, resourceType);
				initUrlAndHowSaves(urlAndHowSaves, categoryItem, item);
				mergeItemUrlAndHowSavesByType(item, std::move(urlAndHowSaves), resourceType);
				pls_invoke_safe(result, item, categoryItem->checkItem(pls_ptr(this), icategory, item, false, resourceType) == State::Ok);
			} else {
				pls_invoke_safe(result, nullptr, false);
			}
		});
	}
	std::pair<Item, bool> checkItem(const QString &categoryId, const QString &itemId, ResourceType resourceType) const override
	{
		std::pair<Item, bool> result{nullptr, false};
		checkItem(false, categoryId, itemId, resourceType, [&result](Item item, bool ok) { result = {item, ok}; });
		return result;
	}
	void checkItem(const QString &categoryId, const QString &itemId, std::function<void(Item item, bool ok)> &&result, ResourceType resourceType) const override
	{
		checkItem(true, categoryId, itemId, resourceType, std::move(result));
	}
	void checkItem(const QString &categoryId, const QString &itemId, QPointer<QObject> receiver, std::function<void(Item item, bool ok)> &&result, ResourceType resourceType) const override
	{
		checkItem(categoryId, itemId, [receiver, result](Item item, bool ok) { pls_async_call(receiver, [item, ok, result]() { pls_invoke_safe(result, item, ok); }); }, resourceType);
	}

	// custom group/items
	GroupImplPtr addCustomGroup(ICategory *icategory, CategoryItemPtr categoryItem, const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs) const
	{
		auto groupImpl = std::make_shared<GroupImpl>(groupId, groupAttrs, true);
		groupImpl->m_customAttrs = groupCustomAttrs;
		groupImpl->m_category = categoryItem->m_category;

		qsizetype pos = -1;
		icategory->getCustomGroupExtras(pos, groupImpl->m_archive, pls_ptr(this), groupImpl);
		categoryItem->m_category->m_allGroups[groupId] = groupImpl;
		categoryItem->m_category->insertGroup(pos, groupId);
		groupImpl->m_uniqueId = icategory->getGroupUniqueId(pls_ptr(this), groupImpl).m_id;
		groupImpl->m_homeDir = icategory->getGroupHomeDir(pls_ptr(this), groupImpl);
		categoryItem->saveCustomGroups();
		return groupImpl;
	}
	std::pair<Group, Item> addCustomItem(const QString &categoryId, const QString &groupId, Item item) override { return addCustomItem(categoryId, groupId, QVariantHash(), QVariantHash(), item); }
	void addCustomItem(const QString &categoryId, const QString &groupId, Item item, std::function<void(Group group, Item item)> &&result) override
	{
		addCustomItem(categoryId, groupId, QVariantHash(), QVariantHash(), item, std::move(result));
	}
	void addCustomItem(const QString &categoryId, const QString &groupId, Item item, QPointer<QObject> receiver, std::function<void(Group group, Item item)> &&result) override
	{
		addCustomItem(categoryId, groupId, QVariantHash(), QVariantHash(), item, receiver, std::move(result));
	}

	void addCustomItem(bool async, const QString &categoryId, const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs, Item item,
			   std::function<void(Group group, Item item)> &&result)
	{
		auto findGroup = async ? &ResourceManager::asyncFindGroup : &ResourceManager::syncFindGroup;
		(this->*findGroup)(categoryId, groupId, [this, groupId, groupAttrs, groupCustomAttrs, item, result](ICategory *icategory, CategoryItemPtr categoryItem, Group group) {
			if (!icategory || !categoryItem || !categoryItem->m_category) {
				pls_invoke_safe(result, nullptr, nullptr);
				return;
			} else if (group && !group->m_custom) {
				pls_invoke_safe(result, nullptr, nullptr);
				return;
			} else if (!group) {
				group = addCustomGroup(icategory, categoryItem, groupId, groupAttrs, groupCustomAttrs);
			}

			qsizetype pos = -1;
			bool archive = false;
			icategory->getCustomItemExtras(pos, archive, pls_ptr(this), item);
			if (!item->m_archive && archive)
				item->m_archive = true;
			item->m_groups.append(group->m_groupId);
			group->insertItem(pos, item->id());

			categoryItem->saveCustomItems();
			categoryItem->saveCustomGroups();

			pls_invoke_safe(result, group, item);
		});
	}
	std::pair<Group, Item> addCustomItem(const QString &categoryId, const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs, Item item) override
	{
		std::pair<Group, Item> result;
		addCustomItem(false, categoryId, groupId, groupAttrs, groupCustomAttrs, item, [&result](Group group, Item item) { result = {group, item}; });
		return result;
	}
	void addCustomItem(const QString &categoryId, const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs, Item item,
			   std::function<void(Group group, Item item)> &&result) override
	{
		addCustomItem(true, categoryId, groupId, groupAttrs, groupCustomAttrs, item, std::move(result));
	}
	void addCustomItem(const QString &categoryId, const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs, Item item, QPointer<QObject> receiver,
			   std::function<void(Group group, Item item)> &&result) override
	{
		addCustomItem(categoryId, groupId, groupAttrs, groupCustomAttrs, item,
			      [receiver, result](Group group, Item item) { pls_async_call(receiver, [group, item, result]() { pls_invoke_safe(result, group, item); }); });
	}
	std::pair<Group, Item> addCustomItem(const QString &categoryId, const QString &groupId, const QString &itemId, const QVariantHash &itemAttrs, const QVariantHash &itemCustomAttrs) override
	{
		return addCustomItem(categoryId, groupId, QVariantHash(), QVariantHash(), itemId, itemAttrs, itemCustomAttrs);
	}
	void addCustomItem(const QString &categoryId, const QString &groupId, const QString &itemId, const QVariantHash &itemAttrs, const QVariantHash &itemCustomAttrs,
			   std::function<void(Group group, Item item)> &&result) override
	{
		addCustomItem(categoryId, groupId, QVariantHash(), QVariantHash(), itemId, itemAttrs, itemCustomAttrs, std::move(result));
	}
	void addCustomItem(const QString &categoryId, const QString &groupId, const QString &itemId, const QVariantHash &itemAttrs, const QVariantHash &itemCustomAttrs, QPointer<QObject> receiver,
			   std::function<void(Group group, Item item)> &&result) override
	{
		addCustomItem(categoryId, groupId, itemId, itemAttrs, itemCustomAttrs,
			      [receiver, result](Group group, Item item) { pls_async_call(receiver, [group, item, result]() { pls_invoke_safe(result, group, item); }); });
	}
	void addCustomItem(bool async, const QString &categoryId, const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs, const QString &itemId,
			   const QVariantHash &itemAttrs, const QVariantHash &itemCustomAttrs, std::function<void(Group group, Item item)> &&result)
	{
		auto findGroup = async ? &ResourceManager::asyncFindGroup : &ResourceManager::syncFindGroup;
		(this->*findGroup)(categoryId, groupId,
				   [this, groupId, groupAttrs, groupCustomAttrs, itemId, itemAttrs, itemCustomAttrs, result](ICategory *icategory, CategoryItemPtr categoryItem, Group group) {
					   if (!icategory || !categoryItem || !categoryItem->m_category) {
						   pls_invoke_safe(result, nullptr, nullptr);
						   return;
					   } else if (group && !group->m_custom) {
						   pls_invoke_safe(result, nullptr, nullptr);
						   return;
					   } else if (!group) {
						   group = addCustomGroup(icategory, categoryItem, groupId, groupAttrs, groupCustomAttrs);
					   }

					   auto item = std::make_shared<ItemImpl>(0, itemId, itemAttrs, true);
					   item->m_customAttrs = itemCustomAttrs;
					   item->m_category = categoryItem->m_category;

					   qsizetype pos = -1;
					   icategory->getCustomItemExtras(pos, item->m_archive, pls_ptr(this), item);
					   categoryItem->m_category->m_allItems[itemId] = item;
					   item->m_groups.append(group->m_groupId);
					   group->insertItem(pos, itemId);
					   item->m_uniqueId = icategory->getItemUniqueId(this, item).m_id;
					   item->m_homeDir = icategory->getItemHomeDir(this, item);

					   categoryItem->saveCustomItems();
					   categoryItem->saveCustomGroups();

					   pls_invoke_safe(result, group, item);
				   });
	}
	std::pair<Group, Item> addCustomItem(const QString &categoryId, const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs, const QString &itemId,
					     const QVariantHash &itemAttrs, const QVariantHash &itemCustomAttrs) override
	{
		std::pair<Group, Item> result;
		addCustomItem(false, categoryId, groupId, groupAttrs, groupCustomAttrs, itemId, itemAttrs, itemCustomAttrs, [&result](Group group, Item item) { result = {group, item}; });
		return result;
	}
	void addCustomItem(const QString &categoryId, const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs, const QString &itemId,
			   const QVariantHash &itemAttrs, const QVariantHash &itemCustomAttrs, std::function<void(Group group, Item item)> &&result) override
	{
		addCustomItem(true, categoryId, groupId, groupAttrs, groupCustomAttrs, itemId, itemAttrs, itemCustomAttrs, std::move(result));
	}
	void addCustomItem(const QString &categoryId, const QString &groupId, const QVariantHash &groupAttrs, const QVariantHash &groupCustomAttrs, const QString &itemId,
			   const QVariantHash &itemAttrs, const QVariantHash &itemCustomAttrs, QPointer<QObject> receiver, std::function<void(Group group, Item item)> &&result) override
	{
		addCustomItem(categoryId, groupId, groupAttrs, groupCustomAttrs, itemId, itemAttrs, itemCustomAttrs,
			      [receiver, result](Group group, Item item) { pls_async_call(receiver, [group, item, result]() { pls_invoke_safe(result, group, item); }); });
	}
	void removeCustomItems(const QString &categoryId, const QString &groupId, bool async = true) override
	{
		auto findCategory = async ? &ResourceManager::asyncFindCategory : &ResourceManager::syncFindCategory;
		(this->*findCategory)(categoryId, [this, groupId](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (!icategory || !categoryItem || !categoryItem->m_category) {
				return;
			} else if (auto groupImpl = categoryItem->findGroup(groupId); groupImpl && groupImpl->m_custom) {
				for (auto itemId : groupImpl->m_items) {
					if (auto itemImpl = categoryItem->m_category->findItem(itemId); itemImpl) {
						itemImpl->m_groups.removeOne(groupImpl->m_groupId);
						if (itemImpl->m_groups.isEmpty()) {
							categoryItem->m_category->m_allItems.erase(itemId);
							categoryItem->removeUsedItem(itemId);
						}
					}
				}

				groupImpl->m_items.clear();

				categoryItem->saveCustomItems();
				categoryItem->saveCustomGroups();
			}
		});
	}
	void removeCustomItem(const QString &categoryId, const QString &groupId, const QString &itemId, bool async = true) override
	{
		auto findGroup = async ? &ResourceManager::asyncFindGroup : &ResourceManager::syncFindGroup;
		(this->*findGroup)(categoryId, groupId, [this, groupId, itemId](ICategory *icategory, CategoryItemPtr categoryItem, Group group) {
			if (!icategory || !categoryItem || !categoryItem->m_category || !group || !group->m_items.contains(itemId)) {
				return;
			} else if (auto itemImpl = categoryItem->findItem(itemId); itemImpl) {
				group->m_items.removeOne(itemId);
				itemImpl->m_groups.removeOne(group->m_groupId);
				if (itemImpl->m_groups.isEmpty()) {
					categoryItem->m_category->m_allItems.erase(itemId);
					categoryItem->removeUsedItem(itemId);
				}

				categoryItem->saveCustomItems();
				categoryItem->saveCustomGroups();
			}
		});
	}
	void removeCustomItem(const QString &categoryId, const QString &itemId, bool async = true) override
	{
		auto findCategory = async ? &ResourceManager::asyncFindCategory : &ResourceManager::syncFindCategory;
		(this->*findCategory)(categoryId, [this, itemId](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (!icategory || !categoryItem || !categoryItem->m_category) {
				return;
			} else if (auto itemImpl = categoryItem->findItem(itemId); itemImpl && itemImpl->m_custom) {
				categoryItem->m_category->m_allItems.erase(itemId);
				categoryItem->removeUsedItem(itemId);
				for (const auto &groupId : itemImpl->m_groups)
					if (auto groupImpl = categoryItem->m_category->findGroup(groupId); groupImpl)
						groupImpl->m_items.removeOne(itemId);

				categoryItem->saveCustomItems();
				categoryItem->saveCustomGroups();
			}
		});
	}

	// recent items
	void useItem(const QString &categoryId, const QString &group, Item item, bool async = true) override
	{
		auto findCategory = async ? &ResourceManager::asyncFindCategory : &ResourceManager::syncFindCategory;
		(this->*findCategory)(categoryId, [this, group, item](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (icategory && categoryItem) {
				categoryItem->useItem(group, item, icategory->useMaxCount(this));
			}
		});
	}
	std::list<Item> getUsedItems(const QString &categoryId, const QString &group) const override
	{
		std::list<Item> result;
		syncFindCategory(categoryId, [group, &result](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (icategory && categoryItem) {
				result = categoryItem->usedItems(group);
			}
		});
		return result;
	}
	void getUsedItems(const QString &categoryId, const QString &group, std::function<void(const std::list<Item> &items)> &&result) const override
	{
		asyncFindCategory(categoryId, [group, result](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (icategory && categoryItem) {
				pls_invoke_safe(result, categoryItem->usedItems(group));
			}
		});
	}
	void getUsedItems(const QString &categoryId, const QString &group, QPointer<QObject> receiver, std::function<void(const std::list<Item> &items)> &&result) const override
	{
		getUsedItems(categoryId, group, [receiver, result](const std::list<Item> &items) { pls_async_call(receiver, [items, result]() { pls_invoke_safe(result, items); }); });
	}
	void listenUsedItems(const QString &categoryId, const QString &group, std::function<void(const QString &group, const std::list<Item> &items)> &&result) const override {}
	void removeUsedItem(const QString &categoryId, const QString &group, Item item, bool async = true) override
	{
		auto findCategory = async ? &ResourceManager::asyncFindCategory : &ResourceManager::syncFindCategory;
		(this->*findCategory)(categoryId, [group, item](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (icategory && categoryItem) {
				categoryItem->removeUsedItem(group, item);
			}
		});
	}
	void removeAllUsedItems(const QString &categoryId, const QString &group, bool async = true) override
	{
		auto findCategory = async ? &ResourceManager::asyncFindCategory : &ResourceManager::syncFindCategory;
		(this->*findCategory)(categoryId, [group](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (icategory && categoryItem) {
				categoryItem->removeUsedItems(group);
			}
		});
	}
	void removeAllUsedItems(const QString &categoryId, bool async = true) override
	{
		auto findCategory = async ? &ResourceManager::asyncFindCategory : &ResourceManager::syncFindCategory;
		(this->*findCategory)(categoryId, [](ICategory *icategory, CategoryItemPtr categoryItem) {
			if (icategory && categoryItem) {
				categoryItem->removeUsedItems();
			}
		});
	}

private:
	void finishStateWaiters(std::map<QString, std::list<std::function<void(State)>>> &waitersMap, const QString &key, State state)
	{
		auto iter = waitersMap.find(key);
		if (iter == waitersMap.end())
			return;

		auto waiters = std::move(iter->second);
		waitersMap.erase(iter);
		for (const auto &waiter : waiters)
			pls_invoke_safe(waiter, state);
	}
	void finishCategoryItemDotJson(const QString &fileName, State state) { finishStateWaiters(m_categoryItemDotJsonWaiters, fileName, state); }
	template<typename ResultCb> void downloadCategoryDotJson(ResultCb resultCb)
	{
		if (!hasCategoryItems()) {
			QJsonArray categories;
			dynamicAddCategoryItem(categories);
			for (const auto &value : categories) {
				auto item = std::make_shared<CategoryItem>(value.toObject());
				if (auto category = getICategory(item->m_categoryId)) {
					item->m_needSaveUsedItems = category->needSaveUsedItems(this);
					addCategoryItem(item);
				}
			}
			for (const auto &[id, category] : m_icategories) {
				if (getCategoryItem(id))
					continue;
				QJsonObject manifest;
				const auto path = category->defaultJsonPath(this);
				const bool loadedManifest = QFileInfo::exists(path) && readJson(manifest, false, path);
				auto item = std::make_shared<CategoryItem>(QJsonObject{{QStringLiteral("categoryId"), id}});
				item->m_needSaveUsedItems = category->needSaveUsedItems(this);
				auto contents = from(category, manifest, id);
				if (!contents)
					continue;
				item->setCategory(this, category, contents);
				addCategoryItem(item);
				if (loadedManifest)
					category->jsonLoaded(this, contents);
			}
		}
		const bool available = hasCategoryItems();
		setState(CATEGORY_DOT_JSON, available ? State::Ok : State::Failed);
		resultCb(available);
	}
	template<typename ResultCb> void downloadCategoryItemDotJson(CategoryItemPtr categoryItem, ICategory *icategory, ResultCb resultCb)
	{
		QString fileName = categoryItem->m_categoryId + QStringLiteral(".json");
		m_categoryItemDotJsonWaiters[fileName].emplace_back(resultCb);
		if (categoryItem->isLoaded()) {
			setState(fileName, State::Ok);
			finishCategoryItemDotJson(fileName, State::Ok);
			return;
		}

		if (startDownload(fileName)) {
			PLS_INFO(LIBRESOURCE_MODULE, "downloading %s", fileName.toUtf8().constData());

			icategory->jsonDownloadStarted(this, categoryItem->m_categoryId);

			UrlAndHowSave urlAndHowSave;
			if (auto defaultJsonPath = icategory->defaultJsonPath(this); !defaultJsonPath.isEmpty())
				urlAndHowSave.defaultFilePath(defaultJsonPath);

			getDownloader()->download(urlAndHowSave //
							  .keyPrefix(QStringLiteral("libresource/resources/") + categoryItem->m_categoryId + '/')
							  .names({fileName})
							  .url(categoryItem->m_resourceUrl)
							  .forceDownload(true)
							  .saveDir(rsm::getAppDataPath(categoryItem->m_categoryId))
							  .fileName(fileName)
							  .encryptJson(true),
						  [this, icategory, categoryItem, fileName](const DownloadResult &result) {
							  asyncCall([this, icategory, categoryItem, fileName, result]() {
								  auto ok = result.isOk();
								  PLS_LOG(ok ? PLS_LOG_INFO : PLS_LOG_ERROR, LIBRESOURCE_MODULE, "download categoryId json %s %s",
									    fileName.toUtf8().constData(), ok ? "ok" : "failed");
								  icategory->jsonDownloaded(this, result);
								  if (!result.hasFilePath()) {
									  setState(fileName, State::Failed);
									  PLS_LOG(PLS_LOG_ERROR, LIBRESOURCE_MODULE, "categoryId json %s not found", fileName.toUtf8().constData());
									  finishCategoryItemDotJson(fileName, State::Failed);
									  return;
								  }
								  PLS_INFO(LIBRESOURCE_MODULE, "load %s", fileName.toUtf8().constData());
								  if (QJsonObject obj; loadCategoryItemDotJson(obj, result, fileName)) {
									  PLS_INFO(LIBRESOURCE_MODULE, "load %s ok", fileName.toUtf8().constData());
									  auto category = from(icategory, obj, categoryItem->m_categoryId);
									  if (!category) {
										  PLS_LOG(PLS_LOG_ERROR, LIBRESOURCE_MODULE, "categoryId json %s contains an invalid resource id", fileName.toUtf8().constData());
										  setState(fileName, State::Failed);
										  finishCategoryItemDotJson(fileName, State::Failed);
										  return;
									  }
									  categoryItem->setCategory(this, icategory, category);
									  setState(fileName, State::Ok);
									  icategory->jsonLoaded(this, category);
									  finishCategoryItemDotJson(fileName, State::Ok);
								  } else {
									  PLS_LOG(PLS_LOG_ERROR, LIBRESOURCE_MODULE, "load categoryId json %s failed", fileName.toUtf8().constData());
									  setState(fileName, State::Failed);
									  finishCategoryItemDotJson(fileName, State::Failed);
								  }
							  });
						  });
		}
	}

	template<typename ResultCb> void downloadCategoryItem(const QString &categoryId, ICategory *icategory, bool manualDownload, ResourceType resourceType, ResultCb resultCb)
	{
		if (auto categoryItem = pls_get_value(m_categoryItems, categoryId, nullptr); categoryItem) {
			downloadCategoryItem(categoryItem, icategory, manualDownload, resourceType, resultCb);
		} else {
			resultCb(State::Failed);
		}
	}
	template<typename ResultCb>
	void downloadCategoryItem(CategoryItemPtr categoryItem, ICategory *icategory, bool manualDownload, ResourceType resourceType, ResultCb resultCb,
				  std::shared_ptr<DownloadAllContext> dac = nullptr)
	{
		auto key = categoryItem->m_categoryId + resourceTypeKey(resourceType);
		if (startDownload(key, resultCb, State::Failed)) {
			setResourceOperationState(categoryItem->m_categoryId, resourceType, State::Downloading);
			downloadCategoryItemDotJson(categoryItem, icategory, [this, icategory, categoryItem, manualDownload, resourceType, resultCb, dac](State state) { //
				if (dac) {
					dac->remove(categoryItem->m_categoryId);
				}

				if (state != State::Ok) {
					setResourceOperationState(categoryItem->m_categoryId, resourceType, state);
					setState(categoryItem->m_categoryId, state);
					resultCb(state);
					// -- ai generated begin
					icategory->allDownload(this, resourceType, false);
					icategory->allDownload(this, resourceType, state);
					// -- ai generated end
					return;
				}

				PLS_INFO(LIBRESOURCE_MODULE, "downloading category [%s]'s groups and items", categoryItem->m_categoryIdUtf8.constData());
				auto context = DownloadingContext::create(categoryItem->m_category, resourceType,
									  [this, categoryItem, icategory, manualDownload, resourceType, resultCb](State state, const std::list<DownloadResult> &) {
										  auto ok1 = state == State::Ok;
										  PLS_LOG(ok1 ? PLS_LOG_INFO : PLS_LOG_ERROR, LIBRESOURCE_MODULE, "category [%s] downloaded %s",
											    categoryItem->m_categoryIdUtf8.constData(),
											    ok1 ? "ok" : ((state == State::PartialFailed) ? "partial failed" : "failed"));
						  setResourceOperationState(categoryItem->m_categoryId, resourceType, state);
						  for (const auto atomicType : kAtomicResourceTypes)
							  if (contains(resourceType, atomicType))
								  setResourceOperationState(categoryItem->m_categoryId, atomicType,
											    resolveCategoryState(categoryItem, icategory, atomicType, manualDownload));
										  setState(categoryItem->m_categoryId, state);
										  icategory->allDownload(this, resourceType, ok1);
										  icategory->allDownload(this, resourceType, state);
										  resultCb(state);
										  DownloadingContext::removeCategoryAll(categoryItem->m_categoryId, resourceType, state);
									  });
				pls_for_each(categoryItem->m_category->m_groups, [this, categoryItem, icategory, manualDownload, resourceType, context](const auto &groupId) {
					downloadCategoryItemGroup(categoryItem, icategory, groupId, manualDownload, resourceType,
								  [context, groupId](State state) { context->removeGroup(groupId, state); });
				});
				pls_for_each(categoryItem->m_category->m_items, [this, categoryItem, icategory, manualDownload, resourceType, context](const auto &itemId) {
					downloadCategoryItemItem(categoryItem, icategory, itemId, manualDownload, resourceType, [context, itemId](State state) { context->removeItem(itemId, state); });
				});
			});
		} else if (dac) {
			dac->remove(categoryItem->m_categoryId);
		}
	}
	static std::list<UrlAndHowSave> getUrlAndHowSavesToDownload(const std::list<UrlAndHowSave> &urlAndHowSaves, ResourceType resourceType)
	{
		auto result = urlAndHowSaves;
		result.remove_if([resourceType](const auto &urlAndHowSave) {
			if (!matchesResourceType(resourceType, urlAndHowSave))
				return true;
			return !urlAndHowSave.savedFilePath().isEmpty();
		});
		if (result.empty()) {
			result = urlAndHowSaves;
			result.remove_if([resourceType](const auto &urlAndHowSave) { return !matchesResourceType(resourceType, urlAndHowSave); });
		}
		return result;
	}
	static std::list<DownloadResult> mergeCachedDownloadResults(const std::list<UrlAndHowSave> &urlAndHowSaves, const std::list<DownloadResult> &results, ResourceType resourceType)
	{
		std::list<DownloadResult> mergedResults;
		for (const auto &result : results) {
			if (matchesResourceType(resourceType, result.m_urlAndHowSave))
				mergedResults.emplace_back(result);
		}
		for (const auto &urlAndHowSave : urlAndHowSaves) {
			if (!matchesResourceType(resourceType, urlAndHowSave) || urlAndHowSave.savedFilePath().isEmpty())
				continue;
			if (std::none_of(mergedResults.begin(), mergedResults.end(), [&urlAndHowSave](const auto &result) { return result.m_urlAndHowSave.m_impl == urlAndHowSave.m_impl; }))
				mergedResults.emplace_back(urlAndHowSave, State::Ok, PathFrom::UseCache, urlAndHowSave.needDecompress());
		}
		return mergedResults;
	}
	template<typename ResultCb>
	void downloadCategoryItemGroup(CategoryItemPtr categoryItem, ICategory *icategory, const QString &groupId, bool manualDownload, ResourceType resourceType, ResultCb resultCb)
	{
		if (auto group = categoryItem->findGroup(groupId); group) {
			downloadCategoryItemGroup(categoryItem, icategory, group, manualDownload, resourceType, resultCb);
		} else {
			resultCb(State::Failed);
		}
	}
	template<typename ResultCb>
	void downloadCategoryItemGroup(CategoryItemPtr categoryItem, ICategory *icategory, GroupImplPtr groupImpl, bool manualDownload, ResourceType resourceType, ResultCb resultCb)
	{
		auto key = categoryItem->m_categoryId + '/' + groupImpl->m_groupId + resourceTypeKey(resourceType);

		if (!icategory->groupNeedDownload(this, groupImpl)) {
			PLS_INFO(LIBRESOURCE_MODULE, "category [%s] group [%s] does not need to be downloaded", categoryItem->m_categoryIdUtf8.constData(), groupImpl->m_groupIdUtf8.constData());
			setState(key, State::Initialized);
			resultCb(State::Ok);
			return;
		} else if (!manualDownload && icategory->groupManualDownload(this, groupImpl)) {
			PLS_INFO(LIBRESOURCE_MODULE, "category [%s] group [%s] need to be downloaded manually", categoryItem->m_categoryIdUtf8.constData(), groupImpl->m_groupIdUtf8.constData());
			setState(key, State::Failed);
			resultCb(State::Failed);
			return;
		}

		if (!startDownloadAndWait(key, resultCb))
			return;

		const auto resourceTypeText = pls_enum_2_string(resourceType);
		PLS_INFO(LIBRESOURCE_MODULE, "downloading category [%s] group [%s], resource type [%s]", categoryItem->m_categoryIdUtf8.constData(), groupImpl->m_groupIdUtf8.constData(),
			 resourceTypeText.constData());

		auto context = DownloadingContext::create(groupImpl, resourceType, [this, icategory, key, groupImpl, resourceType, resultCb](State state, const std::list<DownloadResult> &results) {
			auto ok = state == State::Ok;
			setState(key, state);
			icategory->groupDownloaded(this, groupImpl, ok, results);
			icategory->groupDownloaded(this, groupImpl, state, results);
			finishDownloadWaiters(key, state);
			resultCb(state);
			DownloadingContext::removeGroupAll(groupImpl->m_groupId, resourceType, state, results);
		});
		std::list<UrlAndHowSave> urlAndHowSaves;
		icategory->getGroupDownloadUrlAndHowSaves(this, urlAndHowSaves, groupImpl);
		initUrlAndHowSaves(urlAndHowSaves, categoryItem, groupImpl);
		groupImpl->m_urlAndHowSaves = urlAndHowSaves;

		pls_for_each(groupImpl->m_items, [this, categoryItem, icategory, manualDownload, resourceType, context](const auto &itemId) {
			downloadCategoryItemItem(categoryItem, icategory, itemId, manualDownload, resourceType, [context, itemId](State state) { context->removeItem(itemId, state); });
		});

		if (groupImpl->m_urlAndHowSaves.empty()) {
			context->removeGroup(groupImpl->m_groupId, State::Ok, {});
			return;
		}

		if (categoryItem->checkGroup(this, icategory, groupImpl, true, resourceType) == State::Ok) {
			auto cachedResults = mergeCachedDownloadResults(groupImpl->m_urlAndHowSaves, {}, resourceType);
			context->removeGroup(groupImpl->m_groupId, State::Ok, cachedResults);
			return;
		}

		auto urlAndHowSavesToDownload = getUrlAndHowSavesToDownload(groupImpl->m_urlAndHowSaves, resourceType);

		getDownloader()->download(urlAndHowSavesToDownload, [this, categoryItem, groupImpl, resourceType, context](const std::list<DownloadResult> &results) {
			asyncCall([categoryItem, groupImpl, resourceType, results, context]() {
				auto allResults = mergeCachedDownloadResults(groupImpl->m_urlAndHowSaves, results, resourceType);
				auto state = categoryItem->endDownloadGroup(groupImpl, resourceType, allResults);
				context->removeGroup(groupImpl->m_groupId, state, allResults);
			});
		});
	}
	template<typename ResultCb>
	void downloadCategoryItemItem(CategoryItemPtr categoryItem, ICategory *icategory, const QString &itemId, bool manualDownload, ResourceType resourceType, ResultCb resultCb)
	{
		if (auto item = categoryItem->findItem(itemId); item) {
			downloadCategoryItemItem(categoryItem, icategory, item, manualDownload, resourceType, resultCb);
		} else {
			resultCb(State::Failed);
		}
	}
	template<typename ResultCb>
	void downloadCategoryItemItem(CategoryItemPtr categoryItem, ICategory *icategory, ItemImplPtr itemImpl, bool manualDownload, ResourceType resourceType, ResultCb resultCb)
	{
		auto key = categoryItem->m_categoryId + '/' + itemImpl->m_itemId + resourceTypeKey(resourceType);
		if (!isValidResourceTypeFlags(resourceType)) {
			setState(key, State::Failed);
			resultCb(State::Failed);
			return;
		}

		if (!icategory->itemFilterServiceList(this, itemImpl)) {
			PLS_INFO(LIBRESOURCE_MODULE, "category [%s] item [%s] does not need to be downloaded because prism is not included in the service list.",
				 categoryItem->m_categoryIdUtf8.constData(), itemImpl->m_itemIdUtf8.constData());
			setState(key, State::Initialized);
			resultCb(State::Ok);
			return;
		} else if (!icategory->itemNeedDownload(this, itemImpl)) {
			PLS_INFO(LIBRESOURCE_MODULE, "category [%s] item [%s] does not need to be downloaded", categoryItem->m_categoryIdUtf8.constData(), itemImpl->m_itemIdUtf8.constData());
			setState(key, State::Initialized);
			resultCb(State::Ok);
			return;
		} else if (!manualDownload && icategory->itemManualDownload(this, itemImpl)) {
			PLS_INFO(LIBRESOURCE_MODULE, "category [%s] item [%s] need to be downloaded manually", categoryItem->m_categoryIdUtf8.constData(), itemImpl->m_itemIdUtf8.constData());
			setState(key, State::Failed);
			resultCb(State::Failed);
			return;
		}

		const auto itemOperationKey = categoryItem->m_categoryId + '/' + itemImpl->m_itemId;
		if (auto active = m_activeItemDownloads.find(itemOperationKey); active != m_activeItemDownloads.end()) {
			if (active->second == key) {
				m_downloadWaiters[key].emplace_back(std::move(resultCb));
			} else {
				m_pendingItemDownloads[itemOperationKey].emplace_back([this, categoryItem, icategory, itemImpl, manualDownload, resourceType, resultCb]() mutable {
					downloadCategoryItemItem(categoryItem, icategory, itemImpl, manualDownload, resourceType, std::move(resultCb));
				});
			}
			return;
		}
		if (!startDownloadAndWait(key, resultCb))
			return;
		m_activeItemDownloads[itemOperationKey] = key;
		setResourceOperationState(itemOperationKey, resourceType, State::Downloading);

		const auto resourceTypeText = pls_enum_2_string(resourceType);
		PLS_INFO(LIBRESOURCE_MODULE, "downloading category [%s] item [%s], resource type [%s]", categoryItem->m_categoryIdUtf8.constData(), itemImpl->m_itemIdUtf8.constData(),
			 resourceTypeText.constData());

		auto context = DownloadingContext::create(itemImpl, resourceType, [this, icategory, categoryItem, key, itemImpl, resourceType, itemOperationKey, resultCb](State state, const std::list<DownloadResult> &results) mutable {
			const bool onlyCachedResults = !results.empty() && std::all_of(results.begin(), results.end(), [](const DownloadResult &result) {
					return result.m_pathFrom == PathFrom::UseCache;
				});
			if (state == State::Ok && !onlyCachedResults && !icategory->checkItem(this, itemImpl, resourceType)) {
				PLS_WARN(LIBRESOURCE_MODULE, "downloaded category [%s] item [%s] failed content validation", categoryItem->m_categoryIdUtf8.constData(),
					 itemImpl->m_itemIdUtf8.constData());
				state = State::Failed;
				categoryItem->setItemResourceState(itemImpl, resourceType, state);
			}
			auto ok = state == State::Ok;
			// Keep the item occupied while completion callbacks run; reentrant requests must queue.
			m_activeItemDownloads[itemOperationKey].clear();
			setState(key, state);
			setResourceOperationState(itemOperationKey, resourceType, state);
			icategory->itemDownloaded(this, itemImpl, resourceType, state, results);
			finishDownloadWaiters(key, state);
			resultCb(state);
			DownloadingContext::removeItemAll(itemImpl->m_itemId, resourceType, state, results);
			m_activeItemDownloads.erase(itemOperationKey);
			startPendingItemDownloads(itemOperationKey);
		});
		std::list<UrlAndHowSave> urlAndHowSaves;
		icategory->getItemDownloadUrlAndHowSaves(this, urlAndHowSaves, itemImpl, resourceType);
		initUrlAndHowSaves(urlAndHowSaves, categoryItem, itemImpl);
		for (const auto atomicType : kAtomicResourceTypes) {
			if (!contains(resourceType, atomicType) || !hasNewResourceType(atomicType) ||
			    std::any_of(urlAndHowSaves.begin(), urlAndHowSaves.end(), [atomicType](const auto &urlAndHowSave) { return urlAndHowSave.resourceType() == atomicType; }))
				continue;
			urlAndHowSaves.push_back(UrlAndHowSave()
						 .names({QStringLiteral("missingResourceType-%1").arg(static_cast<quint32>(atomicType))})
						 .resourceType(atomicType)
						 .emptyUrlState(State::Failed));
		}
		const bool hasRequestedType = !urlAndHowSaves.empty();
		if (!CategoryItem::hasRequestedResourceTypes(urlAndHowSaves, resourceType)) {
			categoryItem->setItemResourceState(itemImpl, resourceType, State::Failed);
			context->removeItem(itemImpl->m_itemId, State::Failed, {});
			return;
		}
		const auto requestUrlAndHowSaves = urlAndHowSaves;
		mergeItemUrlAndHowSavesByType(itemImpl, std::move(urlAndHowSaves), resourceType);
		if (!hasRequestedType) {
			context->removeItem(itemImpl->m_itemId, State::Ok, {});
			return;
		}

		if (categoryItem->checkItem(this, icategory, itemImpl, true, resourceType, &requestUrlAndHowSaves) == State::Ok) {
			auto cachedResults = mergeCachedDownloadResults(requestUrlAndHowSaves, {}, resourceType);
			context->removeItem(itemImpl->m_itemId, State::Ok, cachedResults);
			return;
		}
		categoryItem->beginDownloadItem(itemImpl, resourceType);
		icategory->itemDownloadStarted(this, itemImpl, resourceType);

		auto urlAndHowSavesToDownload = getUrlAndHowSavesToDownload(requestUrlAndHowSaves, resourceType);

		getDownloader()->download(urlAndHowSavesToDownload, [this, icategory, categoryItem, itemImpl, resourceType, requestUrlAndHowSaves, context](const std::list<DownloadResult> &results) {
			asyncCall([this, icategory, categoryItem, itemImpl, resourceType, requestUrlAndHowSaves, results, context]() {
				auto allResults = mergeCachedDownloadResults(requestUrlAndHowSaves, results, resourceType);
				auto state = categoryItem->endDownloadItem(itemImpl, resourceType, allResults, requestUrlAndHowSaves);
				context->removeItem(itemImpl->m_itemId, state, allResults);
			});
		});
	}

	CategoryImplPtr from(ICategory *icategory, const QJsonObject &obj, const QString &categoryId) const
	{
		if (!detail::isSafeResourceId(categoryId))
			return {};

		auto category = std::make_shared<CategoryImpl>(obj[QStringLiteral("version")].toInt(), categoryId, obj, icategory->getLessGroup(pls_ptr(this)), icategory->getLessItem(pls_ptr(this)));
		parseGroups(icategory, category, obj[QStringLiteral("group")].toArray());
		parseItems(icategory, category, obj[QStringLiteral("items")].toArray());
		return category;
	}
	void parseGroups(ICategory *icategory, CategoryImplPtr category, const QJsonArray &groups) const
	{
		for (auto gv : groups) {
			auto go = gv.toObject();
			auto groupId = go[QStringLiteral("groupId")].toString();
			if (!detail::isSafeResourceId(groupId)) {
				const auto groupIdUtf8 = groupId.toUtf8();
				PLS_WARN(LIBRESOURCE_MODULE, "category [%s] skip invalid group id [%s]", category->m_categoryIdUtf8.constData(), groupIdUtf8.constData());
				continue;
			}
			auto items = go.take(QStringLiteral("items")).toArray();
			auto group = std::make_shared<GroupImpl>(groupId, go.toVariantHash());
			if (!icategory->groupNeedLoad(pls_ptr(this), group)) {
				PLS_INFO(LIBRESOURCE_MODULE, "category [%s] group [%s] does not need to be loaded", category->m_categoryIdUtf8.constData(), groupId.toUtf8().constData());
				continue;
			}

			category->m_groups.append(groupId);
			group->m_category = category;
			category->m_allGroups[groupId] = group;
			group->m_uniqueId = icategory->getGroupUniqueId(pls_ptr(this), group).m_id;
			group->m_homeDir = icategory->getGroupHomeDir(pls_ptr(this), group);

			for (auto iv : items) {
				auto io = iv.toObject();
				auto itemId = io[QStringLiteral("itemId")].toString();
				if (!detail::isSafeResourceId(itemId)) {
					const auto groupIdUtf8 = groupId.toUtf8();
					const auto itemIdUtf8 = itemId.toUtf8();
					PLS_WARN(LIBRESOURCE_MODULE, "category [%s] group [%s] skip invalid item id [%s]", category->m_categoryIdUtf8.constData(), groupIdUtf8.constData(),
						 itemIdUtf8.constData());
					continue;
				}
				if (auto item = category->findItem(itemId); item) {
					item->m_groups.append(groupId);
					group->addItem(itemId);
					continue;
				}

				auto item = std::make_shared<ItemImpl>(io[QStringLiteral("version")].toInt(), itemId, io.toVariantHash());
				if (!icategory->itemFilterServiceList(pls_ptr(this), item)) {
					PLS_INFO(LIBRESOURCE_MODULE, "category [%s] item [%s] does not need to be loaded because prism is not included in the service list.",
						 category->m_categoryIdUtf8.constData(), itemId.toUtf8().constData());
					continue;
				} else if (!icategory->itemNeedLoad(pls_ptr(this), item)) {
					PLS_INFO(LIBRESOURCE_MODULE, "category [%s] item [%s] does not need to be loaded", category->m_categoryIdUtf8.constData(), itemId.toUtf8().constData());
					continue;
				}

				item->m_category = category;
				item->m_groups.append(groupId);
				category->m_allItems[itemId] = item;
				group->addItem(itemId);
				item->m_uniqueId = icategory->getItemUniqueId(pls_ptr(this), item).m_id;
				item->m_homeDir = icategory->getItemHomeDir(pls_ptr(this), item);
			}
		}
	}
	void parseItems(ICategory *icategory, CategoryImplPtr category, const QJsonArray &items) const
	{
		for (auto iv : items) {
			auto io = iv.toObject();
			auto itemId = io[QStringLiteral("itemId")].toString();
			if (!detail::isSafeResourceId(itemId)) {
				const auto itemIdUtf8 = itemId.toUtf8();
				PLS_WARN(LIBRESOURCE_MODULE, "category [%s] skip invalid item id [%s]", category->m_categoryIdUtf8.constData(), itemIdUtf8.constData());
				continue;
			}
			if (category->m_allItems.contains(itemId)) {
				category->m_items.append(itemId);
				continue;
			}

			auto item = std::make_shared<ItemImpl>(io[QStringLiteral("version")].toInt(), itemId, io.toVariantHash());
			if (!icategory->itemFilterServiceList(pls_ptr(this), item)) {
				PLS_INFO(LIBRESOURCE_MODULE, "category [%s] item [%s] does not need to be loaded because prism is not included in the service list.",
					 category->m_categoryIdUtf8.constData(), itemId.toUtf8().constData());
				continue;
			} else if (!icategory->itemNeedLoad(pls_ptr(this), item)) {
				PLS_INFO(LIBRESOURCE_MODULE, "category [%s] item [%s] does not need to be loaded", category->m_categoryIdUtf8.constData(), itemId.toUtf8().constData());
				continue;
			}

			item->m_category = category;
			category->m_items.append(itemId);
			category->m_allItems[itemId] = item;
			item->m_uniqueId = icategory->getItemUniqueId(pls_ptr(this), item).m_id;
			item->m_homeDir = icategory->getItemHomeDir(pls_ptr(this), item);
		}
	}

	template<typename ImplPtr> void initUrlAndHowSaves(std::list<UrlAndHowSave> &urlAndHowSaves, CategoryItemPtr categoryItem, ImplPtr impl) const
	{
		for (auto &urlAndHowSave : urlAndHowSaves) {
			urlAndHowSave.keyPrefix(QStringLiteral("libresource/resources/") + categoryItem->m_categoryId + '/' + impl->id() + '/');
			if (!urlAndHowSave->m_emptyUrlStateExplicit)
				urlAndHowSave.emptyUrlState(hasNewResourceType(urlAndHowSave.resourceType()) ? State::Failed : State::Ok);
			if (urlAndHowSave->m_names && !urlAndHowSave->m_url)
				urlAndHowSave->m_url = impl->url(urlAndHowSave->m_names.value());
			if (hasNewResourceType(urlAndHowSave.resourceType()) && urlAndHowSave->url().trimmed().isEmpty())
				urlAndHowSave->m_url.reset();
			if (!urlAndHowSave->m_saveDir)
				urlAndHowSave->m_saveDir = getHomeDir(categoryItem->m_categoryId, impl);
		}
	}
	template<typename ImplPtr> QString getHomeDir(const QString &categoryId, ImplPtr impl) const
	{
		if (impl->m_homeDir.isEmpty())
			return resourceHomeDir(categoryId, impl->id());
		return detail::isResourcePathWithinRoot(appResourceRoot(), impl->m_homeDir, canonicalAppResourceRoot()) ? impl->m_homeDir : QString();
	}
	bool loadCategoryItemDotJson(QJsonObject &obj, const DownloadResult &result, const QString &fileName) const
	{
		if (result.m_pathFrom == PathFrom::UseDefault) {
			return result.json(obj);
		} else if (auto defaultFilePath = result.m_urlAndHowSave.defaultFilePath(); defaultFilePath.isEmpty()) {
			return result.json(obj);
		} else if (QJsonObject defobj; !readJson(defobj, result.m_urlAndHowSave->m_defaultFileIsEncrypted, defaultFilePath)) {
			return result.json(obj);
		} else if (QJsonObject dlobj; result.json(dlobj) && (dlobj[QStringLiteral("version")].toInt() >= defobj[QStringLiteral("version")].toInt())) {
			obj = dlobj;
			return true;
		} else {
			PLS_WARN(LIBRESOURCE_MODULE, "%s json version less default version, use default json, file name: %s", (result.m_pathFrom == PathFrom::Downloaded) ? "downloaded" : "cached",
				 fileName.toUtf8().constData());
			obj = defobj;
			return true;
		}
	}
	bool isValidCategoryItem(const QJsonObject &obj) const
	{
		const auto url = QUrl(obj.value(QStringLiteral("resourceUrl")).toString(), QUrl::StrictMode);
		return detail::isSafeResourceId(obj.value(QStringLiteral("categoryId")).toString()) && isHttpsResourceUrl(url);
	}
	void dynamicAddCategoryItem(QJsonArray &categories) const
	{
		if (auto json = pls_get_qsetting_value(QStringLiteral("PublicResourceCategories")).toString(); json.isEmpty()) {
			return;
		} else if (QJsonDocument doc; !pls_parse_json(doc, json.toUtf8())) {
			return;
		} else if (doc.isArray()) {
			for (auto i : doc.array()) {
				if (auto obj = i.toObject(); isValidCategoryItem(obj)) {
					categories.append(obj);
				}
			}
		} else if (doc.isObject()) {
			if (auto obj = doc.object(); isValidCategoryItem(obj)) {
				categories.append(obj);
			}
		}
	}
};

class Initializer {
public:
	Initializer()
	{
		pls_qapp_construct_add_cb([]() {
			qRegisterMetaType<pls::rsm::State>("pls::rsm::State");
			Downloader::instance()->initialize();
			ResourceManager::instance()->initialize();
		});
		pls_qapp_deconstruct_add_cb([]() {
			Downloader::instance()->cleanup();
			ResourceManager::instance()->cleanup();
		});
	}

	static Initializer *initializer() { return &pls::Initializer<Initializer>::s_initializer; }
};

LIRESOURCE_API IDownloader *getDownloader()
{
	return Downloader::instance();
}
LIRESOURCE_API IResourceManager *getResourceManager()
{
	return ResourceManager::instance();
}
LIRESOURCE_API void downloadJson()
{
	ResourceManager::instance()->downloadJson();
}
LIRESOURCE_API void downloadAll(ResourceType resourceType, const std::function<void()> &complete)
{
	ResourceManager::instance()->downloadAll(complete, resourceType);
}
LIRESOURCE_API QString getDataPath(const QString &subpath)
{
	if (subpath.isEmpty())
		return pls_get_app_data_path_pn(QStringLiteral("/resources"));
#if defined(Q_OS_WIN)
	else if (subpath.startsWith('/') || subpath.startsWith('\\'))
#elif defined(Q_OS_MACOS)
	else if (subpath.startsWith('/'))
#endif
		return pls_get_app_data_path_pn(QStringLiteral("/resources")) + subpath;
	else
		return pls_get_app_data_path_pn(QStringLiteral("/resources/")) + subpath;
}
LIRESOURCE_API QString getAppDataPath(const QString &subpath)
{
	if (subpath.isEmpty())
		return pls_get_app_user_data_dir_path_pn(QStringLiteral("/resources"));
#if defined(Q_OS_WIN)
	else if (subpath.startsWith('/') || subpath.startsWith('\\'))
#elif defined(Q_OS_MACOS)
	else if (subpath.startsWith('/'))
#endif
		return pls_get_app_user_data_dir_path_pn(QStringLiteral("/resources")) + subpath;
	else
		return pls_get_app_user_data_dir_path_pn(QStringLiteral("/resources/")) + subpath;
}
// base dir PRISMLiveStudio/resources/{categoryId}/xxx
LIRESOURCE_API QString getItemPath(const QString &categoryId, const UniqueId &uniqueId, const QString &subpath)
{
	if (auto item = getResourceManager()->getItem(categoryId, uniqueId); item)
		return item.filePath(subpath);
	return {};
}

#if defined(Q_OS_WIN)
static bool closeZip(HZIP zip)
{
	if (zip)
		return CloseZip(zip) == ZR_OK;
	return false;
}
#endif
static QString getDstDir(QFileInfo &src, const QString &dstdir)
{
	return dstdir.isEmpty() ? src.path() : dstdir;
}
static QString getDstFile(QFileInfo &src, const QString &dstfile)
{
	return dstfile.isEmpty() ? src.completeBaseName() : dstfile;
}
static bool _zip(const QString &srcpath, const QString &dstdir, const QString &dstfile, QString *error)
{
	if (QFileInfo src(srcpath); !src.exists()) {
		pls_set_value(error, QStringLiteral("source file or directory does not exist"));
		return false;
	} else if (QString _dstdir = getDstDir(src, dstdir); !pls_mkdir(_dstdir)) {
		pls_set_value(error, QStringLiteral("failed to create the destination file's directory"));
		return false;
	} else if (QString dstpath = _dstdir + '/' + getDstFile(src, dstfile), rmerror; !pls_remove_file(dstpath, &rmerror)) {
		pls_set_value(error, QStringLiteral("failed to remove the destination file, reason: ") + rmerror);
		return false;
	}
#if defined(Q_OS_WIN)
	else if (pls::AutoHandle<HZIP, decltype(&closeZip)> zip(CreateZip(dstpath.toStdWString().c_str(), nullptr), closeZip); !zip.handle()) {
		pls_set_value(error, QStringLiteral("failed to create the destination zip file"));
		return false;
	} else if (src.isDir())
		return pls_enum_dir(srcpath, [zip = zip.handle()](const QString &reldir, const QFileInfo &fi) {
			if (QString relpath = reldir.isEmpty() ? fi.fileName() : (reldir + '/' + fi.fileName()); fi.isDir())
				return ZR_OK == ZipAddFolder(zip, relpath.toStdWString().c_str());
			else
				return ZR_OK == ZipAdd(zip, relpath.toStdWString().c_str(), fi.filePath().toStdWString().c_str());
		});
	else
		return ZR_OK == ZipAdd(zip.handle(), src.fileName().toStdWString().c_str(), srcpath.toStdWString().c_str());
#elif defined(Q_OS_MACOS)
	else
		return pls_zipFile(dstpath, src.fileName(), src.path());
#else
	return false;
#endif
}

// srcpath: source file or directory path
// dstpath: dest zip file path
LIRESOURCE_API bool zip(const QString &srcpath, const QString &dstpath, QString *error)
{
	QFileInfo fi(dstpath);
	return _zip(srcpath, fi.path(), fi.fileName(), error);
}
// srcpath: source file or directory path
// dstdir: dest zip file dir
// dstfile: dest zip file name, empty to use srcpath file name
LIRESOURCE_API bool zip(const QString &srcpath, const QString &dstdir, const QString &dstfile, QString *error)
{
	return _zip(srcpath, dstdir, dstfile, error);
}

static bool _unzip(const QString &srcpath, const QString &dstdir, bool removeZip, QStringList *files, QString *error)
{
	if (QFileInfo src(srcpath); !src.isFile()) {
		pls_set_value(error, QStringLiteral("source zip file not exist"));
		return false;
	} else if (QString _dstdir = getDstDir(src, dstdir); !pls_mkdir(_dstdir)) {
		pls_set_value(error, QStringLiteral("failed to create the destination directory"));
		return false;
	}
#if defined(Q_OS_WIN)
	else if (pls::AutoHandle<HZIP, decltype(&closeZip)> zip(OpenZip(srcpath.toStdWString().c_str(), nullptr), closeZip); !zip.handle()) {
		pls_set_value(error, QStringLiteral("failed to open the source zip file"));
		return false;
	} else {
		const auto setBaseDirResult = SetUnzipBaseDir(zip.handle(), _dstdir.toStdWString().c_str());
		if (ZR_OK != setBaseDirResult) {
			pls_set_value(error, QStringLiteral("failed to set unzip base directory: %1").arg(static_cast<int>(setBaseDirResult)));
			return false;
		}

		ZIPENTRY zipEntry;
		const auto getZipItemResult = GetZipItem(zip.handle(), -1, &zipEntry);
		if (ZR_OK != getZipItemResult) {
			pls_set_value(error, QStringLiteral("failed to read source zip entries: %1").arg(static_cast<int>(getZipItemResult)));
			return false;
		}

		for (int i = 0, count = zipEntry.index; i < count; ++i) {
			if (const auto result = GetZipItem(zip.handle(), i, &zipEntry); ZR_OK != result) {
				pls_set_value(error, QStringLiteral("failed to read source zip entry %1: %2").arg(i).arg(static_cast<int>(result)));
				return false;
			} else if (!wcsncmp(zipEntry.name, L"__MACOSX", 8)) {
				continue;
			}
			const auto entryName = QString::fromWCharArray(zipEntry.name);
			const bool isDirectoryEntry = entryName.endsWith('/') || entryName.endsWith('\\');
			const bool isEmptyZipEntry = !isDirectoryEntry && zipEntry.unc_size == 0;
			QString targetPath;
			if (isDirectoryEntry || isEmptyZipEntry) {
				const auto rootPath = QDir::cleanPath(QDir(_dstdir).absolutePath());
				targetPath = QDir::cleanPath(QDir(_dstdir).absoluteFilePath(entryName));
				const auto rootPrefix = rootPath.endsWith('/') ? rootPath : rootPath + '/';
				if (targetPath.compare(rootPath, Qt::CaseInsensitive) != 0 && !targetPath.startsWith(rootPrefix, Qt::CaseInsensitive)) {
					pls_set_value(error, QStringLiteral("unsafe source zip entry path %1").arg(entryName));
					return false;
				}
			}
			if (isDirectoryEntry) {
				if (!QDir().mkpath(targetPath)) {
					pls_set_value(error, QStringLiteral("failed to create source zip entry directory %1").arg(entryName));
					return false;
				}
			} else if (const auto result = UnzipItem(zip.handle(), i, zipEntry.name); ZR_OK != result) {
				// WindowsUnzip reports ZR_FLATE for valid zero-byte entries after creating the empty file.
				bool isEmptyFile = false;
				if (result == ZR_FLATE && isEmptyZipEntry) {
					const QFileInfo outputFile(targetPath);
					isEmptyFile = outputFile.isFile() && outputFile.size() == 0;
				}
				if (!isEmptyFile) {
					pls_set_value(error, QStringLiteral("failed to extract source zip entry %1: %2").arg(i).arg(static_cast<int>(result)));
					return false;
				}
			}
			if (files)
				files->append(_dstdir + '/' + entryName);
		}
	}
#elif defined(Q_OS_MACOS)
	else if (!pls_unZipFile(_dstdir, srcpath)) {
		pls_set_value(error, QStringLiteral("failed to extract source zip"));
		return false;
	}
#endif

	if (removeZip) {
		return pls_remove_file(srcpath);
	}
	return true;
}

// srcpath: zip file path
// dstdir: dest file dir
// removeZip: remove zip file?
LIRESOURCE_API bool unzip(const QString &srcpath, const QString &dstdir, bool removeZip, QString *error)
{
	return _unzip(srcpath, dstdir, removeZip, nullptr, error);
}
// files: output zip file list
// srcpath: zip file path
// dstdir: dest file dir
// removeZip: remove zip file?
LIRESOURCE_API bool unzip(QStringList &files, const QString &srcpath, const QString &dstdir, bool removeZip, QString *error)
{
	return _unzip(srcpath, dstdir, removeZip, &files, error);
}

}
}
