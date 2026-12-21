/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — SPSourceBinder
 *
 * The source-switching machinery, extracted from PLSSourcePropertyDialog so a panel that does
 * NOT inherit it can share the same logic (the Lens filter's LensPropertyUI). The two hosts
 * are a QDialog and a QWidget, so this is composition, not a base class.
 *
 * What lives here is mechanism only:
 *   - which source should be bound right now (via sp_source_model::resolveTarget)
 *   - the six frontend events that can move it, collapsed into one follow()
 *   - item_add/item_remove on the current scene and each of its groups' sub-scenes
 *   - the scene-collection unload teardown
 *   - the reentrancy discipline the above needs
 *
 * What does NOT live here is policy: whether to ask about unsaved changes, what a settings
 * baseline is, preview show-refs, empty states, closing a window. All of that is the host's,
 * behind ISPSourceBindHost. There is deliberately no mention of "unsaved" anywhere in this
 * class -- it only knows that the host MIGHT block when asked.
 *
 * Note on the reentrancy members (m_prompting / m_pending / m_closing): every one of them
 * exists because a host that blocks does so by running a NESTED EVENT LOOP (a modal). A host
 * that never blocks -- Lens, whose settings apply live -- makes them all inert: m_prompting
 * never becomes true, so m_pending is never set, so follow()'s loop runs exactly once, and the
 * post-block m_closing re-checks can never fire. That is why there is no "does this host
 * block?" switch: a second execution path would be the actual risk, whereas an inert guard
 * costs nothing.
 */

#pragma once

#include "source-property-export.h"

#include <obs.hpp>
#include <obs-frontend-api.h>

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QVector>

#include <atomic>
#include <vector>

class SPComboBox;
class SPSourceDropdown;

// Policy the binder delegates to its owner. Every method has a default that suits a host with
// no unsaved-changes concept, so such a host only overrides what it actually needs.
class LIBSOURCE_PROPERTY_API ISPSourceBindHost {
public:
	virtual ~ISPSourceBindHost() = default;

	// About to leave the currently bound source. The binder has already wrapped this call in
	// its reentrancy gate, because this is the one host hook allowed to block (a modal).
	//
	// The host does the outgoing source's ENTIRE wind-down here -- ask the user, persist,
	// roll back, veto -- and then answers one question: may the switch proceed?
	//
	// cancelable == false means OBS has already moved (a scene or collection switch), so the
	// panel has to come along: the host must return true, and a veto has to resolve as
	// "discard" rather than as a refusal.
	//
	// Default: proceed. Correct for a host whose settings apply live.
	virtual bool confirmSwitch(bool cancelable) { return true; }

	// The binding has changed to `source` (may be null). The host adopts it: swap its own
	// refs, retake whatever baseline it keeps, refresh its widgets. Runs before
	// boundSourceChanged() is emitted, so a host can do both or either.
	virtual void adoptBoundSource(obs_source_t *source) { (void)source; }

	// The scene collection is unloading. Surviving panels release their references here.
	// Dialogs may keep them until OBS's CloseDialogs() confirms and closes the window;
	// ClearSceneData() drains DeferredDelete before checking for remaining source references.
	// This hook must not run a modal event loop.
	virtual void releaseForCollectionUnload() {}

	// Whether the host outlives a scene-collection switch.
	//
	// false (a property dialog): the host dies with its collection. The binder latches itself
	// closed and drops its frontend subscription, so the following
	// SCENE_COLLECTION_CHANGED cannot resurrect a closed-but-not-yet-destroyed window.
	//
	// true (a long-lived sidebar panel): the binder stays subscribed and re-resolves against
	// the new collection when it finishes loading. Latching would strand the panel empty.
	virtual bool survivesCollectionSwitch() const { return false; }

	// Hidden panels can pause following without skipping collection-unload cleanup.
	virtual bool isBindingActive() const { return true; }
};

class LIBSOURCE_PROPERTY_API SPSourceBinder : public QObject {
	Q_OBJECT
public:
	// `combo` is the host's Source combo (the host's .ui owns it); `host` outlives this.
	SPSourceBinder(SPComboBox *combo, ISPSourceBindHost *host, QObject *parent = nullptr);
	~SPSourceBinder() override;

	// The accepted source types. Set before start(); not thread-safe to change afterwards.
	void setSourceTypeId(const char *unversionedTypeId);
	void setSourceTypeIds(const QVector<QByteArray> &unversionedTypeIds);

	// When enabled, follow the source item selected in the current scene. Disabled by default
	// to preserve the existing source-binding behavior for hosts that do not need scene-item
	// selection tracking.
	void setSupportSceneItemSelected(bool support);

	// Initializes or re-synchronizes the binding. Pass the source the host was opened for, or null to apply the
	// default-selection rule (topmost accepted source in the current scene, else nothing).
	void start(obs_source_t *initial);

	// The bound source, or null. Returns a strong snapshot owned by the caller; UI thread only.
	OBSSource current() const { return OBSGetStrongRef(m_current); }

	// Re-resolve the target for the current scene and follow it. `ask` is false for "the
	// bound source lost a reference", true for a scene / collection context change. Public so
	// a host can force a re-resolve after something only it knows about.
	void follow(bool ask);

	// Raises the reentrancy gate for the duration of a modal the host runs on its OWN
	// initiative (a dialog's X / Esc confirmation, say). confirmSwitch() is already wrapped by
	// the binder; this is for the host's other nested event loops, so nothing can rebind while
	// one is up.
	class LIBSOURCE_PROPERTY_API ScopedHostBlock {
	public:
		explicit ScopedHostBlock(SPSourceBinder *binder);
		~ScopedHostBlock();
		ScopedHostBlock(const ScopedHostBlock &) = delete;
		ScopedHostBlock &operator=(const ScopedHostBlock &) = delete;

	private:
		QPointer<SPSourceBinder> m_binder;
		bool m_previous = false;
	};

	// True once collection unload stopped this binder. Dialogs can still hold their edited
	// source until OBS closes them, but must never follow or rebind after this point.
	bool isTornDown() const { return m_closing; }
	bool isPrompting() const { return m_prompting; }

signals:
	// The bound source changed (may be null when the current scene has no accepted source).
	// Emitted after the host's adoptBoundSource().
	void boundSourceChanged(OBSSource source);

private:
	// How bind() should consult the host. Whether Cancel exists follows one rule: it is
	// offered only when the switch has not happened yet, so taking it back is meaningful. A
	// scene or collection switch has already been committed by OBS.
	enum class Prompt {
		None,          // initial load, or nothing is bound to ask about
		SaveOrDiscard, // passive follow: the host cannot veto the rebind
		WithCancel,    // the user asked for this switch, so they can take it back
	};

	// The one and only place that changes the bound source. `force` re-runs the host's adopt
	// hook for the same source, which start() needs. Returns false when the rebind did not
	// happen: a host veto under Prompt::WithCancel, or a call arriving while the host is
	// blocking.
	//
	// Being the single entry point is what makes m_prompting sufficient for reentrancy within
	// this class: the host's block runs a nested event loop, and every path that could rebind
	// during it comes back through here and is turned away. It says nothing about how many
	// times an outside action calls in -- see follow()'s replay and onFrontendEvent().
	//
	// The target is weak by contract: the host's block runs a nested event loop, and a strong
	// ref held across it would survive a collection unload landing there -- an orphan ref
	// makes OBS force-exit. Resolved once no modal can run.
	bool bind(OBSWeakSource next, Prompt prompt, bool force = false);
	bool currentExpired() const;
	OBSWeakSource resolveTargetSource() const;
	bool isSameSource(const OBSWeakSource &selected) const;

	// (Re)hook item_add/item_remove on the current scene and each of its groups' sub-scenes. Group
	// members live in their own sub-scene, whose signals do not bubble up to the parent.
	void hookSceneSignals();
	static void onSceneItemAdded(void *data, calldata_t *cd);
	static void onSceneItemRemoved(void *data, calldata_t *cd);
	static void onSceneItemSelected(void *data, calldata_t *cd);
	static void onFrontendEvent(enum obs_frontend_event event, void *data);

	SPComboBox *m_combo = nullptr;
	ISPSourceBindHost *m_host = nullptr;
	SPSourceDropdown *m_dropdown = nullptr;
	QVector<QByteArray> m_typeIds;

	// Weak: the binder tracks the binding without keeping a source alive after its scene reference
	// is gone. Callers promote it to a strong snapshot only for the duration of an operation.
	OBSWeakSource m_current;
	OBSWeakSource m_sceneSource; // Scene identity only; must not keep an unloaded scene alive.

	// The host is blocking (a modal running a nested event loop). The single reentrancy gate:
	// bind() turns away anything that arrives while it is up.
	bool m_prompting = false;
	// A follow() that the gate turned away. Replayed once the host's answer lands, so a scene
	// switched while the host was blocking still ends up loading the final scene's target.
	bool m_pending = false;
	// Latched when the collection this binder belonged to started unloading AND the host does
	// not survive it. follow() early-returns on it, which also invalidates every lambda queued
	// before the teardown, so a finished host can never reacquire a source from the new
	// collection.
	bool m_closing = false;
	// One user switch makes OBS emit several scene events back to back. This collapses them
	// into one follow(), so a blocking host is asked once per switch, not once per event.
	// Atomic because it is only ever claimed with exchange().
	std::atomic<bool> m_followQueued{false};
	// Scene-item callbacks may arrive off-thread. Coalesce pending UI deliveries and resolve the
	// latest scene selection only after returning to the UI thread.
	std::atomic<bool> m_sceneItemSelectQueued{false};
	bool m_supportSceneItemSelected = false;
	// item_add/item_remove on the current scene and its groups' sub-scenes; rehooked on every bind() /
	// follow(), since either can change which scene and groups are in play.
	std::vector<OBSSignal> m_sceneSignals;
};
