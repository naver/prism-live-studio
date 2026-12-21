/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <iterator>
#include <utility>

#include <qlist.h>
#include <qset.h>
#include <qstring.h>

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <obs.hpp>
#include <liblog.h>
#include <libprism.h>
#include <libutils-api.h>
#include <InstanceManager.h>

#include "PLSDualOutputManager.h"
#include "PLSDualOutputMirror.h"
#include "PLSDualOutputPreview.h"
#include "PLSDualOutputSceneCollectionGuard.h"
#include "PLSDualOutputSideBarButton.h"

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-dual-output", "en-US")

MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM dual output";
}

const char *obs_module_name()
{
	return "prism-dual-output";
}

constexpr const char *DUAL_OUTPUT_MODULE = "DualOutput";

static std::shared_ptr<PLSDualOutputSideBarButton> s_sideBarButton;

// the dual-output vertical canvas keeps a scene item on the shared
// source, so deleting the source object (obs_source_remove) leaves it alive and
// findable by name. The Add-Source dialog filters its existing-source list by
// obs_source_is_hidden but not by removed state, so the deleted source stays
// selectable. Always-on (independent of the dual-output switch, which the repro
// turns off first): hide any removed leaf source so the picker drops it, matching
// how the source tree already skips removed sources. Re-adding the source to a real
// scene clears the flag.
static void on_source_remove_hide(void *, calldata_t *cd)
{
	obs_source_t *source = (obs_source_t *)calldata_ptr(cd, "source");
	if (!source || obs_source_is_scene(source) || obs_source_is_group(source))
		return;
	if (PLSDualOutputManager::instance()->isSceneCollectionChanging())
		return;
	obs_source_set_hidden(source, true);
	PLS_INFO(DUAL_OUTPUT_MODULE, "source_remove: hidden leaf '%s' (uuid=%s, name-registered=%d)",
		 obs_source_get_name(source), obs_source_get_uuid(source), obs_source_is_hidden(source));
}

//  undo counterpart: hide filters both the picker and saving (temp_removed). A
// removed source that the shadow canvas keeps alive is reused verbatim by the
// frontend's scene-restore undo (obs_get_source_by_name -> obs_source_load2), so it
// would stay hidden and never return to the Add-Source list. source_load fires on
// that capture-restore path (and on collection load, where clearing is a safe no-op),
// so clear the flag and let the restored source back into the picker.
static void on_source_load_unhide(void *, calldata_t *cd)
{
	obs_source_t *source = (obs_source_t *)calldata_ptr(cd, "source");
	if (!source)
		return;
	obs_source_set_hidden(source, false);
	PLS_INFO(DUAL_OUTPUT_MODULE, "source_load: unhidden '%s' (uuid=%s)", obs_source_get_name(source),
		 obs_source_get_uuid(source));
}

/* ---- hide a leaf source once its last horizontal reference is gone ---- */

// Every horizontal delete path (source-list context menu, preview context menu,
// Del/Backspace, toolbar minus) funnels to actionRemoveSource -> on_actionRemoveSource_triggered
// -> obs_sceneitem_remove, which emits a scene-LOCAL "item_remove" on the owning scene
// source's own signal handler. libobs never calls obs_source_remove for an item
// deletion, so the always-on global source_remove listener at the top never fires for
// these - hence the old fix never ran. For a source shared with the dual-output
// (vertical) side, the removed item may have been the source's only horizontal
// reference; the source object itself stays alive (removed=false, still registered in
// public_sources) and keeps appearing in the Add-Source dialog's "Add Existing" list.
// The agreed criterion: once NO horizontal scene item references the source anymore,
// hide it (temp_removed) so the picker drops it, matching how the source tree already
// skips removed sources. While dual output is OFF, background structure sync removes
// the stale shadow references instead. Undo restores via source_load (capture-restore).

namespace {
QSet<QString> g_hookedDeleteScenes; // horizontal scene uuids with item_remove/item_add attached

// Context for the non-capturing enum callback below. `found` and `pendingGroups`
// are shared across every sub-scene of one reference scan; pendingGroups addrefs
// group SOURCES so their sub-scenes survive while the next iteration enums them.
struct DeleteRefScan {
	bool found = false;
	QList<OBSSource> pendingGroups;
	const char *targetUuid = nullptr;
};
}

// The obs_scene_enum_items callback is a C function pointer, so state travels in
// param. Only collects (sets found / queues a group's source); nothing calls libobs
// that re-enters the scene lock, so no deadlock (same pattern as the mirror).
static bool enum_item_collect(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	auto *ctx = static_cast<DeleteRefScan *>(param);
	obs_source_t *src = obs_sceneitem_get_source(item);
	if (strcmp(obs_source_get_uuid(src), ctx->targetUuid) == 0) {
		ctx->found = true;
		return false;
	}
	if (obs_sceneitem_is_group(item)) {
		if (obs_group_from_source(src))
			ctx->pendingGroups.append(OBSSource(src));
	}
	return !ctx->found;
}

// True when a horizontal scene item (including anywhere inside a group) still
// references `targetUuid`. Shadow scenes (on the dual-output canvas, present only
// while dual output is ON) are excluded, so a vertical-only reference never counts
// as horizontal. Runs on the UI thread; enum callbacks only collect, the group
// descend happens after the scene lock is released (same pattern as the mirror).
static bool source_has_horizontal_reference(const char *targetUuid)
{
	DeleteRefScan scan;
	scan.targetUuid = targetUuid;
	// Stack of (sub-scene, holder). A group child keeps a ref on the group's SOURCE so
	// the group sub-scene stays alive while we enum it on the next iteration.
	QList<std::pair<obs_scene_t *, OBSSource>> pending;
	obs_frontend_source_list scenes{};
	obs_frontend_get_scenes(&scenes);
	for (size_t i = 0; i < scenes.sources.num; ++i)
		pending.append({obs_scene_from_source(scenes.sources.array[i]), OBSSource()});
	obs_frontend_source_list_free(&scenes);

	while (!pending.isEmpty() && !scan.found) {
		auto entry = pending.takeFirst();
		obs_scene_t *scene = entry.first;
		if (!scene)
			continue;
		// Exclude scenes on the dual-output canvas (vertical shadows present only while
		// dual output is ON); a vertical-only reference never counts as horizontal.
		obs_canvas_t *c = obs_source_get_canvas(obs_scene_get_source(scene));
		const bool onDual = c && obs_canvas_get_name(c) &&
				    strcmp(obs_canvas_get_name(c), PLSDualOutputManager::dualOutputCanvasName()) == 0;
		obs_canvas_release(c);
		if (onDual)
			continue;
		obs_scene_enum_items(scene, enum_item_collect, &scan);
		for (const OBSSource &g : std::as_const(scan.pendingGroups))
			pending.append({obs_group_from_source(g), g});
		scan.pendingGroups.clear();
	}
	return scan.found;
}

// item_remove carries the removed item; if that was the source's last horizontal
// reference, hide it so "Add Existing" drops it. The item and source are alive for
// the signal, but the deferred handler keeps only a weak reference across cleanup.
static void on_horizontal_item_remove(void *, calldata_t *cd)
{
	// Background mirroring releases orphan shadow references instead of hiding a
	// still-pasteable source. Keep the existing picker policy for active dual output.
	if (PLSDualOutputMirror::instance()->backgroundSyncActive())
		return;
	obs_scene_t *scene = (obs_scene_t *)calldata_ptr(cd, "scene");
	obs_sceneitem_t *item = (obs_sceneitem_t *)calldata_ptr(cd, "item");
	if (!scene || !item)
		return;
	if (PLSDualOutputManager::instance()->isSceneCollectionChanging())
		return;
	const OBSWeakSource removedSource = OBSGetWeakRef(obs_sceneitem_get_source(item));
	const unsigned long long generation = PLSDualOutputManager::instance()->sceneCollectionGeneration();
	pls_async_call_mt([removedSource, generation]() {
		auto manager = PLSDualOutputManager::instance();
		if (manager->isSceneCollectionChanging() || generation != manager->sceneCollectionGeneration())
			return;
		const OBSSource source = OBSGetStrongRef(removedSource);
		if (!source)
			return;
		const char *uuid = obs_source_get_uuid(source);
		if (source_has_horizontal_reference(uuid))
			return;
		if (!manager->isEnabled())
			return;
		obs_source_set_hidden(source, true);
		PLS_INFO(DUAL_OUTPUT_MODULE, "item_remove: no remaining horizontal ref, hidden leaf '%s' (uuid=%s)",
			 obs_source_get_name(source), uuid);
	});
}

// MJ-08: Studio Program may keep a deleted source alive. Paste Reference reuses
// that object without source_load, so restore saving synchronously on item_add.
static void on_horizontal_item_add(void *, calldata_t *cd)
{
	obs_scene_t *scene = (obs_scene_t *)calldata_ptr(cd, "scene");
	obs_sceneitem_t *item = (obs_sceneitem_t *)calldata_ptr(cd, "item");
	if (!scene || !item || PLSDualOutputManager::instance()->isSceneCollectionChanging())
		return;
	obs_source_t *source = obs_sceneitem_get_source(item);
	if (!source || !obs_source_is_hidden(source))
		return;
	obs_source_set_hidden(source, false);
	PLS_INFO(DUAL_OUTPUT_MODULE, "item_add: unhidden '%s' (uuid=%s)", obs_source_get_name(source), obs_source_get_uuid(source));
}

static void attach_delete_listener(obs_source_t *sceneSource)
{
	const char *uuid = obs_source_get_uuid(sceneSource);
	if (g_hookedDeleteScenes.contains(QLatin1String(uuid)))
		return;
	// Shadow scenes live on the dual-output canvas even after soft-off;
	// skip them - we only wire horizontal scenes.
	obs_canvas_t *c = obs_source_get_canvas(sceneSource);
	const bool onDual = c && obs_canvas_get_name(c) &&
			    strcmp(obs_canvas_get_name(c), PLSDualOutputManager::dualOutputCanvasName()) == 0;
	obs_canvas_release(c);
	if (onDual)
		return; // shadow scene: skip, not horizontal
	signal_handler_connect(obs_source_get_signal_handler(sceneSource), "item_remove", on_horizontal_item_remove, nullptr);
	signal_handler_connect(obs_source_get_signal_handler(sceneSource), "item_add", on_horizontal_item_add, nullptr);
	g_hookedDeleteScenes.insert(QLatin1String(uuid));
}

// Rebuild the always-on horizontal item_remove/item_add wiring. Driven by FINISHED_LOADING and
// SCENE_LIST_CHANGED (covers scene create/remove, group create/remove, collection
// switch/load). Disconnect first so a rename never leaks a second connection.
static void rebuild_delete_listeners()
{
	for (const QString &uuid : std::as_const(g_hookedDeleteScenes)) {
		OBSSourceAutoRelease s = obs_get_source_by_uuid(uuid.toUtf8().constData());
		if (s) {
			signal_handler_disconnect(obs_source_get_signal_handler(s), "item_remove", on_horizontal_item_remove, nullptr);
			signal_handler_disconnect(obs_source_get_signal_handler(s), "item_add", on_horizontal_item_add, nullptr);
		}
	}
	g_hookedDeleteScenes.clear();
	obs_frontend_source_list scenes{};
	obs_frontend_get_scenes(&scenes);
	for (size_t i = 0; i < scenes.sources.num; ++i)
		attach_delete_listener(scenes.sources.array[i]);
	obs_frontend_source_list_free(&scenes);
	PLS_INFO(DUAL_OUTPUT_MODULE, "delete listeners on %d horizontal scenes", (int)g_hookedDeleteScenes.size());
}
// Core video_reset fires inside obs_reset_video, which already freed and rebuilt
// every canvas mix - previously handed-out video_t* are dangling at this point.
// Notify consumers synchronously (re-fetch is safe: restore_canvases has run), but
// keep the parameter rebuild deferred: obs_canvas_reset_video must not re-enter
// video reset on the same stack.
static void on_video_reset(void *, calldata_t *)
{
	if (pls_current_is_main_thread())
		PLSDualOutputManager::instance()->onVideoResetNotify();
	pls_async_call_mt([]() { PLSDualOutputManager::instance()->onVideoReset(); });
}

/* ---- Cross-plugin interface (zero-link consumers; contract in README.md) ----- */

namespace {
constexpr const char *INTERFACE_MODULE = "DualOutput.Interface";

// Every proc logs its call and what it returned, so an integration problem can be
// diagnosed from a log alone (who asked, what they got, when it changed). Queries are
// polled, so a plain per-call log would flood: log the FIRST call, whenever the answer
// CHANGES, and once per interface GENERATION (so a second consumer polling after a new
// `on` still leaves a line even when the value repeats, and every generation's timeline
// is self-contained). `state`/`seenGeneration` are the memory of the last logged answer
// - UI-thread only (documented proc contract), so no synchronization is needed.
// Note: the file:line these lines carry is this helper, not the proc - the message
// names the proc explicitly instead.
template<typename T> void logProcResult(const char *proc, T value, T &state, int &seenGeneration, const char *format)
{
	const int generation = PLSDualOutputManager::instance()->interfaceGeneration();
	if (seenGeneration == generation && state == value)
		return;
	seenGeneration = generation;
	state = value;
	pls_info(false, INTERFACE_MODULE, __FILE__, __LINE__, format, proc, value, generation);
}
}

static void proc_get_enabled(void *, calldata_t *cd)
{
	// Consumer-facing READINESS, not the raw toggle: canvas/video are consumable
	// exactly while this is true (between the announced on and the next off).
	const bool ready = PLSDualOutputManager::instance()->interfaceReady();
	calldata_set_bool(cd, "enabled", ready);
	// Also the current generation, so a consumer that missed the startup `on` and
	// bootstraps through this proc can still tag its logs with the right generation.
	calldata_set_int(cd, "generation", PLSDualOutputManager::instance()->interfaceGeneration());
	static bool state = false;
	static int seenGeneration = -1; // never a real generation, so the first call always logs
	logProcResult("prism_dual_output_get_enabled", ready, state, seenGeneration, "%s -> enabled=%d (generation=%d)");
}

static void proc_get_user_enabled(void *, calldata_t *cd)
{
	// The raw user toggle (sidebar state). Can be true while get_enabled reports
	// false: transitional windows (collection switch, refused activation retry) keep
	// the toggle on with the canvas not yet consumable.
	const bool enabled = PLSDualOutputManager::instance()->isEnabled();
	calldata_set_bool(cd, "enabled", enabled);
	static bool state = false;
	static int seenGeneration = -1;
	logProcResult("prism_dual_output_get_user_enabled", enabled, state, seenGeneration, "%s -> enabled=%d (generation=%d)");
}

static void proc_should_block_scene_collection_action(void *, calldata_t *cd)
{
	calldata_set_bool(cd, "blocked", PLSDualOutputManager::instance()->shouldBlockSceneCollectionAction());
}

static void proc_should_block_output_start(void *, calldata_t *cd)
{
	calldata_set_bool(cd, "blocked", PLSDualOutputSceneCollectionGuard::isOutputStartBlocked());
}

static void proc_get_canvas(void *, calldata_t *cd)
{
	// +1 ref when non-null: the caller must obs_canvas_release it.
	obs_canvas_t *canvas = PLSDualOutputManager::instance()->interfaceCanvasRef();
	calldata_set_ptr(cd, "canvas", canvas);
	// Handing out a reference is a lifetime event, not a poll - always logged so a
	// leaked / prematurely released consumer reference can be traced.
	PLS_INFO(INTERFACE_MODULE, "prism_dual_output_get_canvas -> canvas=%p (+1 ref, caller releases; generation=%d)", static_cast<const void *>(canvas),
		 PLSDualOutputManager::instance()->interfaceGeneration());
}

static void proc_get_video(void *, calldata_t *cd)
{
	// Borrowed pointer owned by the canvas mix: valid while dual output stays on;
	// re-query on prism_dual_output_video_updated.
	video_t *video = PLSDualOutputManager::instance()->interfaceVideo();
	calldata_set_ptr(cd, "video", video);
	static const void *state = nullptr;
	static int seenGeneration = -1;
	logProcResult("prism_dual_output_get_video", static_cast<const void *>(video), state, seenGeneration, "%s -> video=%p (generation=%d)");
}

static void proc_get_video_info(void *, calldata_t *cd)
{
	obs_video_info ovi;
	const bool valid = PLSDualOutputManager::instance()->interfaceVideoInfo(ovi);
	calldata_set_bool(cd, "valid", valid);

	// ONE state machine for both validity and geometry, compared FIELD BY FIELD.
	// Two separate ones (the previous shape) missed valid=false -> valid=true when the
	// geometry was unchanged - exactly the same-resolution collection switch, i.e. the
	// timeline showed the resource being lost but never coming back. A packed XOR was
	// also not collision-free (output_height, fps_num and fps_den overlapped in the low
	// bits), so different geometries could be read as "unchanged".
	static bool lastValid = false;
	static obs_video_info lastOvi = {};
	static int seenGeneration = -1;
	const int generation = PLSDualOutputManager::instance()->interfaceGeneration();
	const bool sameGeometry = valid && lastValid && lastOvi.base_width == ovi.base_width && lastOvi.base_height == ovi.base_height && lastOvi.output_width == ovi.output_width &&
				  lastOvi.output_height == ovi.output_height && lastOvi.fps_num == ovi.fps_num && lastOvi.fps_den == ovi.fps_den;
	if (seenGeneration != generation || lastValid != valid || !sameGeometry) {
		seenGeneration = generation;
		lastValid = valid;
		if (valid) {
			lastOvi = ovi;
			PLS_INFO(INTERFACE_MODULE, "prism_dual_output_get_video_info -> valid=1 base %ux%u output %ux%u fps %u/%u (generation=%d)", ovi.base_width, ovi.base_height,
				 ovi.output_width, ovi.output_height, ovi.fps_num, ovi.fps_den, generation);
		} else {
			PLS_INFO(INTERFACE_MODULE, "prism_dual_output_get_video_info -> valid=0 (generation=%d)", generation);
		}
	}
	if (!valid)
		return;
	calldata_set_int(cd, "base_width", ovi.base_width);
	calldata_set_int(cd, "base_height", ovi.base_height);
	calldata_set_int(cd, "output_width", ovi.output_width);
	calldata_set_int(cd, "output_height", ovi.output_height);
	calldata_set_int(cd, "fps_num", ovi.fps_num);
	calldata_set_int(cd, "fps_den", ovi.fps_den);
}

// Registered on the GLOBAL handlers so consumers link nothing. libobs offers no
// proc/signal removal; modules only unload at shutdown, which is the accepted
// lifetime for global registrations.
static void register_interface()
{
	// Logged so a consumer that connected too early (its own obs_module_load ran
	// first - libobs does not order module loading) can be diagnosed by comparing
	// this timestamp against their "signal not found" warning.
	PLS_INFO(INTERFACE_MODULE, "registering cross-plugin interface (7 procs, 6 signals)");
	proc_handler_t *procs = obs_get_proc_handler();
	proc_handler_add(procs, "void prism_dual_output_get_enabled(out bool enabled, out int generation)", proc_get_enabled, nullptr);
	proc_handler_add(procs, "void prism_dual_output_get_user_enabled(out bool enabled)", proc_get_user_enabled, nullptr);
	proc_handler_add(procs, "void prism_dual_output_should_block_scene_collection_action(out bool blocked)", proc_should_block_scene_collection_action, nullptr);
	proc_handler_add(procs, "void prism_dual_output_should_block_output_start(out bool blocked)", proc_should_block_output_start, nullptr);
	proc_handler_add(procs, "void prism_dual_output_get_canvas(out ptr canvas)", proc_get_canvas, nullptr);
	proc_handler_add(procs, "void prism_dual_output_get_video(out ptr video)", proc_get_video, nullptr);
	proc_handler_add(procs,
			 "void prism_dual_output_get_video_info(out bool valid, out int base_width, out int base_height, out int output_width, out int output_height, out int fps_num, out int fps_den)",
			 proc_get_video_info, nullptr);

	// Not named "signals": Qt's keyword macro would expand it to "public".
	// The declarations live on the GLOBAL handler, so a name collision with another
	// plugin makes signal_handler_add return false - and a signal that was never
	// declared can never be emitted or connected. Claiming success unconditionally
	// would send integration debugging down the wrong path, so the results are checked.
	signal_handler_t *signalHandler = obs_get_signal_handler();
	// `generation` on every event (bumped for every newly ready canvas): the consumer-side logging contract
	// in the integration guide asks for it, and it was previously only in OUR logs.
	// Ignoring the field is safe - calldata is name-addressed, so an old consumer that
	// only reads `canvas` is unaffected.
	const char *signalDecls[] = {
		"void prism_dual_output_on(ptr canvas, int generation)",
		"void prism_dual_output_off(int generation)",
		"void prism_dual_output_scene_collection_changing(int generation)",
		"void prism_dual_output_scene_collection_changed(ptr canvas, int generation)",
		"void prism_dual_output_video_updated(ptr canvas, int generation)",
		"void prism_dual_output_off_refused(int generation)",
	};
	int declared = 0;
	for (const char *decl : signalDecls) {
		if (signal_handler_add(signalHandler, decl))
			declared++;
		else
			PLS_ERROR(INTERFACE_MODULE, "signal declaration REJECTED (duplicate name on the global handler, or malformed): %s", decl);
	}
	if (declared == int(std::size(signalDecls)))
		PLS_INFO(INTERFACE_MODULE, "cross-plugin interface registered (%d/%d signals) - consumers must connect at FINISHED_LOADING (see README)", declared, int(std::size(signalDecls)));
	else
		PLS_ERROR(INTERFACE_MODULE, "cross-plugin interface only PARTIALLY registered (%d/%d signals) - consumers will miss the rejected events", declared, int(std::size(signalDecls)));
}

static void on_frontend_event(enum obs_frontend_event event, void *)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		rebuild_delete_listeners();
		PLSDualOutputManager::instance()->onFinishedLoading();
		PLSDualOutputPreview::installSourceMenuUnionizer();
		PLSDualOutputPreview::installPasteTransformDispatcher();
		break;
	// scene create/remove, group create/remove and collection
	// switch/load all land here - keep the always-on delete listeners in sync.
	case OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED:
		rebuild_delete_listeners();
		break;
	case OBS_FRONTEND_EVENT_SCENE_CHANGED:
		PLSDualOutputManager::instance()->onSceneChanged();
		break;
	case OBS_FRONTEND_EVENT_PREVIEW_SCENE_CHANGED:
		PLSDualOutputManager::instance()->onPreviewSceneChanged();
		break;
	case OBS_FRONTEND_EVENT_TRANSITION_CHANGED:
		PLSDualOutputManager::instance()->onTransitionChanged();
		break;
	case OBS_FRONTEND_EVENT_TBAR_VALUE_CHANGED:
		PLSDualOutputMirror::instance()->onTbarValueChanged();
		break;
	// Fires BEFORE ClearSceneData() (which frees every source, including the private
	// vertical transition, and every shadow scene while channel 0 is still bound).
	// onExit() runs after that on EXIT - too late: the mirror was torn down there, but
	// by then the frontend had already freed the transition it was bound to (access
	// violation on exit). Teardown the mirror here while the sources still exist;
	// onExit()/shutdown() stay as idempotent fallbacks.
	case OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN:
		PLSDualOutputManager::instance()->onScriptingShutdown();
		break;
	case OBS_FRONTEND_EVENT_EXIT:
		PLSDualOutputManager::instance()->onExit();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
		PLSDualOutputManager::instance()->onSceneCollectionChanging();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		PLSDualOutputManager::instance()->onSceneCollectionChanged();
		rebuild_delete_listeners();
		// item_remove handling is deferred onto this same Qt queue.  Keep the
		// collection-teardown guard through the callbacks that ClearSceneData()
		// already queued, then clear it at the tail of the current event turn.
		{
			const unsigned long long generation = PLSDualOutputManager::instance()->sceneCollectionGeneration();
			pls_async_call_mt([generation]() {
				PLSDualOutputManager::instance()->clearSceneCollectionChanging(generation);
			});
		}
		break;
	case OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED:
		PLSDualOutputManager::instance()->onStudioModeEnabled();
		break;
	case OBS_FRONTEND_EVENT_STUDIO_MODE_DISABLED:
		PLSDualOutputManager::instance()->onStudioModeDisabled();
		break;
	// The *_STARTING trio locks the sidebar switch through the connection window;
	// kinds stay separate so an unrelated output's STOPPED cannot unlock the switch
	// while another one is still starting (virtual camera has no STARTING event).
	case OBS_FRONTEND_EVENT_STREAMING_STARTING:
		PLSDualOutputManager::instance()->onOutputStarting(PLSDualOutputManager::OutputKind::Streaming);
		break;
	case OBS_FRONTEND_EVENT_RECORDING_STARTING:
		PLSDualOutputManager::instance()->onOutputStarting(PLSDualOutputManager::OutputKind::Recording);
		break;
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTING:
		PLSDualOutputManager::instance()->onOutputStarting(PLSDualOutputManager::OutputKind::ReplayBuffer);
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
		PLSDualOutputManager::instance()->onOutputStarted(PLSDualOutputManager::OutputKind::Streaming);
		break;
	case OBS_FRONTEND_EVENT_RECORDING_STARTED:
		PLSDualOutputManager::instance()->onOutputStarted(PLSDualOutputManager::OutputKind::Recording);
		break;
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED:
		PLSDualOutputManager::instance()->onOutputStarted(PLSDualOutputManager::OutputKind::ReplayBuffer);
		break;
	case OBS_FRONTEND_EVENT_VIRTUALCAM_STARTED:
		PLSDualOutputManager::instance()->onOutputStarted(PLSDualOutputManager::OutputKind::VirtualCam);
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		PLSDualOutputManager::instance()->onOutputStopped(PLSDualOutputManager::OutputKind::Streaming);
		break;
	case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
		PLSDualOutputManager::instance()->onOutputStopped(PLSDualOutputManager::OutputKind::Recording);
		break;
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED:
		PLSDualOutputManager::instance()->onOutputStopped(PLSDualOutputManager::OutputKind::ReplayBuffer);
		break;
	case OBS_FRONTEND_EVENT_VIRTUALCAM_STOPPED:
		PLSDualOutputManager::instance()->onOutputStopped(PLSDualOutputManager::OutputKind::VirtualCam);
		break;
	default:
		break;
	}
}

bool obs_module_load(void)
{
	pls_init_css();
	PLSDualOutputManager::instance()->loadConfig();
	register_interface();

	s_sideBarButton = std::make_shared<PLSDualOutputSideBarButton>();
	pls_register_instance(s_sideBarButton);

	obs_frontend_add_event_callback(on_frontend_event, nullptr);
	signal_handler_connect(obs_get_signal_handler(), "video_reset", on_video_reset, nullptr);
	signal_handler_connect(obs_get_signal_handler(), "source_remove", on_source_remove_hide, nullptr);
	signal_handler_connect(obs_get_signal_handler(), "source_load", on_source_load_unhide, nullptr);
	return true;
}

void obs_module_post_load(void)
{
	// Register both persistent shells before the platform module restores the global
	// BasicWindow/DockState. Feature ON/OFF only changes their visibility afterwards.
	PLSDualOutputManager::instance()->registerDockShells();
}

void obs_module_unload(void)
{
	signal_handler_disconnect(obs_get_signal_handler(), "video_reset", on_video_reset, nullptr);
	signal_handler_disconnect(obs_get_signal_handler(), "source_remove", on_source_remove_hide, nullptr);
	signal_handler_disconnect(obs_get_signal_handler(), "source_load", on_source_load_unhide, nullptr);
	obs_frontend_remove_event_callback(on_frontend_event, nullptr);
	// Drop the per-scene item_remove/item_add hooks before this DLL's code goes
	// away (the same module-lifetime hazard as the other unloads in this function).
	for (const QString &uuid : std::as_const(g_hookedDeleteScenes)) {
		OBSSourceAutoRelease s = obs_get_source_by_uuid(uuid.toUtf8().constData());
		if (s) {
			signal_handler_disconnect(obs_source_get_signal_handler(s), "item_remove", on_horizontal_item_remove, nullptr);
			signal_handler_disconnect(obs_source_get_signal_handler(s), "item_add", on_horizontal_item_add, nullptr);
		}
	}
	g_hookedDeleteScenes.clear();
	// Screenshot tasks span a global tick callback and a save thread; both must stop
	// before this DLL's code goes away.
	PLSDualOutputPreview::shutdownScreenshots();
	// The qApp event filter would call unloaded code on the next menu open.
	PLSDualOutputPreview::removeSourceMenuUnionizer();
	// Same DLL-lifetime hazard: the dispatcher's lambdas live in this module.
	PLSDualOutputPreview::removePasteTransformDispatcher();
	PLSDualOutputManager::instance()->shutdown();
	// libprism's global InstanceManager outlives this DLL - leaving the shared_ptr
	// registered would call into unloaded code during static teardown (every sidebar
	// plugin in the tree unregisters the same way).
	pls_unregister_instance(s_sideBarButton);
	s_sideBarButton.reset();
}
