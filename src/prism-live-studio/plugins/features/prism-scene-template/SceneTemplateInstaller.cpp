/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "SceneTemplateInstaller.h"
#include "PLSNodeManager.h"
#include "PLSSceneTemplateResourceMgr.h"
#include "SceneTemplateWritableProbe.h"
#include "SceneTemplateHelpers.h"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>
#include <util/platform.h>
#include <obs.hpp>

#include <libprism.h>

#include <QApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QSettings>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QVersionNumber>
#include <QWidget>

#include <memory>
#include <optional>

#include "liblog.h"
#include "libutils-api.h"
#include "libresource.h"
#include "prism-version.h"

#include <IOBSBasicAPI.h>
#include <IOutputSettingGuide.h>
#include <InstanceManager.h>

static const char *MODULE_NAME = "SceneTemplateInstaller";

// Mirror OBS's GetFileSafeName: spaces → '_', non-alnum-non-'_' → removed.
static QString obsFileSafeName(const QString &name)
{
	QString safe;
	for (const QChar &c : name) {
		if (c.isLetterOrNumber() || c == QLatin1Char('_'))
			safe += c;
		else if (c.isSpace())
			safe += QLatin1Char('_');
	}
	return safe.isEmpty() ? QStringLiteral("UnnamedCollection") : safe;
}

// Mirror OBS's GetClosestUnusedFileName: try safeName.json, safeNameN.json (N=2,3,...).
static QString obsClosestUnusedJson(const QString &scenesDir, const QString &safeName)
{
	QString candidate = safeName + QStringLiteral(".json");
	if (!QFile::exists(scenesDir + QLatin1Char('/') + candidate))
		return candidate;
	for (int i = 2; i < 100000; ++i) {
		candidate = safeName + QString::number(i) + QStringLiteral(".json");
		if (!QFile::exists(scenesDir + QLatin1Char('/') + candidate))
			return candidate;
	}
	return {};
}

static bool blockSceneTemplateInstallWhileOutputActive()
{
	// Use the menu guard's raw ON/pending/starting state, not only canvas readiness.
	calldata_t data;
	calldata_init(&data);
	const bool called = proc_handler_call(obs_get_proc_handler(), "prism_dual_output_should_block_scene_collection_action", &data);
	const bool blocked = called ? calldata_bool(&data, "blocked")
				    : (pls::isDualOutputON() && (obs_video_active() || obs_frontend_streaming_active() || obs_frontend_recording_active() ||
							 obs_frontend_replay_buffer_active() || obs_frontend_virtualcam_active()));
	calldata_free(&data);
	if (!blocked)
		return false;

	auto *mainWin = static_cast<QWidget *>(obs_frontend_get_main_window());
	sceneTemplateAlertView(mainWin, QString::fromUtf8(obs_module_text("SceneTemplate.DualOutput.UnavailableWhileOutputActive")),
			       QString::fromUtf8(obs_module_text("SceneTemplate.DualOutput.CannotChangeWhileLive")), {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
	return true;
}

static bool applySceneTemplateResolution(int width, int height)
{
	auto guide = pls_query_instance<pls::IOutputSettingGuide>(pls::IID::OutputSettingGuide);
	if (!guide) {
		PLS_WARN(MODULE_NAME, "applySceneTemplateResolution: IOutputSettingGuide instance not available");
		return false;
	}

	return guide->setResolutionKeepFPS(width, height, /*changeCanvas=*/true);
}

// obs_frontend_add_scene_collection() activates a blank collection and queues an async
// SaveProject() for its auto-created default scene (see OBSBasic::Load's "no file" branch).
// Queuing our write behind that (same-thread FIFO via QueuedConnection) lets the default
// scene's save land first, then we overwrite destFilePath with the real content and reload
// the (still current) collection in place via pls::IOBSBasicAPI::reloadCurrentSceneCollection()
// (PRISM's own OBSBasic bridge, wired up by pls_check_core_modules() in OBSBasic.cpp -- no
// need for a dedicated obs-frontend-api patch just to expose this one call).
// This never activates any other, unrelated scene collection, so it avoids both the preview
// flash and the missing-files dialog previously caused by switching through one.
static void finalizeSceneCollectionInstall(const QString &destFilePath, const QByteArray &collectionJson, SceneTemplateInstallFinishedCallback onFinished,
					  std::optional<SceneTemplateItem> catalogItem = std::nullopt)
{
	QMetaObject::invokeMethod(
		qApp,
		[destFilePath, collectionJson, onFinished, catalogItem]() {
			// Outputs can start after creating the collection and before this queued reload.
			if (blockSceneTemplateInstallWhileOutputActive()) {
				if (onFinished)
					onFinished(SceneTemplateInstallResult::FailureHandled);
				return;
			}
			const QByteArray destFilePathUtf8 = destFilePath.toUtf8();
			// Same write-temp-then-atomically-replace mechanism OBS itself uses for scene
			// collection saves (OBSBasic's obs_data_save_json_safe(..., "tmp", nullptr)).
			bool ok = os_quick_write_utf8_file_safe(destFilePathUtf8.constData(), collectionJson.constData(), static_cast<size_t>(collectionJson.size()), false, "tmp", nullptr);
			if (!ok) {
				PLS_WARN(MODULE_NAME, "failed to write scene collection file: file=%s", qUtf8Printable(QFileInfo(destFilePath).fileName()));
				if (!onFinished) {
					auto *mainWin = static_cast<QWidget *>(obs_frontend_get_main_window());
					sceneTemplateAlertView(mainWin, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Install.Failed.Message"), {{QDialogButtonBox::Ok, QObject::tr("OK")}},
						       QDialogButtonBox::Ok);
				}
				if (onFinished)
					onFinished(SceneTemplateInstallResult::Failed);
				return;
			}
			// The saved collection now references these assets even if reloading it fails.
			if (catalogItem)
				catalogItem->keepInstalledPackages();
			if (auto obsBasicAPI = pls_query_instance<pls::IOBSBasicAPI>(pls::IID::OBSBasicAPI); obsBasicAPI) {
				obsBasicAPI->reloadCurrentSceneCollection();
				if (onFinished)
					onFinished(SceneTemplateInstallResult::Success);
			} else {
				PLS_WARN(MODULE_NAME, "finalizeSceneCollectionInstall: IOBSBasicAPI instance not available");
				if (onFinished)
					onFinished(SceneTemplateInstallResult::Failed);
			}
		},
		Qt::QueuedConnection);
}

// Returns true if install should proceed; false only when the user chose to apply a new
// resolution but it could not be changed (an output is currently active).
static bool checkAndApplySceneTemplateResolution(const SceneTemplateItem &item, QWidget *parent)
{
	if (isSceneTemplateAppClosing())
		return false;

	if (item.width() <= 0 || item.height() <= 0)
		return true;

	obs_video_info ovi;
	if (!obs_get_video_info(&ovi) || ovi.base_height == 0)
		return true;
	double baseScale = double(ovi.base_width) / ovi.base_height;
	double templateScale = double(item.width()) / item.height();
	constexpr double kResolutionScaleEpsilon = 0.001;
	if (qAbs(baseScale - templateScale) < kResolutionScaleEpsilon)
		return true;

	bool isHorizontal = item.width() > item.height();
	QString text = obs_module_text(isHorizontal ? "SceneTemplate.Horizontal.Template" : "SceneTemplate.Vertical.Template");
	const auto clickedButton = sceneTemplateAlertView(
		parent, obs_module_text("Alert.title"), text,
		{{QDialogButtonBox::Yes, obs_module_text("SceneTemplate.Change.resolution")}, {QDialogButtonBox::No, obs_module_text("SceneTemplate.Keep.resolution")}}, QDialogButtonBox::No);

	if (isSceneTemplateAppClosing())
		return false;
	if (clickedButton != QDialogButtonBox::Yes)
		return true;

	if (!applySceneTemplateResolution(item.width(), item.height())) {
		PLS_WARN(MODULE_NAME, "installSceneTemplate: failed to change resolution to %dx%d (output active?)", item.width(), item.height());
		// Match old prism's distinction: if the virtual camera is the only thing active (not
		// streaming/recording), show a virtual-cam-specific message; otherwise the generic one.
		bool streamingOrRecording = obs_frontend_streaming_active() || obs_frontend_recording_active();
		bool virtualCamOnly = obs_frontend_virtualcam_active() && !streamingOrRecording;
		sceneTemplateAlertView(parent, obs_module_text("Alert.title"),
				       obs_module_text(virtualCamOnly ? "SceneTemplate.Resolution.VirtualCamIsActive" : "SceneTemplate.Resolution.InputIsActive"),
				       {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
		return false;
	}
	return true;
}

static void installSceneTemplateAfterResourceReady(const SceneTemplateItem &item, SceneTemplateInstallFinishedCallback onFinished)
{
	const auto notifyFinished = [&onFinished](SceneTemplateInstallResult result) {
		if (onFinished)
			onFinished(result);
	};
	if (isSceneTemplateAppClosing()) {
		notifyFinished(SceneTemplateInstallResult::Failed);
		return;
	}

	if (blockSceneTemplateInstallWhileOutputActive()) {
		notifyFinished(SceneTemplateInstallResult::FailureHandled);
		return;
	}

	auto *mainWin = static_cast<QWidget *>(obs_frontend_get_main_window());
	QString versionLimit = item.versionLimit();
	if (!versionLimit.isEmpty()) {
		auto plsVersion = QVersionNumber(PLS_VERSION_MAJOR, PLS_VERSION_MINOR, PLS_VERSION_PATCH);
		auto match = pls_check_version(versionLimit.toUtf8(), plsVersion);
		if (match.has_value() && !match.value()) {
			PLS_WARN(MODULE_NAME, "installSceneTemplate: version limit '%s' not satisfied", qUtf8Printable(versionLimit));
			sceneTemplateAlertView(mainWin, obs_module_text("Alert.title"), QString(obs_module_text("SceneTemplate.Install.Source.Not.Found.Error")).arg(versionLimit),
					       {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
			notifyFinished(SceneTemplateInstallResult::FailureHandled);
			return;
		}
	}

	if (!checkAndApplySceneTemplateResolution(item, mainWin)) {
		notifyFinished(isSceneTemplateAppClosing() ? SceneTemplateInstallResult::Failed : SceneTemplateInstallResult::FailureHandled);
		return;
	}

	// Verify the config.json exists (resource must be fully downloaded).
	const auto config = item.resource.configJsonPath();
	if (config.isEmpty()) {
		PLS_WARN(MODULE_NAME, "installSceneTemplate: no resource path available");
		notifyFinished(SceneTemplateInstallResult::Failed);
		return;
	}

	const auto configJsonDir = QFileInfo(config).absolutePath();

	// Determine a unique collection name.
	QString collectionName = item.title().isEmpty() ? item.itemId() : item.title();
	{
		char **names = obs_frontend_get_scene_collections();
		QStringList existing;
		for (int i = 0; names && names[i]; ++i)
			existing << QString::fromUtf8(names[i]);
		bfree(names);
		if (existing.contains(collectionName)) {
			QString base = collectionName;
			int idx = 2;
			while (existing.contains(collectionName))
				collectionName = QString("%1 (%2)").arg(base).arg(idx++);
		}
	}

	// Ask NodeManager to parse config.json and produce output.json in the resource dir.
	QString outputPath;
	auto err = PLSNodeManager::instance()->loadConfig(collectionName, configJsonDir, outputPath);
	if (err != NodeErrorType::Ok) {
		PLS_WARN(MODULE_NAME, "scene template configuration load failed: item=%s, error=%d", qUtf8Printable(item.itemId()), static_cast<int>(err));
		if (!onFinished)
			sceneTemplateAlertView(mainWin, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Install.Failed.Message"), {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
		PLSNodeManager::instance()->clear();
		notifyFinished(SceneTemplateInstallResult::Failed);
		return;
	}

	if (outputPath.isEmpty() || !QFile::exists(outputPath)) {
		PLS_WARN(MODULE_NAME, "scene template generated file not found: file=%s", qUtf8Printable(QFileInfo(outputPath).fileName()));
		PLSNodeManager::instance()->clear();
		notifyFinished(SceneTemplateInstallResult::Failed);
		return;
	}

	// Read the generated collection JSON.
	QFile srcFile(outputPath);
	if (!srcFile.open(QIODevice::ReadOnly)) {
		PLS_WARN(MODULE_NAME, "installSceneTemplate: cannot read output.json");
		PLSNodeManager::instance()->clear();
		notifyFinished(SceneTemplateInstallResult::Failed);
		return;
	}
	QByteArray collectionJson = srcFile.readAll();
	srcFile.close();

	// Determine the OBS scenes directory. os_get_config_path() is unaware of PRISM's
	// config-dir redirect (obs-studio -> PRISM OBS, see patches/0004-redirect-config-dir-
	// to-prismlivestudio.patch), so use the same product-name-aware helper the rest of
	// prism-live-studio uses instead of hardcoding "obs-studio/basic/scenes".
	QString scenesDir = pls_get_app_user_data_dir_path_pn(QStringLiteral("basic/scenes"), /*mkdir=*/true);

	// OBS's SetupNewSceneCollection does NOT write the .json file immediately.
	// The file is only written by SaveProjectNow() on the first switch-away.
	// Pre-compute the filename OBS will use so we can overwrite it after switch-away.
	QString destFilePath;
	{
		QString safeName = obsFileSafeName(collectionName);
		QString fileName = obsClosestUnusedJson(scenesDir, safeName);
		if (fileName.isEmpty()) {
			PLS_WARN(MODULE_NAME, "installSceneTemplate: no available filename for '%s'", qUtf8Printable(collectionName));
			PLSNodeManager::instance()->clear();
			notifyFinished(SceneTemplateInstallResult::Failed);
			return;
		}
		destFilePath = scenesDir + QLatin1Char('/') + fileName;
	}

	if (!isScenesDirWritable(scenesDir, obsFileSafeName(collectionName), collectionJson)) {
		PLS_WARN(MODULE_NAME, "scene collection directory is not writable");
		if (!onFinished)
			sceneTemplateAlertView(mainWin, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Install.Failed.Message"), {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
		PLSNodeManager::instance()->clear();
		notifyFinished(SceneTemplateInstallResult::Failed);
		return;
	}

	// Resolution/error dialogs above may have processed output-start events.
	if (blockSceneTemplateInstallWhileOutputActive()) {
		PLSNodeManager::instance()->clear();
		notifyFinished(SceneTemplateInstallResult::FailureHandled);
		return;
	}
	if (!obs_frontend_add_scene_collection(collectionName.toUtf8().constData())) {
		PLS_WARN(MODULE_NAME, "failed to add scene collection: collection=%s", qUtf8Printable(collectionName));
		if (!onFinished)
			sceneTemplateAlertView(mainWin, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Install.Failed.Message"), {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
		PLSNodeManager::instance()->clear();
		notifyFinished(SceneTemplateInstallResult::Failed);
		return;
	}

	finalizeSceneCollectionInstall(destFilePath, collectionJson, onFinished, item);

	PLSNodeManager::instance()->clear();
	PLS_INFO(MODULE_NAME, "scene template installation queued: collection=%s", qUtf8Printable(collectionName));
}

void installSceneTemplate(const SceneTemplateItem &item, SceneTemplateInstallFinishedCallback onFinished)
{
	PLS_INFO(MODULE_NAME, "scene template installation started: item=%s", qUtf8Printable(item.itemId()));
	const auto itemId = item.itemId();
	pls::rsm::getResourceManager()->checkItem(
		PLS_RSM_CID_SCENE_TEMPLATES_V2, itemId, QPointer<QObject>(qApp),
		[itemId, onFinished](pls::rsm::Item checkedItem, bool ok) {
			if (ok) {
				installSceneTemplateAfterResourceReady(PLS_SCENE_TEMPLATE_RESOURCE->makeItem(checkedItem, true), onFinished);
				return;
			}

			PLS_SCENE_TEMPLATE_RESOURCE->downloadItem(
				itemId, pls::rsm::ResourceType::Resource, qApp, [onFinished](pls::rsm::Item downloadedItem, pls::rsm::State state) {
					if (state != pls::rsm::State::Ok || !downloadedItem) {
						PLS_WARN(MODULE_NAME, "scene template installation resource download failed: item=%s",
							 downloadedItem ? qUtf8Printable(downloadedItem.itemId()) : "unknown");
						if (onFinished) {
							onFinished(SceneTemplateInstallResult::Failed);
						} else {
							auto *mainWin = static_cast<QWidget *>(obs_frontend_get_main_window());
							sceneTemplateAlertView(mainWin, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Install.Failed.Message"),
									     {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
						}
						return;
					}
					installSceneTemplateAfterResourceReady(PLS_SCENE_TEMPLATE_RESOURCE->makeItem(downloadedItem, true), onFinished);
				});
		},
		pls::rsm::ResourceType::Resource);
}

// Mirrors old prism's findUpdateSceneItem: recurse into groups, stop at the first outdated source.
static bool findUpdateSceneItem(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	obs_source_t *source = obs_sceneitem_get_source(item);
	if (!source)
		return true;

	bool &found = *reinterpret_cast<bool *>(param);
	if (PLSNodeManagerPtr->checkSourceHasUpgrade(QString::fromUtf8(obs_source_get_id(source)))) {
		found = true;
		return false;
	}

	if (obs_sceneitem_is_group(item))
		obs_sceneitem_group_enum_items(item, findUpdateSceneItem, param);

	return true;
}

static bool currentScenesHaveOutdatedSource()
{
	bool found = false;
	obs_frontend_source_list scenes = {};
	obs_frontend_get_scenes(&scenes);
	for (size_t i = 0; i < scenes.sources.num && !found; ++i) {
		obs_scene_t *scene = obs_scene_from_source(scenes.sources.array[i]);
		if (scene)
			obs_scene_enum_items(scene, findUpdateSceneItem, &found);
	}
	obs_frontend_source_list_free(&scenes);
	return found;
}

enum class SceneTemplateCollectionState {
	Unknown,
	NotTemplate,
	Template,
};

static SceneTemplateCollectionState s_currentSceneCollectionState = SceneTemplateCollectionState::Unknown;
static bool s_sceneCollectionChangePending = false;

// Read the legacy root marker once, then persist either result in module data on save.
static SceneTemplateCollectionState readLegacySceneTemplateCollectionState()
{
	config_t *userConfig = obs_frontend_get_user_config();
	if (!userConfig) {
		PLS_WARN(MODULE_NAME, "failed to get user config while migrating legacy scene template marker");
		return SceneTemplateCollectionState::Unknown;
	}

	const char *fileName = config_get_string(userConfig, "Basic", "SceneCollectionFile");
	if (!fileName || !*fileName) {
		PLS_WARN(MODULE_NAME, "active scene collection file is unavailable while migrating legacy scene template marker");
		return SceneTemplateCollectionState::Unknown;
	}

	QString scenesDir = pls_get_app_user_data_dir_path_pn(QStringLiteral("basic/scenes"), /*mkdir=*/false);
	QString filePath = QDir(scenesDir).filePath(QString::fromUtf8(fileName));
	if (!QFile::exists(filePath))
		return SceneTemplateCollectionState::NotTemplate;

	QJsonObject root;
	QString error;
	if (!pls_read_json(root, filePath, &error)) {
		PLS_WARN(MODULE_NAME, "failed to read legacy scene collection marker: file=%s, error=%s", qUtf8Printable(filePath),
			 qUtf8Printable(error));
		return SceneTemplateCollectionState::Unknown;
	}
	return root[FROM_SCENE_TEMPLATE].toBool() ? SceneTemplateCollectionState::Template : SceneTemplateCollectionState::NotTemplate;
}

// OBS passes the active collection's "modules" object to save callbacks on load and save.
// Keeping the flag here avoids reparsing the full collection file on every collection event.
static void onSceneCollectionData(obs_data_t *modules, bool saving, void *)
{
	if (!saving) {
		// A load callback means the target collection followed the normal load path, even if
		// its metadata cannot be read and the state remains Unknown.
		s_sceneCollectionChangePending = false;
		OBSDataAutoRelease sceneTemplateData = modules ? obs_data_get_obj(modules, SCENE_TEMPLATE_MODULE_KEY) : nullptr;
		if (sceneTemplateData && obs_data_has_user_value(sceneTemplateData, FROM_SCENE_TEMPLATE))
			s_currentSceneCollectionState = obs_data_get_bool(sceneTemplateData, FROM_SCENE_TEMPLATE) ? SceneTemplateCollectionState::Template
													  : SceneTemplateCollectionState::NotTemplate;
		else
			s_currentSceneCollectionState = readLegacySceneTemplateCollectionState();
		return;
	}

	if (!modules || s_currentSceneCollectionState == SceneTemplateCollectionState::Unknown)
		return;

	OBSDataAutoRelease sceneTemplateData = obs_data_get_obj(modules, SCENE_TEMPLATE_MODULE_KEY);

	if (!sceneTemplateData)
		sceneTemplateData = obs_data_create();
	if (!sceneTemplateData) {
		PLS_WARN(MODULE_NAME, "failed to create scene template collection metadata");
		return;
	}

	obs_data_set_bool(sceneTemplateData, FROM_SCENE_TEMPLATE, s_currentSceneCollectionState == SceneTemplateCollectionState::Template);
	obs_data_set_obj(modules, SCENE_TEMPLATE_MODULE_KEY, sceneTemplateData);
}

void registerSceneTemplateCollectionDataCallback()
{
	obs_frontend_add_save_callback(onSceneCollectionData, nullptr);
}

void unregisterSceneTemplateCollectionDataCallback()
{
	obs_frontend_remove_save_callback(onSceneCollectionData, nullptr);
	s_currentSceneCollectionState = SceneTemplateCollectionState::Unknown;
	s_sceneCollectionChangePending = false;
}

void beginSceneTemplateCollectionChange()
{
	s_sceneCollectionChangePending = true;
}

void finishSceneTemplateCollectionChange()
{
	if (!s_sceneCollectionChangePending)
		return;

	// OBS does not call on_load when it creates a default collection for a missing or corrupt file.
	s_currentSceneCollectionState = SceneTemplateCollectionState::NotTemplate;
	s_sceneCollectionChangePending = false;
}

void checkSceneTemplateSourceUpdate()
{
	if (isSceneTemplateAppClosing())
		return;
	if (s_currentSceneCollectionState != SceneTemplateCollectionState::Template)
		return;

	if (currentScenesHaveOutdatedSource()) {
		// This runs synchronously inside OBS's scene-collection-changed event dispatch.
		// Defer the modal so it does not open on the frontend event callback stack.
		pls_async_call_mt([]() {
			if (isSceneTemplateAppClosing())
				return;
			auto *mainWin = static_cast<QWidget *>(obs_frontend_get_main_window());
			sceneTemplateAlertView(mainWin, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Install.Source.Has.Update.Tip"), {{QDialogButtonBox::Ok, QObject::tr("OK")}},
				       QDialogButtonBox::Ok);
		});
	}
}
bool isObsSupportExportTemplates()
{
#ifdef Q_OS_WIN
	QSettings settings(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\OBS Studio"), QSettings::NativeFormat);
	return settings.value(QStringLiteral("SupportExportTemplates")).toBool();
#else
	return false;
#endif
}

// ─── Internal helper: install from an already-extracted configDir ─────────────

static bool installFromDir(const QString &baseName, const QString &configDir, QWidget *parent)
{
	if (blockSceneTemplateInstallWhileOutputActive())
		return false;

	// Deduplicate collection name
	QString collectionName = baseName;
	{
		char **names = obs_frontend_get_scene_collections();
		QStringList existing;
		for (int i = 0; names && names[i]; ++i)
			existing << QString::fromUtf8(names[i]);
		bfree(names);
		if (existing.contains(collectionName)) {
			QString base = collectionName;
			int idx = 2;
			while (existing.contains(collectionName))
				collectionName = QString("%1 (%2)").arg(base).arg(idx++);
		}
	}

	QString outputPath;
	auto err = PLSNodeManager::instance()->loadConfig(collectionName, configDir, outputPath);
	if (err != NodeErrorType::Ok) {
		PLS_WARN(MODULE_NAME, "scene template configuration load failed: error=%d", static_cast<int>(err));
		sceneTemplateAlertView(parent, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Install.Failed.Message"), {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
		PLSNodeManager::instance()->clear();
		return false;
	}

	if (outputPath.isEmpty() || !QFile::exists(outputPath)) {
		PLSNodeManager::instance()->clear();
		return false;
	}

	QFile srcFile(outputPath);
	if (!srcFile.open(QIODevice::ReadOnly)) {
		PLSNodeManager::instance()->clear();
		return false;
	}
	QByteArray collectionJson = srcFile.readAll();
	srcFile.close();

	QString scenesDir = pls_get_app_user_data_dir_path_pn(QStringLiteral("basic/scenes"), /*mkdir=*/true);

	// Pre-compute the filename OBS will assign (mirrors GetFileSafeName + GetClosestUnusedFileName).
	// OBS's SetupNewSceneCollection does NOT write the file; it is only written on switch-away.
	QString destFilePath;
	{
		QString safeName = obsFileSafeName(collectionName);
		QString fileName = obsClosestUnusedJson(scenesDir, safeName);
		if (fileName.isEmpty()) {
			PLSNodeManager::instance()->clear();
			return false;
		}
		destFilePath = scenesDir + QLatin1Char('/') + fileName;
	}

	if (!isScenesDirWritable(scenesDir, obsFileSafeName(collectionName), collectionJson)) {
		PLS_WARN(MODULE_NAME, "scene collection directory is not writable");
		sceneTemplateAlertView(parent, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Install.Failed.Message"), {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
		PLSNodeManager::instance()->clear();
		return false;
	}

	if (blockSceneTemplateInstallWhileOutputActive()) {
		PLSNodeManager::instance()->clear();
		return false;
	}
	if (!obs_frontend_add_scene_collection(collectionName.toUtf8().constData())) {
		PLS_WARN(MODULE_NAME, "failed to add scene collection: collection=%s", qUtf8Printable(collectionName));
		sceneTemplateAlertView(parent, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Install.Failed.Message"), {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
		PLSNodeManager::instance()->clear();
		return false;
	}

	finalizeSceneCollectionInstall(destFilePath, collectionJson, {});

	PLSNodeManager::instance()->clear();
	PLS_INFO(MODULE_NAME, "scene template installation queued: collection=%s", qUtf8Printable(collectionName));
	return true;
}

// ─── Import local .overlay ────────────────────────────────────────────────────

void importLocalOverlay(QWidget *parent)
{
	if (!isObsSupportExportTemplates())
		return;

	QString overlayPath = QFileDialog::getOpenFileName(parent, QApplication::translate("SceneTemplate", "Import Scene Template"), QString(), "Overlay Files (*.overlay)");
	if (overlayPath.isEmpty())
		return;

	QString baseName = QFileInfo(overlayPath).completeBaseName();
	QTemporaryDir extracted(QDir(PLSNodeManager::instance()->getConfigDataPath()).filePath(QStringLiteral("import-XXXXXX")));
	if (!extracted.isValid()) {
		sceneTemplateAlertView(parent, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Install.Failed.Message"), {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
		return;
	}
	const QString extractDir = extracted.path();

	QString unzipError;
	if (!pls::rsm::unzip(overlayPath, extractDir, false, &unzipError)) {
		PLS_WARN(MODULE_NAME, "importLocalOverlay: unzip failed: %s", qUtf8Printable(unzipError));
		sceneTemplateAlertView(parent, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Import.Failed.InvalidFile"), {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
		return;
	}

	// Find config.json within the extracted hierarchy
	QString configDir;
	QDirIterator it(extractDir, {"config.json"}, QDir::Files, QDirIterator::Subdirectories);
	if (it.hasNext()) {
		it.next();
		configDir = it.fileInfo().absolutePath();
	}
	if (configDir.isEmpty()) {
		sceneTemplateAlertView(parent, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Import.Failed.InvalidFile"), {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
		return;
	}

	// The installed collection refers to media inside this directory.
	if (installFromDir(baseName, configDir, parent))
		extracted.setAutoRemove(false);
}

// ─── Export current scene collection to .overlay ─────────────────────────────

void exportCurrentScenes(QWidget *parent)
{
	if (!isObsSupportExportTemplates())
		return;

	char *collName = obs_frontend_get_current_scene_collection();
	QString defaultName = collName ? QString::fromUtf8(collName) : "export";
	bfree(collName);

	QString savePath = QFileDialog::getSaveFileName(parent, QApplication::translate("SceneTemplate", "Export Scene Template"), defaultName + ".overlay", "Overlay Files (*.overlay)");
	if (savePath.isEmpty())
		return;

	if (!savePath.endsWith(".overlay", Qt::CaseInsensitive))
		savePath += ".overlay";

	QString templateName = QFileInfo(savePath).completeBaseName();
	QString exportDir = QDir::tempPath() + "/prism-overlay-export/" + templateName;

	if (QDir(exportDir).exists())
		QDir(exportDir).removeRecursively();

	// Build config.json + copy resource files synchronously on UI thread
	if (!PLSNodeManager::instance()->exportBuildConfig(templateName, exportDir)) {
		QDir(exportDir).removeRecursively();
		sceneTemplateAlertView(parent, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Import.NoScenes.Message"), {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
		return;
	}

	// Zip asynchronously so the UI thread is not blocked
	QPointer<QWidget> parentPtr(parent);
	QString outputPath = savePath;
	QThreadPool::globalInstance()->start([exportDir, outputPath, parentPtr]() {
		QString zipError;
		bool ok = pls::rsm::zip(exportDir, outputPath, &zipError);
		QMetaObject::invokeMethod(
			qApp,
			[ok, exportDir, outputPath, parentPtr, zipError]() {
				QDir(exportDir).removeRecursively();
				if (!parentPtr)
					return;
				if (ok) {
					sceneTemplateAlertView(parentPtr, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Export.Success.Message"), {{QDialogButtonBox::Ok, QObject::tr("OK")}},
						       QDialogButtonBox::Ok);
				} else {
					PLS_WARN("SceneTemplateInstaller", "exportCurrentScenes: zip failed: %s", qUtf8Printable(zipError));
					QFile::remove(outputPath);
					sceneTemplateAlertView(parentPtr, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Export.Failed.Message"), {{QDialogButtonBox::Ok, QObject::tr("OK")}},
						       QDialogButtonBox::Ok);
				}
			},
			Qt::QueuedConnection);
	});
}
