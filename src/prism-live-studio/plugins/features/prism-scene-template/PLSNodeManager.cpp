/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSNodeManager.h"
#include "scene-template-utils.h"
#include "libprism.h"
#include "libutils-api.h"
#include "liblog.h"

#include <obs-module.h>
#include <obs-frontend-api.h>

#include <QMetaEnum>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QUrl>

// Returns true when loadNodeInfo signals that a source should be skipped
// (not registered and has no upgrade path), so callers can continue the
// enclosing loop instead of aborting the whole template install.
static bool isNodeSkipped(NodeErrorType res)
{
	return res == NodeErrorType::SourceSkip;
}

#include <limits>

// content passed to the node parsers' load() below originates from config.json, which is
// user-controllable (imported .overlay files, downloaded template packages). Any "filename"/
// "path"/"value" field must be collapsed to its basename before being appended to
// getTemplatesPath(): legitimate exports only ever write flat files there (see
// copyResourceToExportDir(), which already stores by QFileInfo(...).fileName()), so this
// rejects "../" traversal without breaking any real template.
static QString sanitizeTemplateRelativeFile(const QString &name)
{
	return QFileInfo(name).fileName();
}

// ─── PLSFunctionalNode — lambda-based parser adapter ──────────────────────────
// Wraps a LoadFn (combined load+save) and an optional ExportFn so that callers
// can register import/export behaviour without subclassing PLSBaseNode.
namespace {
class PLSFunctionalNode final : public PLSBaseNode {
	PLSNodeManager::LoadFn   loadFn_;
	PLSNodeManager::ExportFn exportFn_;
	QJsonObject              loadOut_;

public:
	PLSFunctionalNode(const QString &sid, PLSNodeManager::LoadFn lf, PLSNodeManager::ExportFn ef)
		: PLSBaseNode(sid), loadFn_(std::move(lf)), exportFn_(std::move(ef))
	{
	}

	NodeErrorType load(const QJsonObject &content) override
	{
		loadOut_ = QJsonObject();
		return loadFn_(content, loadOut_);
	}

	void save(QJsonObject &output) override
	{
		// Merge lambda output into outputObject, then delegate to PLSBaseNode::save
		// so the "id" field (with upgrade logic) is handled automatically.
		outputObject = loadOut_;
		PLSBaseNode::save(output);
	}

	bool doExport(obs_data_t *s, obs_data_t *p, QJsonObject &out, void *) override
	{
		if (exportFn_)
			return exportFn_(s, p, out);
		return PLSBaseNode::doExport(s, p, out);
	}
};
} // namespace

static const char *nodeMgrModuleName = "PLSNodeManager";
static const char *overlayNodeParserModuleName = "PLSOverlayNode";

// ─── PLSBaseNode ──────────────────────────────────────────────────────────────

PLSBaseNode::PLSBaseNode(const QString &sourceId_) : sourceId(sourceId_) {}

NodeErrorType PLSBaseNode::load(const QJsonObject &content)
{
	outputObject["width"] = content["width"];
	outputObject["height"] = content["height"];
	outputObject["settings"] = content["settings"];
	outputObject["private_settings"] = content["private_settings"];
	return NodeErrorType::Ok;
}

bool PLSBaseNode::checkSourceRegistered()
{
	if (sourceId.isEmpty()) {
		return true; // do not need check
	}
	return (nullptr != obs_source_get_display_name(sourceId.toUtf8().constData()));
}

bool PLSTextNode::checkSourceRegistered()
{
	if (PLSBaseNode::checkSourceRegistered())
		return true;
	return !alternateSourceId.isEmpty() && (nullptr != obs_source_get_display_name(alternateSourceId.toUtf8().constData()));
}

bool PLSBaseNode::checkHasUpdate()
{
	if (sourceId.isEmpty()) {
		return false;
	}
	return PLSNodeManagerPtr->checkSourceHasUpgrade(sourceId);
}

void PLSBaseNode::setForceUpdateSource(bool update)
{
	forceUpdateSource = update;
}

void PLSBaseNode::save(QJsonObject &output)
{
	if (forceUpdateSource && checkHasUpdate()) {
		outputObject["id"] = PLSNodeManagerPtr->getSourceUpgradeId(sourceId);
		outputObject["updated"] = true;
		outputObject["oldId"] = sourceId;
	} else {
		outputObject["id"] = sourceId;
	}

	output = outputObject;
}

void PLSBaseNode::clear()
{
	forceUpdateSource = false;
	outputObject = QJsonObject();
}

bool PLSBaseNode::doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param)
{
	Q_UNUSED(param)
	auto settingsContent = obs_data_get_json(settings);
	if (!pls_is_empty(settingsContent)) {
		QByteArray array(settingsContent);
		QJsonDocument doc = QJsonDocument::fromJson(array);
		output["settings"] = doc.object();
	}
	auto priSettingsContent = obs_data_get_json(priSettings);
	if (!pls_is_empty(priSettingsContent)) {
		QByteArray array(priSettingsContent);
		QJsonDocument doc = QJsonDocument::fromJson(array);
		output["private_settings"] = doc.object();
	}
	return true;
}

QString PLSBaseNode::getSourceId()
{
	return sourceId;
}

NodeErrorType PLSGameCaptureNode::load(const QJsonObject &content)
{
	PLSBaseNode::load(content);

	placeholderFile = content["placeholderFile"].toString();
	if (!placeholderFile.isEmpty()) {
		placeholderFile = PLSNodeManagerPtr->getTemplatesPath().append(sanitizeTemplateRelativeFile(placeholderFile));
	}
	width = content["width"].toInt();
	height = content["height"].toInt();

	return NodeErrorType::Ok;
}

void PLSGameCaptureNode::save(QJsonObject &output)
{
	PLSBaseNode::save(output);

	outputObject["auto_placeholder_image"] = placeholderFile;
	outputObject["width"] = width;
	outputObject["height"] = height;
	output = outputObject;
}

NodeErrorType PLSMediaNode::load(const QJsonObject &content)
{
	outputObject = content["settings"].toObject();
	outputObject["private_settings"] = content["private_settings"];

	QString filename = content["filename"].toString();
	if (!filename.isEmpty()) {
		localFile = PLSNodeManagerPtr->getTemplatesPath().append(sanitizeTemplateRelativeFile(filename));
	} else {
		localFile.clear();
	}

	return NodeErrorType::Ok;
}

void PLSMediaNode::save(QJsonObject &output)
{
	PLSBaseNode::save(output);

	QJsonObject outObject;
	outputObject["local_file"] = localFile;
	outObject["settings"] = outputObject;
	outObject["id"] = outputObject["id"];
	outObject["loop"] = true;
	output = outObject;
}

NodeErrorType PLSScenesNode::load(const QJsonObject &scenesObject)
{
	schemaVersion = scenesObject["schemaVersion"].toString();

	QJsonArray scenesItemArray = scenesObject["items"].toArray();
	for (int i = 0; i < scenesItemArray.count(); i++) {

		QJsonObject itemObject = scenesItemArray[i].toObject();

		SceneInfo sceneInfo;
		sceneInfo.name = itemObject["name"].toString();
		sceneInfo.sceneId = itemObject["sceneId"].toString();

		QJsonObject slotObject = itemObject["slots"].toObject();
		QString nodeType = slotObject["nodeType"].toString();

		QJsonObject outputObject;
		if (auto res = PLSNodeManagerPtr->loadNodeInfo(nodeType, slotObject, outputObject); res != NodeErrorType::Ok) {
			if (isNodeSkipped(res)) {
				continue;
			}
			clear();
			return res;
		}

		sceneInfo.scenesInfo = outputObject;
		sceneInfoVec.push_back(sceneInfo);
	}
	return NodeErrorType::Ok;
}

void PLSScenesNode::save(QJsonObject &output)
{
	QJsonObject outputObject;

	QJsonArray sources;
	QJsonArray scenesOrder;
	QJsonArray groups;
	QString sceneName;
	QMap<QString, QString> sourceNames;
	QSet<QString> seenGroupNames;
	for (int i = 0; i < sceneInfoVec.count(); i++) {
		SceneInfo sceneInfo = sceneInfoVec[i];

		QJsonObject sceneObject;
		sceneObject["id"] = SCENE_SOURCE_ID;
		sceneObject["name"] = sceneInfo.name;

		if (sceneName.isEmpty()) {
			sceneName = sceneInfo.name;
		}

		QJsonObject order;
		order["name"] = sceneInfo.name;
		scenesOrder.push_back(order);

		QJsonObject sceneItemObject = sceneInfo.scenesInfo;
		sceneItemObject.remove("sources");
		sceneItemObject.remove("groups");
		sceneItemObject.remove("childSources");

		// Check in group
		QJsonArray items = sceneItemObject["items"].toArray();
		for (int i = 0; i < items.count(); i++) {
			QJsonObject itemObject = items[i].toObject();
			QString sceneitemId = itemObject["sceneItemId"].toString();
			itemObject["group_item_backup"] = PLSNodeManagerPtr->getSceneItemInGroup(sceneitemId);
			items[i] = itemObject;
		}
		sceneItemObject["items"] = items;
		sceneObject["settings"] = sceneItemObject;
		sources.push_back(sceneObject);

		QJsonArray sourceArray = sceneInfo.scenesInfo["sources"].toArray();
		for (int i = 0; i < sourceArray.count(); i++) {
			QJsonObject sourceObject = sourceArray[i].toObject();
			if (sourceObject.isEmpty()) {
				continue;
			}

			QJsonObject object = sourceObject["sources"].toObject();
			if (object.isEmpty()) {
				continue;
			}

			if (object["id"].toString() == SCENE_SOURCE_ID) {
				continue;
			}
			QString name = sourceObject["name"].toString();
			auto iter = sourceNames.find(name);
			if (iter != sourceNames.end()) {
				continue;
			}

			sourceNames.insert(name, name);
			object["name"] = name;
			sources.push_back(object);
		}

		// Group array
		QJsonArray groupArray = sceneInfo.scenesInfo["groups"].toArray();
		for (int i = 0; i < groupArray.count(); i++) {
			QJsonObject groupObject = groupArray[i].toObject()["groups"].toObject();
			if (groupObject.isEmpty()) {
				continue;
			}

			// Config.json format: content.settings is already OBS-native → use directly.
			QJsonObject contentSettings = groupObject["contentSettings"].toObject();
			QString groupName = groupObject["name"].toString();
			if (!contentSettings.isEmpty()) {
				groupObject.remove("contentSettings");
				groupObject.remove("childrenIds");
				groupObject.remove("cx");
				groupObject.remove("cy");
				groupObject.remove("id_counter");
				groupObject.remove("custom_size");
				groupObject.remove("sceneItemId");
				groupObject["versioned_id"] = GROUP_SOURCE_ID;
				groupObject["settings"] = contentSettings;
				if (!groupName.isEmpty() && !seenGroupNames.contains(groupName)) {
					seenGroupNames.insert(groupName);
					groups.push_back(groupObject);
				}
				continue;
			}

			// Original format: rebuild settings from childrenIds.
			QJsonArray childrenArray = groupObject["childrenIds"].toArray();
			groupObject.remove("childrenIds");
			QJsonArray items;
			QMap<QString, QString> pushedObjs;
			for (int i = 0; i < childrenArray.count(); i++) {
				QString sceneItemId = childrenArray[i].toString();

				QJsonObject object = PLSNodeManagerPtr->getSceneItemsInfo(sceneItemId);
				if (object.isEmpty()) {
					continue;
				}
				auto iter = pushedObjs.find(sceneItemId);
				if (iter != pushedObjs.end()) {
					continue;
				}
				items.push_front(object);
				pushedObjs.insert(sceneItemId, sceneItemId);
			}
			QJsonObject settings;
			settings["items"] = items;
			settings["cx"] = groupObject["cx"];
			settings["cy"] = groupObject["cy"];
			settings["id_counter"] = groupObject["id_counter"];
			settings["custom_size"] = groupObject["custom_size"];
			groupObject["settings"] = settings;

			if (groupName.isEmpty() || !seenGroupNames.contains(groupName)) {
				if (!groupName.isEmpty())
					seenGroupNames.insert(groupName);
				groups.push_back(groupObject);
			}
		}

		// Add group child source definitions (exported by PLSGroupNode) to the sources array.
		const QJsonArray childSourcesArray = sceneInfo.scenesInfo["childSources"].toArray();
		for (int i = 0; i < childSourcesArray.count(); i++) {
			QJsonObject cs = childSourcesArray[i].toObject();
			QString csName = cs["name"].toString();
			if (csName.isEmpty()) continue;
			if (sourceNames.contains(csName)) continue;
			QJsonObject childContent = cs["content"].toObject();
			QString childNodeType = childContent["nodeType"].toString();
			QJsonObject childOutput;
			if (PLSNodeManagerPtr->loadNodeInfo(childNodeType, childContent, childOutput) == NodeErrorType::Ok) {
				childOutput["name"] = csName;
				sourceNames.insert(csName, csName);
				sources.push_back(childOutput);
			}
		}
	}

	outputObject["sources"] = sources;
	outputObject["scene_order"] = scenesOrder;
	outputObject["current_scene"] = sceneName;
	outputObject["current_program_scene"] = sceneName;
	outputObject["groups"] = groups;

	output = outputObject;
	sceneInfoVec.clear();
}

void PLSScenesNode::clear()
{
	PLSBaseNode::clear();
	sceneInfoVec.clear();
}

NodeErrorType PLSRootNode::load(const QJsonObject &rootObject)
{
	schemaVersion = rootObject["schemaVersion"].toString();
	nodeType = rootObject["nodeType"].toString();

	auto res = loadScenes(rootObject["scenes"].toObject());
	if (res != NodeErrorType::Ok) {
		return res;
	}
	res = loadTransitions(rootObject["transition"].toObject());
	if (res != NodeErrorType::Ok) {
		return res;
	}

	return NodeErrorType::Ok;
}

void PLSRootNode::save(QJsonObject &output)
{
	QJsonObject outputOjbect = scenesOutputObject;
	QJsonObject transitionObject = transitionsOutputObject;
	transitionObject.remove("transition_duration");
	transitionObject.remove("current_transition");

	QJsonArray transitionsArray;
	transitionsArray.push_back(transitionObject);

	outputOjbect["transitions"] = transitionsArray;
	outputOjbect["transition_duration"] = transitionsOutputObject["transition_duration"];
	outputOjbect["current_transition"] = transitionsOutputObject["current_transition"];
	QJsonObject sceneTemplateData;
	sceneTemplateData[FROM_SCENE_TEMPLATE] = true;
	QJsonObject modules;
	modules[SCENE_TEMPLATE_MODULE_KEY] = sceneTemplateData;
	outputOjbect["modules"] = modules;

	output = outputOjbect;
}

void PLSRootNode::clear()
{
	PLSBaseNode::clear();
	scenesOutputObject = QJsonObject();
	transitionsOutputObject = QJsonObject();
}

NodeErrorType PLSRootNode::loadScenes(const QJsonObject &scenesObject)
{
	QString scenesNode = scenesObject["nodeType"].toString();

	auto node = PLSNodeManagerPtr->nodeTypeKeyToValue(scenesNode);
	if (node != SNodeType::ScenesNode) {
		PLS_WARN(overlayNodeParserModuleName, "get overlay scenes node config failed.");
		return NodeErrorType::NodeNotMatch;
	}
	return PLSNodeManagerPtr->loadNodeInfo(scenesNode, scenesObject, scenesOutputObject);
}

NodeErrorType PLSRootNode::loadTransitions(const QJsonObject &transitionsObject)
{
	QString transitionsNode = transitionsObject["nodeType"].toString();
	auto node = PLSNodeManagerPtr->nodeTypeKeyToValue(transitionsNode);
	if (node != SNodeType::TransitionNode) {
		PLS_WARN(overlayNodeParserModuleName, "get overlay transitions node config failed.");
		return NodeErrorType::NodeNotMatch;
	}
	return PLSNodeManagerPtr->loadNodeInfo(transitionsNode, transitionsObject, transitionsOutputObject);
}

NodeErrorType PLSSlotsNode::load(const QJsonObject &slotsObject)
{
	schemaVersion = slotsObject["schemaVersion"].toString();
	nodeType = slotsObject["nodeType"].toString();
	QVector<QJsonObject> outputObj;
	QJsonArray itemsArray = slotsObject["items"].toArray();
	for (int i = 0; i < itemsArray.count(); i++) {
		QJsonObject itemInfo = itemsArray[i].toObject();

		// Distinguish whether it is a group.
		// Config.json always exports sceneNodeType="item"; detect groups by content.nodeType="GroupNode".
		QString sceneNodeType = itemInfo["sceneNodeType"].toString();
		QString contentNodeType = itemInfo["content"].toObject()["nodeType"].toString();
		bool isGroup = (sceneNodeType == PLSNodeManagerPtr->sceneNodeTypeValueToKey(PLSNodeManager::SceneNodeType::Folder).toLower()) ||
			       (contentNodeType == PLSNodeManagerPtr->nodeTypeValueToKey(PLSNodeManager::NodeType::GroupNode));
		QJsonObject outputObject;
		if (isGroup) {
			if (auto res = PLSNodeManagerPtr->loadNodeInfo("GroupNode", itemInfo, outputObject); res != NodeErrorType::Ok) {
				if (isNodeSkipped(res)) {
					continue;
				}
				clear();
				return res;
			}
		} else if (sceneNodeType == PLSNodeManagerPtr->sceneNodeTypeValueToKey(PLSNodeManager::SceneNodeType::Item).toLower()) {
			if (auto res = PLSNodeManagerPtr->loadNodeInfo("SceneItemNode", itemInfo, outputObject); res != NodeErrorType::Ok) {
				if (isNodeSkipped(res)) {
					continue;
				}
				clear();
				return res;
			}
		}
		PLSNodeManagerPtr->addSceneItemsInfo(outputObject["sceneItemId"].toString(), outputObject);
		outputObj.push_back(outputObject);
	}
	outputObjects = outputObj;
	return NodeErrorType::Ok;
}

void PLSSlotsNode::save(QJsonObject &output)
{
	QJsonArray items;
	QJsonArray sources;
	QJsonArray groups;
	QJsonArray childSources;
	for (int i = 0; i < outputObjects.count(); i++) {
		QJsonObject object = outputObjects[i];
		if (object.isEmpty()) {
			continue;
		}
		QJsonObject settingObject;
		settingObject["name"] = object["name"].toString();
		settingObject["sources"] = object["sources"].toObject();

		object.remove("sources");

		if (object.contains("groups")) {
			QJsonObject groupObject;
			groupObject["groups"] = object["groups"].toObject();
			object.remove("groups");
			groups.push_back(groupObject);
		}

		// Collect group child source definitions exported by PLSGroupNode.
		if (object.contains("childSources")) {
			const QJsonArray cs = object["childSources"].toArray();
			for (int j = 0; j < cs.count(); j++)
				childSources.push_back(cs[j]);
			object.remove("childSources");
		}

		sources.push_back(settingObject);
		items.push_back(object);
	}
	output["items"] = items;
	output["sources"] = sources;
	output["groups"] = groups;
	output["childSources"] = childSources;
}

void PLSSlotsNode::clear()
{
	PLSBaseNode::clear();
	outputObjects.clear();
}

NodeErrorType PLSSceneItemNode::load(const QJsonObject &itemInfo)
{
	id = itemInfo["id"].toString();
	sceneNodeType = itemInfo["sceneNodeType"].toString();
	name = itemInfo["name"].toString();
	display = itemInfo["display"].toString();

	// Replace App()->GetMainWindow() with obs_get_video_info for canvas dimensions.
	obs_video_info ovi;
	obs_get_video_info(&ovi);
	uint32_t cx = ovi.base_width;
	uint32_t cy = ovi.base_height;

	x = static_cast<float>(itemInfo["x"].toDouble() * cx);
	y = static_cast<float>(itemInfo["y"].toDouble() * cy);
	scaleX = static_cast<float>(itemInfo["scaleX"].toDouble() * cx);
	scaleY = static_cast<float>(itemInfo["scaleY"].toDouble() * cy);

	rotation = static_cast<float>(itemInfo["rotation"].toDouble());
	mixerHidden = itemInfo["mixerHidden"].toBool();
	if (itemInfo.contains("visible")) {
		visible = itemInfo["visible"].toBool();
	}
	if (itemInfo.contains("align")) {
		align = itemInfo["align"].toInt();
	}
	if (itemInfo.contains("bounds_type")) {
		boundsType = itemInfo["bounds_type"].toInt();
	}
	if (itemInfo.contains("bounds_align")) {
		boundsAlign = itemInfo["bounds_align"].toInt();
	}
	if (itemInfo.contains("bounds")) {
		boundsX = static_cast<float>(itemInfo["bounds"].toObject().value("x").toDouble());
		boundsY = static_cast<float>(itemInfo["bounds"].toObject().value("y").toDouble());
	}

	QJsonObject cropObject = itemInfo["crop"].toObject();
	struct CropInfo cropInfo;
	cropInfo.top = cropObject["top"].toInt();
	cropInfo.bottom = cropObject["bottom"].toInt();
	cropInfo.left = cropObject["left"].toInt();
	cropInfo.right = cropObject["right"].toInt();
	crop = cropInfo;

	filters = itemInfo["filters"].toArray();

	QJsonObject contentObject = itemInfo["content"].toObject();
	struct ContentInfo contentInfo;

	contentInfo.schemaVersion = contentObject["schemaVersion"].toString();
	contentInfo.nodeType = contentObject["nodeType"].toString();
	content = contentInfo;

	return PLSNodeManagerPtr->loadNodeInfo(content.nodeType, contentObject, outputSettings);
}

void PLSSceneItemNode::save(QJsonObject &outObject)
{
	// Check source update
	bool hasUpdated = outputSettings["updated"].toBool();
	if (hasUpdated) {
		auto width = outputSettings["width"].toInt();
		auto height = outputSettings["height"].toInt();
		auto oldId = outputSettings["oldId"].toString();
		if (0 == width || 0 == height) {
			auto info = PLSNodeManagerPtr->getSourceUpgradeDefaultInfo(oldId);
			width = info.width;
			height = info.height;
		}
		auto newId = PLSNodeManagerPtr->getSourceUpgradeId(oldId);
		auto info = PLSNodeManagerPtr->getSourceUpgradeDefaultInfo(newId);
		if (info.width != 0) {
			float scale = (float)width / (float)info.width;
			scaleX = (float)scaleX * scale;
			scaleY = (float)scaleY * scale;
		}
	}

	QJsonObject outputItemObjects;

	outputItemObjects["name"] = name;
	outputItemObjects["sceneItemId"] = id;

	QJsonObject posObject = {{"x", x}, {"y", y}};
	outputItemObjects["pos"] = posObject;

	QJsonObject scaleObject = {{"x", scaleX}, {"y", scaleY}};
	outputItemObjects["scale"] = scaleObject;
	outputItemObjects["mixerHidden"] = mixerHidden;
	outputItemObjects["visible"] = visible;

	outputItemObjects["crop_left"] = crop.left;
	outputItemObjects["crop_right"] = crop.right;
	outputItemObjects["crop_top"] = crop.top;
	outputItemObjects["crop_bottom"] = crop.bottom;

	outputItemObjects["rot"] = rotation;
	outputItemObjects["group"] = false;

	if (align != -1) {
		outputItemObjects["align"] = align;
	}
	if (boundsType != -1) {
		outputItemObjects["bounds_type"] = boundsType;
	}
	if (boundsAlign != -1) {
		outputItemObjects["bounds_align"] = boundsAlign;
	}

	QJsonObject bounds;
	bounds["x"] = boundsX;
	bounds["y"] = boundsY;
	outputItemObjects["bounds"] = bounds;

	outputItemObjects["private_settings"] = privateSettings;

	outObject = outputItemObjects;

	QJsonArray outputFilters;
	for (int i = 0; i < filters.count(); i++) {
		QJsonObject obj = filters[i].toObject();
		obj["id"] = obj["type"].toString();
		obj.remove("type");
		outputFilters.push_back(obj);
	}

	if (!outputFilters.isEmpty()) {
		outputSettings["filters"] = outputFilters;
	}
	outObject["sources"] = outputSettings;
}

void PLSSceneItemNode::clear()
{
	PLSBaseNode::clear();
	id.clear();
	sceneNodeType.clear();
	name.clear();
	display.clear();
	x = y = scaleX = scaleY = rotation = 0.f;
	align = boundsType = boundsAlign = -1;
	boundsX = boundsY = 0.f;
	crop = CropInfo();
	filters = QJsonArray();
	mixerHidden = false;
	visible = true;
	content = ContentInfo();
	outputSettings = QJsonObject();
	privateSettings = QJsonObject();
}

NodeErrorType PLSTransitionNode::load(const QJsonObject &object)
{
	QJsonObject settingsObject = object["settings"].toObject();
	// obs_stinger_transition stores its video file(s) in "path" and (optionally) "track_matte_path".
	// Same resolution rule as PLSImageNode::load(): an absolute path means the file couldn't be
	// copied at export time (used as-is if it still exists, else fall back to the basename inside
	// the template directory); otherwise it's the relative filename copyResourceToExportDir() wrote.
	for (const char *key : {"path", "track_matte_path"}) {
		QString path = settingsObject[key].toString();
		if (path.isEmpty())
			continue;
		QString localFile;
		if (QFileInfo(path).isAbsolute()) {
			localFile = QFile::exists(path) ? path : PLSNodeManagerPtr->getTemplatesPath() + QFileInfo(path).fileName();
		} else {
			localFile = PLSNodeManagerPtr->getTemplatesPath() + sanitizeTemplateRelativeFile(path);
		}
		settingsObject[key] = localFile;
	}

	QString name = object["name"].toString();
	if (name.isEmpty()) {
		QString type = object["type"].toString();
		outputObject["name"] = type;
		outputObject["current_transition"] = type;
	} else {
		outputObject["name"] = name;
		outputObject["current_transition"] = name;
	}

	outputObject["settings"] = settingsObject;
	outputObject["id"] = object["type"].toString();
	outputObject["transition_duration"] = object["duration"];
	return NodeErrorType::Ok;
}

void PLSTransitionNode::save(QJsonObject &output)
{
	output = outputObject;
}

NodeErrorType PLSImageNode::load(const QJsonObject &content)
{
	QString path = content["filename"].toString();
	if (!path.isEmpty()) {
		if (QFileInfo(path).isAbsolute()) {
			// Absolute path stored as export fallback when the source file was
			// unreachable at export time.  Use it directly if it still exists;
			// otherwise fall back to the basename inside the template directory.
			if (QFile::exists(path)) {
				fileName = path;
			} else {
				fileName = PLSNodeManagerPtr->getTemplatesPath() + QFileInfo(path).fileName();
			}
		} else {
			fileName = PLSNodeManagerPtr->getTemplatesPath() + sanitizeTemplateRelativeFile(path);
		}
	} else {
		fileName.clear();
	}
	return NodeErrorType::Ok;
}

void PLSImageNode::save(QJsonObject &output)
{
	PLSBaseNode::save(output);
	outputObject["file"] = fileName;

	QJsonObject settings;
	settings["settings"] = outputObject;
	settings["id"] = outputObject["id"];

	output = settings;
}

NodeErrorType PLSGroupNode::load(const QJsonObject &slotsObject)
{
	outputObjects = slotsObject;
	outputObjects["sceneItemId"] = slotsObject["id"];

	// Config.json format: group data lives in content.settings (OBS-native group settings).
	QJsonObject contentNode = slotsObject["content"].toObject();
	QJsonObject contentSettings = contentNode["settings"].toObject();
	if (!contentSettings.isEmpty()) {
		outputObjects["contentSettings"] = contentSettings;
		QJsonArray childSources = contentNode["childSources"].toArray();

		// Server-provided config.json has no childSources — synthesize from settings.items so
		// OBS can resolve group children when loading the generated collection.
		if (childSources.isEmpty()) {
			static const QSet<QString> imageExts = {
				"png", "jpg", "jpeg", "gif", "bmp", "tga", "tiff", "webp",
			};
			const QJsonArray settingsItems = contentSettings["items"].toArray();
			for (int j = 0; j < settingsItems.count(); j++) {
				QString childName = settingsItems[j].toObject()["name"].toString();
				if (childName.isEmpty())
					continue;
				QJsonObject childContent;
				QString ext = QFileInfo(childName).suffix().toLower();
				if (imageExts.contains(ext)) {
					childContent["nodeType"] =
						PLSNodeManagerPtr->nodeTypeValueToKey(PLSNodeManager::NodeType::ImageNode);
					childContent["schemaVersion"] = "1.0";
					childContent["filename"] = childName;
				} else {
					// Non-image (e.g. text): create with TextNode so OBS creates it with defaults
					childContent["nodeType"] =
						PLSNodeManagerPtr->nodeTypeValueToKey(PLSNodeManager::NodeType::TextNode);
					childContent["schemaVersion"] = "1.0";
				}
				QJsonObject childEntry;
				childEntry["name"] = childName;
				childEntry["content"] = childContent;
				childSources.append(childEntry);
			}
		}

		outputObjects["contentChildSources"] = childSources;
	}

	QJsonArray childrenArray = slotsObject["childrenIds"].toArray();
	for (int i = 0; i < childrenArray.count(); i++) {
		QString sceneItemId = childrenArray[i].toString();
		PLSNodeManagerPtr->setSceneItemInGroup(sceneItemId, true);
		PLS_DEBUG("PLSGroupNode", "PLSGroupNode childrenIds : %s", sceneItemId.toUtf8().constData());
	}

	return NodeErrorType::Ok;
}

void PLSGroupNode::save(QJsonObject &output)
{
	QJsonObject outputObj;
	if (outputObjects.contains("visible")) {
		outputObj["visible"] = outputObjects["visible"];
	} else {
		outputObj["visible"] = true;
	}

	auto sceneItemId = outputObjects["sceneItemId"].toString();
	auto childrenIds = outputObjects["childrenIds"].toArray();
	if (!outputObjects.contains("x") || !outputObjects.contains("y")) {
		double minX = std::numeric_limits<double>::max();
		double maxY = std::numeric_limits<double>::lowest();
		bool hasChildPos = false;
		for (int i = 0; i < childrenIds.count(); i++) {
			auto data = PLSNodeManagerPtr->getSceneItemsInfo(childrenIds[i].toString());
			auto posX = data["pos"].toObject()["x"].toDouble();
			auto posY = data["pos"].toObject()["y"].toDouble();
			hasChildPos = true;
			if (posX < minX) {
				minX = posX;
			}
			if (posY > maxY) {
				maxY = posY;
			}
		}
		// An empty group (no children) would otherwise leave minX/maxY at their numeric_limits
		// sentinel values, writing an unusable extreme position into the exported .overlay.
		QJsonObject posObject = hasChildPos ? QJsonObject{{"x", minX}, {"y", maxY}} : QJsonObject{{"x", 0}, {"y", 0}};
		outputObj["pos"] = posObject;
	} else {
		outputObj["mixerHidden"] = outputObjects["mixerHidden"];

		// Replace App()->GetMainWindow() with obs_get_video_info for canvas dimensions.
		obs_video_info ovi;
		obs_get_video_info(&ovi);
		uint32_t cx = ovi.base_width;
		uint32_t cy = ovi.base_height;

		auto x = outputObjects["x"].toDouble() * cx;
		auto y = outputObjects["y"].toDouble() * cy;
		auto scaleX = outputObjects["scaleX"].toDouble() * cx;
		auto scaleY = outputObjects["scaleY"].toDouble() * cy;
		if (outputObjects["custom_size"].toBool()) {
			// Restore custom-size group scale by export-time canvas when available.
			// Fallback keeps old templates (without base info) from being enlarged on 8K.
			const bool hasBaseCanvas = outputObjects.contains("base_cx") && outputObjects.contains("base_cy") &&
						   outputObjects["base_cx"].toDouble() > 0.0 && outputObjects["base_cy"].toDouble() > 0.0;
			if (hasBaseCanvas) {
				scaleX = outputObjects["scaleX"].toDouble() * outputObjects["base_cx"].toDouble();
				scaleY = outputObjects["scaleY"].toDouble() * outputObjects["base_cy"].toDouble();
			} else {
				scaleX = 1.0;
				scaleY = 1.0;
			}
		}

		QJsonObject posObject = {{"x", x}, {"y", y}};
		outputObj["pos"] = posObject;

		QJsonObject scaleObject = {{"x", scaleX}, {"y", scaleY}};
		outputObj["scale"] = scaleObject;

		// Config.json format stores crops in a sub-object; legacy format at top level.
		QJsonObject cropSub = outputObjects["crop"].toObject();
		if (!cropSub.isEmpty()) {
			outputObj["crop_left"] = cropSub["left"].toInt();
			outputObj["crop_right"] = cropSub["right"].toInt();
			outputObj["crop_top"] = cropSub["top"].toInt();
			outputObj["crop_bottom"] = cropSub["bottom"].toInt();
		} else {
			outputObj["crop_left"] = outputObjects["left"].toInt();
			outputObj["crop_right"] = outputObjects["right"].toInt();
			outputObj["crop_top"] = outputObjects["top"].toInt();
			outputObj["crop_bottom"] = outputObjects["bottom"].toInt();
		}

		outputObj["rot"] = outputObjects["rotation"];
	}
	outputObj["group"] = true;

	QJsonObject groupOjbect;
	groupOjbect["id"] = GROUP_SOURCE_ID;
	groupOjbect["sceneItemId"] = sceneItemId;
	groupOjbect["name"] = outputObjects["name"];

	QJsonObject contentSettings = outputObjects["contentSettings"].toObject();
	if (!contentSettings.isEmpty()) {
		// Config.json format: content.settings is already OBS-native group settings.
		// Store it directly so PLSScenesNode::save can use it as the "settings" object.
		groupOjbect["contentSettings"] = contentSettings;
		groupOjbect["cx"] = contentSettings["cx"];
		groupOjbect["cy"] = contentSettings["cy"];
		groupOjbect["id_counter"] = contentSettings["id_counter"];
		groupOjbect["custom_size"] = contentSettings["custom_size"];
	} else {
		groupOjbect["childrenIds"] = outputObjects["childrenIds"];
		if (outputObjects.contains("cx") || outputObjects.contains("cy")) {
			groupOjbect["cx"] = outputObjects["cx"];
			groupOjbect["cy"] = outputObjects["cy"];
		}
		groupOjbect["id_counter"] = outputObjects["id_counter"];
		groupOjbect["custom_size"] = outputObjects["custom_size"];
	}

	outputObj["groups"] = groupOjbect;
	outputObj["sceneItemId"] = sceneItemId;
	outputObj["childSources"] = outputObjects["contentChildSources"];

	outputObj["name"] = outputObjects["name"];
	output = outputObj;
}

void PLSGroupNode::clear()
{
	PLSBaseNode::clear();
	outputObjects = QJsonObject();
}


NodeErrorType PLSSceneSourceNode::load(const QJsonObject &scenesObject)
{
	outputObject["sceneId"] = scenesObject["sceneId"];
	outputObject["width"] = scenesObject["width"];
	outputObject["height"] = scenesObject["height"];
	return NodeErrorType::Ok;
}

NodeErrorType PLSMusicPlaylistNode::load(const QJsonObject &content)
{
	QJsonObject privateSettings = content["private_settings"].toObject();
	QJsonArray playList = privateSettings["play list"].toArray();

	QJsonArray newPlayList;
	for (auto i = 0; i < playList.count(); i++) {
		auto data = playList[i].toObject();
		bool isLocalFile = data["is_local_file"].toBool();
		if (!isLocalFile) {
			newPlayList.push_back(data);
			continue;
		}
		QString url = data["music"].toString();
		if (!url.isEmpty()) {
			auto name = pls_get_path_file_name(url);
			data["music"] = PLSNodeManagerPtr->getTemplatesPath().append(sanitizeTemplateRelativeFile(name));
			newPlayList.push_back(data);
		}
	}

	privateSettings["play list"] = newPlayList;
	outputObject["private_settings"] = privateSettings;
	outputObject["settings"] = content["settings"];

	return NodeErrorType::Ok;
}

static QJsonObject portableTextSettings(QJsonObject settings)
{
	settings.remove("custom_font");
	settings.remove("custom_font_paths");
	return settings;
}

template<typename MapFile> static QJsonObject localStickerSettings(const QJsonObject &input, const MapFile &mapFile)
{
	QJsonObject out;
	for (const auto *key : {"loop", "unload", "unload_when_hidden"}) {
		if (input.contains(key))
			out[key] = input.value(key).toBool();
	}
	for (const auto *key : {"local_file", "media_file", "preview_file", "file", "landscapeVideo", "portraitVideo", "landscapeImage", "portraitImage"}) {
		if (!input.contains(key))
			continue;
		const QString path = QDir::fromNativeSeparators(input.value(key).toString());
		const QString suffix = QFileInfo(path).suffix().toLower();
		static const QStringList formats{"bmp", "gif", "jpeg", "jpg", "png", "webp", "mp4", "mov", "mkv", "webm"};
		if (!path.startsWith("//") && !path.startsWith("\\\\") && !path.startsWith(':') && !path.contains("://") && QUrl(path).scheme().size() <= 1 && formats.contains(suffix))
			out[key] = mapFile(path);
		else if (path.isEmpty())
			out[key] = QString{};
	}
	return out;
}

NodeErrorType PLSPrismStickerNode::load(const QJsonObject &content)
{
	PLSBaseNode::load(content);
	const auto localFile = [](const QString &path) {
		return QDir(PLSNodeManagerPtr->getTemplatesPath()).filePath(sanitizeTemplateRelativeFile(path));
	};
	for (const auto *key : {"settings", "private_settings"})
		outputObject[key] = localStickerSettings(outputObject.value(key).toObject(), localFile);
	return NodeErrorType::Ok;
}

NodeErrorType PLSImageSlideShowNode::load(const QJsonObject &content)
{
	PLSBaseNode::load(content);
	QJsonObject settings = outputObject["settings"].toObject();
	QJsonArray files = settings["files"].toArray();
	QJsonArray newFiles;
	for (int i = 0; i < files.count(); i++) {
		QJsonObject obj = files[i].toObject();
		auto value = obj["value"].toString();
		if (!value.isEmpty()) {
			obj["value"] = PLSNodeManagerPtr->getTemplatesPath().append(sanitizeTemplateRelativeFile(value));
		}
		newFiles.push_back(obj);
	}
	settings["files"] = newFiles;
	outputObject["settings"] = settings;
	return NodeErrorType::Ok;
}

NodeErrorType PLSVlcVideoNode::load(const QJsonObject &content)
{
	PLSBaseNode::load(content);
	QJsonObject settings = outputObject["settings"].toObject();
	QJsonArray files = settings["playlist"].toArray();
	QJsonArray newFiles;
	for (int i = 0; i < files.count(); i++) {
		QJsonObject obj = files[i].toObject();
		auto value = obj["value"].toString();
		bool notFile = obj["NotAFileOrFolder"].toBool();
		if (!value.isEmpty()) {
			if (notFile) {
				obj.remove("NotAFileOrFolder");
			} else {
				obj["value"] = PLSNodeManagerPtr->getTemplatesPath().append(sanitizeTemplateRelativeFile(value));
			}
		}
		newFiles.push_back(obj);
	}
	settings["playlist"] = newFiles;
	outputObject["settings"] = settings;
	return NodeErrorType::Ok;
}

// ─── PLSNodeManager ───────────────────────────────────────────────────────────

PLSNodeManager *PLSNodeManager::instance()
{
	static PLSNodeManager instance;
	return &instance;
}

PLSNodeManager::~PLSNodeManager()
{
	deleteNode();
}

QList<QString> PLSNodeManager::getScenesNames(const SceneTemplateItem &data)
{
	QList<QString> scenesNames;
	const auto file = data.resource.configJsonPath();
	if (!file.isEmpty() && QFileInfo::exists(file)) {
		QJsonObject rootObject;
		pls_read_json(rootObject, file);
		QJsonArray items = rootObject.value("scenes").toObject().value("items").toArray();
		for (auto item : items) {
			QString sceneName = item.toObject().value("name").toString();
			if (sceneName.isEmpty()) {
				continue;
			}
			scenesNames.push_back(sceneName);
		}
	}

	return scenesNames;
}

NodeErrorType PLSNodeManager::loadConfig(const QString &templateName, const QString &path, QString &outputPath)
{
	auto file = QDir(path).filePath("config.json");
	if (!QFile::exists(file)) {
		PLS_WARN(nodeMgrModuleName, "scene template config file not found: template=%s, file=config.json", templateName.toUtf8().constData());
		return NodeErrorType::FileNotExisted;
	}

	QJsonObject rootObject;
	if (!pls_read_json(rootObject, file)) {
		PLS_WARN(nodeMgrModuleName, "get content from %s/config.json failed.", templateName.toUtf8().constData());
		return NodeErrorType::FileContentError;
	}

	QString nodeType = rootObject["nodeType"].toString();
	auto node = PLSNodeManagerPtr->nodeTypeKeyToValue(nodeType);
	if (node != SNodeType::RootNode) {
		PLS_WARN(nodeMgrModuleName, "scene template config is invalid: root node is missing");
		return NodeErrorType::NodeNotMatch;
	}

	PLSNodeManagerPtr->setTemplatesPath(QDir::fromNativeSeparators(path));

	QJsonObject outputObject;
	auto errType = PLSNodeManagerPtr->loadNodeInfo(nodeType, rootObject, outputObject);
	if (errType != NodeErrorType::Ok) {
		clear();
		return errType;
	}
	outputObject["name"] = templateName;
	outputPath = QDir(path).filePath("output.json");
	QString error;
	if (pls_write_json(outputPath, outputObject, &error)) {
		return NodeErrorType::Ok;
	}
	PLS_WARN(nodeMgrModuleName, "failed to save scene template JSON: reason=%s", error.toUtf8().constData());
	return NodeErrorType::SaveFileError;
}

void PLSNodeManager::addNode(NodeType type, PLSBaseNode *baseNode)
{
	if (nodeMap.contains(type))
		delete nodeMap.value(type);
	nodeMap.insert(type, baseNode);
	idMap.insert(baseNode->getSourceId(), type);
}

void PLSNodeManager::deleteNode()
{
	for (auto *node : nodeMap)
		delete node;
	nodeMap.clear();

	for (auto *node : sourceIdMap)
		delete node;
	sourceIdMap.clear();
}

void PLSNodeManager::registerSourceParser(const QString &sourceId, PLSBaseNode *parser)
{
	if (sourceIdMap.contains(sourceId))
		delete sourceIdMap.value(sourceId);
	sourceIdMap.insert(sourceId, parser);
}

void PLSNodeManager::registerSourceParser(const QString &sourceId, LoadFn lf, ExportFn ef)
{
	registerSourceParser(sourceId, new PLSFunctionalNode(sourceId, std::move(lf), std::move(ef)));
}

NodeErrorType PLSNodeManager::loadNodeInfo(const QString &nodeType, const QJsonObject &content, QJsonObject &output)
{
	NodeType type = nodeTypeKeyToValue(nodeType);

	auto iter = nodeMap.find(type);
	if (iter == nodeMap.end()) {
		PLS_WARN(nodeMgrModuleName, "scene template node type is not registered: node_type=%s, action=skip", nodeType.toUtf8().constData());
		return NodeErrorType::SourceSkip;
	}

	PLSBaseNode *nodeParser = iter.value();
	if (!nodeParser) {
		PLS_WARN(nodeMgrModuleName, "scene template node parser is null: node_type=%s, action=skip", nodeType.toUtf8().constData());
		return NodeErrorType::SourceSkip;
	}

	bool registered = nodeParser->checkSourceRegistered();
	bool hasUpdate = nodeParser->checkHasUpdate();
	if (!registered && !hasUpdate) {
		// the source is not registered and has no upgrade path.
		// Skip it silently instead of blocking the entire template install.
		PLS_WARN(nodeMgrModuleName, "scene template source is not registered: source_id=%s, action=skip", nodeParser->getSourceId().toUtf8().constData());
		return NodeErrorType::SourceSkip;
	}

	if (hasUpdate)
		PLS_WARN(nodeMgrModuleName, "id : %s has updated.", nodeParser->getSourceId().toUtf8().constData());

	// Prefer sourceIdMap parser (functional/lambda registrations override class-based ones).
	PLSBaseNode *effectiveParser = nodeParser;
	auto srcIter = sourceIdMap.find(nodeParser->getSourceId());
	if (srcIter != sourceIdMap.end() && srcIter.value())
		effectiveParser = srcIter.value();

	effectiveParser->setForceUpdateSource(hasUpdate);

	auto res = effectiveParser->load(content);
	if (NodeErrorType::Ok == res)
		effectiveParser->save(output);
	effectiveParser->clear();

	// Always reset nodeMap parser state too (forceUpdate flag etc.)
	if (effectiveParser != nodeParser)
		nodeParser->clear();
	return res;
}

bool PLSNodeManager::exportLoadInfo(obs_data_t *settings, obs_data_t *priSettings, NodeType nodeType, QJsonObject &output, void *param)
{
	auto iter = nodeMap.find(nodeType);
	if (iter == nodeMap.end())
		return false;

	PLSBaseNode *nodeParser = iter.value();
	if (!nodeParser)
		return false;

	// Prefer sourceIdMap parser if registered for this source id.
	PLSOverlayNode *effectiveParser = nodeParser;
	auto srcIter = sourceIdMap.find(nodeParser->getSourceId());
	if (srcIter != sourceIdMap.end() && srcIter.value())
		effectiveParser = srcIter.value();

	return effectiveParser->doExport(settings, priSettings, output, param);
}

void PLSNodeManager::clear()
{
	sceneItemsMap.clear();
	sceneUuidMap.clear();
	sceneItemUuidMap.clear();
	sceneItemsInGroup.clear();
}

QString PLSNodeManager::getConfigDataPath()
{
	// Replace pls_get_user_path(SCENE_TEMPLATE_DIR) with obs_module_config_path.
	char *rawPath = obs_module_config_path("scene_templates");
	QString dataPath = QString::fromUtf8(rawPath);
	bfree(rawPath);
	QDir dir(dataPath);
	if (!dir.exists()) {
		dir.mkpath(dataPath);
	}
	return dataPath;
}

SNodeType PLSNodeManager::getNodeTypeById(const QString &sourceId)
{
	auto iter = idMap.find(sourceId);
	if (iter != idMap.end()) {
		return iter.value();
	}
	return SNodeType::UndefinedNode;
}

SNodeType PLSNodeManager::nodeTypeKeyToValue(const QString &nodeType)
{
	return static_cast<NodeType>(QMetaEnum::fromType<NodeType>().keyToValue(nodeType.toUtf8().constData()));
}

QString PLSNodeManager::nodeTypeValueToKey(NodeType nodeType)
{
	return QMetaEnum::fromType<NodeType>().valueToKey(static_cast<int>(nodeType));
}

PLSNodeManager::SceneNodeType PLSNodeManager::sceneNodeTypeKeyToValue(const QString &nodeType)
{
	return static_cast<SceneNodeType>(QMetaEnum::fromType<SceneNodeType>().keyToValue(nodeType.toUtf8().constData()));
}

QString PLSNodeManager::sceneNodeTypeValueToKey(SceneNodeType nodeType)
{
	return QMetaEnum::fromType<SceneNodeType>().valueToKey(static_cast<int>(nodeType));
}

void PLSNodeManager::addSceneItemsInfo(const QString &sceneItemId, const QJsonObject &obejct)
{
	sceneItemsMap.insert(sceneItemId, obejct);
}

bool PLSNodeManager::getSceneItemIsGroup(const QString &sceneItemId)
{
	auto iter = sceneItemsMap.find(sceneItemId);
	if (iter != sceneItemsMap.end()) {
		QJsonObject data = iter.value();
		return data["group"].toBool();
	}
	return false;
}

bool PLSNodeManager::getSceneItemInGroup(const QString &sceneItemId)
{
	return sceneItemsInGroup.contains(sceneItemId);
}

void PLSNodeManager::setSceneItemInGroup(const QString &sceneItemId, bool inGroup)
{
	// Tracked in sceneItemsInGroup (not sceneItemsMap) so this doesn't depend on the child's
	// slot having already been parsed: a group's slot can appear before its children's slots in
	// config.json, in which case sceneItemsMap wouldn't have this id yet.
	if (inGroup)
		sceneItemsInGroup.insert(sceneItemId);
	else
		sceneItemsInGroup.remove(sceneItemId);
}

QJsonObject PLSNodeManager::getSceneItemsInfo(const QString &sceneItemId)
{
	auto iter = sceneItemsMap.find(sceneItemId);
	if (iter != sceneItemsMap.end()) {
		return iter.value();
	}
	return QJsonObject();
}

QString PLSNodeManager::getSceneItemUuidInfo(const int64_t &sceneItemId)
{
	auto iter = sceneItemUuidMap.find(sceneItemId);
	if (iter != sceneItemUuidMap.end()) {
		return iter.value();
	}
	return QString();
}

void PLSNodeManager::setSceneItemUuidInfo(SceneItemUuidMap uuidMap)
{
	sceneItemUuidMap.swap(uuidMap);
}

QString PLSNodeManager::getSceneUuidInfo(const QString &sceneName)
{
	auto iter = sceneUuidMap.find(sceneName);
	if (iter != sceneUuidMap.end()) {
		return iter.value();
	}
	return QString();
}

void PLSNodeManager::setSceneUuidInfo(SceneUuidMap uuidMap)
{
	sceneUuidMap.swap(uuidMap);
}

void PLSNodeManager::setTemplatesPath(const QString &templatesPath_)
{
	templatesPath = templatesPath_;
}

QString PLSNodeManager::getTemplatesPath()
{
	return templatesPath + "/";
}

bool PLSNodeManager::checkSourceHasUpgrade(const QString &id)
{
	auto iter = sourceUpdateMap.find(id);
	if (iter == sourceUpdateMap.end()) {
		return false;
	}
	return (nullptr != obs_source_get_display_name(iter.value().toUtf8().constData()));
}

SourceUpgradeDefaultInfo PLSNodeManager::getSourceUpgradeDefaultInfo(const QString &id)
{
	auto iter = sourceUpgradeDefaultInfo.find(id);
	if (iter != sourceUpgradeDefaultInfo.end()) {
		return iter.value();
	}
	return SourceUpgradeDefaultInfo();
}

QString PLSNodeManager::getSourceUpgradeId(const QString &id)
{
	auto iter = sourceUpdateMap.find(id);
	if (iter != sourceUpdateMap.end()) {
		return iter.value();
	}
	return QString();
}

void PLSNodeManager::registerNodeParser()
{
	// Base Node
	PLSRootNode *root = new PLSRootNode();
	addNode(NodeType::RootNode, root);

	PLSSlotsNode *slotsParser = new PLSSlotsNode();
	addNode(NodeType::SlotsNode, slotsParser);

	PLSSceneItemNode *sceneItem = new PLSSceneItemNode();
	addNode(NodeType::SceneItemNode, sceneItem);

	// OBS standard source nodes
	registerObsDefaultSource();

	// PRISM-specific source nodes
	registerPrismSource();

	// Transition node
	PLSTransitionNode *transition = new PLSTransitionNode("");
	addNode(NodeType::TransitionNode, transition);
}

void PLSNodeManager::registerPrismSource()
{
	PLSPrismStickerNode *prismSticker = new PLSPrismStickerNode(PRISM_STICKER_SOURCE_ID);
	addNode(NodeType::PrismStickerNode, prismSticker);

	addNode(NodeType::LocalStickerNode, new PLSPrismStickerNode(PRISM_LOCAL_STICKER_SOURCE_ID));

	PLSMusicPlaylistNode *musicPlaylist = new PLSMusicPlaylistNode(BGM_SOURCE_ID);
	addNode(NodeType::MusicPlaylistNode, musicPlaylist);

	PLSBaseNode *visual = new PLSBaseNode(PRISM_SPECTRALIZER_SOURCE_ID);
	addNode(NodeType::AudioVisualizerNode, visual);

	PLSBaseNode *virtualTemplate = new PLSBaseNode(PRISM_BACKGROUND_TEMPLATE_SOURCE_ID);
	addNode(NodeType::VirtualTemplateNode, virtualTemplate);

	addNode(NodeType::ClockWidgetNode, new PLSBaseNode(PRISM_TIMER_SOURCE_ID));
}

void PLSNodeManager::registerObsDefaultSource()
{
	PLSBaseNode *webcam = new PLSBaseNode(OBS_DSHOW_SOURCE_ID);
	addNode(NodeType::WebcamNode, webcam);
	registerSourceParser(OBS_DSHOW_SOURCE_ID, [](const QJsonObject &c, QJsonObject &out) -> NodeErrorType {
		out["width"]    = c["width"];
		out["height"]   = c["height"];
		out["settings"] = c["settings"];
		return NodeErrorType::Ok;
	});

	PLSBaseNode *macosAvcapture = new PLSBaseNode("macos-avcapture");
	addNode(NodeType::MacosAvcaptureNode, macosAvcapture);

	PLSBaseNode *macosAvcaptureFast = new PLSBaseNode("macos-avcapture-fast");
	addNode(NodeType::MacosAvcaptureFastNode, macosAvcaptureFast);

	PLSBaseNode *audioInput = new PLSBaseNode(AUDIO_INPUT_SOURCE_ID);
	addNode(NodeType::AudioInputCaptureNode, audioInput);

	PLSBaseNode *audioOutput = new PLSBaseNode(AUDIO_OUTPUT_SOURCE_ID);
	addNode(NodeType::AudioOutputCaptureNode, audioOutput);

	PLSBaseNode *audioOutputV2 = new PLSBaseNode(AUDIO_OUTPUT_SOURCE_ID_V2);
	addNode(NodeType::AudioOutputCaptureNodeV2, audioOutputV2);

	PLSBaseNode *appAudioCapture = new PLSBaseNode(OBS_APP_AUDIO_CAPTURE_ID);
	addNode(NodeType::AppAudioCaptureNode, appAudioCapture);

	PLSGameCaptureNode *gameCapture = new PLSGameCaptureNode(GAME_SOURCE_ID);
	addNode(NodeType::GameCaptureNode, gameCapture);

	PLSBaseNode *display = new PLSBaseNode(PRISM_MONITOR_SOURCE_ID);
	addNode(NodeType::DisplayCaptureNode, display);

	PLSBaseNode *region = new PLSBaseNode(PRISM_REGION_SOURCE_ID);
	addNode(NodeType::DisplayCapturePartNode, region);

	PLSBaseNode *macScreenCapture = new PLSBaseNode(OBS_MACOS_SCREEN_CAPTURE_SOURCE_ID);
	addNode(NodeType::MacScreenCaptureNode, macScreenCapture);

	PLSBaseNode *window = new PLSBaseNode(WINDOW_SOURCE_ID);
	addNode(NodeType::WindowCaptureNode, window);

	PLSBaseNode *spout2Capture = new PLSBaseNode(OBS_INPUT_SPOUT_CAPTURE_ID);
	addNode(NodeType::Spout2CaptureNode, spout2Capture);

	PLSBaseNode *browser = new PLSBaseNode(BROWSER_SOURCE_ID);
	addNode(NodeType::WidgetNode, browser);
	registerSourceParser(BROWSER_SOURCE_ID, [](const QJsonObject &c, QJsonObject &out) -> NodeErrorType {
		out["settings"]         = c["settings"];
		out["private_settings"] = c["private_settings"];
		out["type"]             = c["type"];
		return NodeErrorType::Ok;
	});

	PLSMediaNode *video = new PLSMediaNode(MEDIA_SOURCE_ID);
	addNode(NodeType::VideoNode, video);

	PLSImageNode *image = new PLSImageNode(IMAGE_SOURCE_ID);
	addNode(NodeType::ImageNode, image);

	PLSImageSlideShowNode *imageSlider = new PLSImageSlideShowNode(SLIDESHOW_SOURCE_ID);
	addNode(NodeType::ImageSlideShowNode, imageSlider);

	PLSBaseNode *color = new PLSBaseNode(COLOR_SOURCE_ID_V3);
	addNode(NodeType::ColorNode, color);

	PLSBaseNode *text = new PLSBaseNode(GDIP_TEXT_SOURCE_ID_V2);
	addNode(NodeType::TextNode, text);

#if defined(Q_OS_WIN)
	// Overwrites nodeMap[TextNode] above so checkSourceRegistered() prefers "text_gdiplus_v3"
	// (the id actually registered by current OBS builds) while still falling back to v2, instead
	// of only ever recognizing whichever one plain PLSBaseNode happened to be constructed with.
	addNode(NodeType::TextNode, new PLSTextNode("text_gdiplus_v3", GDIP_TEXT_SOURCE_ID_V2));
#endif

	auto textLoadFn = [](const QJsonObject &c, QJsonObject &out) -> NodeErrorType {
		out["width"]            = c["width"];
		out["height"]           = c["height"];
		out["versioned_id"]     = QString::fromUtf8(GDIP_TEXT_SOURCE_ID_V2);
		out["settings"]         = portableTextSettings(c["settings"].toObject());
		out["private_settings"] = portableTextSettings(c["private_settings"].toObject());
		return NodeErrorType::Ok;
	};
	auto textExportFn = [](obs_data_t *settings, obs_data_t *privateSettings, QJsonObject &out) {
		const char *json = obs_data_get_json(settings);
		out["settings"] = portableTextSettings(QJsonDocument::fromJson(QByteArray(json ? json : "{}")).object());
		const char *privateJson = obs_data_get_json(privateSettings);
		out["private_settings"] = portableTextSettings(QJsonDocument::fromJson(QByteArray(privateJson ? privateJson : "{}")).object());
		return true;
	};
	registerSourceParser(GDIP_TEXT_SOURCE_ID_V2, textLoadFn, textExportFn);
	registerSourceParser("text_gdiplus_v3", textLoadFn, textExportFn);

	PLSScenesNode *scenes = new PLSScenesNode(SCENE_SOURCE_ID);
	addNode(NodeType::ScenesNode, scenes);

	PLSSceneSourceNode *scene = new PLSSceneSourceNode(SCENE_SOURCE_ID);
	addNode(NodeType::SceneSourceNode, scene);

	PLSVlcVideoNode *vlcVideo = new PLSVlcVideoNode(VLC_SOURCE_ID);
	addNode(NodeType::VlcVideoNode, vlcVideo);

	PLSGroupNode *group = new PLSGroupNode(GROUP_SOURCE_ID);
	addNode(NodeType::GroupNode, group);
}

PLSNodeManager::PLSNodeManager()
{
	registerNodeParser();
}

// ─── Export API ───────────────────────────────────────────────────────────────

void PLSNodeManager::setExportDir(const QString &dir)
{
	m_exportDir = dir;
}

void PLSNodeManager::setExportName(const QString &name)
{
	m_exportName = name;
}

QString PLSNodeManager::getExportDir() const
{
	return m_exportDir;
}

// Copies srcPath to exportDir and returns the filename (relative).
// Returns empty string if the source doesn't exist or the copy fails.
static QString copyResourceToExportDir(const QString &srcPath, const QString &exportDir)
{
	if (srcPath.isEmpty() || !QFile::exists(srcPath))
		return {};
	QDir().mkpath(exportDir);
	QString fileName = QFileInfo(srcPath).fileName();
	QString destPath = exportDir + "/" + fileName;
	if (!QFile::exists(destPath) && !QFile::copy(srcPath, destPath))
		return {};
	return fileName;
}

bool PLSNodeManager::exportBuildConfig(const QString &templateName, const QString &exportDir, QString *outputConfigPath)
{
	m_exportDir = exportDir;
	m_exportName = templateName;
	QDir().mkpath(exportDir);

	// ── 1. Enumerate scenes ──────────────────────────────────────────────────
	obs_frontend_source_list sceneList = {};
	obs_frontend_get_scenes(&sceneList);

	if (sceneList.sources.num == 0) {
		obs_frontend_source_list_free(&sceneList);
		PLS_WARN(nodeMgrModuleName, "exportBuildConfig: no scenes to export");
		return false;
	}

	obs_video_info ovi = {};
	obs_get_video_info(&ovi);
	float canvasW = ovi.base_width > 0 ? static_cast<float>(ovi.base_width) : 1920.f;
	float canvasH = ovi.base_height > 0 ? static_cast<float>(ovi.base_height) : 1080.f;

	QJsonArray scenesItemArray;

	for (size_t si = 0; si < sceneList.sources.num; ++si) {
		obs_source_t *sceneSrc = sceneList.sources.array[si];
		obs_scene_t *scene = obs_scene_from_source(sceneSrc);
		if (!scene) {
			// obs_scene_enum_items() itself no-ops on a null scene, so this can't crash, but
			// silently skipping an entry here would still be an invisible export gap.
			PLS_WARN(nodeMgrModuleName, "exportBuildConfig: source '%s' is not a scene, skipping", obs_source_get_name(sceneSrc));
			continue;
		}

		// ── 2. Enumerate scene items ─────────────────────────────────────
		struct ItemCollector {
			QJsonArray items;
			float canvasW;
			float canvasH;
			PLSNodeManager *mgr;
		} collector;
		collector.canvasW = canvasW;
		collector.canvasH = canvasH;
		collector.mgr = this;

		obs_scene_enum_items(
			scene,
			[](obs_scene_t *, obs_sceneitem_t *item, void *data) -> bool {
				auto *c = static_cast<ItemCollector *>(data);
				obs_source_t *src = obs_sceneitem_get_source(item);
				if (!src)
					return true;

				const char *srcId = obs_source_get_id(src);
				NodeType nodeType = c->mgr->getNodeTypeById(QString::fromUtf8(srcId));
				if (nodeType == NodeType::UndefinedNode) {
					PLS_WARN(nodeMgrModuleName, "exportBuildConfig: unsupported source id '%s', skipping", srcId ? srcId : "");
					return true;
				}

				obs_data_t *settings = obs_source_get_settings(src);
				obs_data_t *priSettings = obs_source_get_private_settings(src);

				QJsonObject contentJson;
				contentJson["nodeType"] = c->mgr->nodeTypeValueToKey(nodeType);
				contentJson["schemaVersion"] = "1.0";
				if (!c->mgr->exportLoadInfo(settings, priSettings, nodeType, contentJson)) {
					PLS_WARN(nodeMgrModuleName, "exportBuildConfig: exportLoadInfo failed for source id '%s', skipping", srcId ? srcId : "");
					obs_data_release(settings);
					obs_data_release(priSettings);
					return true;
				}

				obs_data_release(settings);
				obs_data_release(priSettings);

				// For group sources, export children as flat items BEFORE the group entry
				// and record their names in childrenIds (old-format, backward compatible with
				// old PRISM PLSOverlayNode import).  content.settings already contains the
				// OBS-native group data written by exportLoadInfo/PLSBaseNode::doExport,
				// which is used by new-code Path A on re-import.
				QJsonArray groupChildrenIds;
				bool isGroup = obs_sceneitem_is_group(item);
				if (isGroup) {
					struct ChildFlatExporter {
						QJsonArray *items;
						QJsonArray *childrenIds;
						QSet<QString> exported;
						PLSNodeManager *mgr;
						float canvasW;
						float canvasH;
					} cfe{&c->items, &groupChildrenIds, {}, c->mgr, c->canvasW, c->canvasH};

					obs_sceneitem_group_enum_items(
						item,
						[](obs_scene_t *, obs_sceneitem_t *ci, void *d) -> bool {
							auto *e = static_cast<ChildFlatExporter *>(d);
							obs_source_t *csrc = obs_sceneitem_get_source(ci);
							if (!csrc) return true;
							QString cname = QString::fromUtf8(obs_source_get_name(csrc));
							if (e->exported.contains(cname)) return true;

							const char *cid = obs_source_get_id(csrc);
							NodeType ctype = e->mgr->getNodeTypeById(QString::fromUtf8(cid));
							if (ctype == NodeType::UndefinedNode) {
								PLS_WARN(nodeMgrModuleName, "exportBuildConfig: unsupported group child source id '%s', skipping", cid ? cid : "");
								return true;
							}
							e->exported.insert(cname);
							e->childrenIds->append(cname);

							obs_data_t *cs2 = obs_source_get_settings(csrc);
							obs_data_t *cp2 = obs_source_get_private_settings(csrc);
							QJsonObject childContent;
							childContent["nodeType"] = e->mgr->nodeTypeValueToKey(ctype);
							childContent["schemaVersion"] = "1.0";
							if (!e->mgr->exportLoadInfo(cs2, cp2, ctype, childContent)) {
								PLS_WARN(nodeMgrModuleName, "exportBuildConfig: exportLoadInfo failed for group child source id '%s', skipping", cid ? cid : "");
								obs_data_release(cs2);
								obs_data_release(cp2);
								return true;
							}
							obs_data_release(cs2);
							obs_data_release(cp2);

							vec2 cpos = {}, cscale = {};
							obs_sceneitem_get_pos(ci, &cpos);
							obs_sceneitem_get_scale(ci, &cscale);
							float crot = static_cast<float>(obs_sceneitem_get_rot(ci));
							obs_sceneitem_crop ccrop = {};
							obs_sceneitem_get_crop(ci, &ccrop);
							vec2 cbounds = {};
							obs_sceneitem_get_bounds(ci, &cbounds);

							QJsonObject cCropObj;
							cCropObj["top"] = ccrop.top;
							cCropObj["bottom"] = ccrop.bottom;
							cCropObj["left"] = ccrop.left;
							cCropObj["right"] = ccrop.right;
							QJsonObject cBoundsObj;
							cBoundsObj["x"] = static_cast<double>(cbounds.x);
							cBoundsObj["y"] = static_cast<double>(cbounds.y);

							QJsonObject childItem;
							childItem["sceneNodeType"] = e->mgr->sceneNodeTypeValueToKey(PLSNodeManager::SceneNodeType::Item).toLower();
							childItem["id"] = cname;
							childItem["name"] = cname;
							childItem["display"] = cname;
							childItem["x"] = static_cast<double>(cpos.x / e->canvasW);
							childItem["y"] = static_cast<double>(cpos.y / e->canvasH);
							childItem["scaleX"] = static_cast<double>(cscale.x / e->canvasW);
							childItem["scaleY"] = static_cast<double>(cscale.y / e->canvasH);
							childItem["rotation"] = static_cast<double>(crot);
							childItem["mixerHidden"] = obs_source_get_audio_mixers(csrc) == 0;
							childItem["visible"] = obs_sceneitem_visible(ci);
							childItem["align"] = static_cast<int>(obs_sceneitem_get_alignment(ci));
							childItem["bounds_type"] = static_cast<int>(obs_sceneitem_get_bounds_type(ci));
							childItem["bounds_align"] = static_cast<int>(obs_sceneitem_get_bounds_alignment(ci));
							childItem["bounds"] = cBoundsObj;
							childItem["crop"] = cCropObj;
							childItem["filters"] = QJsonArray();
							childItem["content"] = childContent;
							e->items->append(childItem);
							return true;
						},
						&cfe);
				}

				// Position and scale: stored normalised (0.0–1.0 of canvas) in config.json
				vec2 pos = {}, scale = {};
				obs_sceneitem_get_pos(item, &pos);
				obs_sceneitem_get_scale(item, &scale);
				float rotation = static_cast<float>(obs_sceneitem_get_rot(item));

				obs_sceneitem_crop crop = {};
				obs_sceneitem_get_crop(item, &crop);

				QJsonObject cropObj;
				cropObj["top"] = crop.top;
				cropObj["bottom"] = crop.bottom;
				cropObj["left"] = crop.left;
				cropObj["right"] = crop.right;

				vec2 bounds = {};
				obs_sceneitem_get_bounds(item, &bounds);
				QJsonObject boundsObj;
				boundsObj["x"] = static_cast<double>(bounds.x);
				boundsObj["y"] = static_cast<double>(bounds.y);

				QJsonObject itemJson;
				if (isGroup) {
					itemJson["sceneNodeType"] = c->mgr->sceneNodeTypeValueToKey(PLSNodeManager::SceneNodeType::Folder).toLower();
					itemJson["childrenIds"] = groupChildrenIds;
				} else {
					itemJson["sceneNodeType"] = c->mgr->sceneNodeTypeValueToKey(PLSNodeManager::SceneNodeType::Item).toLower();
				}
				const QString srcName = QString::fromUtf8(obs_source_get_name(src));
				// Top-level items/groups must carry an "id", mirroring group children (see
				// childItem["id"] = cname above): PLSSceneItemNode::load()/PLSGroupNode::load()
				// read this back as sceneItemId, which addSceneItemsInfo() uses as its map key.
				// Without it, every top-level entry's sceneItemId collapses to "" on re-import,
				// so only the last one survives in sceneItemsMap/sceneItemsInGroup.
				itemJson["id"] = srcName;
				itemJson["name"] = srcName;
				itemJson["display"] = srcName;
				itemJson["x"] = static_cast<double>(pos.x / c->canvasW);
				itemJson["y"] = static_cast<double>(pos.y / c->canvasH);
				itemJson["scaleX"] = static_cast<double>(scale.x / c->canvasW);
				itemJson["scaleY"] = static_cast<double>(scale.y / c->canvasH);
				itemJson["rotation"] = static_cast<double>(rotation);
				itemJson["mixerHidden"] = obs_source_get_audio_mixers(src) == 0;
				itemJson["visible"] = obs_sceneitem_visible(item);
				itemJson["align"] = static_cast<int>(obs_sceneitem_get_alignment(item));
				itemJson["bounds_type"] = static_cast<int>(obs_sceneitem_get_bounds_type(item));
				itemJson["bounds_align"] = static_cast<int>(obs_sceneitem_get_bounds_alignment(item));
				itemJson["bounds"] = boundsObj;
				itemJson["crop"] = cropObj;
				itemJson["filters"] = QJsonArray();
				itemJson["content"] = contentJson;

				c->items.append(itemJson);
				return true;
			},
			&collector);

		QJsonObject slotsNode;
		slotsNode["nodeType"] = nodeTypeValueToKey(NodeType::SlotsNode);
		slotsNode["schemaVersion"] = "1.0";
		slotsNode["items"] = collector.items;

		QJsonObject sceneEntry;
		sceneEntry["name"] = QString::fromUtf8(obs_source_get_name(sceneSrc));
		sceneEntry["sceneId"] = QString::fromUtf8(obs_source_get_uuid(sceneSrc));
		sceneEntry["slots"] = slotsNode;

		scenesItemArray.append(sceneEntry);
	}

	obs_frontend_source_list_free(&sceneList);

	// ── 3. Build transition info ─────────────────────────────────────────────
	obs_source_t *curTransition = obs_frontend_get_current_transition();
	QJsonObject transitionNode;
	transitionNode["nodeType"] = nodeTypeValueToKey(NodeType::TransitionNode);
	transitionNode["schemaVersion"] = "1.0";
	if (curTransition) {
		transitionNode["type"] = QString::fromUtf8(obs_source_get_id(curTransition));
		transitionNode["name"] = QString::fromUtf8(obs_source_get_name(curTransition));
		obs_data_t *tSettings = obs_source_get_settings(curTransition);
		QJsonObject tSettingsJson;
		const char *tJson = obs_data_get_json(tSettings);
		if (!pls_is_empty(tJson)) {
			QByteArray arr(tJson);
			tSettingsJson = QJsonDocument::fromJson(arr).object();
		}
		obs_data_release(tSettings);

		// obs_stinger_transition stores its video file(s) as absolute paths in "path" and
		// (optionally, for separate-file track mattes) "track_matte_path". Copy them into the
		// export dir and rewrite to relative filenames, same as PLSMediaNode::doExport() does
		// for regular media sources, so the exported .overlay is self-contained.
		if (tSettingsJson.contains("path")) {
			const QString srcPath = tSettingsJson["path"].toString();
			const QString rel = copyResourceToExportDir(srcPath, exportDir);
			tSettingsJson["path"] = rel.isEmpty() ? srcPath : rel;
		}
		if (QString trackMattePath = tSettingsJson["track_matte_path"].toString(); !trackMattePath.isEmpty()) {
			const QString rel = copyResourceToExportDir(trackMattePath, exportDir);
			tSettingsJson["track_matte_path"] = rel.isEmpty() ? trackMattePath : rel;
		}

		transitionNode["settings"] = tSettingsJson;
		obs_source_release(curTransition);
	}
	transitionNode["duration"] = static_cast<int>(obs_frontend_get_transition_duration());

	// ── 4. Assemble root node ────────────────────────────────────────────────
	QJsonObject scenesNode;
	scenesNode["nodeType"] = nodeTypeValueToKey(NodeType::ScenesNode);
	scenesNode["schemaVersion"] = "1.0";
	scenesNode["items"] = scenesItemArray;

	QJsonObject rootJson;
	rootJson["nodeType"] = nodeTypeValueToKey(NodeType::RootNode);
	rootJson["schemaVersion"] = "1.0";
	rootJson["scenes"] = scenesNode;
	rootJson["transition"] = transitionNode;

	// ── 5. Write config.json ─────────────────────────────────────────────────
	QString configPath = exportDir + "/config.json";
	QString writeError;
	if (!pls_write_json(configPath, rootJson, &writeError)) {
		PLS_WARN(nodeMgrModuleName, "exportBuildConfig: write failed: %s", qUtf8Printable(writeError));
		return false;
	}
	if (outputConfigPath)
		*outputConfigPath = configPath;

	PLS_INFO(nodeMgrModuleName, "exportBuildConfig: config.json written to %s", qUtf8Printable(configPath));
	return true;
}

// ─── doExport() implementations ───────────────────────────────────────────────

// PLSImageNode: config.json format uses top-level "filename" (relative path).
bool PLSImageNode::doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param)
{
	Q_UNUSED(priSettings)
	Q_UNUSED(param)
	const QString srcPath = QString::fromUtf8(obs_data_get_string(settings, "file"));
	const QString rel = copyResourceToExportDir(srcPath, PLSNodeManagerPtr->getExportDir());
	output["filename"] = rel.isEmpty() ? srcPath : rel;
	return true;
}

// PLSMediaNode: config.json format uses top-level "filename" + optional "settings".
bool PLSMediaNode::doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param)
{
	if (!PLSBaseNode::doExport(settings, priSettings, output, param))
		return false;
	const QString srcPath = QString::fromUtf8(obs_data_get_string(settings, "local_file"));
	const QString rel = copyResourceToExportDir(srcPath, PLSNodeManagerPtr->getExportDir());
	output["filename"] = rel.isEmpty() ? srcPath : rel;
	// Remove "local_file" from serialised settings; config.json uses "filename" at top level.
	QJsonObject s = output["settings"].toObject();
	s.remove("local_file");
	output["settings"] = s;
	return true;
}

// PLSMusicPlaylistNode: local file paths are in private_settings["play list"][*]["music"].
bool PLSMusicPlaylistNode::doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param)
{
	if (!PLSBaseNode::doExport(settings, priSettings, output, param))
		return false;
	QJsonObject pri = output["private_settings"].toObject();
	QJsonArray playlist = pri["play list"].toArray();
	for (int i = 0; i < playlist.size(); ++i) {
		QJsonObject entry = playlist[i].toObject();
		if (!entry["is_local_file"].toBool())
			continue;
		const QString srcPath = entry["music"].toString();
		const QString rel = copyResourceToExportDir(srcPath, PLSNodeManagerPtr->getExportDir());
		if (!rel.isEmpty())
			entry["music"] = rel;
		playlist[i] = entry;
	}
	pri["play list"] = playlist;
	output["private_settings"] = pri;
	return true;
}

bool PLSPrismStickerNode::doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param)
{
	if (!PLSBaseNode::doExport(settings, priSettings, output, param))
		return false;
	const auto copyFile = [](const QString &path) {
		return copyResourceToExportDir(path, PLSNodeManagerPtr->getExportDir());
	};
	for (const auto *key : {"settings", "private_settings"})
		output[key] = localStickerSettings(output.value(key).toObject(), copyFile);
	return true;
}

// PLSImageSlideShowNode: file paths in settings["files"][*]["value"].
bool PLSImageSlideShowNode::doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param)
{
	if (!PLSBaseNode::doExport(settings, priSettings, output, param))
		return false;
	const QString exportDir = PLSNodeManagerPtr->getExportDir();
	QJsonObject s = output["settings"].toObject();
	QJsonArray files = s["files"].toArray();
	for (int i = 0; i < files.size(); ++i) {
		QJsonObject entry = files[i].toObject();
		const QString srcPath = entry["value"].toString();
		const QString rel = copyResourceToExportDir(srcPath, exportDir);
		if (!rel.isEmpty())
			entry["value"] = rel;
		files[i] = entry;
	}
	s["files"] = files;
	output["settings"] = s;
	return true;
}

// PLSVlcVideoNode: file paths in settings["playlist"][*]["value"] (skip NotAFileOrFolder entries).
bool PLSVlcVideoNode::doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param)
{
	if (!PLSBaseNode::doExport(settings, priSettings, output, param))
		return false;
	const QString exportDir = PLSNodeManagerPtr->getExportDir();
	QJsonObject s = output["settings"].toObject();
	QJsonArray playlist = s["playlist"].toArray();
	for (int i = 0; i < playlist.size(); ++i) {
		QJsonObject entry = playlist[i].toObject();
		if (entry["NotAFileOrFolder"].toBool())
			continue;
		const QString srcPath = entry["value"].toString();
		const QString rel = copyResourceToExportDir(srcPath, exportDir);
		if (!rel.isEmpty())
			entry["value"] = rel;
		playlist[i] = entry;
	}
	s["playlist"] = playlist;
	output["settings"] = s;
	return true;
}
