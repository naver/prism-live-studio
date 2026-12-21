/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSDualOutputManager.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <utility>

#include <obs.hpp>
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>
#include <util/platform.h>
#include <liblog.h>
#include <libprism.h>
#include <EventBus.h>
#include <libutils-api.h>
#include <InstanceManager.h>
#include <ISideBar.h>
#include <IChannelDashboard.h>

#include <qdialogbuttonbox.h>
#include <qdatastream.h>
#include <qiodevice.h>
#include <qstring.h>
#include <qwidget.h>

#include "PLSDualOutputMirror.h"
#include "PLSDualOutputPreview.h"
#include "PLSDualOutputProjector.h"
#include "PLSDualOutputSceneCollectionGuard.h"
#include "PLSDualOutputStatsDock.h"
#include "PLSDualOutputText.h"

#include <qaction.h>
#include <qboxlayout.h>
#include <qcoreapplication.h>
#include <qdockwidget.h>
#include <qevent.h>
#include <qframe.h>
#include <qguiapplication.h>
#include <qlabel.h>
#include <qmainwindow.h>
#include <qmenu.h>
#include <qpushbutton.h>
#include <qscreen.h>
#include <qsizepolicy.h>
#include <qstackedlayout.h>
#include <qtimer.h>

namespace {
constexpr const char *DUAL_OUTPUT_MODULE = "DualOutput";
constexpr const char *DUAL_OUTPUT_CANVAS_NAME = "PRISM Dual Output";
// Name a torn-down canvas takes while a consumer still holds it alive, so the
// incoming scene collection can keep the canonical name (see onCanvasRemoved).
constexpr const char *DUAL_OUTPUT_RETIRED_CANVAS_NAME = "PRISM Dual Output (retired)";
constexpr const char *CONFIG_FILE_NAME = "config.json";
constexpr const char *CONFIG_KEY_ENABLED = "dual_output_enabled";
constexpr const char *CONFIG_KEY_PREVIEW_ENABLED = "preview_enabled";
constexpr const char *CONFIG_KEY_PREVIEW_LOCKED = "preview_locked";
constexpr const char *CONFIG_KEY_PREVIEW_FIXED_SCALING = "preview_fixed_scaling";
constexpr const char *CONFIG_KEY_PREVIEW_SCALING_LEVEL = "preview_scaling_level";
constexpr const char *CONFIG_KEY_DOCK_PLACED = "dock_ever_placed";
constexpr const char *USER_CONFIG_SECTION_DUAL_OUTPUT = "DualOutput";
constexpr const char *USER_CONFIG_KEY_PREVIEW_DOCK_STATE = "PreviewDockStateV2";
constexpr const char *USER_CONFIG_KEY_STATS_DOCK_STATE = "StatsDockStateV2";
constexpr const char *USER_CONFIG_SECTION_BASIC_WINDOW = "BasicWindow";
constexpr const char *USER_CONFIG_KEY_DOCK_STATE = "DockState";

// UI design (Figma IMjpfo87mVfEBFJll9nA1J node 1441-259116, docks variant): default
// content 412x720 holding a 396x704 screen, minimum content width 304 (holding 288x512).
// Height deliberately stays unconstrained while docked so this plugin never raises the
// main window's minimum height; a floating preview keeps its usable 400px floor.
// The 8px band around the screen lives INSIDE the preview display (PREVIEW_EDGE_SIZE) -
// OBS renders the off-canvas cues there, so it cannot be moved out to this container.
constexpr int CONTENT_DEFAULT_WIDTH = 412;
constexpr int CONTENT_DEFAULT_HEIGHT = 720;
constexpr int CONTENT_MIN_WIDTH = 304;
constexpr int DOCK_HEADER_HEIGHT = 28; // native OBS dock header, per the same design

// Vertical Stats dock. These are outer QDockWidget
// dimensions from the approved Figma states, so saved geometry and the actual
// resize constraint use the same coordinate system.
constexpr const char *STATS_DOCK_ID = "prismDualOutputStats";
constexpr int STATS_DOCK_DEFAULT_WIDTH = 828;
constexpr int STATS_DOCK_DEFAULT_HEIGHT = 219;
constexpr int STATS_DOCK_MINIMUM_WIDTH = 670;
constexpr int STATS_DOCK_MINIMUM_HEIGHT = 219;

QByteArray configFilePath()
{
	char *path = obs_module_config_path(CONFIG_FILE_NAME);
	QByteArray result(path);
	bfree(path);
	return result;
}

bool saveDockState(config_t *userConfig, const char *key, QMainWindow *mainWindow, QDockWidget *dock)
{
	if (!userConfig || !key || !mainWindow || !dock)
		return false;
	if (!dock->isFloating()) {
		config_remove_value(userConfig, USER_CONFIG_SECTION_DUAL_OUTPUT, key);
		return true;
	}

	QByteArray state;
	QDataStream stream(&state, QIODevice::WriteOnly);
	stream << quint32(2);
	stream << true;
	stream << qint32(mainWindow->dockWidgetArea(dock));
	stream << dock->geometry();
	stream << (dock->isFloating() ? dock->saveGeometry() : QByteArray());
	if (stream.status() != QDataStream::Ok)
		return false;

	config_set_string(userConfig, USER_CONFIG_SECTION_DUAL_OUTPUT, key, state.toBase64().constData());
	return true;
}

bool restoreDockState(config_t *userConfig, const char *key, QDockWidget *dock)
{
	if (!userConfig || !key || !dock)
		return false;

	const char *stored = config_get_string(userConfig, USER_CONFIG_SECTION_DUAL_OUTPUT, key);
	if (!stored || !*stored)
		return false;

	QByteArray state = QByteArray::fromBase64(QByteArray(stored));
	QDataStream stream(&state, QIODevice::ReadOnly);
	quint32 version = 0;
	bool floating = true;
	qint32 areaValue = int(Qt::RightDockWidgetArea);
	QRect geometry;
	QByteArray windowGeometry;
	stream >> version >> floating >> areaValue >> geometry >> windowGeometry;
	if (stream.status() != QDataStream::Ok || version != 2 || !floating || !geometry.isValid())
		return false;
	Q_UNUSED(areaValue);

	dock->setFloating(true);
	if (!windowGeometry.isEmpty() && !dock->restoreGeometry(windowGeometry))
		dock->setGeometry(geometry);
	QTimer::singleShot(0, dock, [dock, windowGeometry, geometry]() {
		if (!dock->isFloating())
			return;
		if (windowGeometry.isEmpty() || !dock->restoreGeometry(windowGeometry))
			dock->setGeometry(geometry);
	});
	return true;
}

void setDockActionVisible(QDockWidget *dock, bool visible)
{
	if (dock && dock->toggleViewAction())
		dock->toggleViewAction()->setVisible(visible);
}

// OK-only blocking dialog for the Scene Collection menu guard.
void showSceneCollectionMenuBlockedAlert()
{
	static bool showing = false;
	if (showing)
		return;
	showing = true;
	auto parent = static_cast<QWidget *>(obs_frontend_get_main_window());
	pls_alert_view(parent, QString::fromUtf8(obs_module_text("DualOutput.UnavailableWhileOutputActive")),
		       QString::fromUtf8(obs_module_text("DualOutput.CannotChangeWhileLive")),
		       {{QDialogButtonBox::Ok, frontendText("OK", "OK")}});
	showing = false;
}

// A third-party output (e.g. the Spout output "PRISM Spout Output",
// id "spout_output") keeps the canvas video active, so a canvas video reset is
// refused while it runs. Mirror the legacy PRISM behavior (PLSBasic::
// setDualOutputEnabled): refuse the dual-output toggle - both on and off - with an
// OK-only dialog naming the offending output. Returns the offending active
// third-party output name, or an empty string when none is active.
QString activeThirdPartyOutputName()
{
	// Outputs owned by OBS/PRISM itself (stream, file record, replay buffer,
	// virtual camera, ...). Any other active output is treated as third-party -
	// Spout is the current offender and created as "PRISM Spout Output".
	static const auto kBuiltInOutputNames = std::set<std::string>{
		"simple_stream",
		"adv_stream",
		"simple_file_output",
		"adv_file_output",
		"simple_ffmpeg_output",
		"adv_ffmpeg_output",
		"ReplayBuffer",
		"virtualcam_output",
		// Multitrack Video outputs use user-visible names from the stream config
		// (e.g. "rtmp multitrack video"); they are active only while streaming, when
		// the switch is already greyed by the outputs lock, so they never reach here.
	};

	QString name;
	obs_enum_outputs(
		[](void *data, obs_output_t *output) {
			if (!obs_output_active(output))
				return true;

			const char *outputName = obs_output_get_name(output);
			if (!outputName || !*outputName)
				return true;

			if (kBuiltInOutputNames.count(outputName) != 0)
				return true;

			*static_cast<QString *>(data) = QString::fromUtf8(outputName);
			return false;
		},
		&name);
	return name;
}

// OK-only dialog refusing the dual-output toggle while a third-party
// output (Spout) is active. %1 carries the offending output name.
void showThirdPartyBlockedAlert(const QString &outputName)
{
	static bool showing = false;
	if (showing)
		return;
	showing = true;
	auto parent = static_cast<QWidget *>(obs_frontend_get_main_window());
	pls_alert_view(parent, QString::fromUtf8(obs_module_text("DualOutput.Title")),
		       QString::fromUtf8(obs_module_text("DualOutput.ThirdPartyBlocked")).arg(outputName),
		       {{QDialogButtonBox::Ok, frontendText("OK", "OK")}});
	showing = false;
}

// FINISHED_LOADING can also arrive while starting minimized to the tray. Wait
// for the real main window to become visible before showing the startup error.
class MainWindowVisibleCallback final : public QObject {
public:
	MainWindowVisibleCallback(QWidget *window, std::function<void()> callback) : QObject(window), m_window(window), m_callback(std::move(callback))
	{
		window->installEventFilter(this);
		queueIfVisible();
	}

protected:
	bool eventFilter(QObject *, QEvent *event) override
	{
		if (event->type() == QEvent::Show)
			queueIfVisible();
		return false;
	}

private:
	void queueIfVisible()
	{
		if (m_queued || !m_window || !m_window->isVisible())
			return;
		m_queued = true;
		pls_async_call_mt(this, [this]() {
			if (!m_window || !m_window->isVisible()) {
				m_queued = false;
				return;
			}
			// The callback may destroy this context after its modal dialog returns.
			const auto callback = m_callback;
			callback();
		});
	}

	QPointer<QWidget> m_window;
	std::function<void()> m_callback;
	bool m_queued = false;
};

QSize initialDockSize(const QWidget *dock)
{
	// Design default for the docks variant: 412x748 = 412x720 content + the 28px native
	// dock header. Small displays are not covered by the design - shrink proportionally
	// rather than opening a dock taller than the screen.
	QSize target(CONTENT_DEFAULT_WIDTH, CONTENT_DEFAULT_HEIGHT + DOCK_HEADER_HEIGHT);
	if (const QScreen *screen = dock->screen(); screen) {
		const QSize available = screen->availableGeometry().size() - QSize(80, 120); // window frame + taskbar margin
		if (target.width() > available.width() || target.height() > available.height())
			target.scale(available, Qt::KeepAspectRatio);
	}
	return target;
}

// Dock content: the preview display fills the pane (the design's background band is the
// display's own PREVIEW_EDGE_SIZE margin, see the constants above), with the disabled
// page stacked behind it. sizeHint carries the design default so docking and Reset UI
// get a sensible allocation. The actual visible page is selected by the stacked
// layout and always receives the complete dock client rect.
class PLSDualOutputDockContent : public QWidget {
public:
	PLSDualOutputDockContent() = default;

	QSize sizeHint() const override { return QSize(CONTENT_DEFAULT_WIDTH, CONTENT_DEFAULT_HEIGHT); }
};

class DockGeometryFilter : public QObject {
public:
	explicit DockGeometryFilter(QDockWidget *dock, bool previewDock) : QObject(dock), m_previewDock(previewDock)
	{
		m_saveTimer.setSingleShot(true);
		QObject::connect(&m_saveTimer, &QTimer::timeout, this, []() { PLSDualOutputManager::instance()->persistDockLayouts(); });
	}

protected:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		auto dock = qobject_cast<QDockWidget *>(watched);
		if (dock) {
			const auto type = event->type();
			// Show arrives while the dock is still hidden (the filter precedes the show):
			// the hide destroyed the preview's native surface, so swap a fresh display in
			// now and this show never paints the blank pane (X-close -> View > Docks path).
			if (type == QEvent::Show && m_previewDock) {
				PLSDualOutputManager::instance()->recoverPreviewDisplayIfDestroyed();
			}
			// OBS setupDockAction blocks dock signals around setVisible(). Preserve
			// visibilityChanged's tab semantics, but recover the missing menu notification.
			if (m_previewDock && dock->signalsBlocked() && (type == QEvent::Show || type == QEvent::Hide))
				PLSDualOutputManager::instance()->onPreviewDockVisibilityChanged(type == QEvent::Show);
			if (type == QEvent::Show && !PLSDualOutputManager::instance()->isEnabled()) {
				// Reset UI can replay BasicWindow's stale state and briefly show a shell
				// while the feature is OFF. Re-hide it after that replay without changing
				// the Stats user's ON-state preference.
				QTimer::singleShot(0, dock, [dock]() {
					if (!PLSDualOutputManager::instance()->isEnabled()) {
						setDockActionVisible(dock, false);
						dock->setVisible(false);
					}
				});
			}
			if (type == QEvent::Move || type == QEvent::Resize || type == QEvent::WindowStateChange)
				m_saveTimer.start(250);
		}
		return QObject::eventFilter(watched, event);
	}

private:
	bool m_previewDock = false;
	QTimer m_saveTimer;
};

}

PLSDualOutputManager *PLSDualOutputManager::instance()
{
	static PLSDualOutputManager s_instance;
	return &s_instance;
}

void PLSDualOutputManager::registerDockShells()
{
	if (!obs_frontend_get_main_window()) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "persistent dock shell registration skipped: main window is unavailable");
		return;
	}
	ensurePreviewDock();
	ensureStatsDock();
	PLS_INFO(DUAL_OUTPUT_MODULE, "persistent preview and stats dock shells registered before global dock-state restore");
}

void PLSDualOutputManager::captureDockGeometry()
{
	if (!m_dockContent)
		return;
	auto dock = qobject_cast<QDockWidget *>(m_dockContent->parentWidget());
	if (!dock || !dock->isVisible())
		return;

	const QRect dockRect = dock->geometry();
	const QSize contentSize = m_dockContent->size();
	if (dockRect.width() < CONTENT_MIN_WIDTH || dockRect.height() < 200)
		return;

	m_dockFloating = dock->isFloating();
	m_dockEverPlaced = true;
	// Docked topology belongs exclusively to QMainWindow::saveState(). Keep the
	// plugin-owned fallback only for a floating window, whose native geometry can be
	// lost when another module writes BasicWindow/DockState before this shell exists.
	if (!m_dockFloating) {
		m_hasSavedDockGeometry = false;
		return;
	}
	m_dockX = dockRect.x();
	m_dockY = dockRect.y();
	m_dockW = dockRect.width();
	m_dockH = dockRect.height();
	m_dockCW = contentSize.width();
	m_dockCH = contentSize.height();
	m_hasSavedDockGeometry = true;
}

void PLSDualOutputManager::persistDockLayouts()
{
	captureDockGeometry();
	captureStatsDockGeometry();
	if (config_t *userConfig = obs_frontend_get_user_config(); userConfig) {
		auto mainWindow = qobject_cast<QMainWindow *>(static_cast<QWidget *>(obs_frontend_get_main_window()));
		auto previewDock = m_dockContent ? qobject_cast<QDockWidget *>(m_dockContent->parentWidget()) : nullptr;
		auto statsDock = m_statsDockContent ? qobject_cast<QDockWidget *>(m_statsDockContent->parentWidget()) : nullptr;
		const bool previewSaved = saveDockState(userConfig, USER_CONFIG_KEY_PREVIEW_DOCK_STATE, mainWindow, previewDock);
		const bool statsSaved = saveDockState(userConfig, USER_CONFIG_KEY_STATS_DOCK_STATE, mainWindow, statsDock);
		if (!previewSaved && previewDock)
			PLS_WARN(DUAL_OUTPUT_MODULE, "failed to save independent preview dock state");
		if (!statsSaved && statsDock)
			PLS_WARN(DUAL_OUTPUT_MODULE, "failed to save independent stats dock state");
		// Qt can only preserve split/tab ordering as part of QMainWindow's complete
		// state. Do not save during startup: the platform has not restored the prior
		// topology yet. Once startup is complete, Dual Output owns refreshing it after
		// its docks move or hide so an OFF -> restart -> ON cycle keeps their location.
		if (m_finishedLoading && mainWindow) {
			config_set_string(userConfig, USER_CONFIG_SECTION_BASIC_WINDOW, USER_CONFIG_KEY_DOCK_STATE, mainWindow->saveState().toBase64().constData());
			PLS_INFO(DUAL_OUTPUT_MODULE, "saved global dock topology after dual output layout change");
		}
	}
	persistConfig();
	if (config_t *userConfig = obs_frontend_get_user_config(); userConfig)
		config_save_safe(userConfig, "tmp", nullptr);
}

bool PLSDualOutputManager::validateSavedGeometry(QRect &dockRect, QSize &contentSize) const
{
	if (!m_hasSavedDockGeometry || !m_dockFloating)
		return false;

	dockRect = QRect(m_dockX, m_dockY, m_dockW, m_dockH);
	contentSize = QSize(m_dockCW, m_dockCH);

	if (dockRect.width() < CONTENT_MIN_WIDTH || dockRect.height() < 200)
		return false;

	const QList<QScreen *> screens = QGuiApplication::screens();
	for (const QScreen *screen : screens) {
		if (screen && screen->geometry().intersects(dockRect)) {
			QRect intersection = screen->geometry().intersected(dockRect);
			if (intersection.width() >= 100 && intersection.height() >= 30) {
				return true;
			}
		}
	}
	return false;
}

void PLSDualOutputManager::loadConfig()
{
	OBSDataAutoRelease data = obs_data_create_from_json_file_safe(configFilePath().constData(), "bak");
	m_enabled = data && obs_data_get_bool(data, CONFIG_KEY_ENABLED);
	if (data) {
		obs_data_set_default_bool(data, CONFIG_KEY_PREVIEW_ENABLED, true);
		m_previewDisplayEnabled = obs_data_get_bool(data, CONFIG_KEY_PREVIEW_ENABLED);
		m_previewLocked = obs_data_get_bool(data, CONFIG_KEY_PREVIEW_LOCKED);
		m_previewFixedScaling = obs_data_get_bool(data, CONFIG_KEY_PREVIEW_FIXED_SCALING);
		m_previewScalingLevel = int(obs_data_get_int(data, CONFIG_KEY_PREVIEW_SCALING_LEVEL));
		m_dockEverPlaced = obs_data_get_bool(data, CONFIG_KEY_DOCK_PLACED);
	}
	if (config_t *userConfig = obs_frontend_get_user_config(); userConfig) {
		if (config_has_user_value(userConfig, "DualOutput", "DockEverPlaced"))
			m_dockEverPlaced = config_get_bool(userConfig, "DualOutput", "DockEverPlaced");
		if (config_has_user_value(userConfig, "DualOutput", "DockX")) {
			m_dockX = int(config_get_int(userConfig, "DualOutput", "DockX"));
			m_dockY = int(config_get_int(userConfig, "DualOutput", "DockY"));
			m_dockW = int(config_get_int(userConfig, "DualOutput", "DockW"));
			m_dockH = int(config_get_int(userConfig, "DualOutput", "DockH"));
			m_dockCW = int(config_get_int(userConfig, "DualOutput", "DockCW"));
			m_dockCH = int(config_get_int(userConfig, "DualOutput", "DockCH"));
			m_dockFloating = config_get_bool(userConfig, "DualOutput", "DockFloating");
			m_hasSavedDockGeometry = m_dockFloating && m_dockW >= CONTENT_MIN_WIDTH && m_dockH >= 200;
		}
		if (config_has_user_value(userConfig, "DualOutput", "StatsDockEverPlaced"))
			m_statsDockEverPlaced = config_get_bool(userConfig, "DualOutput", "StatsDockEverPlaced");
		if (config_has_user_value(userConfig, "DualOutput", "StatsDockVisible")) {
			m_statsDockVisible = config_get_bool(userConfig, "DualOutput", "StatsDockVisible");
			// Pre-V12 configurations only stored this value after a user could have
			// interacted with the dock, so preserve that existing preference on upgrade.
			m_statsDockVisibilityRecorded = true;
		}
		if (config_has_user_value(userConfig, "DualOutput", "StatsDockVisibilityRecorded"))
			m_statsDockVisibilityRecorded = config_get_bool(userConfig, "DualOutput", "StatsDockVisibilityRecorded");
	}
	PLS_INFO(DUAL_OUTPUT_MODULE, "persisted dual output state: %s (preview display %s, %s, dockPlaced=%d, hasSavedDockGeometry=%d)", m_enabled ? "on" : "off", m_previewDisplayEnabled ? "on" : "off",
		 m_previewLocked ? "locked" : "unlocked", m_dockEverPlaced, m_hasSavedDockGeometry);
}

void PLSDualOutputManager::persistConfig() const
{
	if (config_t *userConfig = obs_frontend_get_user_config(); userConfig) {
		config_set_bool(userConfig, "DualOutput", "DockEverPlaced", m_dockEverPlaced);
		if (m_hasSavedDockGeometry) {
			config_set_int(userConfig, "DualOutput", "DockX", m_dockX);
			config_set_int(userConfig, "DualOutput", "DockY", m_dockY);
			config_set_int(userConfig, "DualOutput", "DockW", m_dockW);
			config_set_int(userConfig, "DualOutput", "DockH", m_dockH);
			config_set_int(userConfig, "DualOutput", "DockCW", m_dockCW);
			config_set_int(userConfig, "DualOutput", "DockCH", m_dockCH);
			config_set_bool(userConfig, "DualOutput", "DockFloating", m_dockFloating);
		} else {
			for (const char *key : {"DockX", "DockY", "DockW", "DockH", "DockCW", "DockCH", "DockFloating"})
				config_remove_value(userConfig, "DualOutput", key);
		}
		config_set_bool(userConfig, "DualOutput", "StatsDockEverPlaced", m_statsDockEverPlaced);
		config_set_bool(userConfig, "DualOutput", "StatsDockVisible", m_statsDockVisible);
		config_set_bool(userConfig, "DualOutput", "StatsDockVisibilityRecorded", m_statsDockVisibilityRecorded);
		for (const char *key : {"StatsDockX", "StatsDockY", "StatsDockW", "StatsDockH", "StatsDockFloating"})
			config_remove_value(userConfig, "DualOutput", key);
	}

	char *configDir = obs_module_config_path(nullptr);
	if (configDir) {
		os_mkdirs(configDir);
		bfree(configDir);
	}

	OBSDataAutoRelease data = obs_data_create();
	obs_data_set_bool(data, CONFIG_KEY_ENABLED, m_enabled);
	obs_data_set_bool(data, CONFIG_KEY_PREVIEW_ENABLED, m_previewDisplayEnabled);
	obs_data_set_bool(data, CONFIG_KEY_PREVIEW_LOCKED, m_previewLocked);
	obs_data_set_bool(data, CONFIG_KEY_PREVIEW_FIXED_SCALING, m_previewFixedScaling);
	obs_data_set_int(data, CONFIG_KEY_PREVIEW_SCALING_LEVEL, m_previewScalingLevel);
	obs_data_set_bool(data, CONFIG_KEY_DOCK_PLACED, m_dockEverPlaced);
	if (!obs_data_save_json_safe(data, configFilePath().constData(), "tmp", "bak"))
		PLS_WARN(DUAL_OUTPUT_MODULE, "failed to persist dual output state");
}

void PLSDualOutputManager::setPreviewDisplayEnabled(bool enabled)
{
	if (m_previewDisplayEnabled == enabled)
		return;
	m_previewDisplayEnabled = enabled;
	if (m_preview)
		m_preview->applyDisplayEnabled(enabled);
	updatePreviewDisplayState();
	persistConfig();
	PLS_INFO(DUAL_OUTPUT_MODULE, "vertical preview display turned %s from its context menu", enabled ? "on" : "off");
}

void PLSDualOutputManager::setPreviewLocked(bool locked)
{
	if (m_previewLocked == locked)
		return;
	m_previewLocked = locked;
	persistConfig();
	PLS_INFO(DUAL_OUTPUT_MODULE, "vertical preview %s from its context menu", locked ? "locked" : "unlocked");
}

void PLSDualOutputManager::setPreviewScaling(bool fixedScaling, int level)
{
	if (m_previewFixedScaling == fixedScaling && m_previewScalingLevel == level)
		return;
	m_previewFixedScaling = fixedScaling;
	m_previewScalingLevel = level;
	persistConfig();
}

// Full-parameter comparison: the vertical mix follows EVERY main video setting except
// the swapped dimensions - colorspace, range, format, scale type and adapter included,
// not just size and FPS.
static bool sameVideoParams(const obs_video_info &a, const obs_video_info &b)
{
	return a.fps_num == b.fps_num && a.fps_den == b.fps_den && a.base_width == b.base_width && a.base_height == b.base_height && a.output_width == b.output_width &&
	       a.output_height == b.output_height && a.output_format == b.output_format && a.adapter == b.adapter && a.gpu_conversion == b.gpu_conversion && a.colorspace == b.colorspace &&
	       a.range == b.range && a.scale_type == b.scale_type;
}

bool PLSDualOutputManager::computeVerticalOvi(obs_video_info &ovi)
{
	if (!obs_get_video_info(&ovi)) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "main video info unavailable, cannot derive vertical canvas resolution");
		return false;
	}
	std::swap(ovi.base_width, ovi.base_height);
	std::swap(ovi.output_width, ovi.output_height);
	return true;
}

const char *PLSDualOutputManager::dualOutputCanvasName()
{
	return DUAL_OUTPUT_CANVAS_NAME;
}

bool PLSDualOutputManager::ensureCanvas(const obs_video_info &ovi)
{
	if (m_canvas && obs_canvas_removed(m_canvas)) {
		PLS_INFO(DUAL_OUTPUT_MODULE, "held canvas is already removed - looking up the current collection's canvas");
		obs_canvas_release(std::exchange(m_canvas, nullptr));
	}
	if (!m_canvas) {
		m_canvas = obs_get_canvas_by_name(DUAL_OUTPUT_CANVAS_NAME);
		// A removed canvas keeps its NAME registered until it is actually destroyed
		// (obs-canvas.c drops it from named_canvases inside obs_canvas_destroy), and a
		// consumer holding the canvas ref past a collection switch - which the README
		// now requires while it holds the video - keeps the old one alive. Reusing that
		// zombie would rebuild the vertical side on the OUTGOING collection's shadow
		// scenes, and it can never be saved again (obs_save_canvas skips REMOVED).
		if (m_canvas && obs_canvas_removed(m_canvas)) {
			PLS_INFO(DUAL_OUTPUT_MODULE, "canvas '%s' found by name is already removed (previous collection, still referenced) - creating a fresh one",
				 DUAL_OUTPUT_CANVAS_NAME);
			obs_canvas_release(m_canvas);
			m_canvas = nullptr;
		}
		if (m_canvas)
			PLS_INFO(DUAL_OUTPUT_MODULE, "reusing persisted canvas '%s'", DUAL_OUTPUT_CANVAS_NAME);
	}

	if (!m_canvas) {
		// SCENE_REF keeps the shadow scenes alive through the canvas; ACTIVATE/MIX_AUDIO are not needed
		// because every mirrored source also lives in a horizontal scene and stays active via the main canvas.
		obs_video_info createOvi = ovi;
		m_canvas = obs_frontend_add_canvas(DUAL_OUTPUT_CANVAS_NAME, &createOvi, SCENE_REF);
		// The ACTUAL name, not the requested one: libobs silently deduplicates a
		// colliding name by appending a number (obs_context_deduplicate_name), which
		// would break every by-name lookup - the retire hook below exists to keep that
		// from happening, and this line proves whether it worked.
		if (m_canvas)
			PLS_INFO(DUAL_OUTPUT_MODULE, "created canvas '%s' (requested '%s')", obs_canvas_get_name(m_canvas), DUAL_OUTPUT_CANVAS_NAME);
	}

	if (!m_canvas) {
		PLS_ERROR(DUAL_OUTPUT_MODULE, "failed to create canvas '%s'", DUAL_OUTPUT_CANVAS_NAME);
		return false;
	}
	installCanvasRetireHook(m_canvas);
	return true;
}

void PLSDualOutputManager::onCanvasRemoved(void *, calldata_t *cd)
{
	// Fires from the frontend's collection teardown (ClearCanvases -> obs_canvas_remove),
	// which happens AFTER the outgoing collection was saved and BEFORE the incoming one
	// loads its canvases - the only window where renaming is both harmless and useful.
	//
	// Why rename at all: a consumer that still holds the canvas ref (required while it
	// holds our video_t) keeps this canvas alive, and a live canvas keeps its NAME
	// registered. The incoming collection's canvas would then collide and be renamed by
	// libobs to "<name> 2", our by-name lookup would miss it, we would create yet
	// another canvas, and the loaded shadow scenes would be orphaned into the saved
	// collection. Freeing the name here keeps the incoming canvas canonical - and,
	// because a loaded canvas carries no video mix, it also keeps activation on the
	// obs_canvas_reset_video path whose obs_video_active() gate defers the new
	// announcement until the consumer's outputs have stopped.
	auto canvas = static_cast<obs_canvas_t *>(calldata_ptr(cd, "canvas"));
	if (!canvas)
		return;
	// obs_canvas_remove holds a temporary reference through this callback. Drop our
	// ownership before the next collection loads so it can reuse the saved UUID.
	auto self = instance();
	if (self->m_canvas == canvas)
		obs_canvas_release(std::exchange(self->m_canvas, nullptr));
	const char *name = obs_canvas_get_name(canvas);
	if (!name || strcmp(name, DUAL_OUTPUT_CANVAS_NAME) != 0)
		return; // already retired (or never ours)
	obs_canvas_set_name(canvas, DUAL_OUTPUT_RETIRED_CANVAS_NAME);
	PLS_INFO(DUAL_OUTPUT_MODULE, "canvas removed - renamed to '%s' so the incoming collection keeps the canonical name", DUAL_OUTPUT_RETIRED_CANVAS_NAME);
}

void PLSDualOutputManager::installCanvasRetireHook(obs_canvas_t *canvas)
{
	// Idempotent: libobs ignores a duplicate (handler, signal, callback, data) triple,
	// and the connection dies with the canvas's own signal handler.
	if (signal_handler_t *handler = obs_canvas_get_signal_handler(canvas); handler)
		signal_handler_connect(handler, "remove", onCanvasRemoved, nullptr);
}

void PLSDualOutputManager::resumeBackgroundSync()
{
	if (m_enabled || PLSDualOutputMirror::instance()->backgroundSyncActive())
		return;
	// Do not create a portrait canvas for collections that have never used it.
	if (!m_canvas)
		m_canvas = obs_get_canvas_by_name(DUAL_OUTPUT_CANVAS_NAME);
	if (!m_canvas)
		return;
	if (obs_canvas_removed(m_canvas)) {
		obs_canvas_release(m_canvas);
		m_canvas = nullptr;
		return;
	}
	installCanvasRetireHook(m_canvas);
	obs_video_info ovi;
	if (!obs_canvas_get_video_info(m_canvas, &ovi)) {
		// Loaded canvases have no dimensions until initialized. Diffing relative
		// transforms before this would corrupt the saved portrait layout.
		if (!computeVerticalOvi(ovi) || !obs_canvas_reset_video(m_canvas, &ovi)) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "background structure sync deferred: canvas initialization unavailable; retry after outputs stop");
			// The frontend retains the canvas and its layouts. Without mirror hooks,
			// keeping our reference here would pin its UUID across a collection reload.
			obs_canvas_release(std::exchange(m_canvas, nullptr));
			return;
		}
	}
	PLSDualOutputMirror::instance()->startBackgroundSync(m_canvas);
}

bool PLSDualOutputManager::activate(bool showPreview)
{
	if (m_shuttingDown || !m_activationBlockedOutput.isEmpty())
		return false;
	obs_video_info ovi;
	if (!computeVerticalOvi(ovi))
		return false;
	if (!ensureCanvas(ovi)) {
		m_activatePending = true;
		return false;
	}

	// A canvas loaded from the scene collection restores neither channels nor its video mix, and the main
	// resolution may have changed since the canvas was saved - (re)apply the flipped ovi when it differs.
	// Skipping a matching mix avoids tearing down a mix the preview may be rendering (double-activate at
	// startup: SCENE_COLLECTION_CHANGED then FINISHED_LOADING).
	obs_video_info applied;
	const bool mixMatches = obs_canvas_get_video_info(m_canvas, &applied) && sameVideoParams(applied, ovi);
	if (!mixMatches) {
		// Detach the preview while the mix is torn down and rebuilt - libobs does not
		// synchronize obs_canvas_reset_video against display draw callbacks.
		setPreviewCanvas(nullptr);
		obs_video_info resetOvi = ovi;
		if (!obs_canvas_reset_video(m_canvas, &resetOvi)) {
			// Restored ON state may encounter an output before its canvas was initialized.
			// Record the actual cause before offering the acknowledgement-to-OFF path.
			obs_video_info probe = resetOvi;
			const bool paramsValid = probe.base_width && probe.base_height && probe.output_width && probe.output_height && probe.fps_num;
			PLS_WARN(DUAL_OUTPUT_MODULE, "vertical canvas video reset refused (obs_video_active=%d, vertical outputs on this mix=%d, requested params valid=%d)", obs_video_active(),
				 verticalOutputsActive(), paramsValid);
			m_activatePending = true;
			if (obs_video_active())
				handleActivationBlocked();
			return false;
		}
	} else if (obs_video_active()) {
		// The mix already matches, so the obs_video_active() gate inside
		// obs_canvas_reset_video never ran - and a freshly CREATED canvas always lands
		// here, because obs_canvas_create builds its mix directly. Announcing now would
		// publish a new generation while a consumer's previous outputs may still be
		// stopping (their video_t is from the old mix), breaking the documented promise
		// that a mid-stream collection switch defers the new `on`. Defer it explicitly.
		PLS_INFO(DUAL_OUTPUT_MODULE, "vertical mix already matches but outputs are still active - withholding the announcement (vertical outputs on this mix=%d)",
			 verticalOutputsActive());
		m_activatePending = true;
		handleActivationBlocked();
		return false;
	}

	// No activation failure path remains, so only a live enable pays the detour cost.
	// Install before mirror callbacks or the on signal can re-enter the frontend API.
	if (m_enabled && m_sceneCollectionMenuGuard)
		m_sceneCollectionMenuGuard->ensureAddSceneCollectionHookInstalled();

	if (obs_canvas_get_video_info(m_canvas, &applied))
		PLS_INFO(DUAL_OUTPUT_MODULE, "dual output active: vertical base %ux%u output %ux%u fps %u/%u", applied.base_width, applied.base_height, applied.output_width,
			 applied.output_height, applied.fps_num, applied.fps_den);

	PLSDualOutputMirror::instance()->start(m_canvas);

	ensurePreviewDock();
	setPreviewCanvas(m_canvas);
	ensureStatsDock();
	updatePreviewDisplayState();
	setStatsDockFeatureEnabled(true);
	// Every OFF -> ON transition opens Preview, regardless of its previous
	// native dock visibility. Retry and collection-rebuild activations retain a user
	// hide while the feature itself never left ON.
	if (auto dock = m_dockContent ? qobject_cast<QDockWidget *>(m_dockContent->parentWidget()) : nullptr)
		setDockActionVisible(dock, true);
	if (auto dock = m_statsDockContent ? qobject_cast<QDockWidget *>(m_statsDockContent->parentWidget()) : nullptr)
		setDockActionVisible(dock, true);
	if (showPreview || m_dockFirstOpen) {
		setPreviewVisible(true);
		if (m_dockFirstOpen)
			applyFirstOpenDockGeometry();
		else if (m_dockRestorePending)
			applyRestoredDockGeometry();
		m_dockFirstOpen = false;
	}

	// Only the first successful enable without an explicit visibility choice
	// opens Vertical Stats by default. Afterwards, user show/hide wins in either state.
	if (!m_statsDockVisibilityRecorded) {
		setStatsDockVisible(true);
		if (m_statsDockFirstOpen) {
			// Clear before applying so a re-entrant visibilityChanged(true) from the
			// resize cannot loop back into first-open geometry (mirrors the handler).
			m_statsDockFirstOpen = false;
			applyFirstOpenStatsDockGeometry();
		}
	} else {
		setStatsDockVisible(m_statsDockVisible);
	}
	m_activatePending = false;

	// Interface edge: first activation announces on. A collection replacement has
	// already sent scene_collection_changing while its old canvas was valid, so its
	// replacement is announced through scene_collection_changed rather than off/on.
	if (!m_interfaceOn) {
		// Monotonic generation, logs only (the ABI keeps a single consumable
		// generation at a time - see the deferral above): it lets one timeline tie
		// resource replacement, queries, and teardown together across provider and
		// consumer logs.
		m_interfaceGeneration++;
		m_interfaceOn = true;
		if (m_sceneCollectionChangePending) {
			m_sceneCollectionChangePending = false;
			emitInterfaceSignal("prism_dual_output_scene_collection_changed", true);
		} else {
			emitInterfaceSignal("prism_dual_output_on", true);
		}
	} else {
		emitInterfaceSignal("prism_dual_output_video_updated", true);
	}
	return true;
}

void PLSDualOutputManager::handleActivationBlocked()
{
	// Do not turn off an already announced canvas feeding a running vertical output.
	if (m_interfaceOn || verticalOutputsActive() || !m_activationBlockedOutput.isEmpty())
		return;
	obs_enum_outputs(
		[](void *data, obs_output_t *output) {
			if (!obs_output_active(output) || !(obs_output_get_flags(output) & OBS_OUTPUT_VIDEO))
				return true;
			*static_cast<QString *>(data) = QString::fromUtf8(obs_output_get_name(output));
			return static_cast<QString *>(data)->isEmpty();
		},
		&m_activationBlockedOutput);
	if (m_activationBlockedOutput.isEmpty()) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "activation blocked by video activity without a named active output");
		return;
	}
	// Keep the switch ON only until acknowledgement; output-stop events must not
	// activate the canvas while the prompt is queued or running its nested loop.
	m_activatePending = false;
	scheduleActivationBlockedAlert();
}

void PLSDualOutputManager::scheduleActivationBlockedAlert()
{
	if (!m_finishedLoading || m_shuttingDown || m_activationBlockedOutput.isEmpty() || m_activationBlockedAlert)
		return;
	QPointer<QWidget> mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	if (!mainWindow) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "cannot show output-blocked activation alert without the main window");
		return;
	}
	const auto generation = m_sceneCollectionGeneration;
	m_activationBlockedAlert = new MainWindowVisibleCallback(mainWindow, [this, mainWindow, generation]() {
		if (m_shuttingDown || generation != m_sceneCollectionGeneration || m_activationBlockedOutput.isEmpty())
			return;
		const QString outputName = m_activationBlockedOutput;
		const QPointer<QObject> alert = m_activationBlockedAlert;
		pls_alert_view(mainWindow, QString::fromUtf8(obs_module_text("DualOutput.Title")), QString::fromUtf8(obs_module_text("DualOutput.ActivationBlocked")).arg(outputName),
			       {{QDialogButtonBox::Ok, frontendText("OK", "OK")}});
		if (!mainWindow || !alert || m_activationBlockedAlert != alert || m_shuttingDown || generation != m_sceneCollectionGeneration)
			return;
		clearActivationBlockedAlert();
		setEnabled(false, /*userToggle=*/false);
		if (!m_enabled) {
			// The frontend still owns the loaded shadows. Drop only our inactive
			// canvas reference so later teardown cannot consume it as a live mirror.
			if (m_canvas && !PLSDualOutputMirror::instance()->backgroundSyncActive())
				obs_canvas_release(std::exchange(m_canvas, nullptr));
			if (auto sideBar = pls_query_instance<pls::ISideBar>(pls::IID::SideBar))
				sideBar->setChecked(pls::SideBarButtonIndex::DualOutput, false);
			PLS_INFO(DUAL_OUTPUT_MODULE, "output-blocked activation acknowledged; dual output is OFF until manually enabled");
		}
	});
}

void PLSDualOutputManager::clearActivationBlockedAlert()
{
	delete m_activationBlockedAlert.data();
	m_activationBlockedAlert = nullptr;
	m_activationBlockedOutput.clear();
	m_activatePending = false;
}

// Queries gate on READINESS (m_interfaceOn = "announced and not being replaced"), not
// on the user toggle: between scene_collection_changing and its later changed event
// (activation may be refused while outputs run) m_enabled is true and m_canvas may
// already exist, but the canvas is not consumable - a late-loading consumer polling
// per the README must not pick it up.
obs_canvas_t *PLSDualOutputManager::interfaceCanvasRef() const
{
	return (m_interfaceOn && m_canvas) ? obs_canvas_get_ref(m_canvas) : nullptr;
}

video_t *PLSDualOutputManager::interfaceVideo() const
{
	return (m_interfaceOn && m_canvas) ? obs_canvas_get_video(m_canvas) : nullptr;
}

bool PLSDualOutputManager::interfaceVideoInfo(obs_video_info &ovi) const
{
	return m_interfaceOn && m_canvas && obs_canvas_get_video_info(m_canvas, &ovi);
}

void PLSDualOutputManager::emitInterfaceSignal(const char *signal, bool withCanvas)
{
	// Logged around the dispatch: the "before" line records what consumers are being
	// told (and with which canvas/video), the "after" line proves the dispatch
	// returned - a consumer callback that blocks or crashes is visible as a missing
	// "done" line. Interface events are rare, so every one is logged.
	video_t *video = m_canvas ? obs_canvas_get_video(m_canvas) : nullptr;
	// The resources are logged even for signals that carry no canvas (off): the whole
	// point of the off line is naming WHICH generation was just revoked, and clearing
	// m_interfaceOn beforehand must not blank that out.
	PLS_INFO(DUAL_OUTPUT_MODULE, "interface signal '%s' -> dispatching (generation=%d canvas=%p video=%p ready=%d user_enabled=%d)", signal, m_interfaceGeneration,
		 static_cast<const void *>(m_canvas), static_cast<const void *>(video), m_interfaceOn, m_enabled);
	calldata_t cd;
	calldata_init(&cd);
	if (withCanvas)
		calldata_set_ptr(&cd, "canvas", m_canvas); // borrowed during the callback
	// Every event carries the generation so a consumer can correlate its own log lines
	// with ours (the integration guide asks for exactly that). It does NOT introduce a
	// multi-generation model: only one generation is ever consumable at a time, and a
	// consumer that ignores the field behaves exactly as before.
	calldata_set_int(&cd, "generation", m_interfaceGeneration);
	signal_handler_signal(obs_get_signal_handler(), signal, &cd);
	calldata_free(&cd);
	PLS_INFO(DUAL_OUTPUT_MODULE, "interface signal '%s' -> done", signal);
}

void PLSDualOutputManager::emitInterfaceOff(const char *reason)
{
	if (!m_interfaceOn)
		return;
	// Reason first: one parameterless signal serves four teardown paths (user toggle,
	// collection switch, failed post-reset rebuild, exit/unload), and without it a log
	// cannot answer "which generation was revoked, and why".
	PLS_INFO(DUAL_OUTPUT_MODULE, "interface off: reason=%s generation=%d canvas=%p video=%p user_enabled=%d", reason, m_interfaceGeneration, static_cast<const void *>(m_canvas),
		 static_cast<const void *>(m_canvas ? obs_canvas_get_video(m_canvas) : nullptr), m_enabled);
	m_interfaceOn = false;
	emitInterfaceSignal("prism_dual_output_off", false);
}

void PLSDualOutputManager::emitSceneCollectionChanging()
{
	if (!m_interfaceOn)
		return;

	// The consumer needs this pre-teardown window to stop asynchronously while it
	// still owns the old canvas reference. Clearing readiness afterwards prevents a
	// late query from binding to a canvas the frontend is about to remove.
	PLS_INFO(DUAL_OUTPUT_MODULE, "interface scene collection changing: generation=%d canvas=%p video=%p user_enabled=%d", m_interfaceGeneration,
		 static_cast<const void *>(m_canvas), static_cast<const void *>(m_canvas ? obs_canvas_get_video(m_canvas) : nullptr), m_enabled);
	emitInterfaceSignal("prism_dual_output_scene_collection_changing", false);
	m_interfaceOn = false;
	m_sceneCollectionChangePending = true;
}

bool *PLSDualOutputManager::startingFlag(OutputKind kind)
{
	switch (kind) {
	case OutputKind::Streaming:
		return &m_streamingStarting;
	case OutputKind::Recording:
		return &m_recordingStarting;
	case OutputKind::ReplayBuffer:
		return &m_replayStarting;
	case OutputKind::VirtualCam:
		return nullptr; // starts instantly, no STARTING event exists
	}
	return nullptr;
}

void PLSDualOutputManager::onOutputStarting(OutputKind kind)
{
	if (bool *flag = startingFlag(kind))
		*flag = true;
	ensureStartFailureBridge();
	// Local outputs have no connect phase: on success STARTED arrives within
	// milliseconds, and a synchronous start failure fires neither STARTED nor
	// STOPPED - a generous grace window self-heals the stuck flag. Streaming is
	// excluded: a legitimate connect can outlast any grace, and its failure path
	// emits StreamingStopped(bool) instead (bridged above).
	if (kind == OutputKind::Recording || kind == OutputKind::ReplayBuffer) {
		auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
		QTimer::singleShot(10000, mainWindow ? static_cast<QObject *>(mainWindow) : QCoreApplication::instance(),
				   [kind]() { PLSDualOutputManager::instance()->onStartingGraceExpired(kind); });
	}
	updateSideBarLock();
}

void PLSDualOutputManager::onStartingGraceExpired(OutputKind kind)
{
	const bool active = (kind == OutputKind::Recording) ? obs_frontend_recording_active() : obs_frontend_replay_buffer_active();
	bool *flag = startingFlag(kind);
	if (!flag || !*flag || active)
		return; // settled normally - the STARTED/STOPPED events own the flag
	PLS_WARN(DUAL_OUTPUT_MODULE, "output start (kind %d) produced neither STARTED nor STOPPED within the grace window - unlocking the sidebar switch", int(kind));
	*flag = false;
	updateSideBarLock();
}

void PLSDualOutputManager::ensureStartFailureBridge()
{
	if (m_startFailureBridged)
		return;
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	if (!mainWindow)
		return;
	m_startFailureBridged = true;
	// A synchronous streaming start failure emits ONLY the main window's
	// StreamingStopped(bool) Qt signal (DisplayStreamStartError) - no frontend
	// event. String-based connect through a QAction bridge (this class has no moc
	// slots); an upstream rename degrades to the WARN below, consistent with the
	// other by-name frontend couplings.
	auto bridge = new QAction(mainWindow);
	bridge->setObjectName(QStringLiteral("dualOutputStreamStopBridge"));
	if (!QObject::connect(mainWindow, SIGNAL(StreamingStopped(bool)), bridge, SLOT(trigger()))) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "StreamingStopped(bool) not found on the main window; a failed stream start keeps the switch locked until the next output event");
		delete bridge;
		return;
	}
	QObject::connect(bridge, &QAction::triggered, bridge, []() { PLSDualOutputManager::instance()->onOutputStopped(OutputKind::Streaming); });
}

void PLSDualOutputManager::onOutputStarted(OutputKind kind)
{
	if (bool *flag = startingFlag(kind))
		*flag = false;
	updateSideBarLock();
}

void PLSDualOutputManager::onOutputStopped(OutputKind kind)
{
	if (bool *flag = startingFlag(kind))
		*flag = false;
	updateSideBarLock();
	if (m_enabled && m_activatePending) {
		PLS_INFO(DUAL_OUTPUT_MODULE, "retrying deferred dual output activation");
		activate();
	}
	if (!m_enabled && !m_sceneCollectionChanging)
		resumeBackgroundSync();
}

void PLSDualOutputManager::connectChannelSignals()
{
	pls::EventBus *eventBus = pls_event_bus();
	if (!eventBus)
		return;

	QObject::connect(eventBus, &pls::EventBus::platformConnectionChanged, [this](pls::PlatformId, bool) { updateSideBarLock(); });
	QObject::connect(eventBus, &pls::EventBus::channelActiveChanged, [this](pls::PlatformId, const QString &, bool) { updateSideBarLock(); });
}

bool PLSDualOutputManager::isStreamingOrLiveActive() const
{
	return m_streamingStarting || obs_frontend_streaming_active();
}

bool PLSDualOutputManager::areOutputsActiveOrStarting() const
{
	return isStreamingOrLiveActive() || m_recordingStarting || m_replayStarting || obs_frontend_recording_active() || obs_frontend_replay_buffer_active() || obs_frontend_virtualcam_active();
}

bool PLSDualOutputManager::shouldBlockSceneCollectionAction() const
{
	return m_enabled && (areOutputsActiveOrStarting() || obs_video_active() || m_activatePending || !m_activationBlockedOutput.isEmpty() || !activeThirdPartyOutputName().isEmpty());
}

void PLSDualOutputManager::setupSceneCollectionMenuGuard()
{
	auto *mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	if (m_sceneCollectionMenuGuard) {
		m_sceneCollectionMenuGuard->watchForMenu(mainWindow);
		return;
	}

	auto *menu = mainWindow ? mainWindow->findChild<QMenu *>("sceneCollectionMenu") : nullptr;
	if (!menu) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "setupSceneCollectionMenuGuard: sceneCollectionMenu unavailable; waiting for menu creation");
	}
	m_sceneCollectionMenuGuard = new PLSDualOutputSceneCollectionGuard(
		menu, [this]() { return shouldBlockSceneCollectionAction(); }, [this]() { return m_enabled; },
		[]() { showSceneCollectionMenuBlockedAlert(); });
	m_sceneCollectionMenuGuard->watchForMenu(mainWindow);
	PLS_INFO(DUAL_OUTPUT_MODULE, "Scene Collection guard initialized; API hook is deferred until Dual Output activation");
}

void PLSDualOutputManager::clearSceneCollectionMenuGuard(bool processExiting)
{
	pls_sync_call_mt([this, processExiting]() {
		auto *guard = m_sceneCollectionMenuGuard.data();
		if (!guard)
			return;

		if (processExiting)
			guard->stopHookDispatchForProcessExit();
		else
			guard->deactivateHookDispatch();

		delete guard;
		m_sceneCollectionMenuGuard = nullptr;
	});
}

void PLSDualOutputManager::updateSideBarLock() const
{
	// The switch is untouchable while outputs run - dual output can neither
	// start (canvas video reset is refused during ANY active output) nor stop
	// mid-session. An active exclusive channel also prevents dual output. The stream
	// service and Studio Mode are NOT part of this lock by UX definition: both refuse
	// on click with their respective dialogs instead of greying the switch.
	const bool outputsActive = areOutputsActiveOrStarting();
	const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard);
	const bool exclusivePlatformSelected = dashboard && dashboard->isExclusivePlatformSelect();
	const bool locked = outputsActive || exclusivePlatformSelected;
	auto sideBar = pls_query_instance<pls::ISideBar>(pls::IID::SideBar);
	QWidget *button = sideBar ? sideBar->widget(pls::SideBarButtonIndex::DualOutput) : nullptr;
	if (!button) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "sidebar dual output button widget not found; switch lock skipped");
		return;
	}
	if (button->isEnabled() == !locked)
		return;
	button->setEnabled(!locked);
}

void PLSDualOutputManager::ensurePreviewDock()
{
	if (m_preview)
		return;

	m_preview = new PLSDualOutputPreview();

	// The dock content owns the live preview and its native preview-disabled page. A stacked layout is
	// required here: the preview must expand with its dock (including when Vertical
	// Stats establishes the shared dock area's minimum width), rather than retain its
	// own size hint above hidden sibling pages.
	auto content = new PLSDualOutputDockContent();
	content->setObjectName(QStringLiteral("dualOutputPreviewContainer"));
	auto contentLayout = new QStackedLayout(content);
	contentLayout->setContentsMargins(0, 0, 0, 0);
	m_preview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	contentLayout->addWidget(m_preview);

	auto disabledPage = new QFrame(content);
	disabledPage->setObjectName(QStringLiteral("dualOutputPreviewDisabledWidget"));
	// The theme paints every direct OBSDock child with --bg_base, while the native
	// disabled widget sits on the central area's --bg_window; reuse the theme's own
	// .bg_window utility class so both disabled panes share one background.
	disabledPage->setProperty("class", "bg_window");
	auto pageLayout = new QVBoxLayout(disabledPage);
	pageLayout->addStretch();
	auto disabledLabel = new QLabel(frontendText("Basic.Main.PreviewDisabled", "Preview is currently disabled"), disabledPage);
	disabledLabel->setObjectName(QStringLiteral("dualOutputPreviewDisabledLabel"));
	disabledLabel->setAlignment(Qt::AlignCenter);
	pageLayout->addWidget(disabledLabel);
	auto buttonRow = new QHBoxLayout();
	buttonRow->addStretch();
	auto enableButton = new QPushButton(frontendText("Basic.Main.PreviewConextMenu.Enable", "Enable Preview"), disabledPage);
	enableButton->setObjectName(QStringLiteral("dualOutputEnablePreviewButton"));
	QObject::connect(enableButton, &QPushButton::clicked, disabledPage, []() { PLSDualOutputManager::instance()->setPreviewDisplayEnabled(true); });
	buttonRow->addWidget(enableButton);
	buttonRow->addStretch();
	pageLayout->addLayout(buttonRow);
	pageLayout->addStretch();
	// Disabled-page right click = enable + preview projector (native parity).
	disabledPage->setContextMenuPolicy(Qt::CustomContextMenu);
	QObject::connect(disabledPage, &QFrame::customContextMenuRequested, disabledPage, [disabledPage](const QPoint &pos) {
		QMenu menu(disabledPage);
		menu.setObjectName(QStringLiteral("dualOutputPreviewDisabledMenu"));
		QAction *enable = menu.addAction(frontendText("Basic.Main.PreviewConextMenu.Enable", "Enable Preview"));
		enable->setObjectName(QStringLiteral("dualOutputEnablePreviewAction"));
		enable->setCheckable(true);
		enable->setChecked(false);
		QObject::connect(enable, &QAction::triggered, &menu, [](bool checked) { PLSDualOutputManager::instance()->setPreviewDisplayEnabled(checked); });
		QMenu *projector = menu.addMenu(frontendText("Projector.Open.Preview", "Open Preview Projector"));
		projector->setObjectName(QStringLiteral("dualOutputPreviewProjectorMenu"));
		const auto screens = QGuiApplication::screens();
		for (int i = 0; i < screens.size(); i++) {
			QAction *action = projector->addAction(PLSDualOutputProjector::formatMonitor(i, screens[i]));
			action->setObjectName(QStringLiteral("dualOutputProjectorFullscreenAction"));
			QObject::connect(action, &QAction::triggered, projector, [i]() { PLSDualOutputManager::instance()->openPreviewProjector(i); });
		}
		projector->addSeparator();
		QAction *windowed = projector->addAction(frontendText("Projector.Window", "Windowed Projector"));
		windowed->setObjectName(QStringLiteral("dualOutputProjectorWindowedAction"));
		QObject::connect(windowed, &QAction::triggered, projector, []() { PLSDualOutputManager::instance()->openPreviewProjector(-1); });
		menu.exec(disabledPage->mapToGlobal(pos));
	});
	contentLayout->addWidget(disabledPage);
	m_previewDisabledPage = disabledPage;

	m_dockContent = content;
	updatePreviewDisplayState();

	// Dock title per the UI design: the feature name, same key the sidebar and the
	// dialogs use. The dock id is persisted in the saved layout - never rename it.
	if (!obs_frontend_add_dock_by_id("prismDualOutputPreview", obs_module_text("DualOutput.Title"), content)) {
		PLS_ERROR(DUAL_OUTPUT_MODULE, "preview dock registration failed (duplicate id?); the vertical preview will not be available");
		delete content; // ownership was not taken
		m_preview = nullptr;
		m_previewDisabledPage = nullptr;
		m_dockContent = nullptr;
		return;
	}

	// A standard free dock - closable (hide-only),
	// movable, floatable, listed under View > Docks; features and lock handling stay
	// fully native (OBS applies them in AddDockWidget).
	auto dock = qobject_cast<QDockWidget *>(content->parentWidget());
	if (!dock) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "preview dock wrapper not found; free-dock placement skipped");
		return;
	}
	QObject::connect(dock, &QDockWidget::visibilityChanged, content, [this](bool visible) { onPreviewDockVisibilityChanged(visible); });
	m_previewDockVisible = dock->isVisible();
	m_preview->updateDisplayVisibility();

	const QSize initialSize = initialDockSize(dock);
	const auto updateDockConstraints = [content](bool floating) {
		content->setMinimumWidth(CONTENT_MIN_WIDTH);
		content->setMinimumHeight(floating ? 400 : 0);
	};
	updateDockConstraints(dock->isFloating());
	QObject::connect(dock, &QDockWidget::topLevelChanged, content, updateDockConstraints);

	// Docked shells register in post-load, so BasicWindow/DockState owns
	// their complete split/tab ordering. The plugin state below is floating-only.
	dock->installEventFilter(new DockGeometryFilter(dock, true));
	auto mainWindow = qobject_cast<QMainWindow *>(static_cast<QWidget *>(obs_frontend_get_main_window()));
	if (restoreDockState(obs_frontend_get_user_config(), USER_CONFIG_KEY_PREVIEW_DOCK_STATE, dock)) {
		m_dockEverPlaced = true;
		if (!m_enabled) {
			setPreviewVisible(false);
			setDockActionVisible(dock, false);
		}
		PLS_INFO(DUAL_OUTPUT_MODULE, "preview floating geometry restored from plugin fallback state");
		return;
	}

	QRect savedDockRect;
	QSize savedContentSize;
	if (validateSavedGeometry(savedDockRect, savedContentSize)) {
		dock->setFloating(true);
		dock->move(savedDockRect.topLeft());
		// The final size/position application happens in applyRestoredDockGeometry() right
		// after setPreviewVisible(true) returns - a shown floating dock keeps an explicit
		// resize/move (same proven ordering as applyFirstOpenDockGeometry). Anything
		// applied during the first show itself (e.g. on DisplayCreated) is still mid-chain
		// and gets overwritten by the first-show recompute documented above.
		m_dockRestorePending = true;

		m_dockEverPlaced = true;
		persistConfig();
		if (!m_enabled) {
			setPreviewVisible(false);
			setDockActionVisible(dock, false);
		}
		PLS_INFO(DUAL_OUTPUT_MODULE, "preview dock layout restored from plugin userConfig: pos (%d,%d), size %dx%d (content %dx%d)",
			 savedDockRect.x(), savedDockRect.y(), savedDockRect.width(), savedDockRect.height(), savedContentSize.width(), savedContentSize.height());
		return;
	}

	// A shell restored while the feature is OFF stays hidden, so its show signal only
	// arrives when the user enables Dual Output again. Do not classify that as a first
	// open: the global layout may already have restored its docked position.
	m_dockFirstOpen = !m_dockEverPlaced;
	if (m_dockFirstOpen) {
		// A floating dock that has never been shown recomputes its window geometry at
		// first show. Position it now and apply its size after that show.
		dock->setFloating(true);
		if (mainWindow) {
			const QRect host = mainWindow->geometry();
			dock->move(host.center().x() - initialSize.width() / 2, host.center().y() - initialSize.height() / 2);
		}
	}
	if (!m_enabled) {
		setPreviewVisible(false);
		setDockActionVisible(dock, false);
	}
	PLS_INFO(DUAL_OUTPUT_MODULE, "preview dock %s: %dx%d applies after first show only for a new dock", m_dockFirstOpen ? "first open pending" : "awaiting global layout", initialSize.width(),
		 initialSize.height());
}

// Runs right after the dock's first show: a shown floating dock keeps an explicit
// resize. Also the moment the plugin starts trusting the window-state memory.
void PLSDualOutputManager::applyFirstOpenDockGeometry()
{
	auto dock = m_dockContent ? qobject_cast<QDockWidget *>(m_dockContent->parentWidget()) : nullptr;
	if (!dock)
		return;
	const QSize initialSize = initialDockSize(dock);
	dock->setFloating(true);
	dock->resize(initialSize);
	if (auto mainWindow = qobject_cast<QMainWindow *>(static_cast<QWidget *>(obs_frontend_get_main_window()))) {
		const QRect host = mainWindow->geometry();
		dock->move(host.center().x() - initialSize.width() / 2, host.center().y() - initialSize.height() / 2);
	}
	m_dockEverPlaced = true;
	persistDockLayouts();
	PLS_INFO(DUAL_OUTPUT_MODULE, "preview dock first open: floating centered at %dx%d (post-show), now %dx%d", initialSize.width(), initialSize.height(), dock->width(), dock->height());
}

// Mirrors applyFirstOpenDockGeometry for the saved-geometry restore branch: runs right
// after the dock's first show (a shown floating dock keeps an explicit resize/move), then
// once more after the event loop drained - the floating first-show geometry finalization
// is itself deferred a frame, so the queued application is the one that lasts. There is
// nothing to un-pin: a floating dock never pins its content (see ensurePreviewDock). Only
// floating docks are nudged - a docked dock is resident (never torn down) and keeps its
// restored layout.
void PLSDualOutputManager::applyRestoredDockGeometry()
{
	m_dockRestorePending = false;
	const auto dock = m_dockContent ? qobject_cast<QDockWidget *>(m_dockContent->parentWidget()) : nullptr;
	if (!dock || !dock->isFloating())
		return;

	dock->resize(m_dockW, m_dockH);
	dock->move(m_dockX, m_dockY);
	QTimer::singleShot(0, dock, [this, dock]() {
		if (!dock->isFloating())
			return;
		dock->resize(m_dockW, m_dockH);
		dock->move(m_dockX, m_dockY);
		PLS_INFO(DUAL_OUTPUT_MODULE, "preview dock restored geometry finalized: pos (%d,%d), size %dx%d, now %dx%d", m_dockX, m_dockY, m_dockW, m_dockH, dock->width(), dock->height());
	});
	PLS_INFO(DUAL_OUTPUT_MODULE, "preview dock restored geometry applied post-show: pos (%d,%d), size %dx%d, now %dx%d", m_dockX, m_dockY, m_dockW, m_dockH, dock->width(), dock->height());
}

void PLSDualOutputManager::setPreviewCanvas(obs_canvas_t *canvas)
{
	// Projectors render the same canvas mix the preview does; every detach point
	// (deactivate, video reset, collection switch, exit) must stop them too. The
	// windows survive parked (drawing nothing) so a rebuild that follows - video
	// reset, collection switch - re-arms them here instead of losing them; the
	// real teardown paths (deactivate/onExit/shutdown) close them explicitly.
	m_projectors.removeAll(nullptr);
	// Parking is counter-intuitive from the outside ("my projector went black"), so
	// it is logged whenever any window is affected.
	if (!m_projectors.isEmpty())
		PLS_INFO(DUAL_OUTPUT_MODULE, "%s %d vertical projector(s)", canvas ? "re-attaching" : "parking (canvas torn down)", int(m_projectors.size()));
	for (const auto &projector : m_projectors) {
		projector->setCanvas(canvas); // nullptr parks (detaches synchronously)
		if (canvas)
			projector->attach();
	}
	if (m_preview)
		m_preview->setCanvas(canvas);
}

void PLSDualOutputManager::openPreviewProjector(int monitor)
{
	// m_enabled too, not just the canvas: soft-off keeps the canvas alive, and the
	// dock can still be surfaced via View > Docks while OFF - a projector opened
	// there would render the idle (black) mix.
	if (!m_enabled || !m_canvas) {
		PLS_INFO(DUAL_OUTPUT_MODULE, "projector open ignored: dual output is off or the canvas is unavailable");
		return;
	}
	m_projectors.removeAll(nullptr);
	// Native OpenProjector semantics: "Limit one fullscreen projector per screen"
	// closes existing projectors on the target monitor first. Only our own windows
	// are reachable - the frontend's projector list is private (recorded limitation).
	// Screen IDENTITY, not the index: unplugging a lower-numbered screen renumbers the
	// survivors, so an index comparison could miss the window already sitting on this
	// very screen (and then two fullscreen projectors would stack on it).
	QScreen *targetScreen = QGuiApplication::screens().value(monitor);
	if (monitor > -1 && targetScreen) {
		if (config_t *config = obs_frontend_get_user_config(); config && config_get_bool(config, "BasicWindow", "CloseExistingProjectors")) {
			// Reverse-index removal like the native loop; close() only queues the
			// deletion, so drop the entry here instead of waiting for the QPointer.
			for (qsizetype i = m_projectors.size() - 1; i >= 0; i--) {
				const QPointer<PLSDualOutputProjector> projector = m_projectors[i];
				if (projector && projector->targetScreen() == targetScreen) {
					projector->detach();
					projector->close();
					m_projectors.removeAt(i);
				}
			}
		}
	}
	m_projectors.append(QPointer<PLSDualOutputProjector>(new PLSDualOutputProjector(m_canvas, monitor)));
	PLS_INFO(DUAL_OUTPUT_MODULE, "vertical preview projector opened (monitor %d)", monitor);
}

void PLSDualOutputManager::closePreviewProjectors()
{
	for (const auto &projector : m_projectors) {
		if (!projector)
			continue;
		// detach() BEFORE close(): every caller is a canvas-mix teardown point and
		// close() only queues the deletion - the deferred destructor would leave the
		// render thread drawing from the freed mix in the meantime (same guarantee
		// the preview gets from its synchronous setPreviewCanvas(nullptr) detach).
		projector->detach();
		projector->close(); // WA_DeleteOnClose destroys it
	}
	m_projectors.clear();
}

void PLSDualOutputManager::setPreviewVisible(bool visible)
{
	if (!m_dockContent)
		return;
	if (auto dock = qobject_cast<QDockWidget *>(m_dockContent->parentWidget()); dock) {
		dock->setVisible(visible);
		if (visible)
			dock->raise();
	}
}

// Rebuild mirrors the original build in ensurePreviewDock (plain construction into the
// content layout): the dock itself and its geometry are untouched, so size/position
// memory and the first-show rules are unaffected. Only the canvas link is re-wired -
// the fresh widget's own DisplayCreated hook re-adds the draw callback on its show.
void PLSDualOutputManager::recoverPreviewDisplayIfDestroyed()
{
	if (!m_preview || !m_dockContent || !m_preview->displayDestroyed())
		return;
	auto contentLayout = qobject_cast<QStackedLayout *>(m_dockContent->layout());
	if (!contentLayout) { // unreachable: ensurePreviewDock always builds a QStackedLayout
		PLS_WARN(DUAL_OUTPUT_MODULE, "preview display rebuild skipped: dock content layout missing");
		return;
	}

	contentLayout->removeWidget(m_preview);
	delete m_preview; // QPointer self-nulls; the widget's context-bound connects die with it
	m_preview = new PLSDualOutputPreview();
	m_preview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
	contentLayout->insertWidget(0, m_preview); // replace the live-preview page without changing the other pages
	m_preview->setCanvas(m_canvas);            // nullptr parks: View > Docks can re-show the dock while OFF
	updatePreviewDisplayState();               // re-apply the preview/disabled-page swap to the new widget
	PLS_INFO(DUAL_OUTPUT_MODULE, "preview display rebuilt for a re-shown dock: native surface had been destroyed by the hide");
}

void PLSDualOutputManager::updatePreviewDisplayState()
{
	if (!m_dockContent)
		return;
	auto contentLayout = qobject_cast<QStackedLayout *>(m_dockContent->layout());
	if (!contentLayout)
		return;

	QWidget *currentPage = m_previewDisplayEnabled ? m_preview.data() : m_previewDisabledPage.data();
	if (currentPage)
		contentLayout->setCurrentWidget(currentPage);
}

void PLSDualOutputManager::onPreviewDockVisibilityChanged(bool visible)
{
	m_previewDockVisible = visible;
	if (m_preview)
		m_preview->updateDisplayVisibility();
	if (!visible)
		return;
	if (m_dockFirstOpen) {
		// Clear the single-shot flag BEFORE applying geometry: resizing a floating
		// first-open dock re-emits visibilityChanged(true), which would otherwise
		// re-enter this handler before the flag clears and recurse to stack overflow
		// (empty-config first launch). Mirrors the restore branch's clear-then-apply.
		m_dockFirstOpen = false;
		applyFirstOpenDockGeometry();
	} else if (m_dockRestorePending) {
		applyRestoredDockGeometry();
	}
}

// The Stats shell remains registered while Dual Output is off so its native placement
// survives, but disabling the feature hides both the window and its View > Docks action until ON.
void PLSDualOutputManager::ensureStatsDock()
{
	if (m_statsDockContent)
		return;

	auto content = new PLSDualOutputStatsDock();
	if (!obs_frontend_add_dock_by_id(STATS_DOCK_ID, obs_module_text("DualOutput.StatsTitle"), content)) {
		PLS_ERROR(DUAL_OUTPUT_MODULE, "stats dock registration failed (duplicate id?); the vertical stats will not be available");
		delete content; // ownership was not taken
		return;
	}
	m_statsDockContent = content;

	auto dock = qobject_cast<QDockWidget *>(content->parentWidget());
	if (!dock) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "stats dock wrapper not found; placement skipped");
		return;
	}
	dock->setMinimumSize(STATS_DOCK_MINIMUM_WIDTH, STATS_DOCK_MINIMUM_HEIGHT);

	QObject::connect(dock, &QDockWidget::visibilityChanged, content, [this](bool visible) { onStatsDockVisibilityChanged(visible); });
	dock->installEventFilter(new DockGeometryFilter(dock, false));
	setStatsDockFeatureEnabled(m_enabled);
	if (restoreDockState(obs_frontend_get_user_config(), USER_CONFIG_KEY_STATS_DOCK_STATE, dock)) {
		m_statsDockEverPlaced = true;
		setDockActionVisible(dock, m_enabled);
		if (!m_enabled)
			setStatsDockVisible(false);
		PLS_INFO(DUAL_OUTPUT_MODULE, "stats floating geometry restored from plugin fallback state");
		return;
	}

	// Keep a restored hidden shell in its global docked location. The default floating
	// placement applies only to a dock the user has never placed before.
	m_statsDockFirstOpen = !m_statsDockEverPlaced;
	if (m_statsDockFirstOpen) {
		dock->setFloating(true);
		if (auto mainWindow = qobject_cast<QMainWindow *>(static_cast<QWidget *>(obs_frontend_get_main_window()))) {
			const QRect host = mainWindow->geometry();
			const QSize hint = dock->sizeHint();
			dock->move(host.center().x() - hint.width() / 2, host.center().y() - hint.height() / 2);
		}
	}
	if (!m_enabled)
		setStatsDockVisible(false);
	setDockActionVisible(dock, m_enabled);
}

void PLSDualOutputManager::setStatsDockVisible(bool visible)
{
	if (!m_statsDockContent)
		return;
	if (auto dock = qobject_cast<QDockWidget *>(m_statsDockContent->parentWidget()); dock) {
		m_updatingStatsDockVisibility = true;
		dock->setVisible(visible);
		m_updatingStatsDockVisibility = false;
		if (visible)
			dock->raise();
	}
}

void PLSDualOutputManager::setStatsDockFeatureEnabled(bool enabled)
{
	if (auto content = qobject_cast<PLSDualOutputStatsDock *>(m_statsDockContent.data()); content)
		content->setDualOutputEnabled(enabled);
}

void PLSDualOutputManager::onStatsDockVisibilityChanged(bool visible)
{
	if (m_updatingStatsDockVisibility || !m_enabled)
		return;
	m_statsDockVisible = visible;
	m_statsDockVisibilityRecorded = true;
	if (visible && m_statsDockFirstOpen) {
		// Clear the single-shot flag BEFORE applying geometry: resizing a floating
		// first-open dock re-emits visibilityChanged(true), which would otherwise
		// re-enter this handler before the flag clears and recurse to stack overflow
		// (empty-config first launch). Mirrors the preview-dock handler.
		m_statsDockFirstOpen = false;
		applyFirstOpenStatsDockGeometry();
	}
	persistDockLayouts();
}

// Runs right after the first show (a shown floating dock keeps an explicit
// resize). These are outer-dock dimensions, matching the Figma frames and the
// minimum-size constraint applied when the wrapper was created.
void PLSDualOutputManager::applyFirstOpenStatsDockGeometry()
{
	auto dock = m_statsDockContent ? qobject_cast<QDockWidget *>(m_statsDockContent->parentWidget()) : nullptr;
	if (!dock)
		return;
	dock->setFloating(true);
	QSize target(STATS_DOCK_DEFAULT_WIDTH, STATS_DOCK_DEFAULT_HEIGHT);
	if (const QScreen *screen = dock->screen(); screen) {
		const QSize available = screen->availableGeometry().size() - QSize(80, 120); // window frame + taskbar margin
		if (target.width() > available.width() || target.height() > available.height())
			target.scale(available, Qt::KeepAspectRatio);
	}
	dock->resize(target);
	if (auto mainWindow = qobject_cast<QMainWindow *>(static_cast<QWidget *>(obs_frontend_get_main_window()))) {
		const QRect host = mainWindow->geometry();
		dock->move(host.center().x() - target.width() / 2, host.center().y() - target.height() / 2);
	}
	m_statsDockEverPlaced = true;
	m_statsDockVisible = true;
	// Flush immediately so a crash after the first open cannot re-pop the default position.
	persistDockLayouts();
	PLS_INFO(DUAL_OUTPUT_MODULE, "stats dock first open: floating centered at %dx%d", target.width(), target.height());
}

void PLSDualOutputManager::captureStatsDockGeometry()
{
	if (!m_statsDockContent)
		return;
	auto dock = qobject_cast<QDockWidget *>(m_statsDockContent->parentWidget());
	if (!dock)
		return;
	if (!dock->isVisible())
		return;
	m_statsDockEverPlaced = true;
}

void PLSDualOutputManager::deactivate()
{
	PLSDualOutputPreview::closeContextMenu();
	// setEnabled(false) flips m_enabled before reaching here, so the forced-hide
	// callback deliberately does not change the user's Stats preference. Snapshot the
	// actual ON-state visibility first; otherwise an OFF -> ON cycle can lose a Stats
	// window the user had opened immediately before disabling Dual Output.
	if (auto dock = m_statsDockContent ? qobject_cast<QDockWidget *>(m_statsDockContent->parentWidget()) : nullptr) {
		m_statsDockVisible = dock->isVisible();
		m_statsDockVisibilityRecorded = true;
		PLS_INFO(DUAL_OUTPUT_MODULE, "preserved stats dock visibility for the next dual output activation: %d", m_statsDockVisible);
	}
	persistDockLayouts();
	emitInterfaceOff("user_off"); // consumers stop/detach while the canvas is still valid
	m_sceneCollectionChangePending = false;
	// Soft-off only: user data (shadow scenes, vertical transforms) always survives the toggle.
	// libobs has no API to drop a canvas video mix; an idle mix with empty channels costs a
	// per-frame clear, which is the accepted trade-off.
	closePreviewProjectors(); // feature off = the windows go too (parking is only for rebuilds)
	setPreviewCanvas(nullptr);
	updatePreviewDisplayState();
	setStatsDockFeatureEnabled(false);
	// OFF removes both entries from View > Docks and closes both shells.
	// The Stats visibility callback is guarded so this forced hide cannot overwrite the
	// user's preferred ON-state.
	setPreviewVisible(false);
	setStatsDockVisible(false);
	if (auto dock = m_dockContent ? qobject_cast<QDockWidget *>(m_dockContent->parentWidget()) : nullptr)
		setDockActionVisible(dock, false);
	if (auto dock = m_statsDockContent ? qobject_cast<QDockWidget *>(m_statsDockContent->parentWidget()) : nullptr)
		setDockActionVisible(dock, false);
	// Soft off: the shadow scenes and their vertical layouts stay, so the removal
	// tombstones that restore them on undo must stay too (see StopReason).
	PLSDualOutputMirror::instance()->stop(PLSDualOutputMirror::StopReason::UserOff);
	m_activatePending = false;
	PLS_INFO(DUAL_OUTPUT_MODULE, "dual output deactivated; dock shells and View > Docks actions hidden");
}

bool PLSDualOutputManager::setEnabled(bool enabled, bool userToggle)
{
	if (m_shuttingDown || (userToggle && !m_activationBlockedOutput.isEmpty()))
		return m_enabled;
	if (enabled == m_enabled)
		return m_enabled;

	// a third-party output (e.g. Spout) keeps the canvas video
	// active, so the video reset behind any toggle would be refused anyway. Mirror
	// the legacy PRISM behavior and refuse both turn-on and turn-off up front with a
	// dialog naming the offending output - the toggle never flips. Scoped to genuine
	// user toggles so lifecycle/sanitation paths (forced off, persisted-state
	// discard) behave as before.
	if (userToggle) {
		const QString thirdPartyOutput = activeThirdPartyOutputName();
		if (!thirdPartyOutput.isEmpty()) {
			PLS_INFO(DUAL_OUTPUT_MODULE, "dual output %s refused: third-party output '%s' is active",
				 enabled ? "on" : "off", thirdPartyOutput.toUtf8().constData());
			showThirdPartyBlockedAlert(thirdPartyOutput);
			return m_enabled;
		}
	}

	if (enabled) {
		setupSceneCollectionMenuGuard();
		m_enabled = true;
		// If an output is already active, the guard must be ready before activate() can
		// re-enter frontend code while it rejects the video reset.
		if (shouldBlockSceneCollectionAction() && m_sceneCollectionMenuGuard)
			m_sceneCollectionMenuGuard->ensureAddSceneCollectionHookInstalled();
		// State first, then activate: activate() emits prism_dual_output_on, and a
		// consumer reacting to it may immediately call the query procs - which all
		// gate on m_enabled (get_enabled/get_canvas/get_video/get_video_info would
		// otherwise report "off"/null during the very signal announcing "on"). Every
		// activate() failure path returns before any signal fires, so the rollback
		// never leaves a consumer with a stale announcement.
		if (!activate(true)) {
			if (m_activationBlockedOutput.isEmpty()) {
				m_enabled = false;
				m_activatePending = false;
			}
			if (shouldBlockSceneCollectionAction() && m_sceneCollectionMenuGuard)
				m_sceneCollectionMenuGuard->ensureAddSceneCollectionHookInstalled();
			return m_enabled;
		}
	} else {
		// Locked decision 4: refuse while the vertical mix still feeds outputs (the
		// streaming side owns them). Log-only feedback for now - the sidebar button
		// snaps back through the returned state; product copy for an alert is pending.
		if (verticalOutputsActive()) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "dual output off refused: vertical outputs still active");
			// Advisory for the streaming side: the user ASKED to turn dual output off
			// and was refused because their outputs still run. They own the decision
			// (prompt, graceful stop, ignore); nothing here changes state, and the
			// canvas stays valid. Product copy for a user-facing alert is pending.
			emitInterfaceSignal("prism_dual_output_off_refused", false);
			return m_enabled;
		}
		// Mirror of the above: deactivate() emits prism_dual_output_off, and the
		// query procs must already report "off" while that signal is dispatched.
		m_enabled = false;
		clearActivationBlockedAlert();
		deactivate();
	}

	persistConfig();
	PLS_INFO(DUAL_OUTPUT_MODULE, "dual output turned %s by user", m_enabled ? "on" : "off");
	return m_enabled;
}

bool PLSDualOutputManager::verticalOutputsActive() const
{
	video_t *video = m_canvas ? obs_canvas_get_video(m_canvas) : nullptr;
	if (!video)
		return false;
	if (video_output_active(video)) // raw-frame consumers only (video-io raw_active)
		return true;
	// GPU texture encoders never raise raw_active (they hold gpu_refs instead), so a
	// vertical stream on NVENC would pass the check above and go black when the user
	// kills the mix mid-broadcast. obs_encoder_parent_video/obs_encoder_active only read
	// encoder state - no lock the enumeration already holds (enum discipline OK).
	//
	// PARENT video, not obs_encoder_video(): an encoder with an FPS divisor (what
	// MultitrackVideoOutput sets) returns its fps_override proxy from obs_encoder_video
	// (obs-encoder.c:1219) while the mix holding gpu_encoder_active is the parent
	// (obs-encoder.c:1234). Comparing the proxy missed exactly those encoders.
	struct Ctx {
		video_t *video;
		bool active = false;
	} ctx{video};
	obs_enum_encoders(
		[](void *param, obs_encoder_t *encoder) {
			auto ctx = static_cast<Ctx *>(param);
			if (obs_encoder_parent_video(encoder) == ctx->video && obs_encoder_active(encoder)) {
				ctx->active = true;
				return false;
			}
			return true;
		},
		&ctx);
	return ctx.active;
}

void PLSDualOutputManager::onFinishedLoading()
{
	m_finishedLoading = true;
	connectChannelSignals();
	// Install the lightweight menu proxies now; defer Detours thread enumeration until
	// Dual Output is first enabled so it cannot delay the startup path.
	setupSceneCollectionMenuGuard();
	updateSideBarLock();
	// Create the shells at startup so the independent layout can be restored, then
	// apply V21 visibility after the persisted feature state is known.
	ensurePreviewDock();
	ensureStatsDock();
	if (shouldBlockSceneCollectionAction() && m_sceneCollectionMenuGuard)
		m_sceneCollectionMenuGuard->ensureAddSceneCollectionHookInstalled();
	if (m_enabled) {
		// A refused activation leaves the freshly loaded shadow hotkeys unswept;
		// sweep them even when acknowledgement will turn the feature back off.
		if (!activate()) {
			if (shouldBlockSceneCollectionAction() && m_sceneCollectionMenuGuard)
				m_sceneCollectionMenuGuard->ensureAddSceneCollectionHookInstalled();
			PLSDualOutputMirror::instance()->unregisterShadowHotkeys();
		}
	} else {
		setPreviewVisible(false);
		setStatsDockVisible(false);
		if (auto dock = m_dockContent ? qobject_cast<QDockWidget *>(m_dockContent->parentWidget()) : nullptr)
			setDockActionVisible(dock, false);
		if (auto dock = m_statsDockContent ? qobject_cast<QDockWidget *>(m_statsDockContent->parentWidget()) : nullptr)
			setDockActionVisible(dock, false);
		// The canvas and its shadow scenes load with the collection regardless of the
		// switch state, and libobs re-registered their item show/hide hotkeys during
		// the load - sweep them or the hotkeys settings page lists vertical entries
		// after a restart with dual output off (the active path sweeps via reconcile).
		PLSDualOutputMirror::instance()->unregisterShadowHotkeys();
	}
	if (!m_enabled)
		resumeBackgroundSync();
	updateBoundSceneCollection();
	pls_async_call_mt([]() { PLSDualOutputMirror::instance()->unregisterShadowHotkeys(); });

	scheduleActivationBlockedAlert();
}

void PLSDualOutputManager::onSceneChanged()
{
	// An open vertical context menu belongs to the scene it was opened on: its actions
	// captured that scene's items, and QMenu::exec's nested event loop lets a hotkey /
	// obs-websocket / API scene switch land while it is up. Dismiss it instead of letting
	// it edit a scene that is no longer visible.
	PLSDualOutputPreview::closeContextMenu();
	if (m_enabled)
		PLSDualOutputMirror::instance()->onCurrentSceneChanged();
}

void PLSDualOutputManager::onPreviewSceneChanged()
{
	if (m_enabled)
		PLSDualOutputMirror::instance()->onPreviewSceneChanged();
}

void PLSDualOutputManager::onVideoResetNotify()
{
	// Called as early as possible after obs_reset_video (synchronously from the core
	// video_reset signal when it fires on the UI thread): the reset already freed and
	// rebuilt every canvas mix (obs_free_canvas_mixes + restore_canvases), so every
	// previously handed-out video_t* is dangling RIGHT NOW - tell consumers to
	// re-fetch before anything else runs. restore_canvases rebuilt the mix with the
	// canvas's old parameters, so the re-fetched video is valid (a parameter change
	// triggers a second video_updated from the deferred rebuild below).
	if (!m_enabled || !m_canvas)
		return;
	setPreviewCanvas(nullptr);
	if (m_interfaceOn)
		emitInterfaceSignal("prism_dual_output_video_updated", true);
	m_resetNotified = true;
}

void PLSDualOutputManager::onVideoReset()
{
	// Deferred part of the video_reset handling (obs_canvas_reset_video must not run
	// on the video_reset signal stack): re-apply the flipped parameters when a main
	// setting changed (resolution, colorspace, range, ...).
	const bool alreadyNotified = std::exchange(m_resetNotified, false);
	if (!m_enabled || !m_canvas)
		return;
	obs_video_info target, current;
	if (!computeVerticalOvi(target))
		return;
	const bool matches = obs_canvas_get_video_info(m_canvas, &current) && sameVideoParams(current, target);
	if (!matches) {
		// Detach the preview across the mix rebuild (no libobs sync vs draw callback).
		setPreviewCanvas(nullptr);
		obs_video_info resetOvi = target;
		if (!obs_canvas_reset_video(m_canvas, &resetOvi)) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "vertical canvas reset refused after video_reset (active outputs are the common cause; invalid parameters also refuse) - retrying when outputs stop, or on the next manual toggle");
			// The canvas still carries the OLD parameters while the main video moved
			// on - report not-ready instead of serving a stale-sized mix (and instead
			// of silently keeping consumers on it: the retry's reset would dangle
			// their video_t* mid-stream). The successful retry re-announces on.
			emitInterfaceOff("video_reset_failed");
			m_activatePending = true;
			return;
		}
		setPreviewCanvas(m_canvas);
		PLSDualOutputMirror::instance()->onCurrentSceneChanged(); // rebind canvas channel 0
		PLS_INFO(DUAL_OUTPUT_MODULE, "vertical canvas rebuilt after main video reset: base %ux%u output %ux%u", target.base_width, target.base_height, target.output_width,
			 target.output_height);
	} else if (alreadyNotified) {
		setPreviewCanvas(m_canvas); // restore preview and projectors detached by onVideoResetNotify
		return; // unchanged parameters and consumers were already told synchronously
	}
	if (m_interfaceOn)
		emitInterfaceSignal("prism_dual_output_video_updated", true); // the old video_t is gone either way
}

void PLSDualOutputManager::onTransitionChanged()
{
	if (m_enabled)
		PLSDualOutputMirror::instance()->onTransitionChanged();
}

void PLSDualOutputManager::onSceneCollectionChanging()
{
	beginSceneCollectionChanging();
	PLSDualOutputPreview::closeContextMenu();
	if (m_preview)
		m_preview->cancelGestureForTeardown();
	// Stop mirroring while the outgoing collection's sources are still alive, then drop
	// the canvas references - the canvas belongs to the outgoing collection. A
	// dedicated event pair preserves the stop-before-destroy contract without the
	// generic Dual Output off/on signals.
	emitSceneCollectionChanging();
	setPreviewCanvas(nullptr);
	PLSDualOutputMirror::instance()->stop(PLSDualOutputMirror::StopReason::Teardown, m_canvas);
	if (m_canvas) {
		obs_canvas_release(m_canvas);
		m_canvas = nullptr;
	}
}

void PLSDualOutputManager::beginSceneCollectionChanging()
{
	clearActivationBlockedAlert();
	m_sceneCollectionChanging = true;
	m_sceneCollectionGeneration++;
}

void PLSDualOutputManager::clearSceneCollectionChanging(unsigned long long generation)
{
	if (generation == m_sceneCollectionGeneration)
		m_sceneCollectionChanging = false;
}

bool PLSDualOutputManager::hasImplicitSceneCollectionChange() const
{
	if (!m_canvas || !m_hasBoundSceneCollection)
		return false;

	char *sceneCollectionName = obs_frontend_get_current_scene_collection();
	if (!sceneCollectionName)
		return false;

	const QString currentSceneCollectionName = QString::fromUtf8(sceneCollectionName);
	bfree(sceneCollectionName);
	return currentSceneCollectionName != m_boundSceneCollectionName;
}

void PLSDualOutputManager::updateBoundSceneCollection()
{
	char *sceneCollectionName = obs_frontend_get_current_scene_collection();
	if (!sceneCollectionName) {
		m_boundSceneCollectionName.clear();
		m_hasBoundSceneCollection = false;
		return;
	}

	m_boundSceneCollectionName = QString::fromUtf8(sceneCollectionName);
	m_hasBoundSceneCollection = true;
	bfree(sceneCollectionName);
}

void PLSDualOutputManager::onSceneCollectionChanged()
{
	if (m_enabled) {
		// External callers can still replace a collection without using the menu guard.
		// Sweep incoming shadow hotkeys even if its activation is refused.
		if (!activate())
			PLSDualOutputMirror::instance()->unregisterShadowHotkeys();
	} else {
		// Same sweep as onFinishedLoading: the incoming collection loads its canvas
		// and shadow scenes (and their item hotkeys) even while dual output is off.
		PLSDualOutputMirror::instance()->unregisterShadowHotkeys();
		resumeBackgroundSync();
	}
	updateBoundSceneCollection();
}

void PLSDualOutputManager::onStudioModeEnabled()
{
	PLSDualOutputMirror::instance()->setStudioModeActive(true);
}

void PLSDualOutputManager::onStudioModeDisabled()
{
	PLSDualOutputMirror::instance()->setStudioModeActive(false);
}

// Fired BEFORE ClearSceneData() (which frees every source - including the private
// vertical transition - and every shadow scene while channel 0 is still bound to it).
// onExit() only runs on EXIT, after that reclamation, so stopping the mirror there was
// too late and left the canvas bound to an already-freed transition. Unbind channel 0
// and release the private transition here, while the sources are still alive; onExit()
// and shutdown() re-stop the mirror as idempotent fallbacks (stop() no-ops when idle).
void PLSDualOutputManager::onScriptingShutdown()
{
	m_shuttingDown = true;
	clearSceneCollectionMenuGuard(/*processExiting=*/true);
	beginSceneCollectionChanging();
	PLSDualOutputMirror::instance()->stop(PLSDualOutputMirror::StopReason::Teardown, m_canvas);
}

void PLSDualOutputManager::onExit()
{
	m_shuttingDown = true;
	clearActivationBlockedAlert();
	clearSceneCollectionMenuGuard(/*processExiting=*/true);
	PLSDualOutputPreview::closeContextMenu();
	if (m_preview)
		m_preview->cancelGestureForTeardown();
	persistDockLayouts();
	// Tear down mirroring while frontend sources are still alive; keep m_enabled untouched
	// so the persisted state restores the toggle on next launch.
	emitInterfaceOff("app_exit");
	closePreviewProjectors();
	setPreviewCanvas(nullptr);
	PLSDualOutputMirror::instance()->stop(PLSDualOutputMirror::StopReason::Teardown, m_canvas);
}

void PLSDualOutputManager::shutdown()
{
	m_shuttingDown = true;
	clearActivationBlockedAlert();
	clearSceneCollectionMenuGuard(/*processExiting=*/false);

	if (m_preview)
		m_preview->cancelGestureForTeardown();
	emitInterfaceOff("module_unload");
	closePreviewProjectors();
	setPreviewCanvas(nullptr); // no-op when the frontend already destroyed the dock
	PLSDualOutputMirror::instance()->stop(PLSDualOutputMirror::StopReason::Teardown, m_canvas);
	if (m_canvas) {
		obs_canvas_release(m_canvas);
		m_canvas = nullptr;
	}
}
