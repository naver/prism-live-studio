/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <atomic>
#include <memory>

#include <obs.h>
#include <obs.hpp>

#include <qhash.h>
#include <qlist.h>
#include <qobject.h>
#include <qpair.h>
#include <qpointer.h>
#include <qset.h>
#include <qstring.h>

class QAction;

// One-way structural mirror (horizontal -> vertical): every main-canvas scene gets a
// same-named shadow scene on the vertical canvas; every scene item (including groups
// and their children) gets a mirrored counterpart referencing the same source. Pairing
// is persisted in private settings so the mapping rebuilds from the scene collection.
//
// Sync strategy: signals are only TRIGGERS - each one queues an idempotent per-scene
// resync that diffs the horizontal snapshot against the shadow and repairs it. This is
// required for groups: libobs emits no per-child add/remove when the user groups,
// ungroups or drags items across a group boundary (only a single item_add/item_remove/
// reorder/refresh on the parent scene). Existing mirrored transforms are carried over
// across the diff (exact context key, then by paired item id, then by source with the
// group transform folded in), so the vertical layout survives drags across a group
// boundary and ungroup alike.
class PLSDualOutputMirror {
public:
	static PLSDualOutputMirror *instance();

	void start(obs_canvas_t *canvas);
	// Keeps shadow structure current without binding a render channel or UI hooks.
	void startBackgroundSync(obs_canvas_t *canvas);
	bool backgroundSyncActive() const { return m_syncActive && !m_active; }
	// UserOff is the soft-off promise (shadow scenes and vertical layouts survive, so
	// the removal tombstones that back "undo a scene deletion" must survive too);
	// Teardown is a collection switch / exit / module unload, where the frontend's undo
	// stack dies anyway and keeping tombstones would only strand them.
	enum class StopReason { UserOff, Teardown };
	// UserOff keeps structure synchronization alive; Teardown stops both modes.
	// Pass the manager's canvas for teardown even if synchronization never started.
	void stop(StopReason reason, obs_canvas_t *inactiveCanvas = nullptr);

	void onCurrentSceneChanged();
	void onPreviewSceneChanged();
	void onTransitionChanged();
	void onTbarValueChanged();
	void setStudioModeActive(bool active);
	bool studioModeActive() const { return m_studioMode; }

	// Currently bound shadow scene source (addref'd, caller releases); null when off
	// or no shadow is bound. Used by the preview for hit testing and editing.
	obs_source_t *currentShadowSceneSource() const;

	// Maps a vertical (shadow) item to its paired horizontal item; sceneHolder keeps
	// the counterpart's scene alive while the caller uses the raw pointer. Null when
	// the item is not a mirror or the pairing cannot be resolved.
	obs_sceneitem_t *horizontalCounterpart(obs_sceneitem_t *vItem, OBSSource &sceneHolder) const;

	// Horizontal scene paired with a shadow scene given by uuid (addref'd, caller
	// releases); null when the uuid is not a shadow scene or the pairing is stale.
	// Used by the vertical-undo callback to switch scenes the way native undo does.
	obs_source_t *pairedHorizontalScene(const char *shadowSceneUuid) const;

	// After a plain left release on the horizontal preview (called by the preview
	// watcher): an empty click that found nothing to deselect emits no signal at
	// all, yet both sides must end deselected - clear the shadow side when the
	// horizontal scene has no selection.
	void clearShadowSelectionIfHorizontalEmpty();
	void snapshotClipboardLayouts();
	// Updates only the list highlight from the current selections on both canvases.
	void scheduleSourceTreeHighlight();

	// Strips the item show/hide hotkeys libobs auto-registers on shadow scenes/groups
	// so the hotkeys settings page never lists vertical entries. Runs after
	// every reconcile/resync while mirroring; also callable with mirroring OFF - the
	// canvas and its shadow scenes load with the scene collection regardless of the
	// switch state and re-register their hotkeys on every startup/collection switch.
	void unregisterShadowHotkeys();

	// RAII: drops the mirror's item-state signal handling (select/visible/locked)
	// while the vertical preview programmatically borrows the horizontal selection
	// (native clipboard copy / native remove). Evaluated at signal time, so the whole
	// borrow sequence stays invisible to the routing semantics.
	class ScopedEchoSuppression {
	public:
		ScopedEchoSuppression();
		~ScopedEchoSuppression();
		ScopedEchoSuppression(const ScopedEchoSuppression &) = delete;
		ScopedEchoSuppression &operator=(const ScopedEchoSuppression &) = delete;

	private:
		void *m_previous; // prior owner-thread id of the suppression flag
	};

private:
	PLSDualOutputMirror() = default;
	~PLSDualOutputMirror() = default;

	enum class ItemState { Visible, Locked, Selected };

	// Signal-thread trampolines: extract stable identifiers, hop to the UI thread.
	static void onSourceCreate(void *data, calldata_t *cd);
	static void onSourceRemove(void *data, calldata_t *cd);
	static void onSourceRename(void *data, calldata_t *cd);
	static void onSceneStructureChanged(void *data, calldata_t *cd); // item_add/item_remove/reorder/refresh on a scene
	static void onGroupStructureChanged(void *data, calldata_t *cd); // item_add/item_remove/reorder on a group sub-scene
	static void onSceneFiltersChanged(void *data, calldata_t *cd);   // filter_add/filter_remove/reorder_filters on a scene
	static void onFilterUpdated(void *data, calldata_t *cd);         // update/enable on a mirrored scene filter
	static void onFilterRenamed(void *data, calldata_t *cd);         // rename on a mirrored scene filter
	static void onGroupFiltersChanged(void *data, calldata_t *cd);   // group filter chain or individual filter state
	static void onItemVisible(void *data, calldata_t *cd);           // item_visible - both directions
	static void onItemLocked(void *data, calldata_t *cd);            // item_locked - both directions
	static void onItemSelect(void *data, calldata_t *cd);            // item_select - both directions
	static void onItemDeselect(void *data, calldata_t *cd);          // item_deselect - both directions
	static void onItemTransform(void *data, calldata_t *cd);         // item_transform - Studio staging refresh
	static void onVerticalTransitionStop(void *data, calldata_t *cd);
	static void onStudioProgramChanged(void *data, calldata_t *cd);
	static void connectItemStateSignals(signal_handler_t *handler, void *data);
	static void disconnectItemStateSignals(signal_handler_t *handler, void *data);

	// UI-thread operations.
	void reconcile();
	bool prepareShadowForScene(const QString &hSceneUuid, bool inheritLayout = true);
	void prepareSceneLayout(obs_source_t *source, bool inheritLayout);
	void inheritSceneLayout(obs_source_t *destination, const QString &originUuid);
	obs_sceneitem_t *repairNestedSceneSource(obs_sceneitem_t *item, obs_source_t *horizontalSource);
	void ensureShadowForScene(const QString &hSceneUuid, bool commit = false);
	void removeShadowForScene(const QString &hSceneUuid);
	void renameShadowForScene(const QString &hSceneUuid, const QString &newName);
	// What the vertical canvas RENDERS is the transition's own notion of its current /
	// destination source (obs_transition_get_active_source); what our
	// bookkeeping tracks is m_boundShadowUuid. obs_transition_start can report success
	// without moving that slot (see the early-outs in obs-source-transition.c:327), and
	// once the two disagree the queued SCENE_CHANGED fallback is powerless: it compares
	// against m_boundShadowUuid, finds it already equal to the target, and no-ops - so the
	// canvas keeps showing the previous scene until the user switches again. Every bind
	// path therefore verifies the slot and forces it, logging the divergence.
	void forceTransitionTarget(obs_source_t *target, const char *via);
	void resyncSceneStructure(const QString &hSceneUuid, bool commit = false);
	// Batch structural edits, including co-owners of groups whose moves only notify one parent.
	void queueBackgroundResync(const QSet<QString> &sceneUuids);
	void resyncSceneFilters(const QString &hSceneUuid);
	struct GroupFilterChanges {
		bool chain = false;
		bool rehook = false;
		QHash<QString, int> filters;
	};
	void queueGroupFilterSync(const QString &groupUuid, const QString &filterUuid, int state, bool rehook);
	void syncGroupFilters(const QString &groupUuid, const GroupFilterChanges &changes);
	bool isShadowHotkeyRegisterer(obs_source_t *source) const;
	void syncFilterState(const QString &hSceneUuid, const QString &filterName);
	// ctrlHeld and rightClickHeld are sampled in the SELECT/DESELECT trampolines at
	// signal time - rightClickHeld prevents opening a context menu from clearing opposite side.
	void applyItemState(const QString &ctxUuid, int64_t itemId, ItemState state, bool value, bool ctrlHeld = false, bool rightClickHeld = false);
	void ensureTransition(obs_source_t *templateTransition = nullptr);
	void releaseTransition();
	void bindCurrentScene();
	void hookMainTransition(obs_source_t *transition = nullptr);
	void unhookMainTransition();
	static void onMainChannelChange(void *data, calldata_t *cd);
	void rebuildVerticalTransitionFor(obs_source_t *mainTransition);
	void hookSourceMediaSignals(obs_source_t *source);
	void unhookSourceMediaSignals(obs_source_t *source);
	static void onMainTransitionStart(void *data, calldata_t *cd);
	static void onMainTransitionStop(void *data, calldata_t *cd);
	static void onMainTransitionUpdate(void *data, calldata_t *cd);
	static void onMainMediaPlay(void *data, calldata_t *cd);
	static void onMainMediaPause(void *data, calldata_t *cd);
	static void onMainMediaRestart(void *data, calldata_t *cd);
	static void onMainMediaNext(void *data, calldata_t *cd);
	static void onMainMediaPrevious(void *data, calldata_t *cd);
	static void onTransitionUpdate(void *data, calldata_t *cd);
	QString studioTransitionTargetUuid(obs_source_t *destination) const;
	void startVerticalTransitionTo(const QString &hSceneUuid, bool manual, obs_source_t *mainTransition);
	void startAutomaticTransition(obs_source_t *mainTransition, obs_source_t *target);
	void stopAutomaticTransition();
	static void tickAutomaticTransition(void *data, float seconds);
	void completeManualVerticalTransition();
	void cancelManualVerticalTransition();
	void refreshStudioPreview(const QString &hSceneUuid, bool resyncStructure, bool resyncFilters);
	void syncStudioPreviewVisibility(const QString &hSceneUuid, obs_source_t *previewSource);
	void scheduleMixerRefresh(const char *reason);
	void invalidateStudioProgramPreparation();
	void prepareStudioProgramForTransition(const QString &hSceneUuid, obs_source_t *previewSource, obs_source_t *programSource);
	obs_scene_t *createStudioProgramClone(const QString &hSceneUuid, obs_source_t *previewSource = nullptr, obs_source_t *programSource = nullptr);
	void hookStudioProgramTree(obs_source_t *programSource);
	void unhookStudioProgramTree();
	void scheduleStudioProgramRefresh();
	void refreshStudioProgramFromCurrentProgram();
	obs_source_t *actualMainProgramSource() const;
	void removeStudioProgramClone(const QString &shadowUuid);
	void removeRetiredStudioProgramClones();
	void clearStudioProgramClones();
	void copyStudioProgramToStaging();
	obs_scene_t *findStudioProgramClone(const QString &shadowUuid) const;
	bool isStudioProgramClone(obs_source_t *source) const;
	bool studioPreviewAffectedByContext(const QString &ctxUuid) const;
	static void copyShadowComposition(obs_scene_t *source, obs_scene_t *destination);

	// Resolves the mirrored counterpart of an item; ctxUuid identifies where the signal
	// came from (horizontal scene / horizontal group / shadow scene / shadow group).
	struct Counterpart {
		OBSSource sceneHolder; // keeps the counterpart's scene alive
		obs_sceneitem_t *item = nullptr;
	};
	// A horizontal group can legally live in SEVERAL scenes (Paste Reference across
	// scenes - libobs only rejects a duplicate reference inside ONE scene), so a group
	// child has one counterpart per owning scene. State changes must reach all of them.
	QList<Counterpart> resolveCounterparts(const QString &ctxUuid, int64_t itemId) const;
	// First match only - for the vertical->horizontal direction, where the context is a
	// shadow scene or shadow group and the mapping is always 1:1 (each shadow scene owns
	// its own group sub-scene, created by obs_scene_add_group).
	Counterpart resolveCounterpart(const QString &ctxUuid, int64_t itemId) const;

	bool isHorizontalScene(obs_source_t *source) const;
	obs_scene_t *findShadowScene(const QString &hSceneUuid) const; // caller releases via obs_scene_release
	// Finds an existing vertical (shadow) group that references the same horizontal
	// group source in another scene - the OWNER that first mirrored it. Returns the
	// shadow group item (borrowed; its owning shadow scene is kept alive in
	// shadowSceneHolder so the caller can embed its source). Null when no other scene
	// has mirrored this group yet, i.e. this scene must create the first (owned)
	// vertical group. A caller that gets a non-null result renders a REFERENCE to the
	// shared group_V source instead of a fresh group, so the vertical canvas shows the
	// same shared vertical group wherever the horizontal group is referenced - the
	// vertical-symmetric twin of the shared group_H reference.
	obs_sceneitem_t *findSharedGroupVItem(const QString &groupSourceUuid, const QString &preferNotSceneUuid, OBSSource &shadowSceneHolder) const;
	// For a scene-source item (nested scene), resolve the mirror source to embed: the
	// shadow twin of the referenced horizontal scene, so the nested scene renders its
	// vertical layout. Returns a non-null ref (caller releases) only when the horizontal
	// source really is a scene source with a paired shadow; otherwise returns null so the
	// caller falls back to reusing the horizontal source.
	obs_source_t *resolveShadowNestedSource(obs_source_t *horizontalSource) const;
	// Old PRISM's default (decision 15.3): scale 1.0 at the canvas origin, independent
	// of the source size - final on first application, so no retry machinery exists.
	void applyDefaultVerticalTransform(obs_sceneitem_t *item) const;
	// Converts placeholder compositions left by older builds to the current default.
	void maybeUpgradeLegacyDefault(obs_sceneitem_t *item) const;
	// Clipboard-layout carry: hooks on the native copy/paste actions snapshot the
	// vertical layouts at copy time so pasted mirrors keep them; removal tombstones
	// give undo-restored items their old vertical layout back.
	void hookClipboardActions();
	void unhookClipboardActions();
	// A preview-highlighted row need not be selected on the horizontal canvas.
	// Reapply the complete native list selection after a user click, then mirror it.
	void syncSelectionFromList();
	void restoreSourceTreeSelection(int generation, int retry);
	void syncSourceTreeHighlight(const QString &sceneUuid, int generation, uint64_t revision, int retry);
	void armPasteWindow(bool duplicate);
	// Applies a paste-window snapshot (top-level mirrors only) or a tombstone to a
	// freshly created mirror; false = neither applies, run the default composition.
	// The identity triplet (horizontal scene uuid, containing group id or -1, item id)
	// scopes tombstone lookups to the exact removed item - undo restores keep all
	// three, a plain re-add gets a fresh item id and misses on purpose.
	// `via` (optional) reports which ledger answered - "paste-ref" / "paste-dup" /
	// "tombstone" - so the resync summary can show where each layout came from.
	bool restoreCarriedLayout(obs_sceneitem_t *vItem, obs_source_t *hSource, bool allowPasteWindow, const QString &hSceneUuid, int64_t groupId, int64_t itemId, const char **via = nullptr);
	void recordTombstone(obs_sceneitem_t *vItem, const QString &hSceneUuid, int64_t groupId, int64_t pairedId);
	void recordSceneTombstones(obs_scene_t *shadow, const QString &hSceneUuid);
	// Vertical-only item state carried across mirror rebuilds: transform, crop AND the
	// independently settable item properties (a rebuild otherwise reseeds them from
	// the horizontal item, wiping vertical-side choices).
	struct CarriedLayout {
		obs_transform_info info = {};
		obs_sceneitem_crop crop = {};
		enum obs_scale_type scaleFilter = OBS_SCALE_DISABLE;
		enum obs_blending_method blendingMethod = OBS_BLEND_METHOD_DEFAULT;
		enum obs_blending_type blendingMode = OBS_BLEND_NORMAL;
	};
	static CarriedLayout captureCarried(obs_sceneitem_t *item);
	static void applyCarried(obs_sceneitem_t *item, const CarriedLayout &layout);
	// A collection teardown must destroy shadow scenes before the horizontal sources
	// unload (AudioMixer lifetime ordering). Keep their vertical-only state on the
	// paired horizontal items so the collection save that follows can retain it.
	static void persistLayout(obs_sceneitem_t *horizontalItem, obs_sceneitem_t *verticalItem);
	static bool restorePersistedLayout(obs_sceneitem_t *verticalItem, obs_sceneitem_t *horizontalItem);
	void persistCollectionLayouts();
	void clearOppositeSelection(const QString &ctxUuid, bool fromShadow);
	void attachSceneSignals(obs_source_t *sceneSource);
	void detachSceneSignals(const QString &sceneUuid);
	void attachShadowSignals(obs_source_t *shadowSceneSource);
	void detachShadowSignals(const QString &shadowUuid);
	void hookShadowGroup(obs_source_t *vGroupSource, const QString &shadowSceneUuid);
	void rehookGroups(obs_source_t *hSceneSource);
	void rehookFilters(obs_source_t *hSceneSource);
	void unhookFiltersForScene(const QString &sceneUuid);
	void rehookGroupFilters(obs_source_t *groupSource);
	void unhookGroupFilters(const QString &groupUuid);

	obs_canvas_t *m_canvas = nullptr;
	// Private transition driving canvas channel 0 so vertical scene switches animate in
	// lockstep with the main-canvas transition instead of hard-cutting.
	obs_source_t *m_transition = nullptr;
	struct AutomaticTransition {
		OBSSource main;
		OBSSource vertical;
		PLSDualOutputMirror *owner = nullptr;
		uint64_t revision = 0;
		bool finished = false; // accessed only by the video tick callback
	};
	std::unique_ptr<AutomaticTransition> m_automaticTransition;
	uint64_t m_automaticTransitionRevision = 0;
	// Forced +1 active/+1 showing on the vertical transition: media-driven transitions
	// (stinger) only play their internal media through the activation chain, which a
	// plugin canvas channel does not provide. Must stay strictly paired (dec exactly
	// once) or libobs underflows the refs.
	bool m_transitionRefsHeld = false;
	// Studio Mode keeps the vertical Program independent until the shared horizontal
	// transition commits the horizontal Preview scene.
	bool m_studioMode = false;
	bool m_mixerRefreshQueued = false;
	QString m_studioPreviewSceneUuid;
	QString m_studioProgramShadowUuid;
	QString m_studioPreparedShadowUuid;
	QString m_studioPreparedHorizontalUuid;
	bool m_studioBlackActive = false;
	// Retained through Program refreshes; reset by the next normal transition.
	bool m_studioProgramUsesActualVisibility = false;
	QSet<QString> m_retiredStudioProgramShadows;
	bool m_studioPreviewRefreshQueued = false;
	bool m_studioProgramRefreshQueued = false;
	bool m_studioProgramRefreshPending = false;
	std::vector<OBSWeakSource> m_hookedStudioProgramSources;
	bool m_manualTransitionActive = false;
	uint64_t m_mainTransitionRevision = 0;
	QString m_manualTransitionTargetUuid;
	OBSWeakSource m_manualTransitionMainTarget;
	QString m_boundShadowUuid;
	// Actual channel-0 transition, including temporary quick/scene/T-bar overrides.
	OBSWeakSource m_mainTransition;
	QSet<QString> m_hookedScenes;                  // horizontal scene uuids with scene+filter signals attached
	// Hooked group sub-scene source uuid -> ALL parent horizontal scene uuids. A set, not
	// one value: the same group source can be referenced from several scenes, and keeping
	// only the first owner both dropped the other shadows' updates and disconnected the
	// group's signals as soon as the first owner let it go.
	QHash<QString, QSet<QString>> m_groupToScene;
	// Weak refs, NOT names: a filter rename would strand the old connection (the old
	// name no longer resolves) and the re-hook would then connect a second time.
	QHash<QString, std::vector<OBSWeakSource>> m_hookedFilters; // horizontal scene uuid -> hooked filters
	QHash<QString, std::vector<OBSWeakSource>> m_hookedGroupFilters;
	QSet<QString> m_hookedShadows;                 // shadow scene uuids with item-state signals attached
	QHash<QString, QString> m_shadowGroupToScene;  // hooked shadow group sub-scene uuid -> shadow scene uuid
	struct LayoutSnapshot {
		QString sourceUuid;     // of the copied horizontal source
		bool hasLayout = false; // unmirrored items stay as placeholders (keeps positions)
		bool used = false;      // reference-paste consumption: N references to one source get N distinct layouts
		bool isGroup = false;   // whole-group copy: consumed by the resync's group path only
		CarriedLayout layout;
		// A copied GROUP also carries each child's vertical layout, in the horizontal
		// group order: matched by child item id for reference pastes (the group source
		// and its sub-scene are shared) and by order for duplicated groups (fresh ids).
		QList<QPair<int64_t, CarriedLayout>> children;
	};
	QList<LayoutSnapshot> m_copiedLayouts; // follows the native clipboard (last copy wins)
	bool m_pasteWindowArmed = false;       // between a paste trigger and the target scene's next resync
	bool m_pasteWindowDuplicate = false;   // duplicate paste matches by clipboard order, not uuid
	QString m_pasteWindowSceneUuid;        // only THAT scene's resync consumes/disarms the window
	int m_pasteMatchCursor = 0;
	// Removed mirrors' last layouts keyed by full identity (horizontal scene uuid |
	// containing group id | item id | source uuid); tiny entries, session-bounded,
	// cleared on stop() (dual output off / collection switch / exit). The identity
	// key makes each removed reference restore its OWN layout on undo and keeps a
	// later plain re-add of the same source (fresh item id) on the default path.
	QHash<QString, CarriedLayout> m_tombstones;
	QMetaObject::Connection m_copyHook;
	QMetaObject::Connection m_removeHook;
	// The main-window actions whose native on_action*_triggered slots the hook severed.
	// Saved on hook so unhook can re-build the native connections a disconnect()
	// (nullptr, nullptr) dropped; the mirror does not own them (window-owned).
	QAction *m_removeAction = nullptr;
	QAction *m_copyAction = nullptr;
	QMetaObject::Connection m_pasteRefHook;
	QMetaObject::Connection m_pasteDupHook;
	QMetaObject::Connection m_sourcesClickHook;
	QPointer<QObject> m_hPreviewWatcher; // empty-click filter on the main preview
	// Display/UI synchronization and structure synchronization have separate lifetimes.
	// Atomic: read by signal trampolines on whatever thread mutates a scene.
	std::atomic<bool> m_active{false};
	std::atomic<bool> m_syncActive{false};
	QSet<QString> m_pendingStructureScenes;  // UI-thread only; coalesces structural edits
	QHash<QString, GroupFilterChanges> m_pendingGroupFilters; // UI-thread only; coalesces filter events
	bool m_deferShadowHotkeyCleanup = false; // UI-thread only; reconcile/structure batches sweep on exit
	// Thread id that owns the echo suppression (the UI thread while the mirror mutates
	// items itself). Only signals from THAT thread are echoes and get dropped; a plain
	// bool would also drop legitimate concurrent mutations from other threads (e.g.
	// obs-websocket toggling visibility during a resync window).
	std::atomic<void *> m_applyingThread{nullptr};
	// Bumped on stop(); queued UI-thread operations from an older generation are dropped.
	// Atomic: captured by signal trampolines on their emitting thread.
	std::atomic<int> m_generation{0};
	std::atomic<uint64_t> m_listSelectionRevision{0};
	std::atomic<uint64_t> m_highlightRevision{0};
};
