/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include <functional>

#include <QString>
#include <QObject>
#include <QJsonObject>
#include <QJsonArray>
#include <QSet>
#include <QStringList>

#include <obs-module.h>

#include "SceneTemplateModel.h"

// ─── Node error codes ─────────────────────────────────────────────────────────
enum class NodeErrorType { Ok, FileNotExisted, FileContentError, UnregisterNode, SourceHasUpdate, SourceNotRegistered, NodeNotMatch, SaveFileError, SourceSkip, Unknown };

// ─── PLSOverlayNode — abstract node parser ────────────────────────────────────
class PLSOverlayNode : public QObject {
	Q_OBJECT
public:
	// Parse nodeType from config.json.
	virtual NodeErrorType load(const QJsonObject &content) = 0;

	// Save to OBS scene collection format.
	virtual void save(QJsonObject &output) = 0;

	// Export path is not used for template install; default impl returns false.
	virtual bool doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param = nullptr)
	{
		Q_UNUSED(settings)
		Q_UNUSED(priSettings)
		Q_UNUSED(output)
		Q_UNUSED(param)
		return false;
	}
};

// ─── Concrete node classes ────────────────────────────────────────────────────

class PLSBaseNode : public PLSOverlayNode {
	Q_OBJECT
public:
	explicit PLSBaseNode(const QString &sourceId = "");
	NodeErrorType load(const QJsonObject &content);
	virtual bool checkSourceRegistered();
	bool checkHasUpdate();
	void setForceUpdateSource(bool update);
	void save(QJsonObject &output);
	virtual void clear();
	bool doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param = nullptr);

	QString getSourceId();

protected:
	QJsonObject outputObject;
	QString sourceId;
	bool forceUpdateSource = false;
};

class PLSRootNode : public PLSBaseNode {
	Q_OBJECT
	using PLSBaseNode::PLSBaseNode;

public:
	NodeErrorType load(const QJsonObject &rootObject);
	void save(QJsonObject &output);
	void clear() override;

private:
	NodeErrorType loadScenes(const QJsonObject &scenesObject);
	NodeErrorType loadTransitions(const QJsonObject &transitionsObject);

private:
	QString schemaVersion;
	QString nodeType;
	QJsonObject scenesOutputObject;
	QJsonObject transitionsOutputObject;
};

class PLSScenesNode : public PLSBaseNode {
	Q_OBJECT
	using PLSBaseNode::PLSBaseNode;

public:
	NodeErrorType load(const QJsonObject &scenesObject);
	void save(QJsonObject &output);
	void clear() override;

	struct SceneInfo {
		QString name;
		QString sceneId;
		QJsonObject scenesInfo;
	};

private:
	QString schemaVersion;
	QVector<SceneInfo> sceneInfoVec;
};

class PLSSceneSourceNode : public PLSBaseNode {
	Q_OBJECT
	using PLSBaseNode::PLSBaseNode;

public:
	NodeErrorType load(const QJsonObject &scenesObject);
};

class PLSSlotsNode : public PLSBaseNode {
	Q_OBJECT
	using PLSBaseNode::PLSBaseNode;

public:
	NodeErrorType load(const QJsonObject &slotsObject);
	void save(QJsonObject &output);
	void clear() override;

private:
	QString schemaVersion;
	QString nodeType;
	QVector<QJsonObject> outputObjects;
};

class PLSGroupNode : public PLSBaseNode {
	Q_OBJECT
	using PLSBaseNode::PLSBaseNode;

public:
	NodeErrorType load(const QJsonObject &slotsObject);
	void save(QJsonObject &output);
	void clear() override;

private:
	QJsonObject outputObjects;
};


class PLSSceneItemNode : public PLSBaseNode {
	Q_OBJECT
	using PLSBaseNode::PLSBaseNode;

public:
	NodeErrorType load(const QJsonObject &slotsObject);
	void save(QJsonObject &output);
	void clear() override;

private:
	struct CropInfo {
		int left = 0;
		int top = 0;
		int right = 0;
		int bottom = 0;
	};

	struct ContentInfo {
		QString schemaVersion;
		QString nodeType;
	};

	QString id;
	QString sceneNodeType;
	QString name;
	QString display;
	float x = 0;
	float y = 0;
	float scaleX = 0;
	float scaleY = 0;
	float rotation = 0;
	int align = -1;
	int boundsType = -1;
	int boundsAlign = -1;
	float boundsX = 0;
	float boundsY = 0;

	CropInfo crop;
	QJsonArray filters;

	bool mixerHidden = false;
	bool visible = true;

	ContentInfo content;

	QJsonObject outputSettings;
	QJsonObject privateSettings;
};

class PLSGameCaptureNode : public PLSBaseNode {
	Q_OBJECT
	using PLSBaseNode::PLSBaseNode;

public:
	NodeErrorType load(const QJsonObject &content);
	void save(QJsonObject &output);

private:
	QString placeholderFile;
	int width = 0;
	int height = 0;
};

class PLSMediaNode : public PLSBaseNode {
	Q_OBJECT
	using PLSBaseNode::PLSBaseNode;

public:
	NodeErrorType load(const QJsonObject &content);
	void save(QJsonObject &output);
	bool doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param = nullptr) override;

private:
	QString localFile;
};

class PLSImageNode : public PLSBaseNode {
	Q_OBJECT
	using PLSBaseNode::PLSBaseNode;

public:
	NodeErrorType load(const QJsonObject &content);
	void save(QJsonObject &output);
	bool doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param = nullptr) override;

private:
	QString fileName;
};


// GDIP_TEXT_SOURCE_ID_V2 ("text_gdiplus_v2") is registered on Windows builds that still ship
// the legacy text source, but the current OBS build registers "text_gdiplus_v3" instead. The
// TextNode parser is re-registered with this class on Windows (see PLSNodeManager's node-map
// setup) so checkSourceRegistered() accepts either id, instead of only whichever one this
// object's own sourceId happens to be -- both remain mapped to NodeType::TextNode in idMap.
class PLSTextNode : public PLSBaseNode {
	Q_OBJECT
public:
	PLSTextNode(const QString &sourceId, const QString &alternateSourceId) : PLSBaseNode(sourceId), alternateSourceId(alternateSourceId) {}
	bool checkSourceRegistered() override;

private:
	QString alternateSourceId;
};

class PLSTransitionNode : public PLSBaseNode {
	Q_OBJECT
	using PLSBaseNode::PLSBaseNode;

public:
	NodeErrorType load(const QJsonObject &content);
	void save(QJsonObject &output);

private:
	QJsonObject outputObject;
};

class PLSMusicPlaylistNode : public PLSBaseNode {
	Q_OBJECT
	using PLSBaseNode::PLSBaseNode;

public:
	NodeErrorType load(const QJsonObject &content);
	bool doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param = nullptr) override;
};

class PLSPrismStickerNode : public PLSBaseNode {
	Q_OBJECT
	using PLSBaseNode::PLSBaseNode;

public:
	NodeErrorType load(const QJsonObject &content);
	bool doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param = nullptr) override;
};

class PLSImageSlideShowNode : public PLSBaseNode {
	Q_OBJECT
	using PLSBaseNode::PLSBaseNode;

public:
	NodeErrorType load(const QJsonObject &content);
	bool doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param = nullptr) override;
};

class PLSVlcVideoNode : public PLSBaseNode {
	Q_OBJECT
	using PLSBaseNode::PLSBaseNode;

public:
	NodeErrorType load(const QJsonObject &content);
	bool doExport(obs_data_t *settings, obs_data_t *priSettings, QJsonObject &output, void *param = nullptr) override;
};

// ─── PLSNodeManager ───────────────────────────────────────────────────────────

const static QString OVERLAY_FILE = ".overlay";
static const char *FROM_SCENE_TEMPLATE = "fromSceneTemplate";
static const char *SCENE_TEMPLATE_MODULE_KEY = "prism-scene-template";


struct SourceUpgradeDefaultInfo {
	int width = 0;
	int height = 0;
	QString id;
};

class PLSNodeManager : public QObject {
	Q_OBJECT

public:
	enum class NodeType {
		RootNode = 0,
		ScenesNode,
		SlotsNode,
		GroupNode,
		GameCaptureNode,
		MacScreenCaptureNode,
		WindowCaptureNode,
		DisplayCaptureNode,
		DisplayCapturePartNode,
		AudioInputCaptureNode,
		AudioOutputCaptureNode,
		AudioOutputCaptureNodeV2,
		AppAudioCaptureNode,
		Spout2CaptureNode,
		ImageNode,
		ImageSlideShowNode,
		TextNode,
		WebcamNode,
		MacosAvcaptureNode,
		MacosAvcaptureFastNode,
		VideoNode,
		VlcVideoNode,
		SceneItemNode,
		SceneSourceNode,
		WidgetNode,
		TransitionNode,
		VirtualTemplateNode,
		MusicPlaylistNode,
		ColorNode,
		AudioVisualizerNode,
		PrismStickerNode,
		LocalStickerNode,
		ClockWidgetNode,
		UndefinedNode
	};
	Q_ENUM(NodeType)

	enum class SceneNodeType { Item, Folder };
	Q_ENUM(SceneNodeType)

	using NodeMap = QMap<NodeType, PLSBaseNode *>;
	using SceneItemMap = QMap<QString, QVector<QJsonObject>>;
	using SceneItemTypeMap = QMap<QString, QJsonObject>;
	using SceneItemUuidMap = QMap<int64_t, QString>;
	using SceneUuidMap = QMap<QString, QString>;

	// Functional registration types — for sourceId-based parser registration
	// that does not require modifying the NodeType enum.
	using LoadFn   = std::function<NodeErrorType(const QJsonObject &, QJsonObject &)>;
	using ExportFn = std::function<bool(obs_data_t *, obs_data_t *, QJsonObject &)>;

	static PLSNodeManager *instance();
	~PLSNodeManager();

	// Read scene names from config.json inside the template resource path.
	QList<QString> getScenesNames(const SceneTemplateItem &data);

	NodeErrorType loadConfig(const QString &templateName, const QString &path, QString &outputPath);

	NodeErrorType loadNodeInfo(const QString &nodeType, const QJsonObject &content, QJsonObject &output);
	bool exportLoadInfo(obs_data_t *settings, obs_data_t *priSettings, NodeType nodeType, QJsonObject &output, void *param = nullptr);

	// Register a parser by OBS source-id, bypassing the NodeType enum.
	// External plugins call this from their obs_module_load() to add import/export
	// support without modifying PLSNodeManager.h.
	// Overrides any existing registration for the same sourceId.
	void registerSourceParser(const QString &sourceId, PLSBaseNode *parser);
	void registerSourceParser(const QString &sourceId, LoadFn loadFn, ExportFn exportFn = {});

	void clear();
	QString getConfigDataPath();

	NodeType getNodeTypeById(const QString &sourceId);

	NodeType nodeTypeKeyToValue(const QString &nodeType);
	QString nodeTypeValueToKey(NodeType nodeType);

	SceneNodeType sceneNodeTypeKeyToValue(const QString &nodeType);
	QString sceneNodeTypeValueToKey(SceneNodeType nodeType);

	void addSceneItemsInfo(const QString &sceneItemId, const QJsonObject &obejct);
	bool getSceneItemIsGroup(const QString &sceneItemId);
	bool getSceneItemInGroup(const QString &sceneItemId);
	void setSceneItemInGroup(const QString &sceneItemId, bool inGroup);
	QJsonObject getSceneItemsInfo(const QString &sceneItemId);

	QString getSceneItemUuidInfo(const int64_t &sceneItemId);
	void setSceneItemUuidInfo(SceneItemUuidMap uuidMap);

	QString getSceneUuidInfo(const QString &sceneName);
	void setSceneUuidInfo(SceneUuidMap uuidMap);

	void setTemplatesPath(const QString &templatesPath);
	QString getTemplatesPath();

	// Export API — call setExportDir/Name before exportBuildConfig
	void setExportDir(const QString &dir);
	void setExportName(const QString &name);
	QString getExportDir() const;
	// Build config.json and copy resource files into exportDir from current OBS state.
	// Returns false if there are no scenes or if writing config.json fails.
	bool exportBuildConfig(const QString &templateName, const QString &exportDir, QString *outputConfigPath = nullptr);


	bool checkSourceHasUpgrade(const QString &id);
	SourceUpgradeDefaultInfo getSourceUpgradeDefaultInfo(const QString &id);
	QString getSourceUpgradeId(const QString &id);

private:
	void registerNodeParser();
	void registerPrismSource();
	void registerObsDefaultSource();
	PLSNodeManager();
	void addNode(NodeType type, PLSBaseNode *baseNode);
	void deleteNode();


private:
	NodeMap nodeMap;
	QMap<QString, PLSBaseNode *> sourceIdMap; // sourceId-keyed, owns its entries
	QMap<QString, NodeType> idMap;
	SceneUuidMap sceneUuidMap;
	SceneItemTypeMap sceneItemsMap;
	SceneItemUuidMap sceneItemUuidMap;
	// Tracked separately from sceneItemsMap so group membership doesn't depend on parse order:
	// a group's slot can appear before or after its children's slots in config.json, and
	// setSceneItemInGroup() must not silently drop the flag if the child isn't registered yet.
	QSet<QString> sceneItemsInGroup;
	QString templatesPath;

	QMap<QString, QString> sourceUpdateMap;
	QMap<QString, SourceUpgradeDefaultInfo> sourceUpgradeDefaultInfo;


	QString m_exportDir;
	QString m_exportName;
};

#define PLSNodeManagerPtr PLSNodeManager::instance()
using SNodeType = PLSNodeManager::NodeType;
