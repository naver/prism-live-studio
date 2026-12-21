/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <atomic>

#include <obs.h>

#include <qlist.h>
#include <qnamespace.h>
#include <qpointer.h>
#include <qstring.h>

class PLSDualOutputPreview;
class PLSDualOutputProjector;
class PLSDualOutputSceneCollectionGuard;
class QDockWidget;
class QWidget;

// Owns the vertical canvas lifecycle and the dual output on/off state. The vertical
// canvas keeps the flipped (portrait) resolution of the main video and will host the
// shadow scenes that mirror the horizontal ones.
// Turning dual output off only releases runtime resources - user data always survives.
class PLSDualOutputManager {
public:
	static PLSDualOutputManager *instance();
	// Register persistent dock shells before the global BasicWindow/DockState restore.
	void registerDockShells();

	// Canonical identity of the vertical canvas (ensureCanvas reuses it by this name);
	// the mirror's hotkey sweep uses it to recognize shadow groups while mirroring is off.
	static const char *dualOutputCanvasName();

	void loadConfig();

	void onFinishedLoading();
	void onSceneChanged();
	void onPreviewSceneChanged();
	// Two-phase video_reset handling: Notify runs synchronously on the signal (every
	// main reset dangles the exported video_t* immediately - consumers must re-fetch
	// as early as possible), onVideoReset runs deferred and re-applies the flipped
	// parameters when a main setting changed.
	void onVideoResetNotify();
	void onVideoReset();
	void onTransitionChanged();
	void onSceneCollectionChanging();
	void onSceneCollectionChanged();
	bool hasImplicitSceneCollectionChange() const;
	bool isSceneCollectionChanging() const { return m_sceneCollectionChanging; }
	unsigned long long sceneCollectionGeneration() const { return m_sceneCollectionGeneration; }
	void clearSceneCollectionChanging(unsigned long long generation);
	void onStudioModeEnabled();
	void onStudioModeDisabled();
	// Per-output start tracking: the frontend *_active() queries stay false between
	// *_STARTING and *_STARTED (connection window), so the sidebar lock derives from
	// per-kind starting flags too - one shared flag would let an unrelated output's
	// STOPPED unlock the switch mid-connect.
	enum class OutputKind { Streaming, Recording, ReplayBuffer, VirtualCam };
	void onOutputStarting(OutputKind kind);
	void onOutputStarted(OutputKind kind);
	void onOutputStopped(OutputKind kind);
	void onExit();
	void onScriptingShutdown();

	bool isEnabled() const { return m_enabled; }
	// UI-thread query shared by menu actions and collection-changing plugin entry points.
	bool shouldBlockSceneCollectionAction() const;
	// Attempts to switch dual output; returns the state actually in effect afterwards
	// (differs from the request when a guard refuses the switch). userToggle mirrors
	// the legacy PLSBasic::setDualOutputEnabled's bInvokeCore: true only for a
	// genuine user click, so the third-party-output refusal dialog only pops for user
	// actions and never during lifecycle/sanitation paths.
	bool setEnabled(bool enabled, bool userToggle = true);

	// Vertical-preview pane state driven by its context menu (parity with the main
	// preview's Enable Preview / Lock Preview entries); both persisted.
	bool previewDisplayEnabled() const { return m_previewDisplayEnabled; }
	bool previewDockVisible() const { return m_previewDockVisible; }
	void setPreviewDisplayEnabled(bool enabled);
	// Atomic: the preview's draw callback reads it per frame from the render thread while
	// the UI thread can flip it from the context menu (relaxed is enough - it gates
	// editing visuals, and the very next frame picks up the new value either way).
	bool previewLocked() const { return m_previewLocked.load(std::memory_order_relaxed); }
	void setPreviewLocked(bool locked);
	// Preview scaling mode/notch (the pan offset is session-only, always recentered).
	bool previewFixedScaling() const { return m_previewFixedScaling; }
	int previewScalingLevel() const { return m_previewScalingLevel; }
	void setPreviewScaling(bool fixedScaling, int level);

	// Self-made projector windows for the vertical canvas (monitor -1 = windowed);
	// all closed whenever the canvas video may be torn down or rebuilt.
	void openPreviewProjector(int monitor);
	void closePreviewProjectors();

	// Cross-plugin interface backing (contract in the plugin README): the global
	// procs query these; results are only served while dual output is enabled.
	obs_canvas_t *interfaceCanvasRef() const; // +1 ref, caller releases; null when not ready
	video_t *interfaceVideo() const;          // borrowed, owned by the canvas mix
	bool interfaceVideoInfo(obs_video_info &ovi) const;
	// Consumer-facing readiness: true between the announced on and the next off. The
	// user toggle (isEnabled) can be true while this is false - e.g. a mid-stream
	// collection switch whose re-activation is still deferred.
	bool interfaceReady() const { return m_interfaceOn; }
	// Monotonic per-announcement counter, for LOG correlation only (procs/signals do
	// not carry it): a query log line that repeats a value can still be told apart
	// across generations, and provider/consumer timelines can be stitched.
	int interfaceGeneration() const { return m_interfaceGeneration; }

	void shutdown();
	void captureDockGeometry();
	// Persists floating fallbacks and refreshes BasicWindow/DockState after startup so
	// Qt retains the complete dock topology. Public for DockGeometryFilter's debounce.
	void persistDockLayouts();
	// Rebuilds the preview widget when its native display was destroyed by a hide (dock
	// closes are hide-only, and the backing surface dies with the hide) BEFORE the dock's
	// re-show completes - OBSQTDisplay::CreateDisplay is sticky-blocked once destroyed
	//, so the same widget would paint a permanently blank pane. A healthy
	// or never-created display is left untouched. Hooked on the dock's Show by
	// DockGeometryFilter, hence public like captureDockGeometry.
	void recoverPreviewDisplayIfDestroyed();
	// Also called by DockGeometryFilter when OBS's menu blocks visibilityChanged.
	void onPreviewDockVisibilityChanged(bool visible);
	// Records Vertical Stats placement. Its user-visible preference is recorded only
	// by an explicit dock visibility change, never by a feature-driven hide.
	void captureStatsDockGeometry();

private:
	PLSDualOutputManager() = default;
	~PLSDualOutputManager() = default;

	bool activate(bool showPreview = false);
	void handleActivationBlocked();
	void scheduleActivationBlockedAlert();
	void clearActivationBlockedAlert();
	void resumeBackgroundSync();
	void deactivate();
	void ensurePreviewDock();
	void setPreviewCanvas(obs_canvas_t *canvas);
	void setPreviewVisible(bool visible);
	// Scene Collection menu guard: blocks switching scene
	// collections via the menu while dual output is on with active outputs.
	// Intercepts Scene Collection menu input and frontend API action dispatch before
	// collection changes reach OBSBasic::ChangeSceneCollection.
	void setupSceneCollectionMenuGuard();
	void clearSceneCollectionMenuGuard(bool processExiting);
	// Greys the sidebar switch while any output runs (including streaming and recording;
	// replay buffer and virtual camera are included because a canvas video reset is
	// refused during ANY active output, so the toggle could not work anyway) or is
	void updateSideBarLock() const;
	// True while the vertical mix feeds any output: raw consumers via
	// video_output_active PLUS active encoders bound to the mix - GPU texture
	// encoders never raise raw_active (they hold gpu_refs instead), so the raw
	// check alone would let the user kill a GPU-encoded vertical stream.
	bool verticalOutputsActive() const;
	bool *startingFlag(OutputKind kind);
	void onStartingGraceExpired(OutputKind kind);
	void ensureStartFailureBridge();
	// Interface signals (README): on fires for the initial ready canvas, off fires
	// BEFORE permanent teardown while the canvas is still valid, scene-collection
	// events bracket a collection replacement, and video_updated follows a mix rebuild.
	// Everything runs on the UI thread.
	void emitInterfaceSignal(const char *signal, bool withCanvas);
	// `reason` identifies which teardown path revoked the generation (user_off /
	// video_reset_failed / app_exit / module_unload) - the signal itself stays
	// parameterless, the reason lives in the log.
	void emitInterfaceOff(const char *reason);
	// A collection owns its canvas. Notify consumers while the old canvas is still
	// valid, then publish the incoming canvas through the matching changed event.
	void emitSceneCollectionChanging();
	// Renames a torn-down canvas that a consumer still holds so the incoming scene
	// collection keeps the canonical name (see the definition for the full rationale).
	static void onCanvasRemoved(void *data, calldata_t *cd);
	void installCanvasRetireHook(obs_canvas_t *canvas);
	void persistConfig() const;
	bool ensureCanvas(const obs_video_info &ovi);
	static bool computeVerticalOvi(obs_video_info &ovi);
	void updateBoundSceneCollection();
	void beginSceneCollectionChanging();

	// Swaps between live preview and preview-disabled pages while the feature is on.
	void updatePreviewDisplayState();

	obs_canvas_t *m_canvas = nullptr;
	QString m_boundSceneCollectionName;
	bool m_hasBoundSceneCollection = false;
	bool m_sceneCollectionChanging = false;
	unsigned long long m_sceneCollectionGeneration = 0;
	// Owned by the OBS dock wrapper, which the frontend destroys BEFORE module unload -
	// QPointer nulls itself so shutdown() never touches the dead widget.
	QPointer<PLSDualOutputPreview> m_preview;
	QPointer<QWidget> m_dockContent;         // dock content: preview + disabled page
	QPointer<QWidget> m_previewDisabledPage; // native previewDisabledWidget replica
	QList<QPointer<PLSDualOutputProjector>> m_projectors; // WA_DeleteOnClose windows
	bool m_enabled = false;
	bool m_previewDisplayEnabled = true;
	bool m_previewDockVisible = false;        // runtime visibility, including the active dock tab; never persisted
	std::atomic<bool> m_previewLocked{false}; // read by the preview's render thread
	bool m_previewFixedScaling = false;
	int m_previewScalingLevel = 0;
	// Scene Collection intercept guard: parented to the menu and
	// shared by visible menu input and invisible frontend-API proxy actions.
	QPointer<PLSDualOutputSceneCollectionGuard> m_sceneCollectionMenuGuard;
	// Set when the dock was just created with no saved layout (first open ever): the
	// dock opens floating and centered regardless of which path activated.
	bool m_dockFirstOpen = false;
	// Persisted: true once the dock has genuinely been placed. It distinguishes a
	// fresh profile from one whose late dock can be restored from OBS DockState.
	bool m_dockEverPlaced = false;
	void applyFirstOpenDockGeometry();

	// Set when the dock was just recreated and the saved-geometry restore branch ran:
	// the final size/position application must happen right after the first show, not
	// during it (a one-shot resize/move mid first-show - e.g. on DisplayCreated - gets
	// overwritten by the first-show recompute; see ensurePreviewDock).
	bool m_dockRestorePending = false;
	void applyRestoredDockGeometry();

	bool validateSavedGeometry(QRect &dockRect, QSize &contentSize) const;
	// The dock shells stay registered while Dual Output is off so their independent
	// state remains valid, but their View > Docks actions and windows are hidden.
	void ensureStatsDock();
	void setStatsDockVisible(bool visible);
	void setStatsDockFeatureEnabled(bool enabled);
	void onStatsDockVisibilityChanged(bool visible);
	void applyFirstOpenStatsDockGeometry();

	// Frontend-owned like the preview dock (destroyed by remove_dock / teardown
	// before module unload; QPointer clears itself).
	QPointer<QWidget> m_statsDockContent;
	bool m_statsDockFirstOpen = false;
	bool m_statsDockEverPlaced = false;
	bool m_statsDockVisible = true;
	bool m_statsDockVisibilityRecorded = false;
	bool m_updatingStatsDockVisibility = false;

	int m_dockX = -1;
	int m_dockY = -1;
	int m_dockW = -1;
	int m_dockH = -1;
	int m_dockCW = -1;
	int m_dockCH = -1;
	bool m_dockFloating = true;
	bool m_hasSavedDockGeometry = false;
	// Activation failed while dual output should be on (canvas video reset is refused
	// while any output runs) - retried when outputs stop.
	bool m_activatePending = false;
	// An output-blocked activation is acknowledged and rolled back to OFF, never retried.
	QString m_activationBlockedOutput;
	QPointer<QObject> m_activationBlockedAlert;
	bool m_shuttingDown = false;
	// Interface readiness tracking. A collection replacement temporarily clears
	// readiness, then continues through the dedicated scene-collection event pair.
	bool m_interfaceOn = false;
	bool m_sceneCollectionChangePending = false;
	bool m_resetNotified = false; // set by onVideoResetNotify, consumed by onVideoReset
	int m_interfaceGeneration = 0; // bumped per announced ready canvas; logs only, not part of the ABI
	// *_STARTING flags with two failure backstops (a start that fails synchronously
	// fires NEITHER *_STARTED NOR *_STOPPED - the frontend only shows an error):
	// streaming failures emit the main window's StreamingStopped(bool) Qt signal
	// (bridged once), recording/replay are local outputs with no connect phase, so
	// a grace timer clears a flag their events never cleared.
	bool isStreamingOrLiveActive() const;
	bool areOutputsActiveOrStarting() const;
	void connectChannelSignals();

	bool m_streamingStarting = false;
	bool m_recordingStarting = false;
	bool m_replayStarting = false;
	bool m_startFailureBridged = false;
	// Startup-restore arbitration: STUDIO_MODE_ENABLED before FINISHED_LOADING (e.g.
	// --studio-mode) has no guard and no user click - revert silently, no dialog.
	bool m_finishedLoading = false;
};
