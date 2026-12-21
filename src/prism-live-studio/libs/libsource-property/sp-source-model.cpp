/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "sp-source-model.hpp"

#include <obs-frontend-api.h>

#include <algorithm>
#include <cstring>

namespace {

// Visual-order flatten, mirroring the main list's model (SourceTreeModel::
// enumItem): obs_scene_enum_items runs bottom-to-top, so front-inserting each
// item — group children first, then the group row — yields the top-to-bottom
// visual order. Groups are always recursed (the list model skips collapsed
// ones because it only holds visible rows; the dropdown wants every source).
bool flattenItem(obs_scene_t *, obs_sceneitem_t *item, void *ptr)
{
	auto &out = *static_cast<QVector<obs_sceneitem_t *> *>(ptr);

	obs_source_t *src = obs_sceneitem_get_source(item);
	if (!src || obs_source_removed(src))
		return true;

	if (obs_sceneitem_is_group(item))
		obs_scene_enum_items(obs_sceneitem_group_get_scene(item), flattenItem, ptr);

	out.insert(0, item);
	return true;
}

// Every item of the current scene (incl. group rows and group members) in
// visual order. Items are borrowed from the live scene: UI thread only.
QVector<obs_sceneitem_t *> flattenCurrentScene()
{
	QVector<obs_sceneitem_t *> items;
	OBSSourceAutoRelease sceneSource = sp_source_model::currentSceneSource();
	if (obs_scene_t *scene = obs_scene_from_source(sceneSource))
		obs_scene_enum_items(scene, flattenItem, &items);
	return items;
}

} // namespace

OBSSourceAutoRelease sp_source_model::currentSceneSource()
{
	// Studio Mode edits the previewed scene, so the property dialog must scope
	// to it; without Studio Mode the program scene is current.
	if (obs_frontend_preview_program_mode_active())
		return obs_frontend_get_current_preview_scene();
	return obs_frontend_get_current_scene();
}

QVector<sp_source_model::Entry> sp_source_model::enumCurrentScene(const char *unversionedTypeId)
{
	if (!unversionedTypeId || !*unversionedTypeId)
		return {};
	// fromRawData, not a copy: the id is only read for the duration of the call below.
	return enumCurrentScene(QVector<QByteArray>{QByteArray::fromRawData(unversionedTypeId, static_cast<qsizetype>(std::strlen(unversionedTypeId)))});
}

QVector<sp_source_model::Entry> sp_source_model::enumCurrentScene(const QVector<QByteArray> &unversionedTypeIds)
{
	QVector<Entry> out;
	if (unversionedTypeIds.isEmpty())
		return out;

	for (obs_sceneitem_t *item : flattenCurrentScene()) {
		obs_source_t *src = obs_sceneitem_get_source(item);
		const char *id = obs_source_get_unversioned_id(src);
		if (!id)
			continue;
		const bool typeMatches = std::any_of(unversionedTypeIds.cbegin(), unversionedTypeIds.cend(), [id](const QByteArray &accepted) { return std::strcmp(id, accepted.constData()) == 0; });
		if (!typeMatches)
			continue;

		const bool selected = obs_sceneitem_selected(item);
		auto existing = std::find_if(out.begin(), out.end(), [src](const Entry &entry) {
			return obs_weak_source_references_source(entry.source, src);
		});
		if (existing != out.end()) {
			// Keep one source row while preserving selection from any scene-item reference.
			existing->selected = existing->selected || selected;
			continue;
		}

		Entry e;
		e.source = OBSGetWeakRef(src);
		e.name = QString::fromUtf8(obs_source_get_name(src));
		e.selected = selected;
		out.push_back(e);
	}
	return out;
}

OBSSource sp_source_model::selectedSource(const QVector<QByteArray> &unversionedTypeIds)
{
	for (const Entry &entry : enumCurrentScene(unversionedTypeIds)) {
		if (entry.selected)
			return OBSGetStrongRef(entry.source);
	}
	return OBSSource();
}

OBSSource sp_source_model::resolveTarget(const char *unversionedTypeId, obs_source_t *prefer)
{
	return resolveTarget(unversionedTypeId, prefer, false);
}

OBSSource sp_source_model::resolveTarget(const char *unversionedTypeId, obs_source_t *prefer, bool preferSelected)
{
	if (!unversionedTypeId || !*unversionedTypeId)
		return OBSSource();
	return resolveTarget(QVector<QByteArray>{QByteArray::fromRawData(unversionedTypeId, static_cast<qsizetype>(std::strlen(unversionedTypeId)))}, prefer, preferSelected);
}

OBSSource sp_source_model::resolveTarget(const QVector<QByteArray> &unversionedTypeIds, obs_source_t *prefer)
{
	return resolveTarget(unversionedTypeIds, prefer, false);
}

OBSSource sp_source_model::resolveTarget(const QVector<QByteArray> &unversionedTypeIds, obs_source_t *prefer, bool preferSelected)
{
	const QVector<Entry> entries = enumCurrentScene(unversionedTypeIds);
	if (preferSelected) {
		for (const Entry &e : entries) {
			if (e.selected)
				return OBSGetStrongRef(e.source);
		}
	}

	// Keeping `prefer` when it is still listed is what makes ordinary list maintenance
	// (rename, reorder, Add Existing, moving into a group) leave the edited source alone.
	for (const Entry &e : entries) {
		if (prefer && obs_weak_source_references_source(e.source, prefer))
			return OBSGetStrongRef(e.source);
	}
	return entries.isEmpty() ? OBSSource() : OBSGetStrongRef(entries.first().source);
}

obs_sceneitem_t *sp_source_model::topmostItemFor(obs_source_t *source)
{
	if (!source)
		return nullptr;
	for (obs_sceneitem_t *item : flattenCurrentScene()) {
		if (!obs_sceneitem_is_group(item) && obs_sceneitem_get_source(item) == source)
			return item;
	}
	return nullptr;
}

void sp_source_model::centerAndFit(obs_sceneitem_t *item)
{
	obs_source_t *source = item ? obs_sceneitem_get_source(item) : nullptr;
	if (!source)
		return;

	obs_video_info videoInfo = {};
	if (!obs_get_video_info(&videoInfo) || !videoInfo.base_width || !videoInfo.base_height)
		return;

	const uint32_t sourceWidth = obs_source_get_width(source);
	const uint32_t sourceHeight = obs_source_get_height(source);
	if (!sourceWidth || !sourceHeight)
		return;

	obs_transform_info info = {};
	info.alignment = OBS_ALIGN_CENTER;
	info.bounds_type = OBS_BOUNDS_NONE;
	vec2_set(&info.pos, static_cast<float>(videoInfo.base_width) * 0.5f, static_cast<float>(videoInfo.base_height) * 0.5f);

	const float scale = std::min({1.0f, static_cast<float>(videoInfo.base_width) / sourceWidth, static_cast<float>(videoInfo.base_height) / sourceHeight});
	vec2_set(&info.scale, scale, scale);

	obs_sceneitem_set_info2(item, &info);
}

void sp_source_model::selectInMainList(obs_source_t *source)
{
	const QVector<obs_sceneitem_t *> items = flattenCurrentScene();

	obs_sceneitem_t *target = nullptr;
	for (obs_sceneitem_t *item : items) {
		if (obs_sceneitem_get_source(item) == source) {
			target = item;
			break; // visual order: first hit is the topmost reference
		}
	}

	// A target inside a COLLAPSED group must not move the selection at
	// all. Returning before the deselect pass is what preserves whatever the user had
	// selected; deselecting first and then skipping the select would clear it instead.
	// "collapsed" is where OBS itself keeps the state (SourceTreeModel/SourceTreeItem).
	if (target) {
		OBSSourceAutoRelease sceneSource = currentSceneSource();
		if (obs_scene_t *scene = obs_scene_from_source(sceneSource)) {
			if (obs_sceneitem_t *group = obs_sceneitem_get_group(scene, target)) {
				// get_private_settings returns an incremented reference.
				OBSDataAutoRelease priv = obs_sceneitem_get_private_settings(group);
				if (obs_data_get_bool(priv, "collapsed"))
					return;
			}
		}
	}

	// Deselect-first so the result is an exclusive selection of the target.
	for (obs_sceneitem_t *item : items) {
		if (item != target && obs_sceneitem_selected(item))
			obs_sceneitem_select(item, false);
	}
	if (target && !obs_sceneitem_selected(target))
		obs_sceneitem_select(target, true);
}
