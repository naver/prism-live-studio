/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "sp-source-binder.hpp"

#include "sp-source-dropdown.hpp"
#include "sp-source-model.hpp"

#include <libutils-api.h> // pls_async_call_mt (signal thread -> UI thread)

#include <algorithm>
#include <utility>

SPSourceBinder::SPSourceBinder(SPComboBox *combo, ISPSourceBindHost *host, QObject *parent) : QObject(parent), m_combo(combo), m_host(host)
{
	// Mark dialogs for close-time confirmation; surviving panels release their refs immediately.
	// The destructor removes this frontend callback when the binder goes away.
	obs_frontend_add_event_callback(onFrontendEvent, this);

	m_dropdown = new SPSourceDropdown(m_combo, this);
	connect(m_dropdown, &SPSourceDropdown::sourcePicked, this, [this](OBSSource src) {
		// Weak across the block bind() may run: this lambda's own strong ref would otherwise
		// still be alive if a collection unload ran ClearSceneData() inside that nested loop.
		const OBSWeakSource picked = OBSGetWeakRef(src);
		src = nullptr;
		// The user asked for this one and nothing has moved yet, so Cancel is offered.
		QPointer<SPSourceBinder> self(this);
		const bool bound = bind(picked, Prompt::WithCancel);
		if (!self)
			return;
		if (bound) {
			const OBSSource current = this->current();
			sp_source_model::selectInMainList(current.Get()); // mirror the pick into the main list
		} else {
			const OBSSource current = this->current();
			m_dropdown->setDisplay(current.Get()); // refused: put the old name back
		}
		// This block is not owned by follow(), whose loop is what normally replays a request
		// its gate deferred — so a scene switch that landed while the host was blocking has to
		// be picked up here or nothing would, and the panel would keep the old scene's source.
		if (std::exchange(m_pending, false))
			follow(/*ask=*/true);
	});
}

SPSourceBinder::~SPSourceBinder()
{
	obs_frontend_remove_event_callback(onFrontendEvent, this);
}

SPSourceBinder::ScopedHostBlock::ScopedHostBlock(SPSourceBinder *binder) : m_binder(binder), m_previous(binder && binder->m_prompting)
{
	if (m_binder)
		m_binder->m_prompting = true;
}

SPSourceBinder::ScopedHostBlock::~ScopedHostBlock()
{
	if (m_binder)
		m_binder->m_prompting = m_previous;
}

void SPSourceBinder::setSourceTypeId(const char *unversionedTypeId)
{
	m_typeIds.clear();
	if (unversionedTypeId && *unversionedTypeId)
		m_typeIds.push_back(QByteArray(unversionedTypeId));
	m_dropdown->setSourceTypeIds(m_typeIds);
}

void SPSourceBinder::setSourceTypeIds(const QVector<QByteArray> &unversionedTypeIds)
{
	m_typeIds = unversionedTypeIds;
	m_dropdown->setSourceTypeIds(m_typeIds);
}

void SPSourceBinder::setSupportSceneItemSelected(bool support)
{
	if (m_supportSceneItemSelected == support)
		return;

	m_supportSceneItemSelected = support;
	if (!m_sceneSignals.empty())
		hookSceneSignals();
}

void SPSourceBinder::start(obs_source_t *initial)
{
	m_current = nullptr;

	if (initial)
		// force: the host was opened for this source, so the binding is not "changing", but
		// the adopt hook and the dropdown text still have to run once.
		bind(OBSGetWeakRef(initial), Prompt::None, /*force=*/true);
	else
		// No source to start from: apply the default-selection rule, or land in the host's
		// empty state when the current scene has none.
		follow(/*ask=*/false);
}

bool SPSourceBinder::bind(OBSWeakSource next, Prompt prompt, bool force)
{
	// The host's block below runs a nested event loop. A pick that arrives during it is simply
	// refused: m_pending is follow()'s business, and replaying a pick as a follow would resolve
	// the default target rather than what the user clicked.
	if (m_prompting)
		return false;
	if (m_closing)
		return false;

	// The target is held weakly until the host is done. A strong ref taken now would still be
	// alive inside the host's nested loop, and a collection unload landing there runs
	// ClearSceneData() before this frame resumes — a surviving ref is enumerated as an orphan
	// and OBS force-exits with "Source Cleanup Error". Resolved below, once nothing can block.
	const bool sameSource = isSameSource(next) && next;
	if (sameSource && !force)
		return true;

	const bool shouldPrompt = [&] {
		const OBSSource current = this->current();
		return current && !obs_source_removed(current.Get());
	}();
	if (prompt != Prompt::None && shouldPrompt) {
		const bool cancelable = (prompt == Prompt::WithCancel);
		QPointer<SPSourceBinder> self(this);
		bool proceed = true;
		{
			// The host may run a modal; gate everything that could rebind during it.
			ScopedHostBlock promptActive(this);
			proceed = m_host->confirmSwitch(cancelable);
		}
		if (!self)
			return false;
		// A non-cancelable switch cannot be refused: OBS has already moved, and staying put
		// would leave the panel on a source the current scene does not contain.
		if (!proceed && cancelable)
			return false;

		// The host's block above ran a nested event loop. A collection unload can land inside
		// it (hotkey / API), and its handler has then already cleared m_current, latched
		// m_closing and let the host tear itself down. Everything below would rebind a host
		// that no longer has a collection — and re-reffing the outgoing source is exactly what
		// trips Source Cleanup Error. Leave the members alone.
		if (m_closing)
			return false;
	}

	if (!sameSource) {
		// Safe to go strong now: no modal can run between here and the end of this function.
		// A target whose collection was unloaded mid-block resolves to null, which lands the
		// host in its empty state rather than on a dead source.
		const OBSSource target = OBSGetStrongRef(next);
		m_current = target ? OBSGetWeakRef(target.Get()) : OBSWeakSource();
	}

	const OBSSource current = this->current();
	m_host->adoptBoundSource(current.Get());
	m_dropdown->setDisplay(current.Get());
	hookSceneSignals();
	emit boundSourceChanged(this->current());
	return true;
}

bool SPSourceBinder::currentExpired() const
{
	return m_current && obs_weak_source_expired(m_current);
}

OBSWeakSource SPSourceBinder::resolveTargetSource() const
{
	OBSSource current = this->current();
	if (m_supportSceneItemSelected) {
		OBSSourceAutoRelease sceneSource = sp_source_model::currentSceneSource();
		// A new scene follows its own selection or first source, even when it reuses the old source.
		if (obs_weak_source_expired(m_sceneSource) || !obs_weak_source_references_source(m_sceneSource, sceneSource))
			current = nullptr;
	}
	const OBSSource resolved = sp_source_model::resolveTarget(m_typeIds, current.Get(), m_supportSceneItemSelected);
	return resolved ? OBSGetWeakRef(resolved.Get()) : OBSWeakSource();
}

bool SPSourceBinder::isSameSource(const OBSWeakSource &selected) const
{
	const OBSSource current = this->current();
	const OBSSource selectedSource = OBSGetStrongRef(selected);
	return !currentExpired() && selectedSource == current.Get();
}

void SPSourceBinder::follow(bool ask)
{
	// The collection this binder belonged to is being unloaded and a non-surviving host has
	// been torn down. Everything reaches follow() through here, so one check invalidates every
	// lambda queued before the teardown as well — without it, SCENE_COLLECTION_CHANGED would
	// rebind a finished host to the NEW collection's source and it would sit there holding a
	// strong ref and scene signals.
	if (m_closing || !m_host->isBindingActive())
		return;

	// The gate belongs here, not only in bind(): a follow() queued while the host is blocking
	// must record the request and leave. Falling through would consume m_pending itself, be
	// turned away by bind() again, and spin — it recursed into a stack overflow before this
	// became a loop.
	if (m_prompting) {
		m_pending = true;
		return;
	}

	// Loops rather than recursing, so a replay cannot grow the stack. Terminates because
	// m_pending is only ever set by the gate above, which needs another block — and every
	// block needs a host answer.
	QPointer<SPSourceBinder> self(this);
	do {
		// Weak for the same reason bind() takes it weak: this ref would otherwise be alive
		// inside the host's block, where a collection unload can run ClearSceneData().
		const OBSWeakSource next = resolveTargetSource();
		// Never vetoable: OBS has already switched, so the panel has to come along.
		const bool sameSource = isSameSource(next) && next;

		const bool bound = !sameSource && bind(next, ask ? Prompt::SaveOrDiscard : Prompt::None);
		if (!self)
			return;
		if (bound) {
			const OBSSource current = this->current();
			sp_source_model::selectInMainList(current.Get());
		}

		// A teardown triggered by an unload that landed in the host's block ends the loop:
		// there is no collection left to follow, and m_pending would otherwise replay against
		// a dead host.
		if (m_closing)
			return;

		// The scene, or its set of groups, can change without the target changing.
		hookSceneSignals();
		// Another iteration replays a follow() that arrived while the host was blocking, so a
		// scene switched mid-block still ends up loading the final scene's target.
	} while (std::exchange(m_pending, false));
}

void SPSourceBinder::hookSceneSignals()
{
	m_sceneSignals.clear();

	OBSSourceAutoRelease sceneSource = sp_source_model::currentSceneSource();
	m_sceneSource = OBSGetWeakRef(sceneSource);
	obs_scene_t *scene = obs_scene_from_source(sceneSource);
	if (!scene)
		return;

	const auto hook = [this](obs_scene_t *s) {
		signal_handler_t *handler = obs_source_get_signal_handler(obs_scene_get_source(s));
		m_sceneSignals.emplace_back(handler, "item_add", onSceneItemAdded, this);
		m_sceneSignals.emplace_back(handler, "item_remove", onSceneItemRemoved, this);
		if (m_supportSceneItemSelected) {
			m_sceneSignals.emplace_back(handler, "item_select", onSceneItemSelected, this);
		}
	};
	hook(scene);

	// Group members live in each group's own sub-scene, whose composition signals do not
	// bubble up to the parent scene.
	QVector<obs_scene_t *> groupScenes;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			if (obs_sceneitem_is_group(item))
				static_cast<QVector<obs_scene_t *> *>(param)->push_back(obs_sceneitem_group_get_scene(item));
			return true;
		},
		&groupScenes);
	for (obs_scene_t *groupScene : groupScenes)
		hook(groupScene);
}

void SPSourceBinder::onSceneItemAdded(void *data, calldata_t *)
{
	auto *self = static_cast<SPSourceBinder *>(data);

	// A long-lived binder may have started with no matching source. Re-resolve after the
	// scene item is fully attached; bind() emits boundSourceChanged() when the target changes.
	pls_async_call_mt(self, [self]() { self->follow(/*ask=*/false); });
}

void SPSourceBinder::onSceneItemRemoved(void *data, calldata_t *cd)
{
	auto *self = static_cast<SPSourceBinder *>(data);
	auto *item = static_cast<obs_sceneitem_t *>(calldata_ptr(cd, "item"));
	if (!item)
		return;

	// The item is alive for the duration of the signal, so collect weak refs here and do every
	// comparison on the UI thread, where m_current is written.
	QVector<OBSWeakSource> removed;
	if (obs_source_t *src = obs_sceneitem_get_source(item))
		removed.push_back(OBSGetWeakRef(src));
	// A removed Group carries only the Group's own source: its members live in the group's
	// sub-scene and are never removed one by one, so without walking them here the bound source
	// would silently stop being part of the current scene with nothing to notice it.
	if (obs_sceneitem_is_group(item)) {
		obs_scene_enum_items(
			obs_sceneitem_group_get_scene(item),
			[](obs_scene_t *, obs_sceneitem_t *member, void *param) {
				if (obs_source_t *src = obs_sceneitem_get_source(member))
					static_cast<QVector<OBSWeakSource> *>(param)->push_back(OBSGetWeakRef(src));
				return true;
			},
			&removed);
	}
	if (removed.isEmpty())
		return;

	pls_async_call_mt(self, [self, removed]() {
		// Only the bound source losing a reference matters. Anything else — including a
		// deletion in the new scene while the host still shows the old one — has to leave the
		// binding alone.
		const OBSSource current = self->current();
		const auto hit = std::any_of(removed.cbegin(), removed.cend(), [&current](const OBSWeakSource &w) { return obs_weak_source_references_source(w, current.Get()); });
		// With a weak binding, the current source may have reached its last release before this
		// queued callback runs. There is no strong pointer left for the identity comparison, but
		// the expired binding still needs to resolve the replacement target.
		if (!hit && !self->currentExpired())
			return;
		// It may only have moved into a group, where resolveTarget() still finds it.
		self->follow(/*ask=*/false);
	});
}

void SPSourceBinder::onSceneItemSelected(void *data, calldata_t *)
{
	auto *self = static_cast<SPSourceBinder *>(data);
	if (!self->m_supportSceneItemSelected)
		return;

	if (self->m_sceneItemSelectQueued.exchange(true))
		return;

	pls_async_call_mt(self, [self]() {
		self->m_sceneItemSelectQueued = false;

		const OBSWeakSource selected = self->resolveTargetSource();
		// selectInMainList() mirrors the bound source back into the scene after bind(). That
		// internal item_select must not be treated as a new user selection: m_current already
		// represents the same source, so queueing another follow() only creates a feedback turn
		// and can re-enter SourceTree's selection synchronization.
		if (self->isSameSource(selected))
			return;

		if (!self->m_followQueued.exchange(true)) {
			// Cleared before the work, so a later selection can still queue its own follow().
			self->m_followQueued = false;
			self->follow(/*ask=*/true);
		}
	});
}

void SPSourceBinder::onFrontendEvent(enum obs_frontend_event event, void *data)
{
	auto *self = static_cast<SPSourceBinder *>(data);

	switch (event) {
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING: {
		if (self->m_closing)
			break; // already torn down by an earlier unload; the work below is not repeatable

		// Never run a modal inside frontend dispatch. Dialogs confirm when OBS closes them
		// in ClearSceneData(); surviving panels release their references immediately.
		self->m_current = nullptr;
		self->m_sceneSource = nullptr;
		self->m_host->releaseForCollectionUnload();
		self->m_sceneSignals.clear(); // the scenes they hang off are going away too

		// A host that dies with its collection is finished. Latch it and drop the frontend
		// subscription right here, so SCENE_COLLECTION_CHANGED cannot rebind a
		// closed-but-not-yet-destroyed window to the new collection. Removing our own callback
		// from inside the callback is safe: OBS walks the list backwards by index and copies
		// each entry before invoking it (OBSStudioAPI::on_event), so erasing our slot only
		// shifts entries it has already visited. The latch also invalidates lambdas queued
		// before the teardown, since they all reach follow(). The destructor's remove is then a
		// harmless no-op.
		//
		// A surviving host (a long-lived sidebar) stays subscribed instead: the
		// SCENE_COLLECTION_CHANGED below is what brings it back on the new collection.
		if (!self->m_host->survivesCollectionSwitch()) {
			self->m_closing = true;
			obs_frontend_remove_event_callback(onFrontendEvent, self);
		}
		break;
	}
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		if (!self->m_host->survivesCollectionSwitch())
			break; // property dialogs close through CloseDialogs() -> reject()
		[[fallthrough]];
	// Any of these can move what currentSceneSource() resolves to;
	// SCENE_LIST_CHANGED rides along because follow() is a no-op when the target has not moved.
	case OBS_FRONTEND_EVENT_SCENE_CHANGED:
	case OBS_FRONTEND_EVENT_PREVIEW_SCENE_CHANGED:
	case OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED:
	case OBS_FRONTEND_EVENT_STUDIO_MODE_DISABLED:
	case OBS_FRONTEND_EVENT_SCENE_LIST_CHANGED:
		// One user switch emits several of these back to back (OBSBasic_Scenes.cpp), so
		// collapse them into ONE follow() — otherwise a blocking host is asked once per event.
		if (!self->m_followQueued.exchange(true))
			pls_async_call_mt(self, [self]() {
				// Cleared before the work, so a later switch can still queue its own follow().
				self->m_followQueued = false;
				self->follow(/*ask=*/true);
			});
		break;
	default:
		break;
	}
}
