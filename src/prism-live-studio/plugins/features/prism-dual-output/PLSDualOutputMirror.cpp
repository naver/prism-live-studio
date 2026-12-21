/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSDualOutputMirror.h"
#include "PLSDualOutputManager.h"
#include "PLSDualOutputPreview.h"
#include "PLSDualOutputSourceTree.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

#include <obs.hpp>
#include <obs-frontend-api.h>
#include <graphics/math-defs.h>
#include <graphics/matrix4.h>
#include <graphics/vec2.h>
#include <graphics/vec3.h>
#include <liblog.h>
#include <libutils-api.h>

#include <qabstractitemmodel.h>
#include <qabstractitemview.h>
#include <qitemselectionmodel.h>
#include <qjsondocument.h>
#include <qmetaobject.h>
#include <qscopeguard.h>
#include <qaction.h>
#include <qthread.h>
#include <qtimer.h>
#include <qapplication.h>
#include <qevent.h>
#include <qguiapplication.h>
#include <qwidget.h>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {
constexpr const char *DUAL_OUTPUT_MODULE = "DualOutput";

bool isCtrlModifierOnly()
{
	if ((QGuiApplication::keyboardModifiers() & Qt::ControlModifier) == 0)
		return false;
#ifdef _WIN32
	if ((GetAsyncKeyState('Z') & 0x8000) || (GetAsyncKeyState('Y') & 0x8000))
		return false;
#endif
	return true;
}
// Private-settings keys carrying the horizontal->vertical pairing; persisted with the
// scene collection, so renaming them would orphan every existing shadow object.
constexpr const char *PRIV_KEY_H_SCENE_UUID = "prism_dual_output_h_scene_uuid";
constexpr const char *PRIV_KEY_ORIGIN_SCENE_UUID = "prism_dual_output_origin_scene_uuid";
// Public scene duplication only; independent of the Studio Program origin tag.
constexpr const char *PRIV_KEY_LAYOUT_ORIGIN_SCENE_UUID = "prism_dual_output_layout_origin_scene_uuid";
constexpr const char *PRIV_KEY_H_ITEM_ID = "prism_dual_output_h_item_id";
constexpr const char *PRIV_KEY_H_GROUP_FILTER_UUID = "prism_dual_output_h_group_filter_uuid";
constexpr const char *PRIV_KEY_VERTICAL_LAYOUT = "prism_dual_output_vertical_layout";
constexpr int VERTICAL_LAYOUT_VERSION = 1;
// Set while a mirror still carries a plugin-applied placeholder/default that a later
// pass may rewrite (R4 P2-3): the upgrades are gated on this explicit marker, never
// on shape-matching alone - a user transform that merely LOOKS like the default
// (e.g. vertical Fit To Screen, group Reset Transform) must stay untouched.
// Only read for items written by older builds: since decision 15.3 the default is
// size-independent and final on first application, so nothing new is ever marked.
constexpr const char *PRIV_KEY_PENDING_DEFAULT = "prism_dual_output_pending_default";
// Studio Mode never renders the regular per-scene shadows directly.  They remain
// mutable staging trees; program clones are separate item/group trees that share
// only the horizontal Program's leaf sources and can therefore remain stable while
// Preview is edited.
constexpr const char *PRIV_KEY_STUDIO_PROGRAM_CLONE = "prism_dual_output_studio_program_clone";

bool studioProgramClone(obs_source_t *source)
{
	OBSDataAutoRelease priv = obs_source_get_private_settings(source);
	return obs_data_get_bool(priv, PRIV_KEY_STUDIO_PROGRAM_CLONE);
}

void setStudioProgramClone(obs_source_t *source, const QString &horizontalSceneUuid)
{
	OBSDataAutoRelease priv = obs_source_get_private_settings(source);
	obs_data_set_bool(priv, PRIV_KEY_STUDIO_PROGRAM_CLONE, true);
	obs_data_set_string(priv, PRIV_KEY_H_SCENE_UUID, horizontalSceneUuid.toUtf8().constData());
}

QString sourceUuid(obs_source_t *source)
{
	return QString::fromUtf8(obs_source_get_uuid(source));
}

std::vector<OBSSource> snapshotFilters(obs_source_t *source)
{
	std::vector<OBSSource> filters;
	obs_source_enum_filters(source, [](obs_source_t *, obs_source_t *filter, void *param) { static_cast<std::vector<OBSSource> *>(param)->emplace_back(filter); }, &filters);
	return filters;
}

enum GroupFilterState { GroupFilterSettings = 1, GroupFilterName = 2, GroupFilterEnabled = 4, GroupFilterAll = 7 };

void syncGroupFilterState(obs_source_t *horizontal, obs_source_t *vertical, int state)
{
	if (state & GroupFilterSettings) {
		OBSDataAutoRelease settings = obs_source_get_settings(horizontal);
		OBSDataAutoRelease current = obs_source_get_settings(vertical);
		if (QJsonDocument::fromJson(obs_data_get_json(settings)) != QJsonDocument::fromJson(obs_data_get_json(current))) {
			// Clear user values too: obs_source_update alone merges removed keys back in.
			obs_source_reset_settings(vertical, settings);
		}
	}
	if ((state & GroupFilterName) && strcmp(obs_source_get_name(vertical), obs_source_get_name(horizontal)) != 0)
		obs_source_set_name(vertical, obs_source_get_name(horizontal));
	if ((state & GroupFilterEnabled) && obs_source_enabled(vertical) != obs_source_enabled(horizontal))
		obs_source_set_enabled(vertical, obs_source_enabled(horizontal));
}

// Group sources are independent on the two canvases. Keep filter instances paired
// by source UUID so renames/reorders and unrelated structure edits do not restart them.
void syncGroupFilterChain(obs_source_t *horizontalGroup, obs_source_t *verticalGroup, bool syncState = true)
{
	if (!horizontalGroup || !verticalGroup || horizontalGroup == verticalGroup)
		return;
	const auto horizontalFilters = snapshotFilters(horizontalGroup);
	QHash<QString, OBSSource> paired;
	QSet<QString> live;
	for (const auto &filter : horizontalFilters)
		live.insert(sourceUuid(filter));
	for (const auto &filter : snapshotFilters(verticalGroup)) {
		OBSDataAutoRelease priv = obs_source_get_private_settings(filter);
		const QString uuid = QString::fromUtf8(obs_data_get_string(priv, PRIV_KEY_H_GROUP_FILTER_UUID));
		if (!live.contains(uuid) || paired.contains(uuid)) {
			obs_source_filter_remove(verticalGroup, filter);
			continue;
		}
		paired.insert(uuid, filter);
	}

	std::vector<OBSSource> ordered;
	for (const auto &horizontal : horizontalFilters) {
		const QString uuid = sourceUuid(horizontal);
		OBSSource vertical = paired.value(uuid);
		if (vertical && strcmp(obs_source_get_id(vertical), obs_source_get_id(horizontal)) != 0) {
			obs_source_filter_remove(verticalGroup, vertical);
			vertical = nullptr;
		}
		if (!vertical) {
			// A do-not-duplicate filter returns the original object. Attaching that
			// object to a second group would change its parent and damage the original.
			OBSSourceAutoRelease copy = obs_source_duplicate(horizontal, obs_source_get_name(horizontal), true);
			if (!copy || copy == horizontal.Get()) {
				PLS_WARN(DUAL_OUTPUT_MODULE, "could not independently mirror group filter '%s'", obs_source_get_name(horizontal));
				continue;
			}
			OBSDataAutoRelease priv = obs_source_get_private_settings(copy);
			obs_data_set_string(priv, PRIV_KEY_H_GROUP_FILTER_UUID, uuid.toUtf8().constData());
			obs_source_set_enabled(copy, obs_source_enabled(horizontal));
			obs_source_filter_add(verticalGroup, copy);
			if (obs_filter_get_parent(copy) != verticalGroup) {
				PLS_WARN(DUAL_OUTPUT_MODULE, "could not attach mirrored group filter '%s'", obs_source_get_name(horizontal));
				continue;
			}
			vertical = copy.Get();
		} else if (syncState) {
			syncGroupFilterState(horizontal, vertical, GroupFilterAll);
		}
		ordered.emplace_back(vertical);
	}
	for (size_t i = 0; i < ordered.size(); ++i) {
		// obs_source_enum_filters enumerates in reverse internal-index order.
		const size_t index = ordered.size() - 1 - i;
		if (obs_source_filter_get_index(verticalGroup, ordered[i]) != int(index))
			obs_source_filter_set_index(verticalGroup, ordered[i], index);
	}
}

QString shadowPairedUuid(obs_source_t *shadowSceneSource)
{
	OBSDataAutoRelease priv = obs_source_get_private_settings(shadowSceneSource);
	return QString::fromUtf8(obs_data_get_string(priv, PRIV_KEY_H_SCENE_UUID));
}

int64_t mirroredItemPairedId(obs_sceneitem_t *item)
{
	OBSDataAutoRelease priv = obs_sceneitem_get_private_settings(item);
	return obs_data_get_int(priv, PRIV_KEY_H_ITEM_ID);
}

void setMirroredItemPairedId(obs_sceneitem_t *item, int64_t hItemId)
{
	OBSDataAutoRelease priv = obs_sceneitem_get_private_settings(item);
	obs_data_set_int(priv, PRIV_KEY_H_ITEM_ID, hItemId);
}

bool pendingDefaultFlag(obs_sceneitem_t *item)
{
	OBSDataAutoRelease priv = obs_sceneitem_get_private_settings(item);
	return obs_data_get_bool(priv, PRIV_KEY_PENDING_DEFAULT);
}

void setPendingDefaultFlag(obs_sceneitem_t *item, bool pending)
{
	OBSDataAutoRelease priv = obs_sceneitem_get_private_settings(item);
	if (pending)
		obs_data_set_bool(priv, PRIV_KEY_PENDING_DEFAULT, true);
	else
		obs_data_erase(priv, PRIV_KEY_PENDING_DEFAULT);
}

std::vector<OBSSource> collectCanvasScenes(obs_canvas_t *canvas)
{
	std::vector<OBSSource> scenes;
	obs_canvas_enum_scenes(
		canvas,
		[](void *param, obs_source_t *source) {
			static_cast<std::vector<OBSSource> *>(param)->emplace_back(source);
			return true;
		},
		&scenes);
	return scenes;
}

// Snapshot of one horizontal item (or group child). Only cheap reads happen inside the
// enum lock; the source is kept via strong ref for use after the enum returns.
struct ItemSnapshot {
	int64_t id = 0;
	OBSSource source;
	bool isGroup = false;
	QString groupName;
	bool visible = true;
	bool locked = false;
	bool selected = false;
	obs_transform_info info = {};
	obs_sceneitem_crop crop = {}; // crop travels with the transform everywhere it is carried
	// Scene-item properties that do NOT ride with the shared source (old PRISM
	// mirrors them): copied onto a NEW mirror only, so vertical-side edits survive.
	enum obs_scale_type scaleFilter = OBS_SCALE_DISABLE;
	enum obs_blending_method blendingMethod = OBS_BLEND_METHOD_DEFAULT;
	enum obs_blending_type blendingMode = OBS_BLEND_NORMAL;
	std::vector<ItemSnapshot> children; // filled for groups only
};

void applySnapshotItemProperties(obs_sceneitem_t *vItem, const ItemSnapshot &snap)
{
	obs_sceneitem_set_scale_filter(vItem, snap.scaleFilter);
	obs_sceneitem_set_blending_method(vItem, snap.blendingMethod);
	obs_sceneitem_set_blending_mode(vItem, snap.blendingMode);
}

ItemSnapshot snapshotItem(obs_sceneitem_t *item)
{
	ItemSnapshot snap;
	snap.id = obs_sceneitem_get_id(item);
	snap.source = OBSSource(obs_sceneitem_get_source(item));
	snap.isGroup = obs_sceneitem_is_group(item);
	if (snap.isGroup)
		snap.groupName = QString::fromUtf8(obs_source_get_name(obs_sceneitem_get_source(item)));
	snap.visible = obs_sceneitem_visible(item);
	snap.locked = obs_sceneitem_locked(item);
	snap.selected = obs_sceneitem_selected(item);
	obs_sceneitem_get_info2(item, &snap.info);
	obs_sceneitem_get_crop(item, &snap.crop);
	snap.scaleFilter = obs_sceneitem_get_scale_filter(item);
	snap.blendingMethod = obs_sceneitem_get_blending_method(item);
	snap.blendingMode = obs_sceneitem_get_blending_mode(item);
	return snap;
}

std::vector<ItemSnapshot> snapshotSceneItems(obs_scene_t *scene)
{
	std::vector<ItemSnapshot> items;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			static_cast<std::vector<ItemSnapshot> *>(param)->push_back(snapshotItem(item));
			return true;
		},
		&items);
	return items;
}

std::vector<ItemSnapshot> snapshotHorizontalScene(obs_scene_t *hScene)
{
	auto items = snapshotSceneItems(hScene);
	for (auto &snap : items) {
		if (!snap.isGroup)
			continue;
		obs_scene_t *groupScene = obs_group_from_source(snap.source);
		if (groupScene)
			snap.children = snapshotSceneItems(groupScene);
	}
	return items;
}

void copyMirroredItemState(obs_sceneitem_t *source, obs_sceneitem_t *destination)
{
	obs_transform_info info = {};
	obs_sceneitem_crop crop = {};
	obs_sceneitem_get_info2(source, &info);
	obs_sceneitem_get_crop(source, &crop);
	obs_sceneitem_set_info2(destination, &info);
	obs_sceneitem_set_crop(destination, &crop);
	obs_sceneitem_set_scale_filter(destination, obs_sceneitem_get_scale_filter(source));
	obs_sceneitem_set_blending_method(destination, obs_sceneitem_get_blending_method(source));
	obs_sceneitem_set_blending_mode(destination, obs_sceneitem_get_blending_mode(source));
	obs_sceneitem_set_visible(destination, obs_sceneitem_visible(source));
	obs_sceneitem_set_locked(destination, obs_sceneitem_locked(source));
	obs_sceneitem_select(destination, obs_sceneitem_selected(source));
	setMirroredItemPairedId(destination, mirroredItemPairedId(source));
}

std::vector<int64_t> snapshotSceneItemIds(obs_scene_t *scene)
{
	std::vector<int64_t> itemIds;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			static_cast<std::vector<int64_t> *>(param)->push_back(obs_sceneitem_get_id(item));
			return true;
		},
		&itemIds);
	return itemIds;
}

obs_sceneitem_t *addStudioProgramItem(obs_scene_t *destination, obs_sceneitem_t *layout, obs_source_t *source, bool visible, bool locked)
{
	// Private Program sources are indexed by UUID too. Never let the loader fall
	// back to a same-named Preview source if the intended source is unavailable.
	OBSSourceAutoRelease resolved = obs_get_source_by_uuid(obs_source_get_uuid(source));
	if (resolved != source)
		return nullptr;
	OBSDataArrayAutoRelease saved = obs_data_array_create();
	obs_sceneitem_save(layout, saved);
	for (size_t i = 0; i < obs_data_array_count(saved); ++i) {
		OBSDataAutoRelease data = obs_data_array_item(saved, i);
		if (obs_data_get_bool(data, "group_item_backup"))
			continue;
		const int64_t id = obs_sceneitem_get_id(layout);
		if (obs_scene_find_sceneitem_by_id(destination, id))
			return nullptr;
		obs_data_set_string(data, "source_uuid", obs_source_get_uuid(source));
		obs_data_set_string(data, "name", obs_source_get_name(source));
		obs_data_set_bool(data, "visible", visible);
		obs_data_set_bool(data, "locked", locked);
		// Preserve the previous clone behavior: item transitions were not copied.
		obs_data_erase(data, "show_transition");
		obs_data_erase(data, "hide_transition");
		OBSDataArrayAutoRelease items = obs_data_array_create();
		obs_data_array_push_back(items, data);
		// The load path synchronously initializes visibility and active refs, unlike
		// set_visible(false), which queues a hide for audio items.
		obs_sceneitems_add(destination, items);
		obs_sceneitem_t *copy = obs_scene_find_sceneitem_by_id(destination, id);
		if (!copy || obs_sceneitem_get_source(copy) != source)
			return nullptr;
		setMirroredItemPairedId(copy, mirroredItemPairedId(layout));
		obs_sceneitem_select(copy, obs_sceneitem_selected(layout));
		return copy;
	}
	return nullptr;
}

obs_scene_t *cloneStudioProgramScene(obs_scene_t *source, obs_scene_t *preview, obs_scene_t *program, obs_canvas_t *canvas, QHash<QString, obs_scene_t *> &clones, bool useProgramVisibility = false);

bool cloneStudioProgramItems(obs_scene_t *source, obs_scene_t *preview, obs_scene_t *program, obs_scene_t *destination, obs_canvas_t *canvas, QHash<QString, obs_scene_t *> &clones,
			     bool ancestorsVisible = true, bool useProgramVisibility = false)
{
	const std::vector<int64_t> sourceItemIds = snapshotSceneItemIds(source);
	const std::vector<int64_t> previewItemIds = snapshotSceneItemIds(preview);
	const std::vector<int64_t> programItemIds = snapshotSceneItemIds(program);
	if (previewItemIds.size() != programItemIds.size()) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "Studio Program clone rejected: Preview has %d items but Program has %d", int(previewItemIds.size()), int(programItemIds.size()));
		return false;
	}

	for (const int64_t sourceItemId : sourceItemIds) {
		obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(source, sourceItemId);
		if (!item)
			return false;
		const int64_t previewItemId = mirroredItemPairedId(item);
		auto previewIt = std::find(previewItemIds.begin(), previewItemIds.end(), previewItemId);
		if (previewIt == previewItemIds.end()) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "Studio Program clone rejected: staging item %lld has no Preview counterpart", long long(sourceItemId));
			return false;
		}
		const size_t programIndex = size_t(std::distance(previewItemIds.begin(), previewIt));
		obs_sceneitem_t *previewItem = obs_scene_find_sceneitem_by_id(preview, previewItemId);
		obs_sceneitem_t *programItem = obs_scene_find_sceneitem_by_id(program, programItemIds[programIndex]);
		if (!previewItem || !programItem)
			return false;
		obs_source_t *itemSource = obs_sceneitem_get_source(item);
		obs_source_t *previewItemSource = obs_sceneitem_get_source(previewItem);
		obs_source_t *programItemSource = obs_sceneitem_get_source(programItem);
		if (!itemSource || !previewItemSource || !programItemSource || obs_sceneitem_is_group(item) != obs_sceneitem_is_group(previewItem) ||
		    obs_sceneitem_is_group(previewItem) != obs_sceneitem_is_group(programItem) ||
		    strcmp(obs_source_get_id(previewItemSource), obs_source_get_id(programItemSource)) != 0) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "Studio Program clone rejected: Preview and Program counterpart for staging item %lld do not have matching structure",
				 long long(sourceItemId));
			return false;
		}
		// A group hide only changes the group's item state in libobs. Its children
		// keep their own visible/showing state, so an audio child would otherwise
		// remain in Audio Mixer even though the group renders black. Carry the
		// effective Preview visibility down while building the Program clone.
		// Fade-to-Black restores an older Program snapshot. Shared source identity
		// does not make its scene-item visibility equal to the edited Preview's.
		obs_sceneitem_t *visibilityOwner = !useProgramVisibility && (obs_sceneitem_is_group(item) || previewItemSource == programItemSource) ? previewItem : programItem;
		const bool copyVisible = ancestorsVisible && obs_sceneitem_visible(visibilityOwner);

		obs_sceneitem_t *copy = nullptr;
		if (obs_sceneitem_is_group(item)) {
			copy = obs_scene_add_group(destination, obs_source_get_name(itemSource));
			if (copy) {
				// Retain the new, empty group while replacing its default-visible item.
				OBSSource groupSource(obs_sceneitem_get_source(copy));
				obs_sceneitem_remove(copy);
				copy = addStudioProgramItem(destination, item, groupSource, copyVisible, obs_sceneitem_locked(programItem));
			}
			if (copy) {
				obs_scene_t *sourceGroup = obs_sceneitem_group_get_scene(item);
				obs_scene_t *previewGroup = obs_sceneitem_group_get_scene(previewItem);
				obs_scene_t *programGroup = obs_sceneitem_group_get_scene(programItem);
				obs_scene_t *copyGroup = obs_sceneitem_group_get_scene(copy);
				if (!sourceGroup || !previewGroup || !programGroup || !copyGroup) {
					PLS_WARN(DUAL_OUTPUT_MODULE, "Studio Program clone rejected: group item %lld has no scene", long long(sourceItemId));
					return false;
				}
				obs_source_copy_filters(obs_sceneitem_get_source(copy), programItemSource);
				if (!cloneStudioProgramItems(sourceGroup, previewGroup, programGroup, copyGroup, canvas, clones, copyVisible, useProgramVisibility))
					return false;
			}
		} else {
			obs_source_t *sourceToEmbed = programItemSource;
			if (!shadowPairedUuid(itemSource).isEmpty()) {
				obs_scene_t *nestedSource = obs_scene_from_source(itemSource);
				obs_scene_t *nestedPreview = obs_scene_from_source(previewItemSource);
				obs_scene_t *nestedProgram = obs_scene_from_source(programItemSource);
				obs_scene_t *nested = nestedSource && nestedPreview && nestedProgram
							      ? cloneStudioProgramScene(nestedSource, nestedPreview, nestedProgram, canvas, clones, useProgramVisibility)
							      : nullptr;
				if (!nested) {
					PLS_WARN(DUAL_OUTPUT_MODULE, "Studio Program clone rejected: nested scene item %lld has no Program counterpart", long long(sourceItemId));
					return false;
				}
				sourceToEmbed = obs_scene_get_source(nested);
			}
			copy = addStudioProgramItem(destination, item, sourceToEmbed, copyVisible, obs_sceneitem_locked(programItem));
		}
		if (!copy) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "Studio Program clone rejected: could not add item %lld", long long(sourceItemId));
			return false;
		}
		// Layout remains vertical-only, but show/hide and lock are Program composition.
		// Staging intentionally does not receive Preview item-state changes until
		// Transition, so copying either state from it would keep the old Program state
		// on air.
		// libobs never duplicates sources inside a group, and nested
		// scenes are shared references - Preview and Program then hold the SAME source
		// object. A source hidden in Preview kept its showing ref through that shared
		// instance: the old Program item and the vertical clone both kept showing it,
		// so the media audio kept playing and the Audio Mixer kept the entry even after
		// Transition retired the old Program. For shared sources and group items the
		// new clone takes the Preview composition, so the change reaches the air
		// exactly at Transition. Privately duplicated top-level sources keep the old
		// on-air state until Transition, as before.
		obs_sceneitem_set_visible(copy, copyVisible);
		obs_sceneitem_set_locked(copy, obs_sceneitem_locked(programItem));
	}
	return true;
}

obs_scene_t *cloneStudioProgramScene(obs_scene_t *source, obs_scene_t *preview, obs_scene_t *program, obs_canvas_t *canvas, QHash<QString, obs_scene_t *> &clones, bool useProgramVisibility)
{
	if (!source || !preview || !program || !canvas)
		return nullptr;
	obs_source_t *sourceScene = obs_scene_get_source(source);
	obs_source_t *programScene = obs_scene_get_source(program);
	const QString sourceUuidValue = sourceUuid(sourceScene);
	const QString cloneKey = sourceUuidValue + QLatin1Char(':') + sourceUuid(programScene);
	if (auto it = clones.constFind(cloneKey); it != clones.constEnd())
		return it.value();

	const QString pairedUuid = shadowPairedUuid(sourceScene);
	obs_scene_t *copy = obs_canvas_scene_create(canvas, qUtf8Printable(QStringLiteral("__studio_program_%1").arg(sourceUuidValue)));
	if (!copy)
		return nullptr;
	clones.insert(cloneKey, copy);
	setStudioProgramClone(obs_scene_get_source(copy), pairedUuid);
	obs_source_copy_filters(obs_scene_get_source(copy), programScene);
	if (!cloneStudioProgramItems(source, preview, program, copy, canvas, clones, true, useProgramVisibility)) {
		clones.remove(cloneKey);
		obs_canvas_scene_remove(copy);
		obs_scene_release(copy);
		return nullptr;
	}
	// obs_canvas_scene_create returns the caller's source ref. The canvas and every
	// cloned parent item retain their own refs, so release ours before handing back the
	// borrowed scene pointer used only during this construction pass.
	obs_scene_release(copy);
	return copy;
}

// Raw (unpaired) view of the shadow scene used for diffing.
struct ShadowItem {
	obs_sceneitem_t *item = nullptr; // borrowed; valid while the shadow scene ref is held
	int64_t pairedId = 0;
	bool isGroup = false;
};

std::vector<ShadowItem> collectShadowItems(obs_scene_t *scene)
{
	std::vector<int64_t> ids;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			static_cast<std::vector<int64_t> *>(param)->push_back(obs_sceneitem_get_id(item));
			return true;
		},
		&ids);

	std::vector<ShadowItem> result;
	for (int64_t id : ids) {
		obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
		if (!item)
			continue;
		result.push_back({item, mirroredItemPairedId(item), obs_sceneitem_is_group(item)});
	}
	return result;
}

void syncStudioPreviewVisibilityTree(obs_scene_t *preview, obs_scene_t *staging, bool ancestorsVisible = true)
{
	for (const auto &previewItem : snapshotSceneItems(preview)) {
		obs_sceneitem_t *stagingItem = nullptr;
		for (const auto &candidate : collectShadowItems(staging)) {
			if (candidate.pairedId == previewItem.id && candidate.isGroup == previewItem.isGroup) {
				stagingItem = candidate.item;
				break;
			}
		}
		if (!stagingItem) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "Studio Mode could not synchronize staging visibility for Preview item %lld", long long(previewItem.id));
			continue;
		}

		// Match the Program clone's effective visibility. Copying a child's own
		// visible flag would reactivate it under a hidden group on every Transition.
		const bool effectiveVisible = ancestorsVisible && previewItem.visible;
		if (previewItem.isGroup) {
			obs_scene_t *previewGroup = obs_group_from_source(previewItem.source);
			obs_scene_t *stagingGroup = obs_sceneitem_group_get_scene(stagingItem);
			if (!previewGroup || !stagingGroup) {
				PLS_WARN(DUAL_OUTPUT_MODULE, "Studio Mode could not synchronize visibility for Preview group %lld", long long(previewItem.id));
			} else {
				// Update children first so showing a group cannot briefly reactivate a child
				// that Preview has already hidden.
				syncStudioPreviewVisibilityTree(previewGroup, stagingGroup, effectiveVisible);
			}
		}

		if (obs_sceneitem_visible(stagingItem) != effectiveVisible)
			obs_sceneitem_set_visible(stagingItem, effectiveVisible);
	}
}

bool hasInvalidShadowTransform(obs_sceneitem_t *item)
{
	obs_transform_info info = {};
	obs_sceneitem_get_info2(item, &info);
	return !std::isfinite(info.pos.x) || !std::isfinite(info.pos.y) || !std::isfinite(info.scale.x) || !std::isfinite(info.scale.y) ||
	       !std::isfinite(info.rot) || !std::isfinite(info.bounds.x) || !std::isfinite(info.bounds.y);
}

int removeInvalidShadowItems(obs_scene_t *scene)
{
	if (!scene)
		return 0;

	int removed = 0;
	for (const auto &item : collectShadowItems(scene)) {
		if (obs_scene_t *group = obs_sceneitem_group_get_scene(item.item))
			removed += removeInvalidShadowItems(group);
		if (!item.isGroup && hasInvalidShadowTransform(item.item)) {
			obs_sceneitem_remove(item.item);
			removed++;
		}
	}
	return removed;
}

QString transformKeyTop(int64_t id)
{
	return QStringLiteral("T:%1").arg(id);
}
QString transformKeyGroup(int64_t id)
{
	return QStringLiteral("G:%1").arg(id);
}
QString transformKeyChild(int64_t groupId, int64_t childId)
{
	return QStringLiteral("C:%1:%2").arg(groupId).arg(childId);
}

// Full identity of a removed mirror for the tombstone ledger (R4 P1-6): horizontal
// scene, containing group (-1 = top level), item id and source uuid together. Undo
// restores keep all four (obs-scene.c reloads the saved item id), a plain re-add of
// the same source gets a fresh id and misses.
QString tombstoneKey(const QString &hSceneUuid, int64_t groupId, int64_t itemId, const QString &srcUuid)
{
	return QStringLiteral("%1|%2|%3|%4").arg(hSceneUuid).arg(groupId).arg(itemId).arg(srcUuid);
}

// Scales a transform by a (possibly rotated) base matrix the way the frontend/libobs
// group math does: position through the matrix, scale via the transformed axis
// lengths (sign preserved). Shared by the fold/unfold pair below.
void transformThroughMatrix(obs_transform_info &info, const matrix4 &base)
{
	vec3 pos;
	vec3_set(&pos, info.pos.x, info.pos.y, 0.0f);
	vec3_transform(&pos, &pos, &base);
	vec2_set(&info.pos, pos.x, pos.y);

	matrix4 noTranslate = base;
	vec4_set(&noTranslate.t, 0.0f, 0.0f, 0.0f, 1.0f);
	matrix4 mat;
	vec4_set(&mat.x, info.scale.x, 0.0f, 0.0f, 0.0f);
	vec4_set(&mat.y, 0.0f, info.scale.y, 0.0f, 0.0f);
	vec4_set(&mat.z, 0.0f, 0.0f, 1.0f, 0.0f);
	vec4_set(&mat.t, 0.0f, 0.0f, 0.0f, 1.0f);
	matrix4_mul(&mat, &mat, &noTranslate);
	info.scale.x = vec4_len(&mat.x) * (info.scale.x >= 0.0f ? 1.0f : -1.0f);
	info.scale.y = vec4_len(&mat.y) * (info.scale.y >= 0.0f ? 1.0f : -1.0f);
}

// Folds a vertical group's transform into a child transform (group-local -> canvas
// space) - upstream parity with get_ungrouped_transform (obs-scene.c:3317): the
// group's DRAW transform carries bounds-typed scaling too, so every group shape
// folds (the old plain-scale-only version could not).
void foldFromGroup(obs_sceneitem_t *vGroupItem, obs_transform_info &info)
{
	matrix4 groupTransform;
	obs_sceneitem_get_draw_transform(vGroupItem, &groupTransform);
	transformThroughMatrix(info, groupTransform);
	obs_transform_info group;
	obs_sceneitem_get_info2(vGroupItem, &group);
	info.rot += group.rot;
}

// Inverse mapping (canvas space -> group-local) - upstream parity with
// apply_group_transform (obs-scene.c:3371). False when the group matrix is not
// invertible (degenerate scale); callers fall back to the default composition.
bool unfoldIntoGroup(obs_sceneitem_t *vGroupItem, obs_transform_info &info)
{
	matrix4 groupTransform, inverse;
	obs_sceneitem_get_draw_transform(vGroupItem, &groupTransform);
	if (!matrix4_inv(&inverse, &groupTransform))
		return false;
	transformThroughMatrix(info, inverse);
	obs_transform_info group;
	obs_sceneitem_get_info2(vGroupItem, &group);
	info.rot -= group.rot;
	return true;
}

// Save/restore guard: while the mirror mutates items itself, signal echoes from THE
// MUTATING THREAD are dropped by the trampolines (libobs item signals fire
// synchronously on the caller). Owning-thread scoping keeps legitimate concurrent
// mutations from other threads (e.g. obs-websocket) flowing during the window.
struct ApplyingGuard {
	std::atomic<void *> &flag;
	void *previous;
	explicit ApplyingGuard(std::atomic<void *> &f) : flag(f), previous(f.load()) { flag.store(QThread::currentThreadId()); }
	~ApplyingGuard() { flag.store(previous); }
};

// Finds the group ITEM of a scene whose group source has the given uuid.
obs_sceneitem_t *findGroupItemBySourceUuid(obs_scene_t *scene, const QString &groupSourceUuid)
{
	struct Ctx {
		const QString &uuid;
		obs_sceneitem_t *found = nullptr;
	} ctx{groupSourceUuid};
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			auto ctx = static_cast<Ctx *>(param);
			if (obs_sceneitem_is_group(item) && sourceUuid(obs_sceneitem_get_source(item)) == ctx->uuid) {
				ctx->found = item;
				return false;
			}
			return true;
		},
		&ctx);
	return ctx.found;
}
}

PLSDualOutputMirror *PLSDualOutputMirror::instance()
{
	static PLSDualOutputMirror s_instance;
	return &s_instance;
}

void PLSDualOutputMirror::start(obs_canvas_t *canvas)
{
	if (m_active)
		return;

	if (!m_canvas)
		m_canvas = obs_canvas_get_ref(canvas);
	if (!m_canvas) {
		PLS_ERROR(DUAL_OUTPUT_MODULE, "mirror start failed: canvas unavailable");
		return;
	}
	m_active = true;
	m_syncActive = true;
	// Reconcile below supersedes queued background diffs, including callbacks that
	// must not run against a newly created Studio Mode Program composition.
	m_generation++;
	m_pendingStructureScenes.clear();
	m_pendingGroupFilters.clear();
	// The Studio Mode event may have arrived before a persisted Dual Output state is
	// restored. Build the normal shadows first, then create the isolated Program clone.
	// Program clones are runtime-only. A project save made while Studio Mode was open
	// can restore them with the canvas, so discard those stale snapshots before they
	// can be mistaken for normal per-scene shadows.
	clearStudioProgramClones();
	const bool studioModeAtStart = obs_frontend_preview_program_mode_active();
	m_studioMode = false;

	signal_handler_t *global = obs_get_signal_handler();
	signal_handler_connect(global, "source_create", onSourceCreate, this);
	signal_handler_connect(global, "source_remove", onSourceRemove, this);
	signal_handler_connect(global, "source_rename", onSourceRename, this);

	reconcile();
	signal_handler_connect(global, "channel_change", onMainChannelChange, this);
	hookMainTransition();
	hookClipboardActions();
	if (studioModeAtStart)
		setStudioModeActive(true);
	PLS_INFO(DUAL_OUTPUT_MODULE, "mirror started");
}

void PLSDualOutputMirror::startBackgroundSync(obs_canvas_t *canvas)
{
	if (m_syncActive || !canvas)
		return;
	m_canvas = obs_canvas_get_ref(canvas);
	if (!m_canvas)
		return;
	m_syncActive = true;
	m_studioMode = false;
	clearStudioProgramClones();
	obs_canvas_set_channel(m_canvas, 0, nullptr);
	signal_handler_t *global = obs_get_signal_handler();
	signal_handler_connect(global, "source_create", onSourceCreate, this);
	signal_handler_connect(global, "source_remove", onSourceRemove, this);
	signal_handler_connect(global, "source_rename", onSourceRename, this);
	reconcile();
	PLS_INFO(DUAL_OUTPUT_MODULE, "background structure sync started (render channel unbound)");
}

void PLSDualOutputMirror::setStudioModeActive(bool active)
{
	if (m_studioMode == active)
		return;
	++m_listSelectionRevision;
	++m_highlightRevision;

	if (!m_active) {
		// start() reads the frontend state when display resumes. Background sync
		// must not adopt Studio Mode's independent Program composition rules.
		return;
	}

	stopAutomaticTransition();
	if (!active) {
		unhookStudioProgramTree();
		copyStudioProgramToStaging();
		obs_scene_t *programClone = findStudioProgramClone(m_studioProgramShadowUuid);
		const QString programSceneUuid = programClone ? shadowPairedUuid(obs_scene_get_source(programClone)) : QString();
		obs_scene_t *staging = programSceneUuid.isEmpty() ? nullptr : findShadowScene(programSceneUuid);
		if (staging) {
			ensureTransition();
			if (m_transition) {
				obs_transition_set(m_transition, obs_scene_get_source(staging));
				obs_canvas_set_channel(m_canvas, 0, m_transition);
			}
			m_boundShadowUuid = sourceUuid(obs_scene_get_source(staging));
			obs_scene_release(staging);
		}
		if (programClone)
			obs_scene_release(programClone);
		m_studioMode = false;
		clearStudioProgramClones();
		reconcile();
		return;
	}

	m_studioMode = true;
	// The frontend's current scene is the logical Program scene. With Duplicate Sources
	// active, its leaf sources differ from the private scene currently rendered by the
	// main transition, so use it only as the stable Preview/item mapping tree.
	OBSSourceAutoRelease logicalProgram = obs_frontend_get_current_scene();
	OBSSourceAutoRelease actualProgram = actualMainProgramSource();
	if (logicalProgram && actualProgram) {
		const QString programUuid = sourceUuid(logicalProgram);
		if (obs_scene_t *programClone = createStudioProgramClone(programUuid, logicalProgram, actualProgram)) {
			m_studioProgramShadowUuid = sourceUuid(obs_scene_get_source(programClone));
			ensureTransition();
			if (m_transition) {
				obs_transition_set(m_transition, obs_scene_get_source(programClone));
				obs_canvas_set_channel(m_canvas, 0, m_transition);
			}
			m_boundShadowUuid = m_studioProgramShadowUuid;
			hookStudioProgramTree(actualProgram);
		} else {
			PLS_ERROR(DUAL_OUTPUT_MODULE, "Studio Mode could not create the initial vertical Program clone");
		}
	}
	onPreviewSceneChanged();
}

void PLSDualOutputMirror::stop(StopReason reason, obs_canvas_t *inactiveCanvas)
{
	if (!m_canvas) {
		if (reason != StopReason::Teardown || !inactiveCanvas)
			return;
		m_canvas = obs_canvas_get_ref(inactiveCanvas);
		if (!m_canvas)
			return;
	}
	obs_video_info canvasInfo{};
	const bool canvasInitialized = obs_canvas_get_video_info(m_canvas, &canvasInfo) && canvasInfo.base_width && canvasInfo.base_height;
	const bool canPersistLayouts = (m_active || m_syncActive) && canvasInitialized;
	m_active = false;
	m_syncActive = false;
	m_generation++;
	m_mixerRefreshQueued = false;
	m_pendingStructureScenes.clear();
	m_pendingGroupFilters.clear();

	signal_handler_t *global = obs_get_signal_handler();
	signal_handler_disconnect(global, "source_create", onSourceCreate, this);
	signal_handler_disconnect(global, "source_remove", onSourceRemove, this);
	signal_handler_disconnect(global, "source_rename", onSourceRename, this);
	signal_handler_disconnect(global, "channel_change", onMainChannelChange, this);
	unhookStudioProgramTree();

	const auto hooked = m_hookedScenes;
	for (const auto &uuid : hooked)
		detachSceneSignals(uuid);
	const auto hookedShadows = m_hookedShadows;
	for (const auto &uuid : hookedShadows)
		detachShadowSignals(uuid);
	m_hookedScenes.clear();
	m_groupToScene.clear();
	m_hookedFilters.clear();
	m_hookedGroupFilters.clear();
	m_hookedShadows.clear();
	m_shadowGroupToScene.clear();
	unhookClipboardActions();
	m_copiedLayouts.clear();
	// Tombstones back "undo a scene/item removal restores its vertical layout". A user
	// soft-off keeps every shadow scene and vertical transform alive AND leaves the
	// frontend undo stack intact, so dropping them here would silently break the
	// documented promise (delete a scene -> toggle off -> undo -> toggle on). Only a
	// teardown (collection switch / exit / unload) invalidates the undo history itself.
	if (reason == StopReason::Teardown)
		m_tombstones.clear();
	m_pasteWindowArmed = false;
	m_manualTransitionActive = false;
	++m_mainTransitionRevision;
	m_manualTransitionTargetUuid.clear();
	m_manualTransitionMainTarget = nullptr;

	unhookMainTransition();
	obs_canvas_set_channel(m_canvas, 0, nullptr);
	// The private transition owns its current/source-A/source-B shadow scene(s).
	// Release it before removing canvas scenes; otherwise its active target keeps a
	// shadow scene -- and the horizontal sources referenced by that scene -- alive
	// through the host's subsequent ClearSceneData() pass.
	releaseTransition();
	if (m_studioMode) {
		// Program clones are transient. Preserve a direct vertical Program edit in the
		// persistent shadow before this mirror releases its canvas resources.
		if (canPersistLayouts)
			copyStudioProgramToStaging();
		clearStudioProgramClones();
		m_studioMode = false;
	}
	m_boundShadowUuid.clear();
	if (reason == StopReason::Teardown && canPersistLayouts) {
		// SCENE_COLLECTION_CHANGING precedes the host's SaveProjectNow(). The shadow
		// scenes need to go away for the AudioMixer release order below, so transfer
		// their vertical-only state to the paired horizontal items before removing them.
		persistCollectionLayouts();
		// tear each shadow scene down individually (same per-scene path
		// removeShadowForScene takes) BEFORE releasing the canvas. Releasing the canvas
		// alone drops the shadow items' refs on every shared audio source in one
		// synchronous bulk, reordering each source's destruction ahead of the horizontal
		// teardown that AudioMixer observes - leaving a nulled, non-erased VolumeControl
		// entry behind for updateControlVisibility to crash on. Per-scene removal aligns
		// the shared ref release with the horizontal source lifecycle.
		//
		// Teardown ONLY (collection switch / exit / module unload): on a soft-off
		// (UserOff) the canvas stays alive and the shadow scenes must be LEFT IN PLACE,
		// otherwise the vertical item transforms are destroyed here and every vertical
		// source falls back to the default composition (top-left) on the next enable.
		// The soft-off promise (shadow scenes and their vertical layouts survive the
		// toggle) is exactly what lets the next resync carry the positions across.
		for (const auto &sceneSource : collectCanvasScenes(m_canvas)) {
			obs_scene_t *shadow = obs_scene_from_source(sceneSource);
			if (!shadow)
				continue;
			// A detached canvas scene can still be held temporarily by a frontend or
			// plugin reference. Empty it first so such a reference cannot keep the
			// outgoing collection's public sources alive through ClearSceneData().
			// Layouts were persisted above; shadow items are teardown-only state.
			for (const auto &shadowItem : collectShadowItems(shadow))
				obs_sceneitem_remove(shadowItem.item);
			obs_canvas_scene_remove(shadow);
			// `shadow` is borrowed from sceneSource. The OBSSource snapshot owns the
			// matching strong reference and releases it when this loop finishes.
			// Releasing shadow here would drop that snapshot ref a second time.
		}
	} else if (reason == StopReason::Teardown) {
		// Loaded shadows still contain valid relative transforms. Reading them in a
		// zero-sized canvas would overwrite those layouts before SaveProjectNow().
		// Leave them owned by the frontend for saving and its subsequent cleanup.
		PLS_INFO(DUAL_OUTPUT_MODULE, "preserving uninitialized canvas shadows without persisting absolute layouts");
	}
	obs_canvas_t *canvas = m_canvas;
	m_canvas = nullptr;
	if (reason == StopReason::UserOff && canvasInitialized) {
		startBackgroundSync(canvas);
		const int generation = m_generation;
		pls_async_call_mt([this, generation]() { restoreSourceTreeSelection(generation, 0); });
	}
	obs_canvas_release(canvas);
	PLS_INFO(DUAL_OUTPUT_MODULE, "mirror stopped (reason=%s, %d removal tombstone(s) %s)", reason == StopReason::UserOff ? "user_off" : "teardown", int(m_tombstones.size()),
		 reason == StopReason::UserOff ? "kept for undo" : "dropped");
}

void PLSDualOutputMirror::onTransitionChanged()
{
	if (!m_active)
		return;
	// A selection change is distinct from a temporary channel override. Preserve
	// the rendered source (including black) when updating the transition type.
	unhookMainTransition();
	hookMainTransition();
	OBSSourceAutoRelease transition = OBSGetStrongRef(m_mainTransition);
	OBSSourceAutoRelease current = m_transition ? obs_transition_get_active_source(m_transition) : currentShadowSceneSource();
	if (m_transition)
		obs_canvas_set_channel(m_canvas, 0, nullptr);
	releaseTransition();
	ensureTransition(transition);
	if (m_transition) {
		obs_transition_set(m_transition, current);
		obs_canvas_set_channel(m_canvas, 0, m_transition);
	}
}

void PLSDualOutputMirror::hookSourceMediaSignals(obs_source_t *source)
{
	if (!source)
		return;
	signal_handler_t *sh = obs_source_get_signal_handler(source);
	signal_handler_connect(sh, "media_play", onMainMediaPlay, this);
	signal_handler_connect(sh, "media_pause", onMainMediaPause, this);
	signal_handler_connect(sh, "media_restart", onMainMediaRestart, this);
	signal_handler_connect(sh, "media_next", onMainMediaNext, this);
	signal_handler_connect(sh, "media_previous", onMainMediaPrevious, this);

	obs_source_enum_full_tree(
		source,
		[](obs_source_t *, obs_source_t *child, void *param) {
			auto self = static_cast<PLSDualOutputMirror *>(param);
			signal_handler_t *csh = obs_source_get_signal_handler(child);
			signal_handler_connect(csh, "media_play", onMainMediaPlay, self);
			signal_handler_connect(csh, "media_pause", onMainMediaPause, self);
			signal_handler_connect(csh, "media_restart", onMainMediaRestart, self);
			signal_handler_connect(csh, "media_next", onMainMediaNext, self);
			signal_handler_connect(csh, "media_previous", onMainMediaPrevious, self);
		},
		this);
}

void PLSDualOutputMirror::unhookSourceMediaSignals(obs_source_t *source)
{
	if (!source)
		return;
	signal_handler_t *sh = obs_source_get_signal_handler(source);
	signal_handler_disconnect(sh, "media_play", onMainMediaPlay, this);
	signal_handler_disconnect(sh, "media_pause", onMainMediaPause, this);
	signal_handler_disconnect(sh, "media_restart", onMainMediaRestart, this);
	signal_handler_disconnect(sh, "media_next", onMainMediaNext, this);
	signal_handler_disconnect(sh, "media_previous", onMainMediaPrevious, this);

	obs_source_enum_full_tree(
		source,
		[](obs_source_t *, obs_source_t *child, void *param) {
			auto self = static_cast<PLSDualOutputMirror *>(param);
			signal_handler_t *csh = obs_source_get_signal_handler(child);
			signal_handler_disconnect(csh, "media_play", onMainMediaPlay, self);
			signal_handler_disconnect(csh, "media_pause", onMainMediaPause, self);
			signal_handler_disconnect(csh, "media_restart", onMainMediaRestart, self);
			signal_handler_disconnect(csh, "media_next", onMainMediaNext, self);
			signal_handler_disconnect(csh, "media_previous", onMainMediaPrevious, self);
		},
		this);
}

void PLSDualOutputMirror::onMainChannelChange(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active || calldata_int(cd, "channel") != 0)
		return;
	// The global channel_change signal only describes the main canvas. It runs
	// before channel assignment, with the channel mutex held: use its source
	// directly and only reconnect signals here, never query or rebuild outputs.
	auto transition = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	self->unhookMainTransition();
	if (transition && obs_source_get_type(transition) == OBS_SOURCE_TYPE_TRANSITION)
		self->hookMainTransition(transition);
}

void PLSDualOutputMirror::hookMainTransition(obs_source_t *transition)
{
	OBSSourceAutoRelease frontendTransition;
	if (!transition) {
		frontendTransition = obs_get_output_source(0);
		transition = frontendTransition;
	}
	if (!transition || obs_source_get_type(transition) != OBS_SOURCE_TYPE_TRANSITION)
		return;
	signal_handler_t *sh = obs_source_get_signal_handler(transition);
	signal_handler_connect(sh, "transition_start", onMainTransitionStart, this);
	signal_handler_connect(sh, "transition_stop", onMainTransitionStop, this);
	signal_handler_connect(sh, "update", onMainTransitionUpdate, this);

	hookSourceMediaSignals(transition);

	m_mainTransition = OBSGetWeakRef(transition);
}

void PLSDualOutputMirror::unhookMainTransition()
{
	OBSSourceAutoRelease mainTransition = OBSGetStrongRef(m_mainTransition);
	if (mainTransition) {
		signal_handler_t *sh = obs_source_get_signal_handler(mainTransition);
		signal_handler_disconnect(sh, "transition_start", onMainTransitionStart, this);
		signal_handler_disconnect(sh, "transition_stop", onMainTransitionStop, this);
		signal_handler_disconnect(sh, "update", onMainTransitionUpdate, this);

		unhookSourceMediaSignals(mainTransition);
	}
	m_mainTransition = nullptr;
}

void PLSDualOutputMirror::rebuildVerticalTransitionFor(obs_source_t *mainTransition)
{
	if (!mainTransition)
		return;
	if (m_transition && strcmp(obs_source_get_id(m_transition), obs_source_get_id(mainTransition)) == 0) {
		OBSDataAutoRelease settings = obs_source_get_settings(mainTransition);
		if (settings)
			obs_source_update(m_transition, settings);
		return;
	}

	OBSSourceAutoRelease current = m_transition ? obs_transition_get_active_source(m_transition) : currentShadowSceneSource();
	if (m_transition) {
		obs_canvas_set_channel(m_canvas, 0, nullptr);
		releaseTransition();
	}
	ensureTransition(mainTransition);
	if (m_transition) {
		obs_transition_set(m_transition, current);
		obs_canvas_set_channel(m_canvas, 0, m_transition);
	}
}

void PLSDualOutputMirror::onMainTransitionUpdate(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	auto source = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!source)
		return;

	OBSWeakSource weak = OBSGetWeakRef(source);
	const int generation = self->m_generation.load();
	pls_async_call_mt([self, weak, generation]() {
		if (!self->m_active || generation != self->m_generation.load())
			return;
		OBSSource mainTransition = OBSGetStrongRef(weak);
		OBSSource currentTransition = OBSGetStrongRef(self->m_mainTransition);
		if (!mainTransition || mainTransition != currentTransition)
			return;
		self->hookSourceMediaSignals(mainTransition);
		if (self->m_transition) {
			OBSDataAutoRelease settings = obs_source_get_settings(mainTransition);
			if (settings)
				obs_source_update(self->m_transition, settings);
		}
	});
}

void PLSDualOutputMirror::onMainTransitionStart(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active)
		return;
	auto mainTransition = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!mainTransition)
		return;
	OBSSourceAutoRelease output = obs_get_output_source(0);
	if (mainTransition != output)
		return;
	OBSSourceAutoRelease previous = obs_transition_get_source(mainTransition, OBS_TRANSITION_SOURCE_A);
	OBSSourceAutoRelease destination = obs_transition_get_source(mainTransition, OBS_TRANSITION_SOURCE_B);
	OBSSource previousProgramSource(previous);
	OBSSource programSource(destination);
	OBSSource transition(mainTransition);
	const int generation = self->m_generation;
	auto startVerticalTransition = [self, transition, previousProgramSource, programSource, generation]() {
		if (!self->m_active || generation != self->m_generation)
			return;
		if (self->m_manualTransitionActive) {
			// The old stop callback may still be queued. The new horizontal A slot
			// preserves its result even when the same transition object is reused.
			OBSSource manualTarget = OBSGetStrongRef(self->m_manualTransitionMainTarget);
			if (self->m_transition && manualTarget && previousProgramSource == manualTarget)
				self->completeManualVerticalTransition();
			else
				self->cancelManualVerticalTransition();
		}
		++self->m_mainTransitionRevision;
		self->stopAutomaticTransition();
		self->hookSourceMediaSignals(transition);
		// Fixed-duration transitions retain their existing media lifecycle when the
		// type is unchanged. Ordinary overrides still need their settings copied.
		if (!self->m_transition || strcmp(obs_source_get_id(self->m_transition), obs_source_get_id(transition)) != 0 || !obs_transition_fixed(transition))
			self->rebuildVerticalTransitionFor(transition);
		if (!self->m_transition)
			return;
		const bool manual = self->m_studioMode && obs_frontend_get_tbar_position() > 0;
		if (!programSource) {
			// Null B is Fade to Black, not a missing scene. Persist portrait edits
			// before retiring the old Program after its fade-out has finished.
			self->copyStudioProgramToStaging();
			self->m_studioBlackActive = self->m_studioMode;
			self->invalidateStudioProgramPreparation();
			self->startAutomaticTransition(transition, nullptr);
			if (!self->m_studioProgramShadowUuid.isEmpty())
				self->m_retiredStudioProgramShadows.insert(self->m_studioProgramShadowUuid);
			self->m_studioProgramShadowUuid.clear();
			self->m_boundShadowUuid.clear();
			return;
		}
		const QString studioTargetUuid = self->studioTransitionTargetUuid(programSource);
		OBSSourceAutoRelease previewSource = obs_get_source_by_uuid(studioTargetUuid.toUtf8().constData());
		if (self->m_studioMode) {
			// Every exit from black follows the actual destination: a restored
			// snapshot for FTB, or a fresh destination for a normal Transition.
			self->m_studioProgramUsesActualVisibility = self->m_studioBlackActive;
			self->m_studioBlackActive = false;
			self->prepareStudioProgramForTransition(studioTargetUuid, previewSource, programSource);
		}
		self->startVerticalTransitionTo(studioTargetUuid, manual, transition);
		if (manual && self->m_manualTransitionActive)
			self->m_manualTransitionMainTarget = OBSGetWeakRef(programSource);
	};
	// Runs synchronously inside the main obs_transition_start call stack (UI thread for
	// every frontend-driven switch - hotkeys are rerouted, set_current_scene marshals) -
	// starting the vertical transition HERE is what keeps both canvases in lockstep;
	// the queued SCENE_CHANGED event arrives frames later and then no-ops because the
	// target is already bound. A third-party plugin calling obs_transition_start from
	// another thread loses the same-frame guarantee and goes through the queue instead.
	if (!pls_current_is_main_thread()) {
		pls_async_call_mt(startVerticalTransition);
		return;
	}
	startVerticalTransition();
}

void PLSDualOutputMirror::onMainTransitionStop(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active || !self->m_manualTransitionActive)
		return;
	// obs_transition_set_manual_time(..., 0.0f) emits transition_stop *before*
	// obs_transition_set clears the main transition's active state.  A natural
	// completion emits it after that state has been cleared.  This distinction is
	// needed because OBS resets the T-bar with signals blocked on release, so a
	// near-zero cancellation has no final TBAR_VALUE_CHANGED notification for us.
	auto mainTransition = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	const bool cancelled = mainTransition && obs_transition_is_active(mainTransition);
	const int generation = self->m_generation;
	const uint64_t revision = self->m_mainTransitionRevision;
	pls_async_call_mt([self, generation, revision, cancelled]() {
		if (!self->m_active || generation != self->m_generation || revision != self->m_mainTransitionRevision)
			return;
		if (self->m_manualTransitionActive) {
			if (cancelled)
				self->cancelManualVerticalTransition();
			else
				self->completeManualVerticalTransition();
		}
	});
}

QString PLSDualOutputMirror::studioTransitionTargetUuid(obs_source_t *destination) const
{
	if (!destination)
		return {};
	const QString transitionDestinationUuid = sourceUuid(destination);
	if (!m_studioMode || !obs_obj_is_private(destination))
		return transitionDestinationUuid;
	OBSDataAutoRelease sceneData = obs_source_get_private_settings(destination);
	const QString originalUuid = QString::fromUtf8(obs_data_get_string(sceneData, PRIV_KEY_ORIGIN_SCENE_UUID));
	if (!originalUuid.isEmpty())
		return originalUuid;

	// The plugin tags the public scene before OBS duplicates its private settings.
	// Normal frontend duplicates keep that tag through Fade to Black, so restoring them
	// never accidentally selects a Preview changed while the output was black.
	OBSSourceAutoRelease preview = obs_frontend_get_current_preview_scene();
	if (preview) {
		const QString previewUuid = sourceUuid(preview);
		if (!previewUuid.isEmpty())
			return previewUuid;
	}

	// A non-frontend caller can lack a current Preview scene.  Preserve the existing
	// strict prepared-target validation in startVerticalTransitionTo in that case.
	return transitionDestinationUuid;
}

void PLSDualOutputMirror::onMainMediaPlay(void *data, calldata_t *)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active || !self->m_transition)
		return;
	// Only drive the vertical transition: shadow canvas sources are the main canvas'
	// shared instances, so tree-wide forwarding would re-push media_* onto them (extra
	// OBSEvents/allocations on the graphics thread) with no playback benefit.
	obs_source_media_play_pause(self->m_transition, false);
}

void PLSDualOutputMirror::onMainMediaPause(void *data, calldata_t *)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active || !self->m_transition)
		return;
	// Only the vertical transition: shadow sources are shared main-canvas instances
	// (no per-shadow media to drive here, and no tree-wide re-push).
	obs_source_media_play_pause(self->m_transition, true);
}

void PLSDualOutputMirror::onMainMediaRestart(void *, calldata_t *)
{
	// Do not forward automatic media_restart to vertical transition;
	// obs_transition_start manages its own internal media restart lifecycle.
}

void PLSDualOutputMirror::onMainMediaNext(void *data, calldata_t *)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active || !self->m_transition)
		return;
	// Only the vertical transition: shadow sources are shared main-canvas instances
	// (no per-shadow media to drive here, and no tree-wide re-push).
	obs_source_media_next(self->m_transition);
}

void PLSDualOutputMirror::onMainMediaPrevious(void *data, calldata_t *)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active || !self->m_transition)
		return;
	// Only the vertical transition: shadow sources are shared main-canvas instances
	// (no per-shadow media to drive here, and no tree-wide re-push).
	obs_source_media_previous(self->m_transition);
}

void PLSDualOutputMirror::onTransitionUpdate(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	auto source = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!source)
		return;

	OBSWeakSource weak = OBSGetWeakRef(source);
	const int generation = self->m_generation.load();
	pls_async_call_mt([self, weak, generation]() {
		if (!self->m_active || generation != self->m_generation.load())
			return;
		OBSSource source = OBSGetStrongRef(weak);
		if (!source || source != self->m_transition)
			return;
		self->unregisterShadowHotkeys();
	});
}

void PLSDualOutputMirror::startVerticalTransitionTo(const QString &hSceneUuid, bool manual, obs_source_t *mainTransition)
{
	if (!m_transition) {
		PLS_WARN(DUAL_OUTPUT_MODULE,
			 "startVerticalTransitionTo: vertical transition not ready, scene switch deferred to SCENE_CHANGED fallback");
		return;
	}
	obs_scene_t *shadow = nullptr;
	if (m_studioMode) {
		if (m_studioPreparedHorizontalUuid != hSceneUuid) {
			PLS_WARN(DUAL_OUTPUT_MODULE,
				 "Studio Mode transition target for '%s' was not prepared; keeping the current vertical Program",
				 qUtf8Printable(hSceneUuid));
			return;
		}
		shadow = findStudioProgramClone(m_studioPreparedShadowUuid);
	} else {
		shadow = findShadowScene(hSceneUuid);
	}
	if (!shadow) {
		PLS_WARN(DUAL_OUTPUT_MODULE,
			 "startVerticalTransitionTo: no shadow scene found for '%s', switch skipped",
			 qUtf8Printable(hSceneUuid));
		return;
	}
	obs_source_t *target = obs_scene_get_source(shadow);
	if (!target) {
		obs_scene_release(shadow);
		PLS_WARN(DUAL_OUTPUT_MODULE,
			 "startVerticalTransitionTo: shadow scene '%s' holds no source, switch skipped",
			 qUtf8Printable(hSceneUuid));
		return;
	}
	const QString targetUuid = sourceUuid(target);
	if (m_boundShadowUuid != targetUuid) {
		if (manual) {
			// Match OBSBasic::TBarChanged: both transitions follow the same target
			// curve, rather than letting the portrait side complete on its own clock.
			obs_transition_set_manual_torque(m_transition, 8.0f, 0.05f);
			if (!obs_transition_start(m_transition, OBS_TRANSITION_MODE_MANUAL, 0, target)) {
				obs_scene_release(shadow);
				PLS_WARN(DUAL_OUTPUT_MODULE, "manual vertical transition to '%s' could not start", qUtf8Printable(hSceneUuid));
				return;
			}
			const float progress = std::clamp(float(obs_frontend_get_tbar_position()) / 1024.0f, 0.01f, 0.99f);
			obs_transition_set_manual_time(m_transition, progress);
			m_manualTransitionActive = true;
			m_manualTransitionTargetUuid = targetUuid;
			obs_scene_release(shadow);
			return;
		}
		startAutomaticTransition(mainTransition, target);
	}
	// Always verify the destination slot against what the canvas ACTUALLY renders, exactly
	// like bindCurrentScene's unconditional heal. The cached m_boundShadowUuid can advance
	// to the target while the slot stays behind (obs_transition_start early-outs on a
	// persistent-active transition); if that's true and a later switch lands on the same
	// uuid, the gate above skips and we would otherwise never check - leaving the canvas
	// on the previous scene until the next switch.
	forceTransitionTarget(target, "same-frame");
	m_boundShadowUuid = targetUuid;
	if (m_studioMode && m_studioPreparedHorizontalUuid == hSceneUuid && targetUuid == m_studioPreparedShadowUuid) {
		if (!m_studioProgramShadowUuid.isEmpty() && m_studioProgramShadowUuid != targetUuid) {
			// Keep the fading-out A clone until the transition stops. libobs releases
			// its showing/active contributions when detaching it, before post-stop cleanup.
			m_retiredStudioProgramShadows.insert(m_studioProgramShadowUuid);
		}
		m_studioProgramShadowUuid = targetUuid;
		m_studioPreparedShadowUuid.clear();
		m_studioPreparedHorizontalUuid.clear();
	}
	obs_scene_release(shadow);
}

void PLSDualOutputMirror::startAutomaticTransition(obs_source_t *mainTransition, obs_source_t *target)
{
	stopAutomaticTransition();
	if (!m_transition) {
		obs_canvas_set_channel(m_canvas, 0, target);
		return;
	}
	if (obs_transition_fixed(mainTransition)) {
		// Keep the existing automatic path for fixed-duration transitions.
		if (!obs_transition_start(m_transition, OBS_TRANSITION_MODE_AUTO, obs_frontend_get_transition_duration(), target))
			obs_transition_set(m_transition, target);
		return;
	}

	// Public OBS APIs expose progress, but not the effective quick/scene-override
	// duration. Follow that progress on the video thread instead of guessing a
	// duration or depending on frontend/private libobs fields.
	obs_transition_set_manual_torque(m_transition, 0.0f, 0.0f);
	if (!obs_transition_start(m_transition, OBS_TRANSITION_MODE_MANUAL, 0, target)) {
		obs_transition_set(m_transition, target);
		return;
	}
	m_automaticTransition = std::make_unique<AutomaticTransition>();
	m_automaticTransition->main = mainTransition;
	m_automaticTransition->vertical = m_transition;
	m_automaticTransition->owner = this;
	m_automaticTransition->revision = ++m_automaticTransitionRevision;
	obs_add_tick_callback(tickAutomaticTransition, m_automaticTransition.get());
}

void PLSDualOutputMirror::tickAutomaticTransition(void *data, float)
{
	auto transition = static_cast<AutomaticTransition *>(data);
	if (transition->finished)
		return;
	const float progress = obs_transition_is_active(transition->main) ? obs_transition_get_time(transition->main) : 1.0f;
	// Setting manual time to exactly zero cancels a transition in libobs. Leave
	// its initial zero value alone until the first horizontal frame advances.
	if (progress > 0.0f)
		obs_transition_set_manual_time(transition->vertical, std::min(progress, 1.0f));
	transition->finished = progress >= 1.0f;
	if (transition->finished) {
		// Remove the tick and release its sources outside the video callback lock.
		// A newer follower may start before this queued cleanup reaches the UI thread.
		pls_async_call_mt([self = transition->owner, revision = transition->revision]() {
			if (self->m_automaticTransition && self->m_automaticTransition->revision == revision)
				self->stopAutomaticTransition();
		});
	}
}

void PLSDualOutputMirror::stopAutomaticTransition()
{
	if (!m_automaticTransition)
		return;
	// Removal waits for an in-flight tick under OBS's callback mutex; the pair's
	// strong source refs must outlive that tick and be released afterwards.
	obs_remove_tick_callback(tickAutomaticTransition, m_automaticTransition.get());
	m_automaticTransition.reset();
}

void PLSDualOutputMirror::onTbarValueChanged()
{
	if (!m_active || !m_manualTransitionActive || !m_transition)
		return;
	const int position = obs_frontend_get_tbar_position();
	if (position <= 0) {
		cancelManualVerticalTransition();
		return;
	}
	const float progress = std::clamp(float(position) / 1024.0f, 0.01f, 0.99f);
	obs_transition_set_manual_time(m_transition, progress);
}

void PLSDualOutputMirror::completeManualVerticalTransition()
{
	if (!m_manualTransitionActive || !m_transition)
		return;
	const QString targetUuid = m_manualTransitionTargetUuid;
	obs_transition_set_manual_time(m_transition, 1.0f);
	m_boundShadowUuid = targetUuid;
	if (m_studioMode && targetUuid == m_studioPreparedShadowUuid) {
		if (!m_studioProgramShadowUuid.isEmpty() && m_studioProgramShadowUuid != targetUuid) {
			// The retired clone is still the fading-out A side at manual completion.
			// Defer removal until libobs detaches it when the transition stops.
			m_retiredStudioProgramShadows.insert(m_studioProgramShadowUuid);
		}
		m_studioProgramShadowUuid = targetUuid;
		m_studioPreparedShadowUuid.clear();
		m_studioPreparedHorizontalUuid.clear();
	}
	m_manualTransitionActive = false;
	m_manualTransitionTargetUuid.clear();
	m_manualTransitionMainTarget = nullptr;
}

void PLSDualOutputMirror::cancelManualVerticalTransition()
{
	if (!m_manualTransitionActive)
		return;
	if (m_transition)
		obs_transition_set_manual_time(m_transition, 0.0f);
	if (m_studioMode && !m_studioPreparedShadowUuid.isEmpty())
		removeStudioProgramClone(m_studioPreparedShadowUuid);
	m_studioPreparedShadowUuid.clear();
	m_studioPreparedHorizontalUuid.clear();
	m_manualTransitionActive = false;
	m_manualTransitionTargetUuid.clear();
	m_manualTransitionMainTarget = nullptr;
}

void PLSDualOutputMirror::copyShadowComposition(obs_scene_t *source, obs_scene_t *destination)
{
	if (!source || !destination)
		return;
	for (const auto &sourceItem : collectShadowItems(source)) {
		for (const auto &destinationItem : collectShadowItems(destination)) {
			if (sourceItem.pairedId != destinationItem.pairedId || sourceItem.isGroup != destinationItem.isGroup)
				continue;
			copyMirroredItemState(sourceItem.item, destinationItem.item);
			if (sourceItem.isGroup)
				copyShadowComposition(obs_sceneitem_group_get_scene(sourceItem.item), obs_sceneitem_group_get_scene(destinationItem.item));
			break;
		}
	}
}

bool PLSDualOutputMirror::isStudioProgramClone(obs_source_t *source) const
{
	return source && studioProgramClone(source);
}

obs_scene_t *PLSDualOutputMirror::findStudioProgramClone(const QString &shadowUuid) const
{
	obs_source_t *source = obs_get_source_by_uuid(shadowUuid.toUtf8().constData());
	if (!source)
		return nullptr;
	if (!isStudioProgramClone(source)) {
		obs_source_release(source);
		return nullptr;
	}
	return obs_scene_from_source(source); // caller releases the source ref via obs_scene_release
}

obs_scene_t *PLSDualOutputMirror::createStudioProgramClone(const QString &hSceneUuid, obs_source_t *previewSource, obs_source_t *programSource)
{
	obs_scene_t *staging = findShadowScene(hSceneUuid);
	if (!staging) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "Studio Mode could not find staging shadow for '%s'", qUtf8Printable(hSceneUuid));
		return nullptr;
	}
	OBSSourceAutoRelease previewHolder;
	OBSSourceAutoRelease programHolder;
	if (!previewSource) {
		previewHolder = obs_get_source_by_uuid(hSceneUuid.toUtf8().constData());
		previewSource = previewHolder;
	}
	if (!programSource) {
		programHolder = obs_get_source_by_uuid(hSceneUuid.toUtf8().constData());
		programSource = programHolder;
	}
	obs_scene_t *preview = previewSource ? obs_scene_from_source(previewSource) : nullptr;
	obs_scene_t *program = programSource ? obs_scene_from_source(programSource) : nullptr;
	if (!preview || !program) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "Studio Mode could not find Preview/Program scene for '%s'", qUtf8Printable(hSceneUuid));
		obs_scene_release(staging);
		return nullptr;
	}
	QHash<QString, obs_scene_t *> clones;
	obs_scene_t *clone = cloneStudioProgramScene(staging, preview, program, m_canvas, clones, m_studioProgramUsesActualVisibility);
	if (!clone) {
		for (obs_scene_t *partialClone : clones)
			obs_canvas_scene_remove(partialClone);
	}
	obs_scene_release(staging);
	unregisterShadowHotkeys();
	return clone;
}

void PLSDualOutputMirror::removeStudioProgramClone(const QString &shadowUuid)
{
	if (shadowUuid.isEmpty())
		return;
	OBSSourceAutoRelease source = obs_get_source_by_uuid(shadowUuid.toUtf8().constData());
	obs_scene_t *scene = source ? obs_scene_from_source(source) : nullptr;
	if (scene && isStudioProgramClone(source)) {
		// Only drop canvas ownership here; this does not detach transition A/B.
		// Retired clones normally arrive after libobs recursively releases their
		// showing/active contributions. Unbound prepared clones have no transition contribution.
		// Preparation invalidation preserves the current manual target until
		// completion adopts it as Program or cancellation detaches and removes it.
		// Preserve item visibility so cleanup cannot hide a clone still in use.
		obs_canvas_scene_remove(scene);
	}
}

void PLSDualOutputMirror::removeRetiredStudioProgramClones()
{
	if (m_transition && obs_transition_is_active(m_transition))
		return;
	for (const auto &uuid : m_retiredStudioProgramShadows)
		removeStudioProgramClone(uuid);
	m_retiredStudioProgramShadows.clear();
}

void PLSDualOutputMirror::onVerticalTransitionStop(void *data, calldata_t *)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	// A manual cancellation reaches transition_stop synchronously from
	// obs_transition_set_manual_time(..., 0.0f), before the horizontal T-bar
	// release has restored its Program source.  Refreshing here would therefore
	// sample the still-pending horizontal B source and immediately replace the
	// vertical A source we just restored.  A successful manual transition stops
	// later, after completeManualVerticalTransition clears this flag, and still
	// takes the normal refresh path.
	if (self->m_manualTransitionActive)
		return;
	const int generation = self->m_generation;
	pls_async_call_mt([self, generation]() {
		if (!self->m_active || generation != self->m_generation || !self->m_studioMode)
			return;
		self->removeRetiredStudioProgramClones();
		self->scheduleStudioProgramRefresh();
		self->scheduleMixerRefresh("transition-stop");
	});
}

void PLSDualOutputMirror::onStudioProgramChanged(void *data, calldata_t *)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active || !self->m_studioMode)
		return;
	const int generation = self->m_generation;
	pls_async_call_mt([self, generation]() {
		if (!self->m_active || generation != self->m_generation || !self->m_studioMode)
			return;
		self->scheduleStudioProgramRefresh();
	});
}

void PLSDualOutputMirror::hookStudioProgramTree(obs_source_t *programSource)
{
	unhookStudioProgramTree();
	if (!programSource)
		return;

	QSet<QString> hooked;
	auto hookSource = [this, &hooked](obs_source_t *source) {
		if (!source || hooked.contains(sourceUuid(source)))
			return;
		hooked.insert(sourceUuid(source));
		signal_handler_t *handler = obs_source_get_signal_handler(source);
		signal_handler_connect(handler, "update", onStudioProgramChanged, this);
		signal_handler_connect(handler, "filter_add", onStudioProgramChanged, this);
		signal_handler_connect(handler, "filter_remove", onStudioProgramChanged, this);
		signal_handler_connect(handler, "reorder_filters", onStudioProgramChanged, this);
		if (obs_source_is_scene(source) || obs_source_is_group(source)) {
			signal_handler_connect(handler, "item_add", onStudioProgramChanged, this);
			signal_handler_connect(handler, "item_remove", onStudioProgramChanged, this);
			signal_handler_connect(handler, "item_visible", onStudioProgramChanged, this);
			signal_handler_connect(handler, "reorder", onStudioProgramChanged, this);
			signal_handler_connect(handler, "refresh", onStudioProgramChanged, this);
		}
		m_hookedStudioProgramSources.emplace_back(OBSGetWeakRef(source));

		std::vector<OBSSource> filters;
		obs_source_enum_filters(source,
					[](obs_source_t *, obs_source_t *filter, void *param) { static_cast<std::vector<OBSSource> *>(param)->emplace_back(filter); },
					&filters);
		for (const auto &filter : filters) {
			if (hooked.contains(sourceUuid(filter)))
				continue;
			hooked.insert(sourceUuid(filter));
			signal_handler_t *filterHandler = obs_source_get_signal_handler(filter);
			signal_handler_connect(filterHandler, "update", onStudioProgramChanged, this);
			signal_handler_connect(filterHandler, "enable", onStudioProgramChanged, this);
			signal_handler_connect(filterHandler, "rename", onStudioProgramChanged, this);
			m_hookedStudioProgramSources.emplace_back(OBSGetWeakRef(filter));
		}
	};

	hookSource(programSource);
	obs_source_enum_full_tree(
		programSource,
		[](obs_source_t *, obs_source_t *child, void *param) { (*static_cast<decltype(hookSource) *>(param))(child); },
		&hookSource);
}

void PLSDualOutputMirror::unhookStudioProgramTree()
{
	for (const auto &weak : m_hookedStudioProgramSources) {
		OBSSourceAutoRelease source = OBSGetStrongRef(weak);
		if (!source)
			continue;
		signal_handler_t *handler = obs_source_get_signal_handler(source);
		signal_handler_disconnect(handler, "update", onStudioProgramChanged, this);
		signal_handler_disconnect(handler, "filter_add", onStudioProgramChanged, this);
		signal_handler_disconnect(handler, "filter_remove", onStudioProgramChanged, this);
		signal_handler_disconnect(handler, "reorder_filters", onStudioProgramChanged, this);
		signal_handler_disconnect(handler, "item_add", onStudioProgramChanged, this);
		signal_handler_disconnect(handler, "item_remove", onStudioProgramChanged, this);
		signal_handler_disconnect(handler, "item_visible", onStudioProgramChanged, this);
		signal_handler_disconnect(handler, "reorder", onStudioProgramChanged, this);
		signal_handler_disconnect(handler, "refresh", onStudioProgramChanged, this);
		signal_handler_disconnect(handler, "enable", onStudioProgramChanged, this);
		signal_handler_disconnect(handler, "rename", onStudioProgramChanged, this);
	}
	m_hookedStudioProgramSources.clear();
	m_studioProgramRefreshQueued = false;
	m_studioProgramRefreshPending = false;
}

void PLSDualOutputMirror::scheduleStudioProgramRefresh()
{
	if (!m_studioMode)
		return;
	m_studioProgramRefreshPending = true;
	if (m_studioProgramRefreshQueued)
		return;
	m_studioProgramRefreshQueued = true;
	const int generation = m_generation;
	pls_async_call_mt([this, generation]() {
		if (!m_active || generation != m_generation || !m_studioMode)
			return;
		refreshStudioProgramFromCurrentProgram();
	});
}

void PLSDualOutputMirror::refreshStudioProgramFromCurrentProgram()
{
	m_studioProgramRefreshQueued = false;
	if (!m_studioProgramRefreshPending || !m_studioMode || !m_transition || obs_transition_is_active(m_transition))
		return;
	m_studioProgramRefreshPending = false;

	obs_scene_t *currentClone = findStudioProgramClone(m_studioProgramShadowUuid);
	const QString hSceneUuid = currentClone ? shadowPairedUuid(obs_scene_get_source(currentClone)) : QString();
	if (currentClone)
		obs_scene_release(currentClone);
	if (hSceneUuid.isEmpty())
		return;

	OBSSourceAutoRelease previewSource = obs_get_source_by_uuid(hSceneUuid.toUtf8().constData());
	OBSSourceAutoRelease programSource = actualMainProgramSource();
	if (!previewSource || !programSource)
		return;

	copyStudioProgramToStaging();
	obs_scene_t *replacement = createStudioProgramClone(hSceneUuid, previewSource, programSource);
	if (!replacement) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "Studio Mode could not refresh the vertical Program clone after a horizontal Program change");
		return;
	}

	const QString oldUuid = m_studioProgramShadowUuid;
	obs_source_t *replacementSource = obs_scene_get_source(replacement);
	const QString replacementUuid = sourceUuid(replacementSource);
	obs_transition_set(m_transition, replacementSource);
	obs_canvas_set_channel(m_canvas, 0, m_transition);
	forceTransitionTarget(replacementSource, "program-update");
	m_studioProgramShadowUuid = replacementUuid;
	m_boundShadowUuid = replacementUuid;
	if (!oldUuid.isEmpty() && oldUuid != replacementUuid)
		m_retiredStudioProgramShadows.insert(oldUuid);
	removeRetiredStudioProgramClones();
}

obs_source_t *PLSDualOutputMirror::actualMainProgramSource() const
{
	OBSSourceAutoRelease transition = obs_get_output_source(0);
	if (!transition)
		return nullptr;
	if (obs_source_get_type(transition) != OBS_SOURCE_TYPE_TRANSITION)
		return obs_source_get_ref(transition);
	return obs_transition_get_active_source(transition);
}

void PLSDualOutputMirror::clearStudioProgramClones()
{
	for (const auto &source : collectCanvasScenes(m_canvas)) {
		if (!isStudioProgramClone(source))
			continue;
		if (obs_scene_t *scene = obs_scene_from_source(source))
			obs_canvas_scene_remove(scene);
	}
	m_studioProgramShadowUuid.clear();
	m_studioPreparedShadowUuid.clear();
	m_studioPreparedHorizontalUuid.clear();
	m_retiredStudioProgramShadows.clear();
	m_studioPreviewSceneUuid.clear();
	m_studioBlackActive = false;
	m_studioProgramUsesActualVisibility = false;
	m_studioPreviewRefreshQueued = false;
}

void PLSDualOutputMirror::copyStudioProgramToStaging()
{
	obs_scene_t *programClone = findStudioProgramClone(m_studioProgramShadowUuid);
	if (!programClone)
		return;
	const QString horizontalSceneUuid = shadowPairedUuid(obs_scene_get_source(programClone));
	obs_scene_t *staging = findShadowScene(horizontalSceneUuid);
	if (staging) {
		ApplyingGuard applying(m_applyingThread);
		copyShadowComposition(programClone, staging);
		obs_scene_release(staging);
	}
	obs_scene_release(programClone);
}

void PLSDualOutputMirror::invalidateStudioProgramPreparation()
{
	if (!m_studioMode)
		return;
	// The prepared clone is already transition B. Preserve its canvas ownership
	// and identity so completion can adopt it, or cancellation can remove it after detachment.
	if (m_manualTransitionActive && m_studioPreparedShadowUuid == m_manualTransitionTargetUuid)
		return;
	if (!m_studioPreparedShadowUuid.isEmpty())
		removeStudioProgramClone(m_studioPreparedShadowUuid);
	m_studioPreparedShadowUuid.clear();
	m_studioPreparedHorizontalUuid.clear();
}

void PLSDualOutputMirror::prepareStudioProgramForTransition(const QString &hSceneUuid, obs_source_t *previewSource, obs_source_t *programSource)
{
	if (!m_studioMode || hSceneUuid.isEmpty() || !previewSource || !programSource)
		return;
	// A Studio Program clone owns the direct portrait edits.  Persist it and bring
	// the target Preview's structure up to date before creating the next clone;
	// otherwise a quick Transition can clone stale layout or source membership.
	copyStudioProgramToStaging();
	refreshStudioPreview(hSceneUuid, true, true);
	if (!m_studioProgramUsesActualVisibility)
		syncStudioPreviewVisibility(hSceneUuid, previewSource);
	invalidateStudioProgramPreparation();
	if (obs_scene_t *prepared = createStudioProgramClone(hSceneUuid, previewSource, programSource)) {
		if (m_studioProgramUsesActualVisibility) {
			// Keep staging's showing/audio refs consistent with the restored
			// composition, without applying edits made to Preview while black.
			OBSSceneAutoRelease staging = findShadowScene(hSceneUuid);
			if (staging) {
				ApplyingGuard applying(m_applyingThread);
				copyShadowComposition(prepared, staging);
			}
		}
		m_studioPreparedShadowUuid = sourceUuid(obs_scene_get_source(prepared));
		m_studioPreparedHorizontalUuid = hSceneUuid;
	} else {
		PLS_ERROR(DUAL_OUTPUT_MODULE, "Studio Mode could not prepare the next vertical Program scene for '%s'", qUtf8Printable(hSceneUuid));
	}
}

void PLSDualOutputMirror::syncStudioPreviewVisibility(const QString &hSceneUuid, obs_source_t *previewSource)
{
	obs_scene_t *preview = obs_scene_from_source(previewSource);
	obs_scene_t *staging = findShadowScene(hSceneUuid);
	if (!preview || !staging) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "Studio Mode could not synchronize Preview visibility for '%s'", qUtf8Printable(hSceneUuid));
		if (staging)
			obs_scene_release(staging);
		return;
	}

	// Program state was copied to staging above to preserve vertical transforms. The
	// next clone takes Preview visibility, so staging must now take the same state or
	// its shared Media source remains active after the transition.
	ApplyingGuard applying(m_applyingThread);
	syncStudioPreviewVisibilityTree(preview, staging);
	obs_scene_release(staging);
}

void PLSDualOutputMirror::refreshStudioPreview(const QString &hSceneUuid, bool resyncStructure, bool resyncFilters)
{
	if (!m_studioMode || hSceneUuid.isEmpty())
		return;
	if (resyncStructure)
		resyncSceneStructure(hSceneUuid, true);
	if (resyncFilters)
		resyncSceneFilters(hSceneUuid);
	if (hSceneUuid == m_studioPreviewSceneUuid)
		invalidateStudioProgramPreparation();
}

void PLSDualOutputMirror::onPreviewSceneChanged()
{
	++m_listSelectionRevision;
	++m_highlightRevision;
	PLSDualOutputSourceTree::invalidateStructure();
	if (!m_active || !m_studioMode)
		return;
	scheduleMixerRefresh("preview-scene");
	OBSSourceAutoRelease preview = obs_frontend_get_current_preview_scene();
	if (preview && !obs_obj_is_private(preview))
		attachSceneSignals(preview);
	if (!preview)
		return;
	m_studioPreviewSceneUuid = sourceUuid(preview);
	bool previewIsCurrentProgram = false;
	if (!m_studioProgramShadowUuid.isEmpty()) {
		OBSSourceAutoRelease program = obs_get_source_by_uuid(m_studioProgramShadowUuid.toUtf8().constData());
		previewIsCurrentProgram = program && shadowPairedUuid(program) == m_studioPreviewSceneUuid;
	}
	if (previewIsCurrentProgram)
		copyStudioProgramToStaging();

	refreshStudioPreview(m_studioPreviewSceneUuid, true, true);
}

void PLSDualOutputMirror::scheduleMixerRefresh(const char *reason)
{
	// Callers have already dispatched OBS events to the main thread. Coalesce the
	// structural signals so the cache sees the completed group/ungroup operation.
	if (!m_active || !m_studioMode || m_mixerRefreshQueued)
		return;
	m_mixerRefreshQueued = true;
	const int generation = m_generation;
	const QString refreshReason = QString::fromUtf8(reason);
	pls_async_call_mt([this, generation, refreshReason]() {
		if (generation != m_generation)
			return;
		m_mixerRefreshQueued = false;
		if (!m_active || !m_studioMode)
			return;
		auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
		QObject *mixer = nullptr;
		if (mainWindow) {
			for (QObject *child : mainWindow->findChildren<QObject *>()) {
				if (child->inherits("AudioMixer")) {
					mixer = child;
					break;
				}
			}
		}
		if (!mixer) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "Mixer refresh (%s): AudioMixer unavailable", qUtf8Printable(refreshReason));
			return;
		}
		// Runtime slot lookup avoids linking the plugin to frontend implementation
		// symbols. Dispatch is handled above; these two calls must run in order.
		const bool previewUpdated = QMetaObject::invokeMethod(mixer, "updatePreviewSources", Qt::DirectConnection);
		const bool layoutQueued = QMetaObject::invokeMethod(mixer, "queueLayoutUpdate", Qt::DirectConnection);
		if (previewUpdated && layoutQueued) {
			PLS_INFO(DUAL_OUTPUT_MODULE, "Mixer refresh (%s): previewInvokeOk=%d layoutInvokeOk=%d", qUtf8Printable(refreshReason), int(previewUpdated), int(layoutQueued));
		} else {
			PLS_WARN(DUAL_OUTPUT_MODULE, "Mixer refresh (%s): previewInvokeOk=%d layoutInvokeOk=%d", qUtf8Printable(refreshReason), int(previewUpdated), int(layoutQueued));
		}
	});
}

void PLSDualOutputMirror::onCurrentSceneChanged()
{
	++m_listSelectionRevision;
	++m_highlightRevision;
	PLSDualOutputSourceTree::invalidateStructure();
	if (!m_active)
		return;
	// In Studio Mode SCENE_CHANGED means the main transition is complete. Never
	// rebind from obs_frontend_get_current_scene() here: with Duplicate Sources it
	// identifies the logical Program scene, not the private source actually on air.
	// Do not refresh Preview here: the frontend's real
	// PREVIEW_SCENE_CHANGED notification is the sole owner of clone preparation.
	if (m_studioMode) {
		const int generation = m_generation;
		pls_async_call_mt([this, generation]() {
			if (!m_active || generation != m_generation || !m_studioMode)
				return;
			OBSSourceAutoRelease program = actualMainProgramSource();
			hookStudioProgramTree(program);
			removeRetiredStudioProgramClones();
		});
		return;
	}
	if (m_active)
		bindCurrentScene();
}

bool PLSDualOutputMirror::studioPreviewAffectedByContext(const QString &ctxUuid) const
{
	return ctxUuid == m_studioPreviewSceneUuid || m_groupToScene.value(ctxUuid).contains(m_studioPreviewSceneUuid);
}

obs_source_t *PLSDualOutputMirror::currentShadowSceneSource() const
{
	if (!m_active || m_boundShadowUuid.isEmpty())
		return nullptr;
	return obs_get_source_by_uuid(m_boundShadowUuid.toUtf8().constData());
}

bool PLSDualOutputMirror::isHorizontalScene(obs_source_t *source) const
{
	if (!obs_source_is_scene(source) || obs_source_is_group(source))
		return false;
	obs_canvas_t *canvas = obs_source_get_canvas(source);
	const bool vertical = (canvas == m_canvas);
	obs_canvas_release(canvas);
	return !vertical;
}

obs_scene_t *PLSDualOutputMirror::findShadowScene(const QString &hSceneUuid) const
{
	for (const auto &sceneSource : collectCanvasScenes(m_canvas)) {
		if (!isStudioProgramClone(sceneSource) && shadowPairedUuid(sceneSource) == hSceneUuid) {
			obs_source_t *ref = obs_source_get_ref(sceneSource);
			return ref ? obs_scene_from_source(ref) : nullptr;
		}
	}
	return nullptr;
}

obs_sceneitem_t *PLSDualOutputMirror::findSharedGroupVItem(const QString &groupSourceUuid, const QString &preferNotSceneUuid, OBSSource &shadowSceneHolder) const
{
	// m_groupToScene maps each horizontal group source uuid to every horizontal scene
	// that references it (rehookGroups maintains it), so the owners are enumerated
	// here directly. We are looking for the scene that OWNS the shared vertical group:
	// the first owner called findSharedGroupVItem, found no other instance, and created
	// a fresh group via obs_scene_add_group; the shadow group item in that scene's
	// shadow IS the shared group_V whose source the reference scenes embed.
	for (const QString &hSceneUuid : m_groupToScene.value(groupSourceUuid)) {
		if (!preferNotSceneUuid.isEmpty() && hSceneUuid == preferNotSceneUuid)
			continue;
		obs_scene_t *shadow = findShadowScene(hSceneUuid);
		if (!shadow)
			continue;
		obs_sceneitem_t *hit = nullptr;
		// The shadow group's OWN source uuid is plugin-generated and distinct from the
		// horizontal group's (obs_scene_add_group makes a fresh group scene), so match
		// on the PAIRED horizontal item instead: each shadow item records the id of the
		// horizontal item it mirrors (mirroredItemPairedId), and that horizontal item's
		// source is the group's shared source. This is the same reverse-resolution used
		// by resolveCounterpart for shadow top-level items.
		OBSSourceAutoRelease hSceneSource = obs_get_source_by_uuid(hSceneUuid.toUtf8().constData());
		obs_scene_t *hScene = hSceneSource ? obs_scene_from_source(hSceneSource) : nullptr;
		for (const auto &vs : collectShadowItems(shadow)) {
			if (!vs.isGroup || !hScene)
				continue;
			obs_sceneitem_t *hGroupItem = obs_scene_find_sceneitem_by_id(hScene, vs.pairedId);
			if (hGroupItem && sourceUuid(obs_sceneitem_get_source(hGroupItem)) == groupSourceUuid) {
				hit = vs.item;
				break;
			}
		}
		if (hit) {
			obs_source_t *ref = obs_scene_get_source(shadow);
			shadowSceneHolder = ref ? obs_source_get_ref(ref) : nullptr;
			obs_scene_release(shadow);
			return hit;
		}
		obs_scene_release(shadow);
	}
	return nullptr;
}

obs_source_t *PLSDualOutputMirror::resolveShadowNestedSource(obs_source_t *horizontalSource) const
{
	// A nested scene reference (id "scene", not a group) shares the referenced scene's
	// source object across the canvases, so the horizontal source IS the target scene's
	// source. Its uuid therefore identifies the referenced horizontal scene directly;
	// resolve it to that scene's shadow twin and embed the twin's source so the vertical
	// canvas renders the nested scene's vertical layout instead of its horizontal one
	//.
	if (!horizontalSource || obs_source_get_type(horizontalSource) != OBS_SOURCE_TYPE_SCENE)
		return nullptr;
	if (obs_source_is_group(horizontalSource))
		return nullptr;

	obs_scene_t *shadow = findShadowScene(sourceUuid(horizontalSource));
	if (!shadow)
		return nullptr;

	obs_source_t *shadowSource = obs_scene_get_source(shadow);
	obs_source_t *ref = shadowSource ? obs_source_get_ref(shadowSource) : nullptr;
	obs_scene_release(shadow);
	return ref;
}

obs_sceneitem_t *PLSDualOutputMirror::repairNestedSceneSource(obs_sceneitem_t *item, obs_source_t *horizontalSource)
{
	OBSSourceAutoRelease nestedShadow = resolveShadowNestedSource(horizontalSource);
	if (!nestedShadow || obs_sceneitem_get_source(item) == nestedShadow)
		return item;

	obs_scene_t *scene = obs_sceneitem_get_scene(item);
	const int64_t id = obs_sceneitem_get_id(item);
	const int position = obs_sceneitem_get_order_position(item);
	const bool selected = obs_sceneitem_selected(item);
	const CarriedLayout layout = captureCarried(item);
	OBSDataArrayAutoRelease saved = obs_data_array_create();
	obs_sceneitem_save(item, saved);
	OBSDataAutoRelease data = obs_data_array_item(saved, 0);
	if (!data) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "could not save nested scene item %lld for repair", static_cast<long long>(id));
		return item;
	}
	obs_data_set_string(data, "source_uuid", obs_source_get_uuid(nestedShadow));
	obs_data_set_string(data, "name", obs_source_get_name(nestedShadow));
	// Allocate a fresh ID while the old item is still alive. Loading preserves private
	// pairing data, transitions and hidden audio state synchronously (unlike set_visible).
	obs_data_set_int(data, "id", 0);
	const auto previousIds = snapshotSceneItemIds(scene);
	obs_sceneitems_add(scene, saved);
	std::vector<OBSSceneItem> addedItems;
	for (const auto &candidate : collectShadowItems(scene)) {
		const int64_t candidateId = obs_sceneitem_get_id(candidate.item);
		if (std::find(previousIds.begin(), previousIds.end(), candidateId) == previousIds.end() && obs_sceneitem_get_source(candidate.item) == nestedShadow)
			addedItems.emplace_back(candidate.item);
	}
	// Identify the newly loaded item independently of its pairing metadata. Never
	// adopt an existing mirror or remove unrelated sources when rolling back.
	if (addedItems.size() != 1) {
		for (const auto &addedItem : addedItems)
			obs_sceneitem_remove(addedItem);
		PLS_WARN(DUAL_OUTPUT_MODULE, "could not repair nested scene item %lld; keeping its original source", static_cast<long long>(id));
		return item;
	}
	obs_sceneitem_t *replacement = addedItems.front();
	setMirroredItemPairedId(replacement, mirroredItemPairedId(item));
	applyCarried(replacement, layout);
	obs_sceneitem_remove(item);
	obs_sceneitem_set_id(replacement, id);
	obs_sceneitem_set_order_position(replacement, position);
	obs_sceneitem_select(replacement, selected);
	PLS_INFO(DUAL_OUTPUT_MODULE, "repaired nested scene item %lld to use its vertical scene", static_cast<long long>(id));
	return replacement;
}

void PLSDualOutputMirror::applyDefaultVerticalTransform(obs_sceneitem_t *item) const
{
	// Old PRISM's default, verbatim (decision 15.3, superseding 15.1's shrink clamp):
	// scale 1.0 at the canvas origin, nothing derived from the source size at all - the
	// same state obs_scene_add_internal leaves a native new item in, so both canvases
	// start a freshly added source identically. An oversized source overflows the
	// vertical canvas exactly as it did in old PRISM (the user fits it manually); a
	// size-independent default also removes the whole class of transient-size bugs (a
	// GDI+ text source reports 2x256 before any text is typed) and needs no retry
	// machinery for late-sizing sources. Plain scaling (never a bounds box) keeps the
	// item's logical box equal to its visible content, so the selection outline hugs
	// the content and hit testing stays precise.
	obs_transform_info info = {};
	vec2_set(&info.pos, 0.0f, 0.0f);
	vec2_set(&info.scale, 1.0f, 1.0f);
	info.rot = 0.0f;
	info.alignment = OBS_ALIGN_TOP | OBS_ALIGN_LEFT;
	info.bounds_alignment = OBS_ALIGN_CENTER;
	info.crop_to_bounds = false;
	info.bounds_type = OBS_BOUNDS_NONE;
	vec2_set(&info.bounds, 0.0f, 0.0f);
	obs_sceneitem_set_info2(item, &info);
}

void PLSDualOutputMirror::maybeUpgradeLegacyDefault(obs_sceneitem_t *item) const
{
	// Converts a still-marked placeholder left by an older build to today's default.
	// Gated on the explicit marker AND on the transform still having a placeholder
	// shape: a user transform that merely looks like one (vertical Fit To Screen sets
	// the identical SCALE_INNER box) is never rewritten. The current default is
	// size-independent (decision 15.3), so no size gate and no retry - the conversion
	// resolves on first sight.
	if (!pendingDefaultFlag(item))
		return;
	obs_video_info ovi;
	if (!obs_canvas_get_video_info(m_canvas, &ovi))
		return;
	obs_transform_info info;
	obs_sceneitem_get_info2(item, &info);
	const bool defaultShape = info.bounds_alignment == OBS_ALIGN_CENTER && info.scale.x == 1.0f && info.scale.y == 1.0f && info.rot == 0.0f &&
				  info.alignment == (OBS_ALIGN_TOP | OBS_ALIGN_LEFT);
	// 15.2-era placeholder: plain scale parked at the canvas origin, no bounds - that IS
	// today's default already, only the marker needs to go.
	const bool pendingPlainDefault = defaultShape && info.bounds_type == OBS_BOUNDS_NONE && info.pos.x == 0.0f && info.pos.y == 0.0f;
	// Placeholders written by builds before decision 15.2 used a full-canvas bounds box.
	const bool defaultBoundsShape = defaultShape && info.bounds.x == float(ovi.base_width) && info.bounds.y == float(ovi.base_height);
	const bool legacyBounds = defaultBoundsShape && (info.bounds_type == OBS_BOUNDS_SCALE_TO_WIDTH || info.bounds_type == OBS_BOUNDS_SCALE_INNER);
	if (!pendingPlainDefault && !legacyBounds) {
		setPendingDefaultFlag(item, false); // the user reshaped the placeholder - stop tracking it
		return;
	}
	if (legacyBounds)
		applyDefaultVerticalTransform(item); // it was never a final layout - normalise it
	setPendingDefaultFlag(item, false); // resolved - from here on it is user state
}

void PLSDualOutputMirror::connectItemStateSignals(signal_handler_t *handler, void *data)
{
	signal_handler_connect(handler, "item_visible", onItemVisible, data);
	signal_handler_connect(handler, "item_locked", onItemLocked, data);
	signal_handler_connect(handler, "item_select", onItemSelect, data);
	signal_handler_connect(handler, "item_deselect", onItemDeselect, data);
	signal_handler_connect(handler, "item_transform", onItemTransform, data);
}

void PLSDualOutputMirror::disconnectItemStateSignals(signal_handler_t *handler, void *data)
{
	signal_handler_disconnect(handler, "item_visible", onItemVisible, data);
	signal_handler_disconnect(handler, "item_locked", onItemLocked, data);
	signal_handler_disconnect(handler, "item_select", onItemSelect, data);
	signal_handler_disconnect(handler, "item_deselect", onItemDeselect, data);
	signal_handler_disconnect(handler, "item_transform", onItemTransform, data);
}

void PLSDualOutputMirror::attachSceneSignals(obs_source_t *sceneSource)
{
	const QString uuid = sourceUuid(sceneSource);
	// obs_scene_duplicate copies private settings. Refresh public scenes with
	// their own UUID so a user-created duplicate does not retain its parent's tag.
	OBSDataAutoRelease privateSettings = obs_source_get_private_settings(sceneSource);
	obs_data_set_string(privateSettings, PRIV_KEY_ORIGIN_SCENE_UUID, uuid.toUtf8().constData());
	if (m_hookedScenes.contains(uuid))
		return;

	signal_handler_t *handler = obs_source_get_signal_handler(sceneSource);
	signal_handler_connect(handler, "item_add", onSceneStructureChanged, this);
	signal_handler_connect(handler, "item_remove", onSceneStructureChanged, this);
	signal_handler_connect(handler, "reorder", onSceneStructureChanged, this);
	signal_handler_connect(handler, "refresh", onSceneStructureChanged, this);
	signal_handler_connect(handler, "filter_add", onSceneFiltersChanged, this);
	signal_handler_connect(handler, "filter_remove", onSceneFiltersChanged, this);
	signal_handler_connect(handler, "reorder_filters", onSceneFiltersChanged, this);
	connectItemStateSignals(handler, this);
	m_hookedScenes.insert(uuid);
}

void PLSDualOutputMirror::detachSceneSignals(const QString &sceneUuid)
{
	OBSSourceAutoRelease source = obs_get_source_by_uuid(sceneUuid.toUtf8().constData());
	if (source) {
		signal_handler_t *handler = obs_source_get_signal_handler(source);
		signal_handler_disconnect(handler, "item_add", onSceneStructureChanged, this);
		signal_handler_disconnect(handler, "item_remove", onSceneStructureChanged, this);
		signal_handler_disconnect(handler, "reorder", onSceneStructureChanged, this);
		signal_handler_disconnect(handler, "refresh", onSceneStructureChanged, this);
		signal_handler_disconnect(handler, "filter_add", onSceneFiltersChanged, this);
		signal_handler_disconnect(handler, "filter_remove", onSceneFiltersChanged, this);
		signal_handler_disconnect(handler, "reorder_filters", onSceneFiltersChanged, this);
		disconnectItemStateSignals(handler, this);
	}
	m_hookedScenes.remove(sceneUuid);

	// Only this scene stops owning the groups; a group still referenced by another scene
	// keeps its single connection (see m_groupToScene).
	for (auto it = m_groupToScene.begin(); it != m_groupToScene.end();) {
		if (!it.value().remove(sceneUuid) || !it.value().isEmpty()) {
			++it;
			continue;
		}
		OBSSourceAutoRelease groupSource = obs_get_source_by_uuid(it.key().toUtf8().constData());
		if (groupSource) {
			signal_handler_t *handler = obs_source_get_signal_handler(groupSource);
			signal_handler_disconnect(handler, "item_add", onGroupStructureChanged, this);
			signal_handler_disconnect(handler, "item_remove", onGroupStructureChanged, this);
			signal_handler_disconnect(handler, "reorder", onGroupStructureChanged, this);
			signal_handler_disconnect(handler, "filter_add", onGroupFiltersChanged, this);
			signal_handler_disconnect(handler, "filter_remove", onGroupFiltersChanged, this);
			signal_handler_disconnect(handler, "reorder_filters", onGroupFiltersChanged, this);
			disconnectItemStateSignals(handler, this);
		}
		unhookGroupFilters(it.key());
		it = m_groupToScene.erase(it);
	}

	unhookFiltersForScene(sceneUuid);
}

void PLSDualOutputMirror::attachShadowSignals(obs_source_t *shadowSceneSource)
{
	const QString uuid = sourceUuid(shadowSceneSource);
	if (m_hookedShadows.contains(uuid))
		return;
	connectItemStateSignals(obs_source_get_signal_handler(shadowSceneSource), this);
	m_hookedShadows.insert(uuid);
}

void PLSDualOutputMirror::detachShadowSignals(const QString &shadowUuid)
{
	OBSSourceAutoRelease source = obs_get_source_by_uuid(shadowUuid.toUtf8().constData());
	if (source)
		disconnectItemStateSignals(obs_source_get_signal_handler(source), this);
	m_hookedShadows.remove(shadowUuid);

	const auto groupUuids = m_shadowGroupToScene.keys(shadowUuid);
	for (const auto &groupUuid : groupUuids) {
		OBSSourceAutoRelease groupSource = obs_get_source_by_uuid(groupUuid.toUtf8().constData());
		if (groupSource)
			disconnectItemStateSignals(obs_source_get_signal_handler(groupSource), this);
		m_shadowGroupToScene.remove(groupUuid);
	}
}

void PLSDualOutputMirror::hookShadowGroup(obs_source_t *vGroupSource, const QString &shadowSceneUuid)
{
	const QString groupUuid = sourceUuid(vGroupSource);
	if (m_shadowGroupToScene.contains(groupUuid))
		return;
	connectItemStateSignals(obs_source_get_signal_handler(vGroupSource), this);
	m_shadowGroupToScene.insert(groupUuid, shadowSceneUuid);
}

void PLSDualOutputMirror::rehookGroups(obs_source_t *hSceneSource)
{
	const QString sceneUuid = sourceUuid(hSceneSource);

	QSet<QString> liveGroups;
	for (const auto &snap : snapshotSceneItems(obs_scene_from_source(hSceneSource))) {
		if (!snap.isGroup)
			continue;
		const QString groupUuid = sourceUuid(snap.source);
		liveGroups.insert(groupUuid);
		// One connection per group source no matter how many scenes reference it -
		// a second connect with the same (callback, data) pair would be deduped by
		// libobs anyway, but the owner set must gain this scene either way.
		const bool alreadyHooked = m_groupToScene.contains(groupUuid);
		m_groupToScene[groupUuid].insert(sceneUuid);
		if (alreadyHooked)
			continue;
		signal_handler_t *handler = obs_source_get_signal_handler(snap.source);
		signal_handler_connect(handler, "item_add", onGroupStructureChanged, this);
		signal_handler_connect(handler, "item_remove", onGroupStructureChanged, this);
		signal_handler_connect(handler, "reorder", onGroupStructureChanged, this);
		signal_handler_connect(handler, "filter_add", onGroupFiltersChanged, this);
		signal_handler_connect(handler, "filter_remove", onGroupFiltersChanged, this);
		signal_handler_connect(handler, "reorder_filters", onGroupFiltersChanged, this);
		connectItemStateSignals(handler, this);
		rehookGroupFilters(snap.source);
	}

	// This scene dropped some groups; other scenes may still reference them.
	for (auto it = m_groupToScene.begin(); it != m_groupToScene.end();) {
		if (liveGroups.contains(it.key()) || !it.value().remove(sceneUuid) || !it.value().isEmpty()) {
			++it;
			continue;
		}
		OBSSourceAutoRelease groupSource = obs_get_source_by_uuid(it.key().toUtf8().constData());
		if (groupSource) {
			signal_handler_t *handler = obs_source_get_signal_handler(groupSource);
			signal_handler_disconnect(handler, "item_add", onGroupStructureChanged, this);
			signal_handler_disconnect(handler, "item_remove", onGroupStructureChanged, this);
			signal_handler_disconnect(handler, "reorder", onGroupStructureChanged, this);
			signal_handler_disconnect(handler, "filter_add", onGroupFiltersChanged, this);
			signal_handler_disconnect(handler, "filter_remove", onGroupFiltersChanged, this);
			signal_handler_disconnect(handler, "reorder_filters", onGroupFiltersChanged, this);
			disconnectItemStateSignals(handler, this);
		}
		unhookGroupFilters(it.key());
		it = m_groupToScene.erase(it);
	}
}

void PLSDualOutputMirror::rehookGroupFilters(obs_source_t *groupSource)
{
	const QString uuid = sourceUuid(groupSource);
	unhookGroupFilters(uuid);
	auto &hooked = m_hookedGroupFilters[uuid];
	for (const auto &filter : snapshotFilters(groupSource)) {
		signal_handler_t *handler = obs_source_get_signal_handler(filter);
		signal_handler_connect(handler, "update", onGroupFiltersChanged, this);
		signal_handler_connect(handler, "enable", onGroupFiltersChanged, this);
		signal_handler_connect(handler, "rename", onGroupFiltersChanged, this);
		hooked.emplace_back(OBSGetWeakRef(filter));
	}
}

void PLSDualOutputMirror::unhookGroupFilters(const QString &groupUuid)
{
	for (const auto &weak : m_hookedGroupFilters.take(groupUuid)) {
		OBSSourceAutoRelease filter = OBSGetStrongRef(weak);
		if (!filter)
			continue;
		signal_handler_t *handler = obs_source_get_signal_handler(filter);
		signal_handler_disconnect(handler, "update", onGroupFiltersChanged, this);
		signal_handler_disconnect(handler, "enable", onGroupFiltersChanged, this);
		signal_handler_disconnect(handler, "rename", onGroupFiltersChanged, this);
	}
}

void PLSDualOutputMirror::rehookFilters(obs_source_t *hSceneSource)
{
	const QString sceneUuid = sourceUuid(hSceneSource);
	unhookFiltersForScene(sceneUuid);

	std::vector<OBSSource> filters;
	obs_source_enum_filters(
		hSceneSource, [](obs_source_t *, obs_source_t *filter, void *param) { static_cast<std::vector<OBSSource> *>(param)->emplace_back(filter); }, &filters);

	std::vector<OBSWeakSource> hooked;
	hooked.reserve(filters.size());
	for (const auto &filter : filters) {
		signal_handler_t *handler = obs_source_get_signal_handler(filter);
		signal_handler_connect(handler, "update", onFilterUpdated, this);
		signal_handler_connect(handler, "enable", onFilterUpdated, this);
		signal_handler_connect(handler, "rename", onFilterRenamed, this);
		hooked.emplace_back(OBSGetWeakRef(filter));
	}
	if (!hooked.empty())
		m_hookedFilters.insert(sceneUuid, std::move(hooked));
}

void PLSDualOutputMirror::unhookFiltersForScene(const QString &sceneUuid)
{
	// Identity-based (weak refs): a rename between hook and unhook must still find
	// the connection, or it survives forever and the re-hook doubles the callbacks.
	const auto hooked = m_hookedFilters.take(sceneUuid);
	for (const auto &weak : hooked) {
		OBSSourceAutoRelease filter = OBSGetStrongRef(weak);
		if (!filter)
			continue; // destroyed - its handler died with it
		signal_handler_t *handler = obs_source_get_signal_handler(filter);
		signal_handler_disconnect(handler, "update", onFilterUpdated, this);
		signal_handler_disconnect(handler, "enable", onFilterUpdated, this);
		signal_handler_disconnect(handler, "rename", onFilterRenamed, this);
	}
}

/* ------------------------------------------------------------------------- */
/* Signal trampolines                                                         */

void PLSDualOutputMirror::onSourceCreate(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	auto source = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!source || !obs_source_is_scene(source) || obs_source_is_group(source))
		return;
	const QString uuid = sourceUuid(source);
	const int generation = self->m_generation;
	pls_async_call_mt([self, uuid, generation]() {
		if (!self->m_syncActive || generation != self->m_generation)
			return;
		OBSSourceAutoRelease source = obs_get_source_by_uuid(uuid.toUtf8().constData());
		if (!source || obs_source_removed(source) || !self->isHorizontalScene(source))
			return;
		self->ensureShadowForScene(uuid);
	});
}

void PLSDualOutputMirror::onSourceRemove(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	auto source = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!source || !obs_source_is_scene(source) || obs_source_is_group(source))
		return;
	auto manager = PLSDualOutputManager::instance();
	if (manager->isSceneCollectionChanging())
		return;
	if (pls_current_is_main_thread() && manager->hasImplicitSceneCollectionChange()) {
		PLS_INFO(DUAL_OUTPUT_MODULE, "scene collection changed without a changing event; tearing down before source removal");
		manager->onSceneCollectionChanging();
		return;
	}
	const QString uuid = sourceUuid(source);
	const int generation = self->m_generation;
	pls_async_call_mt([self, uuid, generation]() {
		if (!self->m_syncActive || generation != self->m_generation)
			return;
		self->removeShadowForScene(uuid);
	});
}

void PLSDualOutputMirror::onSourceRename(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	auto source = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	// Groups are NOT obs_source_is_scene (their info id is "group") - test both, or the
	// group-rename branch below is unreachable.
	if (!source || (!obs_source_is_scene(source) && !obs_source_is_group(source)))
		return;
	// Group renames resync the owning scene (the shadow group name follows there);
	// plain scene renames rename the shadow scene directly.
	if (obs_source_is_group(source)) {
		const QString groupUuid = sourceUuid(source);
		const int generation = self->m_generation;
		pls_async_call_mt([self, groupUuid, generation]() {
			if (!self->m_syncActive || generation != self->m_generation)
				return;
			// Every scene referencing this group shows the new name. Iterate a COPY:
			// resyncSceneStructure rehooks groups and can rewrite the owner map.
			const QSet<QString> owners = self->m_groupToScene.value(groupUuid);
			if (!self->m_active) {
				self->queueBackgroundResync(owners);
				return;
			}
			for (const auto &sceneUuid : owners)
				self->resyncSceneStructure(sceneUuid);
		});
		return;
	}
	const QString uuid = sourceUuid(source);
	const QString newName = QString::fromUtf8(calldata_string(cd, "new_name"));
	const int generation = self->m_generation;
	pls_async_call_mt([self, uuid, newName, generation]() {
		if (!self->m_syncActive || generation != self->m_generation)
			return;
		self->renameShadowForScene(uuid, newName);
	});
}

void PLSDualOutputMirror::onSceneStructureChanged(void *data, calldata_t *cd)
{
	PLSDualOutputSourceTree::invalidateStructure();
	auto self = static_cast<PLSDualOutputMirror *>(data);
	auto scene = static_cast<obs_scene_t *>(calldata_ptr(cd, "scene"));
	if (!scene)
		return;
	const QString sceneUuid = sourceUuid(obs_scene_get_source(scene));
	const int generation = self->m_generation;
	pls_async_call_mt([self, sceneUuid, generation]() {
		if (!self->m_syncActive || generation != self->m_generation)
			return;
		QSet<QString> scenes{sceneUuid};
		// Include Preview in the same batch instead of resyncing it a second time.
		if (self->m_active && self->m_studioMode && !self->m_studioPreviewSceneUuid.isEmpty())
			scenes.insert(self->m_studioPreviewSceneUuid);
		self->queueBackgroundResync(scenes);
	});
}

void PLSDualOutputMirror::queueBackgroundResync(const QSet<QString> &sceneUuids)
{
	const bool alreadyQueued = !m_pendingStructureScenes.isEmpty();
	m_pendingStructureScenes.unite(sceneUuids);
	if (alreadyQueued || m_pendingStructureScenes.isEmpty())
		return;
	const int generation = m_generation;
	// The mirror is a process-lifetime singleton; stop() invalidates this work
	// through the generation before collection or module teardown.
	pls_async_call_mt([this, generation]() {
		if (!m_syncActive || generation != m_generation)
			return;
		QSet<QString> pending;
		pending.swap(m_pendingStructureScenes);
		const bool wasDeferred = std::exchange(m_deferShadowHotkeyCleanup, true);
		const auto hotkeyCleanup = qScopeGuard([this, wasDeferred]() {
			m_deferShadowHotkeyCleanup = wasDeferred;
			unregisterShadowHotkeys();
		});
		// Group moves notify only one parent; include all current co-owners before
		// resync rewrites the ownership map. Each scene is diffed once per batch.
		QSet<QString> affected = pending;
		for (auto it = m_groupToScene.constBegin(); it != m_groupToScene.constEnd(); ++it) {
			if (it.value().intersects(pending))
				affected.unite(it.value());
		}
		bool previewResynced = false;
		const auto resync = [this, &previewResynced](const QString &uuid) {
			OBSSourceAutoRelease source = obs_get_source_by_uuid(uuid.toUtf8().constData());
			if (source && !obs_source_removed(source) && isHorizontalScene(source)) {
				const bool isPreview = m_active && m_studioMode && uuid == m_studioPreviewSceneUuid;
				resyncSceneStructure(uuid, isPreview);
				previewResynced |= isPreview;
			}
		};
		// Let the paste target establish shared groups and their copied child layouts first.
		const QString pasteTarget = m_pasteWindowSceneUuid;
		if (m_pasteWindowArmed && !pasteTarget.isEmpty() && affected.remove(pasteTarget))
			resync(pasteTarget);
		for (const QString &uuid : affected)
			resync(uuid);
		if (m_active) {
			scheduleMixerRefresh("scene-structure");
			if (previewResynced)
				refreshStudioPreview(m_studioPreviewSceneUuid, false, false);
		}
	});
}

void PLSDualOutputMirror::onGroupStructureChanged(void *data, calldata_t *cd)
{
	PLSDualOutputSourceTree::invalidateStructure();
	auto self = static_cast<PLSDualOutputMirror *>(data);
	auto groupScene = static_cast<obs_scene_t *>(calldata_ptr(cd, "scene"));
	if (!groupScene)
		return;
	const QString groupUuid = sourceUuid(obs_scene_get_source(groupScene));
	const int generation = self->m_generation;
	pls_async_call_mt([self, groupUuid, generation]() {
		if (!self->m_syncActive || generation != self->m_generation)
			return;
		// The group's contents changed for EVERY scene referencing it. Copy first:
		// resyncSceneStructure rehooks groups and can rewrite the owner map.
		const QSet<QString> owners = self->m_groupToScene.value(groupUuid);
		self->queueBackgroundResync(owners);
	});
}

void PLSDualOutputMirror::onGroupFiltersChanged(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active)
		return; // Reconcile group filters when Dual Output is enabled again.
	auto source = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	QString filterUuid;
	int state = GroupFilterSettings;
	if (source && obs_source_get_type(source) == OBS_SOURCE_TYPE_FILTER) {
		filterUuid = sourceUuid(source);
		bool enabled;
		const char *name;
		if (calldata_get_bool(cd, "enabled", &enabled))
			state = GroupFilterEnabled;
		else if (calldata_get_string(cd, "new_name", &name))
			state = GroupFilterName;
		source = obs_filter_get_parent(source);
	}
	if (!source || !obs_source_is_group(source))
		return;
	const QString groupUuid = sourceUuid(source);
	// add/remove carry a filter; reorder only carries the group source.
	const bool rehook = filterUuid.isEmpty() && calldata_ptr(cd, "filter");
	const int generation = self->m_generation;
	pls_async_call_mt([self, groupUuid, filterUuid, state, rehook, generation]() {
		if (!self->m_active || generation != self->m_generation)
			return;
		self->queueGroupFilterSync(groupUuid, filterUuid, state, rehook);
	});
}

void PLSDualOutputMirror::queueGroupFilterSync(const QString &groupUuid, const QString &filterUuid, int state, bool rehook)
{
	// Signal callbacks can run on the video thread. Accumulate only after dispatch
	// to the UI thread, then flush once for all events received before that flush.
	const bool queued = !m_pendingGroupFilters.isEmpty();
	auto &changes = m_pendingGroupFilters[groupUuid];
	if (filterUuid.isEmpty()) {
		changes.chain = true;
		changes.rehook |= rehook;
	} else {
		changes.filters[filterUuid] |= state;
	}
	if (queued)
		return;
	const int generation = m_generation;
	pls_async_call_mt([this, generation]() {
		if (generation != m_generation)
			return; // start/stop clears pending events when changing generations.
		QHash<QString, GroupFilterChanges> pending;
		pending.swap(m_pendingGroupFilters);
		if (!m_active)
			return;
		for (auto it = pending.constBegin(); it != pending.constEnd(); ++it)
			syncGroupFilters(it.key(), it.value());
	});
}

void PLSDualOutputMirror::onSceneFiltersChanged(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active)
		return; // Reconcile filters on the next activation.
	auto source = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!source)
		return;
	const QString sceneUuid = sourceUuid(source);
	const int generation = self->m_generation;
	pls_async_call_mt([self, sceneUuid, generation]() {
		if (!self->m_active || generation != self->m_generation)
			return;
		self->resyncSceneFilters(sceneUuid);
		if (self->m_studioMode && sceneUuid == self->m_studioPreviewSceneUuid)
			self->refreshStudioPreview(sceneUuid, false, false);
	});
}

void PLSDualOutputMirror::onFilterRenamed(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active)
		return;
	auto filter = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!filter)
		return;
	obs_source_t *parent = obs_filter_get_parent(filter);
	if (!parent)
		return;
	// A rename breaks both the name-keyed hook bookkeeping and the by-name shadow
	// lookup - rebuild the shadow filter set (which also re-hooks with fresh names).
	const QString sceneUuid = sourceUuid(parent);
	const int generation = self->m_generation;
	pls_async_call_mt([self, sceneUuid, generation]() {
		if (!self->m_active || generation != self->m_generation)
			return;
		self->resyncSceneFilters(sceneUuid);
		if (self->m_studioMode && sceneUuid == self->m_studioPreviewSceneUuid)
			self->refreshStudioPreview(sceneUuid, false, false);
	});
}

void PLSDualOutputMirror::onFilterUpdated(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active)
		return;
	auto filter = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	if (!filter)
		return;
	obs_source_t *parent = obs_filter_get_parent(filter);
	if (!parent)
		return;
	const QString sceneUuid = sourceUuid(parent);
	const QString filterName = QString::fromUtf8(obs_source_get_name(filter));
	const int generation = self->m_generation;
	pls_async_call_mt([self, sceneUuid, filterName, generation]() {
		if (!self->m_active || generation != self->m_generation)
			return;
		self->syncFilterState(sceneUuid, filterName);
		if (self->m_studioMode && sceneUuid == self->m_studioPreviewSceneUuid)
			self->refreshStudioPreview(sceneUuid, false, false);
	});
}

void PLSDualOutputMirror::onItemVisible(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active)
		return;
	if (self->m_applyingThread.load() == QThread::currentThreadId())
		return;
	auto scene = static_cast<obs_scene_t *>(calldata_ptr(cd, "scene"));
	auto item = static_cast<obs_sceneitem_t *>(calldata_ptr(cd, "item"));
	if (!scene || !item)
		return;
	const QString ctxUuid = sourceUuid(obs_scene_get_source(scene));
	const int64_t itemId = obs_sceneitem_get_id(item);
	const bool value = calldata_bool(cd, "visible");
	const int generation = self->m_generation;
	pls_async_call_mt([self, ctxUuid, itemId, value, generation]() {
		if (!self->m_active || generation != self->m_generation)
			return;
		self->applyItemState(ctxUuid, itemId, ItemState::Visible, value);
		if (self->m_hookedScenes.contains(ctxUuid) || self->m_groupToScene.contains(ctxUuid))
			self->scheduleMixerRefresh("item-visible");
	});
}

void PLSDualOutputMirror::onItemLocked(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active)
		return;
	if (self->m_applyingThread.load() == QThread::currentThreadId())
		return;
	auto scene = static_cast<obs_scene_t *>(calldata_ptr(cd, "scene"));
	auto item = static_cast<obs_sceneitem_t *>(calldata_ptr(cd, "item"));
	if (!scene || !item)
		return;
	const QString ctxUuid = sourceUuid(obs_scene_get_source(scene));
	const int64_t itemId = obs_sceneitem_get_id(item);
	const bool value = calldata_bool(cd, "locked");
	const int generation = self->m_generation;
	pls_async_call_mt([self, ctxUuid, itemId, value, generation]() {
		if (!self->m_active || generation != self->m_generation)
			return;
		self->applyItemState(ctxUuid, itemId, ItemState::Locked, value);
	});
}

void PLSDualOutputMirror::onItemTransform(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active)
		return;
	if (self->m_applyingThread.load() == QThread::currentThreadId())
		return;
	auto scene = static_cast<obs_scene_t *>(calldata_ptr(cd, "scene"));
	if (!scene)
		return;
	const QString ctxUuid = sourceUuid(obs_scene_get_source(scene));
	const int generation = self->m_generation;
	pls_async_call_mt([self, ctxUuid, generation]() {
		if (!self->m_active || generation != self->m_generation || !self->m_studioMode)
			return;
		if (!self->studioPreviewAffectedByContext(ctxUuid) || self->m_studioPreviewRefreshQueued)
			return;
		self->m_studioPreviewRefreshQueued = true;
		pls_async_call_mt([self, generation]() {
			self->m_studioPreviewRefreshQueued = false;
			if (!self->m_active || generation != self->m_generation || !self->m_studioMode)
				return;
			self->refreshStudioPreview(self->m_studioPreviewSceneUuid, false, false);
		});
	});
}

void PLSDualOutputMirror::onItemSelect(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active)
		return;
	if (self->m_applyingThread.load() == QThread::currentThreadId())
		return;
	auto scene = static_cast<obs_scene_t *>(calldata_ptr(cd, "scene"));
	auto item = static_cast<obs_sceneitem_t *>(calldata_ptr(cd, "item"));
	if (!scene || !item)
		return;
	const QString ctxUuid = sourceUuid(obs_scene_get_source(scene));
	const int64_t itemId = obs_sceneitem_get_id(item);
	const int generation = self->m_generation;
	const uint64_t listRevision = self->m_listSelectionRevision;
	++self->m_highlightRevision;
	// Modifier state travels with the signal: by the time the queued apply runs the
	// user may have released Ctrl (fast click-release), misrouting a cross-side
	// multi-select as a plain click. Click-driven select signals fire on the UI thread.
	const bool ctrlHeld = isCtrlModifierOnly();
	const bool rightClickHeld = (QGuiApplication::mouseButtons() & Qt::RightButton) != 0;
	pls_async_call_mt([self, ctxUuid, itemId, generation, listRevision, ctrlHeld, rightClickHeld]() {
		if (!self->m_active || generation != self->m_generation || listRevision != self->m_listSelectionRevision)
			return;
		self->applyItemState(ctxUuid, itemId, ItemState::Selected, true, ctrlHeld, rightClickHeld);
	});
}

void PLSDualOutputMirror::onItemDeselect(void *data, calldata_t *cd)
{
	auto self = static_cast<PLSDualOutputMirror *>(data);
	if (!self->m_active)
		return;
	if (self->m_applyingThread.load() == QThread::currentThreadId())
		return;
	auto scene = static_cast<obs_scene_t *>(calldata_ptr(cd, "scene"));
	auto item = static_cast<obs_sceneitem_t *>(calldata_ptr(cd, "item"));
	if (!scene || !item)
		return;
	const QString ctxUuid = sourceUuid(obs_scene_get_source(scene));
	const int64_t itemId = obs_sceneitem_get_id(item);
	const int generation = self->m_generation;
	const uint64_t listRevision = self->m_listSelectionRevision;
	++self->m_highlightRevision;
	const bool ctrlHeld = isCtrlModifierOnly();
	const bool rightClickHeld = (QGuiApplication::mouseButtons() & Qt::RightButton) != 0;
	pls_async_call_mt([self, ctxUuid, itemId, generation, listRevision, ctrlHeld, rightClickHeld]() {
		if (!self->m_active || generation != self->m_generation || listRevision != self->m_listSelectionRevision)
			return;
		self->applyItemState(ctxUuid, itemId, ItemState::Selected, false, ctrlHeld, rightClickHeld);
	});
}

/* ------------------------------------------------------------------------- */
/* UI-thread mirror operations                                                */

namespace {
void deselectAllInScene(obs_scene_t *scene)
{
	if (!scene)
		return;
	std::vector<int64_t> ids;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			static_cast<std::vector<int64_t> *>(param)->push_back(obs_sceneitem_get_id(item));
			return true;
		},
		&ids);
	for (int64_t id : ids) {
		obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
		if (!item)
			continue;
		if (obs_sceneitem_selected(item))
			obs_sceneitem_select(item, false);
		if (obs_sceneitem_is_group(item))
			deselectAllInScene(obs_sceneitem_group_get_scene(item));
	}
}
}

void PLSDualOutputMirror::clearOppositeSelection(const QString &ctxUuid, bool fromShadow)
{
	ApplyingGuard guard(m_applyingThread);
	if (fromShadow) {
		// ctx is a shadow scene or shadow group: clear the paired horizontal scene.
		const QString shadowUuid = m_hookedShadows.contains(ctxUuid) ? ctxUuid : m_shadowGroupToScene.value(ctxUuid);
		OBSSourceAutoRelease shadowSource = obs_get_source_by_uuid(shadowUuid.toUtf8().constData());
		if (!shadowSource)
			return;
		OBSSourceAutoRelease hSceneSource = obs_get_source_by_uuid(shadowPairedUuid(shadowSource).toUtf8().constData());
		if (hSceneSource)
			deselectAllInScene(obs_scene_from_source(hSceneSource));
	} else {
		// ctx is a horizontal scene or horizontal group: clear the paired shadow scene.
		// A group can belong to several scenes - selecting inside the shared sub-scene
		// selects it in all of them, so all of their shadows must be cleared.
		QSet<QString> hSceneUuids;
		if (m_hookedScenes.contains(ctxUuid))
			hSceneUuids.insert(ctxUuid);
		else
			hSceneUuids = m_groupToScene.value(ctxUuid);
		for (const auto &hSceneUuid : hSceneUuids) {
			obs_scene_t *shadow = findShadowScene(hSceneUuid);
			if (shadow) {
				deselectAllInScene(shadow);
				obs_scene_release(shadow);
			}
		}
	}
}

PLSDualOutputMirror::Counterpart PLSDualOutputMirror::resolveCounterpart(const QString &ctxUuid, int64_t itemId) const
{
	return resolveCounterparts(ctxUuid, itemId).value(0);
}

QList<PLSDualOutputMirror::Counterpart> PLSDualOutputMirror::resolveCounterparts(const QString &ctxUuid, int64_t itemId) const
{
	QList<Counterpart> results;
	Counterpart result;

	// Horizontal scene -> shadow top-level mirror.
	if (m_hookedScenes.contains(ctxUuid)) {
		obs_scene_t *shadow = findShadowScene(ctxUuid);
		if (!shadow)
			return results;
		result.sceneHolder = OBSSource(obs_scene_get_source(shadow));
		for (const auto &vs : collectShadowItems(shadow)) {
			if (vs.pairedId == itemId) {
				result.item = vs.item;
				break;
			}
		}
		obs_scene_release(shadow);
		if (result.item)
			results.append(result);
		return results;
	}

	// Horizontal group child -> shadow group child, once per scene referencing the group.
	if (m_groupToScene.contains(ctxUuid)) {
		for (const auto &hSceneUuid : m_groupToScene.value(ctxUuid)) {
			OBSSourceAutoRelease hSceneSource = obs_get_source_by_uuid(hSceneUuid.toUtf8().constData());
			obs_scene_t *shadow = findShadowScene(hSceneUuid);
			if (!hSceneSource || !shadow) {
				if (shadow)
					obs_scene_release(shadow);
				continue;
			}
			Counterpart owner;
			owner.sceneHolder = OBSSource(obs_scene_get_source(shadow));
			if (obs_sceneitem_t *hGroupItem = findGroupItemBySourceUuid(obs_scene_from_source(hSceneSource), ctxUuid)) {
				const int64_t hGroupId = obs_sceneitem_get_id(hGroupItem);
				for (const auto &vs : collectShadowItems(shadow)) {
					if (!vs.isGroup || vs.pairedId != hGroupId)
						continue;
					if (obs_scene_t *vGroupScene = obs_sceneitem_group_get_scene(vs.item)) {
						for (const auto &cs : collectShadowItems(vGroupScene)) {
							if (cs.pairedId == itemId) {
								owner.item = cs.item;
								break;
							}
						}
					}
					break;
				}
			}
			obs_scene_release(shadow);
			if (owner.item)
				results.append(owner);
		}
		return results;
	}

	// Shadow scene -> horizontal top-level item (reverse: the shadow item carries the
	// paired horizontal id in its private settings).
	if (m_hookedShadows.contains(ctxUuid)) {
		OBSSourceAutoRelease shadowSource = obs_get_source_by_uuid(ctxUuid.toUtf8().constData());
		if (!shadowSource)
			return results;
		obs_scene_t *shadowScene = obs_scene_from_source(shadowSource);
		obs_sceneitem_t *vItem = shadowScene ? obs_scene_find_sceneitem_by_id(shadowScene, itemId) : nullptr;
		if (!vItem)
			return results;
		const QString hSceneUuid = shadowPairedUuid(shadowSource);
		OBSSourceAutoRelease hSceneSource = obs_get_source_by_uuid(hSceneUuid.toUtf8().constData());
		if (!hSceneSource)
			return results;
		result.sceneHolder = OBSSource(hSceneSource);
		result.item = obs_scene_find_sceneitem_by_id(obs_scene_from_source(hSceneSource), mirroredItemPairedId(vItem));
		if (result.item)
			results.append(result);
		return results;
	}

	// Shadow group child -> horizontal group child.
	if (m_shadowGroupToScene.contains(ctxUuid)) {
		const QString shadowUuid = m_shadowGroupToScene.value(ctxUuid);
		OBSSourceAutoRelease shadowSource = obs_get_source_by_uuid(shadowUuid.toUtf8().constData());
		OBSSourceAutoRelease vGroupSource = obs_get_source_by_uuid(ctxUuid.toUtf8().constData());
		if (!shadowSource || !vGroupSource)
			return results;
		obs_scene_t *vGroupScene = obs_group_from_source(vGroupSource);
		obs_sceneitem_t *vChild = vGroupScene ? obs_scene_find_sceneitem_by_id(vGroupScene, itemId) : nullptr;
		obs_sceneitem_t *vGroupItem = findGroupItemBySourceUuid(obs_scene_from_source(shadowSource), ctxUuid);
		if (!vChild || !vGroupItem)
			return results;
		const QString hSceneUuid = shadowPairedUuid(shadowSource);
		OBSSourceAutoRelease hSceneSource = obs_get_source_by_uuid(hSceneUuid.toUtf8().constData());
		if (!hSceneSource)
			return results;
		result.sceneHolder = OBSSource(hSceneSource);
		obs_sceneitem_t *hGroupItem = obs_scene_find_sceneitem_by_id(obs_scene_from_source(hSceneSource), mirroredItemPairedId(vGroupItem));
		if (!hGroupItem || !obs_sceneitem_is_group(hGroupItem))
			return results;
		if (obs_scene_t *hGroupScene = obs_sceneitem_group_get_scene(hGroupItem))
			result.item = obs_scene_find_sceneitem_by_id(hGroupScene, mirroredItemPairedId(vChild));
		if (result.item)
			results.append(result);
		return results;
	}

	return results;
}

obs_sceneitem_t *PLSDualOutputMirror::horizontalCounterpart(obs_sceneitem_t *vItem, OBSSource &sceneHolder) const
{
	if (!vItem)
		return nullptr;
	// The item's direct parent (shadow scene or shadow group sub-scene) is exactly the
	// signal context resolveCounterpart expects.
	obs_scene_t *parentScene = obs_sceneitem_get_scene(vItem);
	obs_source_t *parentSource = parentScene ? obs_scene_get_source(parentScene) : nullptr;
	if (!parentSource)
		return nullptr;
	Counterpart cp = resolveCounterpart(sourceUuid(parentSource), obs_sceneitem_get_id(vItem));
	sceneHolder = cp.sceneHolder;
	return cp.item;
}

obs_source_t *PLSDualOutputMirror::pairedHorizontalScene(const char *shadowSceneUuid) const
{
	if (!shadowSceneUuid || !*shadowSceneUuid)
		return nullptr;
	OBSSourceAutoRelease shadow = obs_get_source_by_uuid(shadowSceneUuid);
	if (!shadow)
		return nullptr;
	const QString hUuid = shadowPairedUuid(shadow);
	if (hUuid.isEmpty())
		return nullptr;
	return obs_get_source_by_uuid(hUuid.toUtf8().constData()); // addref'd, caller releases
}

PLSDualOutputMirror::ScopedEchoSuppression::ScopedEchoSuppression() : m_previous(instance()->m_applyingThread.load())
{
	instance()->m_applyingThread.store(QThread::currentThreadId());
}

PLSDualOutputMirror::ScopedEchoSuppression::~ScopedEchoSuppression()
{
	instance()->m_applyingThread.store(m_previous);
}

namespace {
// libobs item_select does not say WHICH UI drove it; the focus widget does: list
// clicks and list keyboard navigation focus the sources list, preview clicks focus
// the preview widget. Walk up from the focus widget looking for the OBS sources
// list (objectName "sources", class SourceTree*).
bool selectionDrivenBySourcesList()
{
	for (QWidget *widget = QApplication::focusWidget(); widget; widget = widget->parentWidget()) {
		if (widget->objectName() == QStringLiteral("sources") || QByteArray(widget->metaObject()->className()).contains("SourceTree"))
			return true;
	}
	return false;
}

} // namespace

void PLSDualOutputMirror::scheduleSourceTreeHighlight()
{
	if (!m_active || m_studioMode)
		return;
	OBSSourceAutoRelease current = obs_frontend_get_current_scene();
	if (!current)
		return;
	const QString sceneUuid = sourceUuid(current);
	const int generation = m_generation;
	const uint64_t revision = ++m_highlightRevision;
	pls_async_call_mt([this, sceneUuid, generation, revision]() { syncSourceTreeHighlight(sceneUuid, generation, revision, 0); });
}

void PLSDualOutputMirror::restoreSourceTreeSelection(int generation, int retry)
{
	if (m_active || generation != m_generation)
		return;
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	auto view = mainWindow ? mainWindow->findChild<QAbstractItemView *>(QStringLiteral("sources")) : nullptr;
	if (!view)
		return;

	const auto defer = [this, mainWindow, generation](int nextRetry) {
		QTimer::singleShot(25, mainWindow, [this, generation, nextRetry]() { restoreSourceTreeSelection(generation, nextRetry); });
	};
	if (QGuiApplication::mouseButtons() != Qt::NoButton) {
		defer(retry);
		return;
	}

	// UserOff removes the list-click repair hook. Drop portrait-only highlights so
	// clicking the same row can select its horizontal item through the native handler.
	// Read the current frontend mode: stop() has already cleared m_studioMode.
	OBSSourceAutoRelease current = obs_frontend_preview_program_mode_active() ? obs_frontend_get_current_preview_scene() : obs_frontend_get_current_scene();
	if (!current)
		return;
	if (!PLSDualOutputSourceTree::selectHorizontalItems(view, obs_scene_from_source(current))) {
		if (retry < 3)
			defer(retry + 1);
		else
			PLS_WARN(DUAL_OUTPUT_MODULE, "sources list selection could not be restored after dual output was disabled");
		return;
	}
	QMetaObject::invokeMethod(mainWindow, "UpdateContextBarDeferred", Qt::DirectConnection);
	QMetaObject::invokeMethod(mainWindow, "UpdateEditMenu", Qt::DirectConnection);
}

void PLSDualOutputMirror::syncSourceTreeHighlight(const QString &sceneUuid, int generation, uint64_t revision, int retry)
{
	if (!m_active || m_studioMode || generation != m_generation || revision != m_highlightRevision)
		return;
	OBSSourceAutoRelease current = obs_frontend_get_current_scene();
	if (!current || sourceUuid(current) != sceneUuid)
		return;
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	auto view = mainWindow ? mainWindow->findChild<QAbstractItemView *>(QStringLiteral("sources")) : nullptr;
	if (!view)
		return;

	// Drag/drop changes Qt rows before updating the OBS order. Never synchronize
	// from a model notification or while the user is still dragging/pressing.
	const auto defer = [this, mainWindow, sceneUuid, generation, revision](int nextRetry) {
		QTimer::singleShot(25, mainWindow, [this, sceneUuid, generation, revision, nextRetry]() { syncSourceTreeHighlight(sceneUuid, generation, revision, nextRetry); });
	};
	if (QGuiApplication::mouseButtons() != Qt::NoButton) {
		defer(retry);
		return;
	}

	ApplyingGuard guard(m_applyingThread);
	const auto snapshot = PLSDualOutputSourceTree::synchronize(view);
	PLSDualOutputSourceTree::ItemKeys selected;
	for (const auto &item : PLSDualOutputSourceTree::selectedItems(obs_scene_from_source(current)))
		selected.insert(PLSDualOutputSourceTree::itemKey(item));
	obs_scene_t *shadow = findShadowScene(sceneUuid);
	if (shadow) {
		for (const auto &item : PLSDualOutputSourceTree::selectedItems(shadow)) {
			OBSSource holder;
			if (obs_sceneitem_t *horizontal = horizontalCounterpart(item, holder))
				selected.insert(PLSDualOutputSourceTree::itemKey(horizontal));
		}
	}
	if (shadow)
		obs_scene_release(shadow);
	// Rebuild the complete highlight after a native model reset, preserving Ctrl
	// selections from either side without selecting any horizontal scene item.
	if (revision != m_highlightRevision)
		return;
	if (!PLSDualOutputSourceTree::selectItems(view, snapshot, selected)) {
		if (retry < 3)
			defer(retry + 1);
		else
			PLS_WARN(DUAL_OUTPUT_MODULE, "sources list changed during synchronization; highlight update skipped");
		return;
	}
	QMetaObject::invokeMethod(mainWindow, "UpdateContextBarDeferred", Qt::DirectConnection);
	QMetaObject::invokeMethod(mainWindow, "UpdateEditMenu", Qt::DirectConnection);
}

void PLSDualOutputMirror::applyItemState(const QString &ctxUuid, int64_t itemId, ItemState state, bool value, bool ctrlHeld, bool rightClickHeld)
{
	if (m_studioMode) {
		// Studio Mode has no horizontal-to-portrait item-state propagation.  The
		// displayed portrait Program is an unhooked clone, so its direct edits stay
		// local and are written back only when that Program is retired or selected
		// again as Preview.  Horizontal visibility and lock changes are composition
		// edits too; they must not overwrite portrait staging.
		// visibility for SHARED sources (group children / nested
		// scenes) is picked up from Preview when the NEXT Program clone is built in
		// cloneStudioProgramItems(), so a hide takes effect at Transition like the
		// horizontal side. No immediate propagation happens here: until Transition the
		// old clone keeps showing the shared source (audio keeps playing), matching
		// Studio Mode semantics on both canvases.
		return;
	}
	ApplyingGuard guard(m_applyingThread);

	// Selection semantics: each preview
	// selects only its own canvas; ONLY the sources list selects both sides. Visible
	// and locked stay strictly bidirectional.
	if (state == ItemState::Selected) {
		// Old-PRISM cross-side multi-select: while Ctrl is held, each preview
		// manages its own selection additively and the opposite side stays untouched
		// (no clearing, no paired-deselect propagation) - the same net effect as
		// DoCtrlSelect toggling one item of the single shared scene in old PRISM.
		// ctrlHeld was sampled in the trampoline at signal time (see the declaration).
		const bool fromShadow = m_hookedShadows.contains(ctxUuid) || m_shadowGroupToScene.contains(ctxUuid);
		if (fromShadow) {
			// Vertical preview owns the working focus: clear the horizontal selection.
			// (The vertical empty-click clears the horizontal side in the preview
			// widget itself - there is no select signal to route in that case.)
			if (value && !ctrlHeld && !rightClickHeld)
				clearOppositeSelection(ctxUuid, true);

			scheduleSourceTreeHighlight();
			return;
		}
		if (!selectionDrivenBySourcesList()) {
			// Horizontal preview owns the working focus: clear the vertical selection.
			if (value) {
				if (!ctrlHeld && !rightClickHeld)
					clearOppositeSelection(ctxUuid, false);

				// This signal already identifies the horizontal item, including group context.
				scheduleSourceTreeHighlight();
				return;
			}
			scheduleSourceTreeHighlight();
			if (ctrlHeld)
				return; // Ctrl toggle-off stays side-local (items are independent)
			// Horizontal-preview DESELECTS fall through and mirror to the shadow
			// counterpart: an empty click natively deselects everything, and both
			// sides must end deselected (old-PRISM whole-scene semantics).
		}
	}

	// A shared group's child has one counterpart per owning scene - all of them follow.
	const auto counterparts = resolveCounterparts(ctxUuid, itemId);
	if (counterparts.isEmpty())
		return;

	for (const auto &cp : counterparts) {
		switch (state) {
		case ItemState::Visible:
			if (obs_sceneitem_visible(cp.item) != value)
				obs_sceneitem_set_visible(cp.item, value);
			break;
		case ItemState::Locked:
			if (obs_sceneitem_locked(cp.item) != value)
				obs_sceneitem_set_locked(cp.item, value);
			break;
		case ItemState::Selected:
			if (obs_sceneitem_selected(cp.item) != value)
				obs_sceneitem_select(cp.item, value);
			break;
		}
	}
}

void PLSDualOutputMirror::inheritSceneLayout(obs_source_t *destination, const QString &originUuid)
{
	if (originUuid.isEmpty() || originUuid == sourceUuid(destination) || obs_obj_is_private(destination))
		return;
	OBSSourceAutoRelease origin = obs_get_source_by_uuid(originUuid.toUtf8().constData());
	if (!origin || obs_source_removed(origin) || obs_obj_is_private(origin) || !isHorizontalScene(origin))
		return;
	OBSSceneAutoRelease existingShadow = findShadowScene(sourceUuid(destination));
	if (existingShadow)
		return; // Never overwrite an already restored or user-edited composition.
	OBSSceneAutoRelease originShadow = findShadowScene(originUuid);
	if (!originShadow)
		return;

	obs_scene_t *destinationScene = obs_scene_from_source(destination);
	const auto originalItems = snapshotHorizontalScene(obs_scene_from_source(origin));
	const auto destinationItems = snapshotHorizontalScene(destinationScene);
	// OBS 33 duplicates group sources even under OBS_SCENE_DUP_REFS. Ordinary
	// sources and order are preserved, but item IDs are allocated again in each
	// scene/group. Validate both levels before writing, including repeated sources.
	if (originalItems.size() != destinationItems.size()) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "scene layout inheritance skipped for '%s': item count changed", obs_source_get_name(destination));
		return;
	}
	for (size_t i = 0; i < originalItems.size(); ++i) {
		const auto &original = originalItems[i];
		const auto &copy = destinationItems[i];
		if (original.isGroup != copy.isGroup || (!original.isGroup && original.source != copy.source)) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "scene layout inheritance skipped for '%s': source order changed", obs_source_get_name(destination));
			return;
		}
		if (original.children.size() != copy.children.size()) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "scene layout inheritance skipped for '%s': group item count changed", obs_source_get_name(destination));
			return;
		}
		for (size_t j = 0; j < original.children.size(); ++j) {
			if (original.children[j].source != copy.children[j].source || original.children[j].isGroup != copy.children[j].isGroup) {
				PLS_WARN(DUAL_OUTPUT_MODULE, "scene layout inheritance skipped for '%s': group source order changed", obs_source_get_name(destination));
				return;
			}
		}
	}

	// Build local indexes in one enumeration, including destination items. Using
	// collectShadowItems or finding each destination by ID would still repeatedly
	// scan libobs's linked list. Keep item refs while applying layouts outside the lock.
	using ItemIndex = QHash<QPair<int64_t, bool>, OBSSceneItem>;
	const auto indexItems = [](obs_scene_t *scene, bool paired) {
		ItemIndex items;
		struct Context {
			ItemIndex &items;
			bool paired;
		} context{items, paired};
		obs_scene_enum_items(
			scene,
			[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
				auto &ctx = *static_cast<Context *>(param);
				const auto key = qMakePair(ctx.paired ? mirroredItemPairedId(item) : obs_sceneitem_get_id(item), obs_sceneitem_is_group(item));
				if (!ctx.items.contains(key))
					ctx.items.insert(key, OBSSceneItem(item)); // Preserve first-match behavior.
				return true;
			},
			&context);
		return items;
	};
	const auto shadowItems = indexItems(originShadow, true);
	const auto destinationItemIndex = indexItems(destinationScene, false);
	int inherited = 0;
	for (size_t i = 0; i < originalItems.size(); ++i) {
		const auto shadowItem = shadowItems.constFind(qMakePair(originalItems[i].id, originalItems[i].isGroup));
		if (shadowItem == shadowItems.constEnd())
			continue;
		// Seed the destination only. Its first structural resync restores this
		// snapshot with its OWN paired ID, including children of copied groups.
		persistLayout(destinationItemIndex.value(qMakePair(destinationItems[i].id, destinationItems[i].isGroup)), shadowItem.value());
		if (originalItems[i].isGroup && originalItems[i].source != destinationItems[i].source) {
			obs_scene_t *shadowGroup = obs_sceneitem_group_get_scene(shadowItem.value());
			obs_scene_t *destinationGroup = obs_group_from_source(destinationItems[i].source);
			if (shadowGroup && destinationGroup) {
				const auto shadowChildren = indexItems(shadowGroup, true);
				const auto destinationChildren = indexItems(destinationGroup, false);
				for (size_t j = 0; j < originalItems[i].children.size(); ++j) {
					const auto &originalChild = originalItems[i].children[j];
					const auto &destinationChild = destinationItems[i].children[j];
					const auto shadowChild = shadowChildren.constFind(qMakePair(originalChild.id, originalChild.isGroup));
					if (shadowChild != shadowChildren.constEnd())
						persistLayout(destinationChildren.value(qMakePair(destinationChild.id, destinationChild.isGroup)), shadowChild.value());
				}
			}
		}
		++inherited;
	}
	PLS_INFO(DUAL_OUTPUT_MODULE, "inherited %d/%d vertical layout(s) from '%s' into '%s'", inherited, int(destinationItems.size()), obs_source_get_name(origin), obs_source_get_name(destination));
}

void PLSDualOutputMirror::prepareSceneLayout(obs_source_t *source, bool inheritLayout)
{
	if (!source || obs_obj_is_private(source) || !isHorizontalScene(source))
		return;
	const QString uuid = sourceUuid(source);
	// Consume the independent layout tag once, including when the parent is gone.
	// Keep an owned string: replacing the obs_data value invalidates its char pointer.
	OBSDataAutoRelease settings = obs_source_get_private_settings(source);
	const QString layoutOrigin = QString::fromUtf8(obs_data_get_string(settings, PRIV_KEY_LAYOUT_ORIGIN_SCENE_UUID));
	obs_data_set_string(settings, PRIV_KEY_LAYOUT_ORIGIN_SCENE_UUID, uuid.toUtf8().constData());
	if (inheritLayout)
		inheritSceneLayout(source, layoutOrigin);
}

bool PLSDualOutputMirror::prepareShadowForScene(const QString &hSceneUuid, bool inheritLayout)
{
	OBSSourceAutoRelease hSource = obs_get_source_by_uuid(hSceneUuid.toUtf8().constData());
	if (!hSource)
		return false;

	attachSceneSignals(hSource);
	prepareSceneLayout(hSource, inheritLayout);

	obs_scene_t *shadow = findShadowScene(hSceneUuid);
	if (!shadow) {
		shadow = obs_canvas_scene_create(m_canvas, obs_source_get_name(hSource));
		if (!shadow) {
			PLS_ERROR(DUAL_OUTPUT_MODULE, "failed to create shadow scene for '%s'", obs_source_get_name(hSource));
			return false;
		}
		OBSDataAutoRelease priv = obs_source_get_private_settings(obs_scene_get_source(shadow));
		obs_data_set_string(priv, PRIV_KEY_H_SCENE_UUID, hSceneUuid.toUtf8().constData());
		PLS_INFO(DUAL_OUTPUT_MODULE, "shadow scene created for '%s'", obs_source_get_name(hSource));
	} else if (QString::fromUtf8(obs_source_get_name(obs_scene_get_source(shadow))) != QString::fromUtf8(obs_source_get_name(hSource))) {
		// Refresh a stale shadow name (renames that happened while mirroring was off).
		obs_source_set_name(obs_scene_get_source(shadow), obs_source_get_name(hSource));
	}
	attachShadowSignals(obs_scene_get_source(shadow));
	obs_scene_release(shadow);
	return true;
}

void PLSDualOutputMirror::ensureShadowForScene(const QString &hSceneUuid, bool commit)
{
	if (!prepareShadowForScene(hSceneUuid))
		return;

	resyncSceneStructure(hSceneUuid, commit);
	if (m_active)
		resyncSceneFilters(hSceneUuid);

	// Shadow creation is deferred behind the frontend's synchronous scene switch: when
	// the paired scene is already current, channel 0 must be rebound now or the
	// vertical canvas stays black until the next scene change.
	OBSSourceAutoRelease current = obs_frontend_get_current_scene();
	if (!m_studioMode && !commit && current && sourceUuid(current) == hSceneUuid)
		bindCurrentScene();
}

void PLSDualOutputMirror::removeShadowForScene(const QString &hSceneUuid)
{
	detachSceneSignals(hSceneUuid);
	obs_scene_t *shadow = findShadowScene(hSceneUuid);
	if (!shadow)
		return;
	detachShadowSignals(sourceUuid(obs_scene_get_source(shadow)));
	// Undo of a scene removal recreates the scene; tombstones give the recreated
	// mirrors their old vertical layouts back.
	recordSceneTombstones(shadow, hSceneUuid);
	obs_canvas_scene_remove(shadow);
	obs_scene_release(shadow);
	PLS_INFO(DUAL_OUTPUT_MODULE, "shadow scene removed");
}

// Watches the main preview for plain left releases: an empty click that had
// nothing to deselect emits no libobs signal, so the mirror re-checks the
// horizontal selection AFTER the native handler ran (the filter fires first).
// Ctrl is excluded - a native Ctrl click on empty space deselects nothing.
class PLSDualOutputHPreviewWatcher : public QObject {
public:
	using QObject::QObject;

protected:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		if (event->type() == QEvent::MouseButtonRelease) {
			auto mouse = static_cast<QMouseEvent *>(event);
			if (mouse->button() == Qt::LeftButton && !(mouse->modifiers() & Qt::ControlModifier))
				pls_async_call_mt([]() { PLSDualOutputMirror::instance()->clearShadowSelectionIfHorizontalEmpty(); });
		}
		return QObject::eventFilter(watched, event);
	}
};

static bool hasSelectedItems(obs_scene_t *scene)
{
	if (!scene)
		return false;
	struct Ctx {
		bool found = false;
	} ctx;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			if (obs_sceneitem_selected(item)) {
				static_cast<Ctx *>(param)->found = true;
				return false;
			}
			return true;
		},
		&ctx);
	return ctx.found;
}

void PLSDualOutputMirror::hookClipboardActions()
{
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	if (!mainWindow)
		return;

	const auto hook = [this, mainWindow](const char *name, auto handler) {
		QAction *action = mainWindow->findChild<QAction *>(QString::fromUtf8(name));
		if (!action) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "main window action '%s' not found; pasted items fall back to the default vertical layout", name);
			return QMetaObject::Connection();
		}
		return QObject::connect(action, &QAction::triggered, action, handler);
	};

	if (QAction *copyAction = mainWindow->findChild<QAction *>(QStringLiteral("actionCopySource"))) {
		m_copyAction = copyAction; // saved so unhook rebuilds the native slot the disconnect below drops
		QObject::disconnect(copyAction, &QAction::triggered, nullptr, nullptr);
		m_copyHook = QObject::connect(copyAction, &QAction::triggered, mainWindow, [this, mainWindow]() {
			if (m_studioMode) {
				// The native clipboard belongs to Preview; the portrait Program selection
				// and any layout snapshot from a previous normal-mode copy must stay out.
				m_copiedLayouts.clear();
				m_pasteWindowArmed = false;
				if (!QMetaObject::invokeMethod(mainWindow, "on_actionCopySource_triggered", Qt::DirectConnection))
					PLS_WARN(DUAL_OUTPUT_MODULE, "Studio copy skipped: native copy slot unavailable");
				return;
			}
			OBSSourceAutoRelease shadowSource = PLSDualOutputMirror::instance()->currentShadowSceneSource();
			obs_scene_t *vScene = shadowSource ? obs_scene_from_source(shadowSource) : nullptr;
			if (vScene && hasSelectedItems(vScene)) {
				copySelectionViaHorizontal(vScene);
			} else {
				QMetaObject::invokeMethod(mainWindow, "on_actionCopySource_triggered", Qt::DirectConnection);
				PLSDualOutputMirror::instance()->snapshotClipboardLayouts();
			}
		});
	}

	if (QAction *removeAction = mainWindow->findChild<QAction *>(QStringLiteral("actionRemoveSource"))) {
		m_removeAction = removeAction; // saved so unhook rebuilds the native slot the disconnect below drops
		QObject::disconnect(removeAction, &QAction::triggered, nullptr, nullptr);
		m_removeHook = QObject::connect(removeAction, &QAction::triggered, mainWindow, [this, mainWindow]() {
			if (m_studioMode) {
				// SourceTree edits Preview even when the portrait Program retains a selection.
				if (!QMetaObject::invokeMethod(mainWindow, "on_actionRemoveSource_triggered", Qt::DirectConnection))
					PLS_WARN(DUAL_OUTPUT_MODULE, "Studio remove skipped: native remove slot unavailable");
				return;
			}
			OBSSourceAutoRelease shadowSource = PLSDualOutputMirror::instance()->currentShadowSceneSource();
			obs_scene_t *vScene = shadowSource ? obs_scene_from_source(shadowSource) : nullptr;
			if (vScene && hasSelectedItems(vScene)) {
				removeSelectionViaHorizontal(vScene);
			} else {
				QMetaObject::invokeMethod(mainWindow, "on_actionRemoveSource_triggered", Qt::DirectConnection);
			}
		});
	}

	m_pasteRefHook = hook("actionPasteRef", [this]() { armPasteWindow(false); });
	m_pasteDupHook = hook("actionPasteDup", [this]() { armPasteWindow(true); });

	// Preview highlighting can select a row without selecting its horizontal item.
	// Reconcile even when the list selection does not change. Use clicked so Qt has
	// completed release-time selection changes (including Ctrl/Shift multi-selection).
	if (auto view = qobject_cast<QAbstractItemView *>(mainWindow->findChild<QWidget *>(QStringLiteral("sources"))))
		m_sourcesClickHook = QObject::connect(view, &QAbstractItemView::clicked, view, [this](const QModelIndex &) { syncSelectionFromList(); });
	else
		PLS_WARN(DUAL_OUTPUT_MODULE, "sources list view not found; list clicks on already-selected rows will not re-mirror the selection");

	if (QWidget *hPreview = mainWindow->findChild<QWidget *>(QStringLiteral("preview"))) {
		m_hPreviewWatcher = new PLSDualOutputHPreviewWatcher(hPreview); // parented: dies with the preview
		hPreview->installEventFilter(m_hPreviewWatcher);
	} else {
		PLS_WARN(DUAL_OUTPUT_MODULE, "main preview widget not found; horizontal empty clicks will not clear the vertical selection");
	}
}

void PLSDualOutputMirror::unhookClipboardActions()
{
	QObject::disconnect(m_copyHook);
	QObject::disconnect(m_removeHook);
	QObject::disconnect(m_pasteRefHook);
	QObject::disconnect(m_pasteDupHook);
	QObject::disconnect(m_sourcesClickHook);
	m_copyHook = {};

	// Rebuild the native remove/copy slots that hookClipboardActions severed. Its
	// disconnect(action, &QAction::triggered, nullptr, nullptr) dropped EVERY
	// receiver - including the on_action*_triggered connections established by
	// setupUi/connectSlotsByName - and dropping only our own hook on stop() left
	// these actions with zero receivers, so remove/copy source silently did nothing
	// after a dual-output off. SIGNAL/SLOT string connection matches
	// connectSlotsByName's semantics and avoids an OBSBasic.hpp dependency here.
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	if (m_removeAction && mainWindow)
		QObject::connect(m_removeAction, SIGNAL(triggered()), mainWindow, SLOT(on_actionRemoveSource_triggered()));
	if (m_copyAction && mainWindow)
		QObject::connect(m_copyAction, SIGNAL(triggered()), mainWindow, SLOT(on_actionCopySource_triggered()));
	m_removeAction = nullptr;
	m_copyAction = nullptr;

	m_removeHook = {};
	m_pasteRefHook = {};
	m_pasteDupHook = {};
	m_sourcesClickHook = {};
	if (m_hPreviewWatcher) {
		m_hPreviewWatcher->deleteLater(); // also removes the event filter
		m_hPreviewWatcher = nullptr;
	}
}

void PLSDualOutputMirror::clearShadowSelectionIfHorizontalEmpty()
{
	if (!m_active || m_studioMode)
		return;
	// A locked main preview ignores clicks entirely - nothing to mirror.
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	QAction *lockPreview = mainWindow ? mainWindow->findChild<QAction *>(QStringLiteral("actionLockPreview")) : nullptr;
	if (lockPreview && lockPreview->isChecked())
		return;

	OBSSourceAutoRelease hSceneSource = obs_frontend_get_current_scene();
	obs_scene_t *hScene = hSceneSource ? obs_scene_from_source(hSceneSource) : nullptr;
	if (!hScene)
		return;

	// Any surviving horizontal selection means the click hit something.
	struct SelCheck {
		bool selected = false;
	} check;
	obs_scene_enum_items(
		hScene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			auto check = static_cast<SelCheck *>(param);
			if (obs_sceneitem_selected(item)) {
				check->selected = true;
				return false;
			}
			if (obs_sceneitem_is_group(item)) {
				if (obs_scene_t *groupScene = obs_sceneitem_group_get_scene(item)) {
					obs_scene_enum_items(
						groupScene,
						[](obs_scene_t *, obs_sceneitem_t *child, void *param) {
							auto check = static_cast<SelCheck *>(param);
							if (obs_sceneitem_selected(child)) {
								check->selected = true;
								return false;
							}
							return true;
						},
						param);
				}
			}
			return !check->selected;
		},
		&check);
	if (check.selected)
		return;

	obs_scene_t *shadow = findShadowScene(sourceUuid(hSceneSource));
	if (!shadow)
		return;
	ApplyingGuard guard(m_applyingThread);
	deselectAllInScene(shadow);
	obs_scene_release(shadow);
	scheduleSourceTreeHighlight();
}

void PLSDualOutputMirror::syncSelectionFromList()
{
	if (!m_active || m_studioMode)
		return;
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	auto view = mainWindow ? mainWindow->findChild<QAbstractItemView *>(QStringLiteral("sources")) : nullptr;
	if (!view || !view->model() || !view->selectionModel())
		return;
	++m_listSelectionRevision;
	++m_highlightRevision;

	// Qt has completed the click's Ctrl/Shift handling. Save its full selection
	// before native item-select signals can change it during reconciliation.
	QList<QPersistentModelIndex> selectedRows;
	for (const auto &index : view->selectionModel()->selectedRows())
		selectedRows.push_back(index);
	const QPersistentModelIndex currentIndex(view->currentIndex());

	OBSSourceAutoRelease hSceneSource = obs_frontend_get_current_scene();
	if (!hSceneSource)
		return;
	obs_scene_t *hScene = obs_scene_from_source(hSceneSource);
	if (!hScene)
		return;
	obs_scene_t *shadow = findShadowScene(sourceUuid(hSceneSource));
	if (!shadow)
		return;

	ApplyingGuard applying(m_applyingThread);
	{
		QSignalBlocker blocker(view->selectionModel());
		deselectAllInScene(hScene);
		view->selectionModel()->clearSelection();
	}
	QItemSelection selection;
	for (const auto &index : selectedRows) {
		if (index.isValid())
			selection.select(index, index);
	}
	// Native SourceTree::selectionChanged knows the exact items bound to these
	// rows, including same-name duplicates and group children. No identity roles
	// or frontend C++ linkage are needed in the plugin.
	view->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
	if (currentIndex.isValid())
		view->selectionModel()->setCurrentIndex(currentIndex, QItemSelectionModel::NoUpdate);
	if (selection.isEmpty()) {
		QMetaObject::invokeMethod(mainWindow, "UpdateContextBarDeferred", Qt::DirectConnection);
		QMetaObject::invokeMethod(mainWindow, "UpdateEditMenu", Qt::DirectConnection);
	}
	const auto hItems = snapshotHorizontalScene(hScene);

	for (const auto &h : hItems) {
		for (const auto &vs : collectShadowItems(shadow)) {
			if (vs.pairedId != h.id || vs.isGroup != h.isGroup)
				continue;
			if (obs_sceneitem_selected(vs.item) != h.selected)
				obs_sceneitem_select(vs.item, h.selected);
			if (h.isGroup) {
				if (obs_scene_t *vGroupScene = obs_sceneitem_group_get_scene(vs.item)) {
					for (const auto &cs : collectShadowItems(vGroupScene)) {
						for (const auto &c : h.children) {
							if (c.id == cs.pairedId && obs_sceneitem_selected(cs.item) != c.selected)
								obs_sceneitem_select(cs.item, c.selected);
						}
					}
				}
			}
			break;
		}
	}
	obs_scene_release(shadow);
}

// Captures the vertical layouts behind what the native copy just put on its
// clipboard (= the currently selected horizontal items, locked included), in scene
// order so a duplicate paste can match positionally. Items without a mirrored
// layout become placeholders to keep positions aligned; selected groups are
// excluded because a pasted group never consumes a cursor entry (the group mirror
// path skips restoreCarriedLayout), so a group entry would shift every later
// positional match by one. Selected group children ride along because the native
// paste recreates them as top-level items.
void PLSDualOutputMirror::snapshotClipboardLayouts()
{
	if (!m_active)
		return;
	m_copiedLayouts.clear();
	m_pasteWindowArmed = false;
	OBSSourceAutoRelease current = obs_frontend_get_current_scene();
	obs_scene_t *hScene = current ? obs_scene_from_source(current) : nullptr;
	if (!hScene)
		return;
	obs_scene_t *shadow = findShadowScene(sourceUuid(current));
	if (!shadow)
		return;

	// Two-phase (ids inside the enum, lookups after) to stay out of the enum lock.
	struct TopEntry {
		int64_t id = 0;
		bool selected = false;
		bool isGroup = false;
	};
	std::vector<TopEntry> topEntries;
	obs_scene_enum_items(
		hScene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			static_cast<std::vector<TopEntry> *>(param)->push_back({obs_sceneitem_get_id(item), obs_sceneitem_selected(item), obs_sceneitem_is_group(item)});
			return true;
		},
		&topEntries);

	const auto shadowTop = collectShadowItems(shadow);
	const auto shadowLayoutFor = [&shadowTop](int64_t pairedId, LayoutSnapshot &snap) {
		for (const auto &vs : shadowTop) {
			if (vs.pairedId == pairedId && !vs.isGroup) {
				snap.layout = captureCarried(vs.item);
				snap.hasLayout = true;
				return;
			}
		}
	};

	for (const auto &entry : topEntries) {
		obs_sceneitem_t *hItem = obs_scene_find_sceneitem_by_id(hScene, entry.id);
		if (!hItem)
			continue;
		if (entry.selected && !entry.isGroup) {
			LayoutSnapshot snap;
			snap.sourceUuid = sourceUuid(obs_sceneitem_get_source(hItem));
			shadowLayoutFor(entry.id, snap);
			m_copiedLayouts.append(snap);
		}
		if (entry.selected && entry.isGroup) {
			// Whole-group copy: the group's own vertical transform plus every
			// child's, in horizontal group order (paste matches by child id for
			// reference pastes, by order for duplicated groups).
			LayoutSnapshot snap;
			snap.sourceUuid = sourceUuid(obs_sceneitem_get_source(hItem));
			snap.isGroup = true;
			for (const auto &vs : shadowTop) {
				if (vs.pairedId != entry.id || !vs.isGroup)
					continue;
				snap.layout = captureCarried(vs.item);
				snap.hasLayout = true;
				obs_scene_t *hGroupScene = obs_sceneitem_group_get_scene(hItem);
				obs_scene_t *vGroupScene = obs_sceneitem_group_get_scene(vs.item);
				if (hGroupScene && vGroupScene) {
					std::vector<int64_t> orderedChildIds;
					obs_scene_enum_items(
						hGroupScene,
						[](obs_scene_t *, obs_sceneitem_t *child, void *param) {
							static_cast<std::vector<int64_t> *>(param)->push_back(obs_sceneitem_get_id(child));
							return true;
						},
						&orderedChildIds);
					const auto shadowChildren = collectShadowItems(vGroupScene);
					for (int64_t childId : orderedChildIds) {
						for (const auto &cs : shadowChildren) {
							if (cs.pairedId == childId) {
								snap.children.append({childId, captureCarried(cs.item)});
								break;
							}
						}
					}
				}
				break;
			}
			m_copiedLayouts.append(snap);
		}
		if (!entry.isGroup)
			continue;
		// Selected children copy (and paste back) individually even when their
		// group is not selected. Their mirrored layout lives in the shadow group.
		obs_scene_t *hGroupScene = obs_sceneitem_group_get_scene(hItem);
		if (!hGroupScene)
			continue;
		std::vector<int64_t> childIds;
		obs_scene_enum_items(
			hGroupScene,
			[](obs_scene_t *, obs_sceneitem_t *child, void *param) {
				if (obs_sceneitem_selected(child))
					static_cast<std::vector<int64_t> *>(param)->push_back(obs_sceneitem_get_id(child));
				return true;
			},
			&childIds);
		if (childIds.empty())
			continue;
		obs_scene_t *vGroupScene = nullptr;
		for (const auto &vs : shadowTop) {
			if (vs.pairedId == entry.id && vs.isGroup) {
				vGroupScene = obs_sceneitem_group_get_scene(vs.item);
				break;
			}
		}
		const auto shadowChildren = vGroupScene ? collectShadowItems(vGroupScene) : std::vector<ShadowItem>();
		for (int64_t childId : childIds) {
			obs_sceneitem_t *hChild = obs_scene_find_sceneitem_by_id(hGroupScene, childId);
			if (!hChild)
				continue;
			LayoutSnapshot snap;
			snap.sourceUuid = sourceUuid(obs_sceneitem_get_source(hChild));
			for (const auto &cs : shadowChildren) {
				if (cs.pairedId == childId) {
					snap.layout = captureCarried(cs.item);
					snap.hasLayout = true;
					break;
				}
			}
			m_copiedLayouts.append(snap);
		}
	}
	obs_scene_release(shadow);
	PLS_INFO(DUAL_OUTPUT_MODULE, "clipboard layout snapshot: %d entries", int(m_copiedLayouts.size()));
}

void PLSDualOutputMirror::armPasteWindow(bool duplicate)
{
	if (!m_active || m_copiedLayouts.isEmpty())
		return;
	m_pasteWindowArmed = true;
	m_pasteWindowDuplicate = duplicate;
	m_pasteMatchCursor = 0;
	for (auto &snap : m_copiedLayouts)
		snap.used = false; // each paste consumes the snapshot afresh
	// Studio pastes land in Preview, not Program. Only the actual target's resync
	// may consume or disarm the window; another scene draining first must leave
	// the snapshots available for the pasted mirrors.
	OBSSourceAutoRelease current = m_studioMode ? obs_frontend_get_current_preview_scene() : obs_frontend_get_current_scene();
	m_pasteWindowSceneUuid = current ? sourceUuid(current) : QString();
	PLS_INFO(DUAL_OUTPUT_MODULE, "paste window armed on scene '%s': %d snapshots, mode %s", current ? obs_source_get_name(current) : "?", int(m_copiedLayouts.size()),
		 duplicate ? "duplicate" : "reference");
}

PLSDualOutputMirror::CarriedLayout PLSDualOutputMirror::captureCarried(obs_sceneitem_t *item)
{
	CarriedLayout layout;
	obs_sceneitem_get_info2(item, &layout.info);
	obs_sceneitem_get_crop(item, &layout.crop);
	layout.scaleFilter = obs_sceneitem_get_scale_filter(item);
	layout.blendingMethod = obs_sceneitem_get_blending_method(item);
	layout.blendingMode = obs_sceneitem_get_blending_mode(item);
	return layout;
}

void PLSDualOutputMirror::applyCarried(obs_sceneitem_t *item, const CarriedLayout &layout)
{
	obs_transform_info info = layout.info;
	obs_sceneitem_crop crop = layout.crop;
	obs_sceneitem_set_info2(item, &info);
	obs_sceneitem_set_crop(item, &crop);
	obs_sceneitem_set_scale_filter(item, layout.scaleFilter);
	obs_sceneitem_set_blending_method(item, layout.blendingMethod);
	obs_sceneitem_set_blending_mode(item, layout.blendingMode);
}

void PLSDualOutputMirror::persistLayout(obs_sceneitem_t *horizontalItem, obs_sceneitem_t *verticalItem)
{
	if (!horizontalItem || !verticalItem)
		return;

	const CarriedLayout layout = captureCarried(verticalItem);
	OBSDataAutoRelease stored = obs_data_create();
	obs_data_set_int(stored, "version", VERTICAL_LAYOUT_VERSION);
	obs_data_set_double(stored, "pos_x", layout.info.pos.x);
	obs_data_set_double(stored, "pos_y", layout.info.pos.y);
	obs_data_set_double(stored, "scale_x", layout.info.scale.x);
	obs_data_set_double(stored, "scale_y", layout.info.scale.y);
	obs_data_set_double(stored, "rot", layout.info.rot);
	obs_data_set_int(stored, "alignment", layout.info.alignment);
	obs_data_set_int(stored, "bounds_alignment", layout.info.bounds_alignment);
	obs_data_set_int(stored, "bounds_type", layout.info.bounds_type);
	obs_data_set_bool(stored, "crop_to_bounds", layout.info.crop_to_bounds);
	obs_data_set_double(stored, "bounds_x", layout.info.bounds.x);
	obs_data_set_double(stored, "bounds_y", layout.info.bounds.y);
	obs_data_set_int(stored, "crop_left", layout.crop.left);
	obs_data_set_int(stored, "crop_top", layout.crop.top);
	obs_data_set_int(stored, "crop_right", layout.crop.right);
	obs_data_set_int(stored, "crop_bottom", layout.crop.bottom);
	obs_data_set_int(stored, "scale_filter", layout.scaleFilter);
	obs_data_set_int(stored, "blending_method", layout.blendingMethod);
	obs_data_set_int(stored, "blending_mode", layout.blendingMode);

	OBSDataAutoRelease privateSettings = obs_sceneitem_get_private_settings(horizontalItem);
	obs_data_set_obj(privateSettings, PRIV_KEY_VERTICAL_LAYOUT, stored);
}

bool PLSDualOutputMirror::restorePersistedLayout(obs_sceneitem_t *verticalItem, obs_sceneitem_t *horizontalItem)
{
	if (!verticalItem || !horizontalItem)
		return false;

	OBSDataAutoRelease privateSettings = obs_sceneitem_get_private_settings(horizontalItem);
	OBSDataAutoRelease stored = obs_data_get_obj(privateSettings, PRIV_KEY_VERTICAL_LAYOUT);
	if (!stored || obs_data_get_int(stored, "version") != VERTICAL_LAYOUT_VERSION)
		return false;

	CarriedLayout layout;
	layout.info.pos.x = float(obs_data_get_double(stored, "pos_x"));
	layout.info.pos.y = float(obs_data_get_double(stored, "pos_y"));
	layout.info.scale.x = float(obs_data_get_double(stored, "scale_x"));
	layout.info.scale.y = float(obs_data_get_double(stored, "scale_y"));
	layout.info.rot = float(obs_data_get_double(stored, "rot"));
	layout.info.alignment = uint32_t(obs_data_get_int(stored, "alignment"));
	layout.info.bounds_alignment = uint32_t(obs_data_get_int(stored, "bounds_alignment"));
	layout.info.bounds_type = obs_bounds_type(obs_data_get_int(stored, "bounds_type"));
	layout.info.crop_to_bounds = obs_data_get_bool(stored, "crop_to_bounds");
	layout.info.bounds.x = float(obs_data_get_double(stored, "bounds_x"));
	layout.info.bounds.y = float(obs_data_get_double(stored, "bounds_y"));
	layout.crop.left = int(obs_data_get_int(stored, "crop_left"));
	layout.crop.top = int(obs_data_get_int(stored, "crop_top"));
	layout.crop.right = int(obs_data_get_int(stored, "crop_right"));
	layout.crop.bottom = int(obs_data_get_int(stored, "crop_bottom"));
	layout.scaleFilter = obs_scale_type(obs_data_get_int(stored, "scale_filter"));
	layout.blendingMethod = obs_blending_method(obs_data_get_int(stored, "blending_method"));
	layout.blendingMode = obs_blending_type(obs_data_get_int(stored, "blending_mode"));

	if (!std::isfinite(layout.info.pos.x) || !std::isfinite(layout.info.pos.y) || !std::isfinite(layout.info.scale.x) || !std::isfinite(layout.info.scale.y) ||
	    !std::isfinite(layout.info.rot) || !std::isfinite(layout.info.bounds.x) || !std::isfinite(layout.info.bounds.y))
		return false;

	applyCarried(verticalItem, layout);
	return true;
}

void PLSDualOutputMirror::persistCollectionLayouts()
{
	int persisted = 0;
	for (const auto &shadowSource : collectCanvasScenes(m_canvas)) {
		if (isStudioProgramClone(shadowSource))
			continue;
		const QString horizontalSceneUuid = shadowPairedUuid(shadowSource);
		if (horizontalSceneUuid.isEmpty())
			continue;
		OBSSourceAutoRelease horizontalSceneSource = obs_get_source_by_uuid(horizontalSceneUuid.toUtf8().constData());
		obs_scene_t *horizontalScene = horizontalSceneSource ? obs_scene_from_source(horizontalSceneSource) : nullptr;
		obs_scene_t *shadowScene = obs_scene_from_source(shadowSource);
		if (!horizontalScene || !shadowScene)
			continue;

		for (const auto &shadowItem : collectShadowItems(shadowScene)) {
			obs_sceneitem_t *horizontalItem = obs_scene_find_sceneitem_by_id(horizontalScene, shadowItem.pairedId);
			if (!horizontalItem)
				continue;
			persistLayout(horizontalItem, shadowItem.item);
			persisted++;

			if (!shadowItem.isGroup)
				continue;
			obs_scene_t *horizontalGroup = obs_group_from_source(obs_sceneitem_get_source(horizontalItem));
			obs_scene_t *shadowGroup = obs_sceneitem_group_get_scene(shadowItem.item);
			if (!horizontalGroup || !shadowGroup)
				continue;
			for (const auto &shadowChild : collectShadowItems(shadowGroup)) {
				obs_sceneitem_t *horizontalChild = obs_scene_find_sceneitem_by_id(horizontalGroup, shadowChild.pairedId);
				if (!horizontalChild)
					continue;
				persistLayout(horizontalChild, shadowChild.item);
				persisted++;
			}
		}
	}
	PLS_INFO(DUAL_OUTPUT_MODULE, "persisted %d vertical layout(s) before collection teardown", persisted);
}

// Restore priority for a fresh mirror: an armed paste window's snapshot first
// (reference pastes match by source uuid, duplicate pastes consume entries in
// clipboard order), then a removal tombstone (undo-restored items, exact identity).
bool PLSDualOutputMirror::restoreCarriedLayout(obs_sceneitem_t *vItem, obs_source_t *hSource, bool allowPasteWindow, const QString &hSceneUuid, int64_t groupId, int64_t itemId, const char **via)
{
	const QString uuid = sourceUuid(hSource);
	const auto report = [via](const char *source) {
		if (via)
			*via = source;
	};
	if (allowPasteWindow && m_pasteWindowArmed && hSceneUuid == m_pasteWindowSceneUuid) {
		// Group snapshots are consumed by the resync's group path, never here.
		if (m_pasteWindowDuplicate) {
			// An exact source match wins even in duplicate mode: do-not-duplicate
			// sources paste as references and keep their uuid, and order-based
			// consumption must not hand their layout to an unrelated duplicate.
			for (auto &snap : m_copiedLayouts) {
				if (!snap.used && !snap.isGroup && snap.hasLayout && snap.sourceUuid == uuid) {
					snap.used = true;
					applyCarried(vItem, snap.layout);
					report("paste-dup(uuid)");
					return true;
				}
			}
			// Duplicates get fresh uuids; consume the remaining entries in clipboard
			// order (documented best-effort for extreme orderings).
			while (m_pasteMatchCursor < m_copiedLayouts.size()) {
				LayoutSnapshot &snap = m_copiedLayouts[m_pasteMatchCursor];
				if (snap.used || snap.isGroup) {
					m_pasteMatchCursor++;
					continue;
				}
				m_pasteMatchCursor++;
				snap.used = true;
				if (snap.hasLayout) {
					applyCarried(vItem, snap.layout);
					report("paste-dup(order)");
					return true;
				}
				break; // placeholder entry consumed - fall through to the tombstones
			}
		} else {
			// Consume on hit: several references to ONE source carry several distinct
			// vertical layouts - each pasted reference must take its own snapshot,
			// not all of them the first one.
			for (auto &snap : m_copiedLayouts) {
				if (!snap.used && !snap.isGroup && snap.hasLayout && snap.sourceUuid == uuid) {
					snap.used = true;
					applyCarried(vItem, snap.layout);
					report("paste-ref");
					return true;
				}
			}
		}
	}
	if (auto it = m_tombstones.find(tombstoneKey(hSceneUuid, groupId, itemId, uuid)); it != m_tombstones.end()) {
		const CarriedLayout layout = it.value();
		m_tombstones.erase(it); // one-shot; a later removal re-records it
		applyCarried(vItem, layout);
		report("tombstone");
		return true;
	}
	return false;
}

void PLSDualOutputMirror::recordTombstone(obs_sceneitem_t *vItem, const QString &hSceneUuid, int64_t groupId, int64_t pairedId)
{
	if (!vItem || obs_sceneitem_is_group(vItem))
		return;
	obs_source_t *source = obs_sceneitem_get_source(vItem);
	if (!source)
		return;
	m_tombstones.insert(tombstoneKey(hSceneUuid, groupId, pairedId, sourceUuid(source)), captureCarried(vItem));
}

void PLSDualOutputMirror::recordSceneTombstones(obs_scene_t *shadow, const QString &hSceneUuid)
{
	for (const auto &vs : collectShadowItems(shadow)) {
		if (vs.isGroup) {
			// The group's own layout too - a scene-removal undo restores groups
			// with their item ids like everything else.
			m_tombstones.insert(tombstoneKey(hSceneUuid, -1, vs.pairedId, QStringLiteral("group")), captureCarried(vs.item));
			if (obs_scene_t *vGroupScene = obs_sceneitem_group_get_scene(vs.item)) {
				for (const auto &cs : collectShadowItems(vGroupScene))
					recordTombstone(cs.item, hSceneUuid, vs.pairedId, cs.pairedId);
			}
			continue;
		}
		recordTombstone(vs.item, hSceneUuid, -1, vs.pairedId);
	}
}

void PLSDualOutputMirror::renameShadowForScene(const QString &hSceneUuid, const QString &newName)
{
	obs_scene_t *shadow = findShadowScene(hSceneUuid);
	if (!shadow)
		return;
	obs_source_set_name(obs_scene_get_source(shadow), newName.toUtf8().constData());
	obs_scene_release(shadow);
	PLS_INFO(DUAL_OUTPUT_MODULE, "shadow scene renamed");
}

void PLSDualOutputMirror::resyncSceneStructure(const QString &hSceneUuid, bool commit)
{
	OBSSourceAutoRelease hSource = obs_get_source_by_uuid(hSceneUuid.toUtf8().constData());
	if (!hSource)
		return;
	obs_scene_t *shadow = findShadowScene(hSceneUuid);
	if (!shadow) {
		ensureShadowForScene(hSceneUuid, commit); // creates the shadow, then resyncs
		return;
	}

	rehookGroups(hSource);

	// The whole diff below mutates shadow items; drop same-thread signal echoes.
	ApplyingGuard applying(m_applyingThread);
	const QString shadowUuid = sourceUuid(obs_scene_get_source(shadow));

	// Diagnostics for the layout-carry paths (this is where every reported "my
	// vertical composition is gone" originates). Counted, not logged per item: a
	// batch paste of 20 sources must stay ONE line. Summarized at the end, and only
	// when the resync actually changed something.
	struct {
		int created = 0;   // new mirrors (top level + group children)
		int removed = 0;   // mirrors whose horizontal partner disappeared
		int carried = 0;   // exact-context key hit (same context recreation)
		int byId = 0;      // by-item-id fallback (moved across a group boundary)
		int folded = 0;    // subset of byId that needed a coordinate-space conversion
		int foldSkipped = 0; // conversion impossible (fresh group / degenerate matrix)
		int bySource = 0;  // ungroup fold carry
		int pasted = 0;    // clipboard paste window
		int tombstone = 0; // undo-restored removal
		int persisted = 0; // collection-switch layout saved on the horizontal item
		int defaulted = 0; // plugin default composition applied
		int seeded = 0;    // group child kept the horizontal in-group layout
		int idAmbiguous = 0; // by-id candidates were not unique - deliberately carried nothing
		int movedIn = 0;     // mirror moved INTO a shadow group by the boundary pre-pass
		int movedOut = 0;    // mirror moved OUT of a shadow group by the boundary pre-pass
	} stats;

	obs_scene_t *horizontalScene = obs_scene_from_source(hSource);
	if (!horizontalScene) {
		obs_scene_release(shadow);
		return;
	}
	const auto hItems = snapshotHorizontalScene(horizontalScene);
	// Studio Mode owns an independent portrait composition.  This diff still follows
	// the horizontal tree for item creation, removal, and group membership, but it
	// must never copy presentation state from an existing horizontal item into its
	// portrait counterpart.  The current portrait Program is a clone and remains
	// unchanged until Transition selects a clone rebuilt from this staging tree.
	const bool keepStudioComposition = m_studioMode;
	// A canvas is loaded before its video mix, so older persisted shadow items can carry
	// a zero scale reference. Their public absolute transform becomes infinite after the
	// mix is restored and renders no pixels. Recreate only those invalid mirrors now that
	// the canvas is ready; the normal diff below restores saved vertical layouts first.
	const int invalidMirrors = removeInvalidShadowItems(shadow);
	if (invalidMirrors) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "removed %d shadow item(s) with an invalid transform in scene '%s'; rebuilding them after canvas initialization", invalidMirrors,
			 obs_source_get_name(hSource));
	}

	// Carry-over maps: paired-key -> existing vertical layout (transform AND crop -
	// both are vertical-only state per decision 3), collected from the whole shadow
	// (top level and group children) BEFORE the diff mutates anything. The
	// exact-context key covers same-context recreation; the by-id fallback covers
	// items dragged across a group boundary (libobs keeps the item id there). Item
	// ids are only unique WITHIN one (sub-)scene, so the by-id entry also records
	// the source and a hit only applies when the source matches.
	struct CarriedById {
		CarriedLayout layout; // in the ORIGINAL context's coordinate space
		QString sourceUuid;
		// Cross-context moves change the coordinate space (top level = canvas, group
		// child = group-local): entries captured inside a group also carry the
		// canvas-space fold so either target context can apply them correctly.
		bool fromGroup = false;
		obs_transform_info canvasInfo = {};
		int64_t parentGroupId = -1; // -1 = captured at top level; else the owning group's item id
	};
	QHash<QString, CarriedLayout> carried;
	// MULTI hash: two different groups can each hold "same source uuid + same item id"
	// (ids are allocated per sub-scene and survive group operations), so a plain hash
	// silently overwrote one group's layout with the other's. All candidates are kept and
	// an ambiguous lookup applies NOTHING - a wrong carry is worse than the horizontal seed.
	QMultiHash<int64_t, CarriedById> carriedById;
	// Returns the single candidate for (item id, source uuid), or null when there is none
	// or more than one; `ambiguous` counts the discarded ties for the resync summary.
	const auto uniqueCarriedById = [&carriedById](int64_t id, const QString &srcUuid, int &ambiguous) -> const CarriedById * {
		const CarriedById *hit = nullptr;
		int matches = 0;
		int64_t firstParent = -1;
		int64_t secondParent = -1;
		for (auto it = carriedById.constFind(id); it != carriedById.constEnd() && it.key() == id; ++it) {
			if (it.value().sourceUuid != srcUuid)
				continue;
			matches++;
			if (matches == 1)
				firstParent = it.value().parentGroupId;
			else if (matches == 2)
				secondParent = it.value().parentGroupId;
			hit = &it.value();
		}
		if (matches > 1) {
			ambiguous++;
			// Abnormal branch, so it gets its own line: this is exactly where a
			// "my vertical layout came from some other item" report would start.
			// Parent -1 means the candidate was captured at the top level.
			// Do not name a fallback path here: declining the carry lets the item fall
			// through to by-source, then paste/tombstone, then the default composition,
			// and the resync summary line reports which one actually won. Naming one
			// ("horizontal seed") contradicted that line's own counters.
			PLS_WARN(DUAL_OUTPUT_MODULE, "ambiguous layout carry for item id %lld (source %s): %d candidates (parent groups %lld / %lld) - declining the carry, see the resync summary for the fallback used",
				 static_cast<long long>(id), srcUuid.toUtf8().constData(), matches, static_cast<long long>(firstParent), static_cast<long long>(secondParent));
			return nullptr;
		}
		return hit;
	};
	// Third fallback for UNGROUP: libobs regenerates the horizontal item ids when a
	// group dissolves, so both key maps miss. Children of a dissolving shadow group
	// are recorded by SOURCE with the group transform folded in, so the vertical
	// layout survives the ungroup just like the horizontal one does.
	QMultiHash<QString, CarriedLayout> carriedBySource;

	// Shadow groups the boundary pre-pass below created. The diff finds them by paired id
	// like any existing group, so it would otherwise treat them as settled - but a group
	// born this resync still needs the fresh-group guard for its children (see the
	// groupJustCreated use further down).
	QSet<int64_t> preCreatedGroups;

	// Group-boundary pre-pass: when a horizontal item crosses a group boundary, MOVE its
	// mirror with libobs's own group operations instead of letting the diff below destroy
	// and recreate it. obs_sceneitem_group_add_item / _remove_item run
	// apply_group_transform / remove_group_transform internally (obs-scene.c:3700 / 3735) -
	// that is exactly what keeps a horizontal item visually still when the user groups or
	// ungroups it, so doing the same to the shadow keeps the VERTICAL layout visually still,
	// for free and for every group shape. The hand-rolled fold/unfold could not: it needs
	// the group's settled draw transform, and a group created in this resync has none
	// (deferred do_update_transform), so it fell back to the horizontal seed - grouping in
	// the horizontal silently replaced the vertical layout, rotation included.
	//
	// Runs BEFORE the shadow snapshot and the carry maps so everything below sees a
	// structure whose MEMBERSHIP already matches the horizontal: the diff then only syncs
	// properties and never touches a moved item's transform. A moved item needs no carry.
	{
		// Item ids are unique only within one (sub)scene, so every key is qualified by the
		// source uuid and carries a match count: an ambiguous key moves NOTHING and is left
		// to the diff below, the same fail-safe policy as the by-id carry.
		const auto locKey = [](int64_t id, const QString &uuid) { return QString::number(id) + QLatin1Char('|') + uuid; };
		struct HLoc {
			int64_t groupId = -1; // -1 = top level, else the owning group's item id
			int matches = 0;
		};
		QHash<QString, HLoc> hLoc;
		const auto noteH = [&hLoc, &locKey](int64_t id, obs_source_t *src, int64_t groupId) {
			HLoc &loc = hLoc[locKey(id, sourceUuid(src))];
			loc.groupId = groupId;
			loc.matches++;
		};
		for (const auto &h : hItems) {
			// Groups themselves never cross a boundary (libobs forbids nesting).
			if (!h.isGroup)
				noteH(h.id, h.source, -1);
			for (const auto &c : h.children)
				noteH(c.id, c.source, h.id);
		}

		struct VLoc {
			obs_sceneitem_t *item = nullptr;
			obs_sceneitem_t *group = nullptr; // null = top level
			int64_t groupPairedId = -1;
			int matches = 0;
		};
		QHash<QString, VLoc> vLoc;
		QHash<int64_t, obs_sceneitem_t *> shadowGroups; // paired horizontal group id -> shadow group item
		const auto noteV = [&vLoc, &locKey](obs_sceneitem_t *item, int64_t pairedId, obs_sceneitem_t *group, int64_t groupPairedId) {
			VLoc &loc = vLoc[locKey(pairedId, sourceUuid(obs_sceneitem_get_source(item)))];
			loc.item = item;
			loc.group = group;
			loc.groupPairedId = groupPairedId;
			loc.matches++;
		};
		for (const auto &vs : collectShadowItems(shadow)) {
			if (!vs.isGroup) {
				noteV(vs.item, vs.pairedId, nullptr, -1);
				continue;
			}
			shadowGroups.insert(vs.pairedId, vs.item);
			if (obs_scene_t *vGroupScene = obs_sceneitem_group_get_scene(vs.item)) {
				for (const auto &cs : collectShadowItems(vGroupScene))
					noteV(cs.item, cs.pairedId, vs.item, vs.pairedId);
			}
		}

		// Candidate moves: BOTH sides unique AND the container differs. Computed BEFORE any
		// group pre-creation, because a bare shadow group may only be created when a move
		// will actually land in it. The first version pre-created on a v-side-only test:
		// a same-scene group DUPLICATE paste collides its children's (id, uuid) keys with
		// the original's, so no move executes - but the pre-created group made the diff
		// take its else branch, skipping the creation branch where paste snapshots and
		// tombstones apply, and the pasted group ended up on the default composition
		// (caught by 33(5): copy at the canvas origin, 1080 wide, original untouched).
		struct CandidateMove {
			obs_sceneitem_t *item = nullptr;
			obs_sceneitem_t *fromGroup = nullptr;
			int64_t destGroupId = -1; // -1 = top level
		};
		std::vector<CandidateMove> candidates;
		for (auto it = vLoc.constBegin(); it != vLoc.constEnd(); ++it) {
			const auto hIt = hLoc.constFind(it.key());
			if (hIt == hLoc.constEnd() || hIt->matches != 1 || it->matches != 1)
				continue;
			if (hIt->groupId == it->groupPairedId)
				continue; // already in the right container
			candidates.push_back({it->item, it->group, hIt->groupId});
		}

		// A brand-new horizontal group has no shadow group to move into yet, so create it
		// here (bare) to give the moves a target - but ONLY for a destination some
		// candidate actually names. It KEEPS the pending-default marker: should the move
		// still not land, the group must get its default composition exactly as before
		// this pre-pass existed. The marker is cleared per group the moment a child
		// actually lands in it, because resize_group derives the group's transform from
		// the moved children - that derived transform is what holds them in place, and a
		// default composition applied afterwards would drag them off again.
		for (const auto &h : hItems) {
			if (!h.isGroup || shadowGroups.contains(h.id))
				continue;
			const bool isMoveDestination = std::any_of(candidates.begin(), candidates.end(), [&h](const CandidateMove &c) { return c.destGroupId == h.id; });
			if (!isMoveDestination)
				continue;
			obs_sceneitem_t *vGroup = obs_scene_add_group(shadow, h.groupName.toUtf8().constData());
			if (!vGroup)
				continue;
			setMirroredItemPairedId(vGroup, h.id);
			applySnapshotItemProperties(vGroup, h);
			shadowGroups.insert(h.id, vGroup);
			preCreatedGroups.insert(h.id);
			stats.created++;
		}

		// Resolve candidates into executable moves: item -> destination group item (null =
		// top level). Executed below in ONE obs_scene_reorder_items2 call - the frontend's
		// own drag-into-group path (SourceTree::dropEvent builds an order list, never
		// obs_sceneitem_group_add_item). The distinction matters: reorder_items2 folds the
		// OLD parent's transform out and the NEW parent's in (obs-scene.c:3872), which is
		// the visually-lossless conversion, while group_add_item's remove+apply pair both
		// use the NEW group - a net-zero on the stored transform, so entering a translated
		// group displaced the mirror by exactly the group's translation (caught by the
		// probe below: the second child moved by precisely the first child's position).
		struct PlannedMove {
			obs_sceneitem_t *item = nullptr;
			obs_sceneitem_t *fromGroup = nullptr;
			obs_sceneitem_t *toGroup = nullptr;
			obs_transform_info before = {};
		};
		std::vector<PlannedMove> moves;
		// Canvas-space view of an item: its own transform composed through its owning
		// group's draw transform. Used only by the position-preservation probe.
		const auto canvasSnapshot = [](obs_sceneitem_t *item, obs_sceneitem_t *group) {
			obs_transform_info info;
			obs_sceneitem_get_info2(item, &info);
			if (group)
				foldFromGroup(group, info);
			return info;
		};
		for (const auto &c : candidates) {
			obs_sceneitem_t *target = c.destGroupId < 0 ? nullptr : shadowGroups.value(c.destGroupId);
			if (c.destGroupId >= 0 && !target)
				continue; // no shadow group to move into - leave it to the diff
			moves.push_back({c.item, c.fromGroup, target, canvasSnapshot(c.item, c.fromGroup)});
		}

		if (!moves.empty()) {
			const auto destinationOf = [&moves](obs_sceneitem_t *item, bool &moved) -> obs_sceneitem_t * {
				for (const auto &m : moves) {
					if (m.item == item) {
						moved = true;
						return m.toGroup;
					}
				}
				moved = false;
				return nullptr;
			};
			// Flattened order list over the CURRENT shadow structure with the moved items
			// re-homed. reorder_items2 rebuilds the linked lists purely from this list, so
			// it must contain every item exactly once; a group's children must immediately
			// follow their group entry. Placement within the target is irrelevant - the
			// diff below re-syncs z-order to the horizontal anyway.
			std::vector<obs_sceneitem_order_info> order;
			const auto append = [&order](obs_sceneitem_t *group, obs_sceneitem_t *item) { order.push_back({group, item}); };
			for (const auto &vs : collectShadowItems(shadow)) {
				bool moved = false;
				if (!vs.isGroup) {
					if (destinationOf(vs.item, moved); !moved)
						append(nullptr, vs.item);
					continue; // a moved top-level item is emitted under its target group
				}
				append(nullptr, vs.item);
				if (obs_scene_t *vGroupScene = obs_sceneitem_group_get_scene(vs.item)) {
					for (const auto &cs : collectShadowItems(vGroupScene)) {
						if (destinationOf(cs.item, moved); !moved)
							append(vs.item, cs.item);
					}
				}
				for (const auto &m : moves) {
					if (m.toGroup == vs.item)
						append(vs.item, m.item);
				}
			}
			for (const auto &m : moves) {
				if (!m.toGroup)
					append(nullptr, m.item); // moved out to the top level
			}
			obs_scene_reorder_items2(shadow, order.data(), order.size());

			for (const auto &m : moves) {
				if (m.fromGroup)
					stats.movedOut++;
				if (m.toGroup)
					stats.movedIn++;
				// Position-preservation probe, canvas space both sides. One line per
				// boundary move - rare user actions, no spam.
				const obs_transform_info after = canvasSnapshot(m.item, m.toGroup);
				PLS_INFO(DUAL_OUTPUT_MODULE, "boundary move %s: canvas pos (%.1f, %.1f) scale (%.3f, %.3f) rot %.1f -> pos (%.1f, %.1f) scale (%.3f, %.3f) rot %.1f",
					 m.toGroup ? (m.fromGroup ? "group->group" : "top->group") : "group->top", m.before.pos.x, m.before.pos.y, m.before.scale.x, m.before.scale.y,
					 m.before.rot, after.pos.x, after.pos.y, after.scale.x, after.scale.y, after.rot);
			}
		}
	}

	auto shadowTop = collectShadowItems(shadow);

	// Dedup: at most one mirror per horizontal identity (item id + kind). The transform
	// dialog's undo restores by id + group name (obs_scene_load_transform_states) and can
	// transiently leave two mirrors on the same pairedId; without this guard neither the
	// remove pass (the pairedId still has a live horizontal match) nor the create pass
	// (it never dedups a second mirror) would ever clean the duplicate up.
	{
		int duplicateRemoved = 0;
		QHash<QString, obs_sceneitem_t *> seen;
		seen.reserve(shadowTop.size());
		for (const auto &vs : shadowTop) {
			const QString key = QStringLiteral("%1|%2").arg(vs.pairedId).arg(vs.isGroup ? 1 : 0);
			obs_sceneitem_t *prev = seen.value(key, nullptr);
			if (prev) {
				// Drop the later one through the normal removal path so its vertical layout
				// survives via tombstone / fold carry (mirrors the remove pass below).
				if (vs.isGroup) {
					m_shadowGroupToScene.remove(sourceUuid(obs_sceneitem_get_source(vs.item)));
					if (obs_scene_t *dupGroupScene = obs_sceneitem_group_get_scene(vs.item))
						for (const auto &cs : collectShadowItems(dupGroupScene))
							recordTombstone(cs.item, hSceneUuid, vs.pairedId, cs.pairedId);
				} else {
					recordTombstone(vs.item, hSceneUuid, -1, vs.pairedId);
				}
				obs_sceneitem_remove(vs.item);
				duplicateRemoved++;
			} else {
				seen.insert(key, vs.item);
			}
		}
		if (duplicateRemoved)
			PLS_WARN(DUAL_OUTPUT_MODULE, "removed %d duplicate vertical mirror(s) in scene '%s' (transform-undo window cleanup)",
				 duplicateRemoved, hSceneUuid.toUtf8().constData());
	}

	for (const auto &vs : collectShadowItems(shadow)) {
		const CarriedLayout layout = captureCarried(vs.item);
		if (vs.isGroup) {
			carried.insert(transformKeyGroup(vs.pairedId), layout);
			obs_scene_t *vGroupScene = obs_sceneitem_group_get_scene(vs.item);
			if (vGroupScene) {
				for (const auto &cs : collectShadowItems(vGroupScene)) {
					const CarriedLayout childLayout = captureCarried(cs.item);
					carried.insert(transformKeyChild(vs.pairedId, cs.pairedId), childLayout);
					obs_transform_info canvasInfo = childLayout.info;
					foldFromGroup(vs.item, canvasInfo);
					carriedById.insert(cs.pairedId, {childLayout, sourceUuid(obs_sceneitem_get_source(cs.item)), true, canvasInfo, vs.pairedId});
				}
			}
		} else {
			carried.insert(transformKeyTop(vs.pairedId), layout);
			carriedById.insert(vs.pairedId, {layout, sourceUuid(obs_sceneitem_get_source(vs.item)), false, layout.info, -1});
		}
	}

	// Remove top-level mirrors whose horizontal partner is gone or changed kind.
	for (const auto &vs : shadowTop) {
		const auto match = std::find_if(hItems.begin(), hItems.end(), [&vs](const ItemSnapshot &h) { return h.id == vs.pairedId && h.isGroup == vs.isGroup; });
		if (match == hItems.end()) {
			if (vs.isGroup) {
				const QString groupUuid = sourceUuid(obs_sceneitem_get_source(vs.item));
				// Distinguish the OWNER of a shared group_V from a REFERENCE that merely embeds
				// it: the shared source maps to the owner's shadow scene (the first scene that
				// created it), so when this item's group uuid owns a DIFFERENT shadow, the item
				// is a cross-scene reference and its teardown must NOT drop the shared source's
				// bookkeeping nor tombstone the owner's children.
				const bool isOwner = (m_shadowGroupToScene.value(groupUuid) == shadowUuid);
				if (isOwner) {
					m_shadowGroupToScene.remove(groupUuid);
					// Undo of a group removal restores the group with its item id -
					// record the group's OWN layout too (children go through their
					// identity tombstones below). "group" stands in for the source
					// uuid: the shadow group source is plugin-owned, not shared.
					m_tombstones.insert(tombstoneKey(hSceneUuid, -1, vs.pairedId, QStringLiteral("group")), captureCarried(vs.item));
					// A dissolving group is the ungroup signature: keep its children's
					// folded transforms for the recreated top-level mirrors below.
					// Tombstones cover the plain group-removal case (undo restore) -
					// the folded carry is consumed first in the same resync.
					if (obs_scene_t *vGroupScene = obs_sceneitem_group_get_scene(vs.item)) {
						for (const auto &cs : collectShadowItems(vGroupScene)) {
							CarriedLayout folded = captureCarried(cs.item);
							foldFromGroup(vs.item, folded.info);
							carriedBySource.insert(sourceUuid(obs_sceneitem_get_source(cs.item)), folded);
							recordTombstone(cs.item, hSceneUuid, vs.pairedId, cs.pairedId);
						}
					}
				} else {
					// Reference teardown: the shared source stays owned by the first scene;
					// only the per-scene position is worth carrying for an undo restore.
					recordTombstone(vs.item, hSceneUuid, -1, vs.pairedId);
				}
			} else {
				// Undo of the removal recreates the item; keep its layout.
				recordTombstone(vs.item, hSceneUuid, -1, vs.pairedId);
			}
			obs_sceneitem_remove(vs.item);
			stats.removed++;
		}
	}

	// Build after moves and removals; keep the index current for top-level ordering.
	QHash<QPair<int64_t, bool>, obs_sceneitem_t *> shadowTopById;
	shadowTopById.reserve(hItems.size());
	for (const auto &vs : collectShadowItems(shadow)) {
		const auto key = qMakePair(vs.pairedId, vs.isGroup);
		if (!shadowTopById.contains(key))
			shadowTopById.insert(key, vs.item);
	}

	// Create/update mirrors following the horizontal snapshot.
	for (const auto &h : hItems) {
		const auto key = qMakePair(h.id, h.isGroup);
		obs_sceneitem_t *vItem = shadowTopById.value(key, nullptr);

		if (!h.isGroup) {
			if (!vItem) {
				obs_source_t *embeddedSource = h.source;
				obs_source_t *nestedShadow = resolveShadowNestedSource(h.source); // may be null
				if (nestedShadow)
					embeddedSource = nestedShadow;
				vItem = obs_scene_add(shadow, embeddedSource);
				if (!vItem) {
					if (nestedShadow)
						obs_source_release(nestedShadow);
					continue;
				}
				if (nestedShadow)
					obs_source_release(nestedShadow);
				setMirroredItemPairedId(vItem, h.id);
				applySnapshotItemProperties(vItem, h); // scale filter / blending seed (P1-7)
				stats.created++;
				if (auto it = carried.constFind(transformKeyTop(h.id)); it != carried.constEnd()) {
					applyCarried(vItem, it.value());
					stats.carried++;
				} else if (const CarriedById *byId = uniqueCarriedById(h.id, sourceUuid(h.source), stats.idAmbiguous); byId) {
					// An item dragged OUT of a group keeps its id; its captured
					// layout is group-local - apply the canvas-space fold instead.
					CarriedLayout layout = byId->layout;
					if (byId->fromGroup) {
						layout.info = byId->canvasInfo;
						stats.folded++;
					}
					applyCarried(vItem, layout);
					stats.byId++;
				} else if (auto bySource = carriedBySource.find(sourceUuid(h.source)); bySource != carriedBySource.end()) {
					// Consumed one-shot so duplicate sources pair up best-effort in order.
					applyCarried(vItem, bySource.value());
					carriedBySource.erase(bySource);
					stats.bySource++;
				} else if (const char *via = nullptr; restoreCarriedLayout(vItem, h.source, true, hSceneUuid, -1, h.id, &via)) {
					// Pasted or undo-restored item: reuse the layout captured at
					// copy / removal time instead of the default composition.
					if (via && strcmp(via, "tombstone") == 0)
						stats.tombstone++;
					else
						stats.pasted++;
				} else if (restorePersistedLayout(vItem, obs_scene_find_sceneitem_by_id(horizontalScene, h.id))) {
					stats.persisted++;
				} else {
					stats.defaulted++;
					applyDefaultVerticalTransform(vItem);
				}
			} else {
				// Converts placeholders left by older builds; the current default is
				// size-independent, so there is nothing to re-check later.
				vItem = repairNestedSceneSource(vItem, h.source);
				maybeUpgradeLegacyDefault(vItem);
			}
			// Nested scene repair can replace the item, so retain its returned pointer.
			shadowTopById.insert(key, vItem);
			// Outside Studio Mode, keep the legacy mirrored item state.  Studio
			// Mode deliberately retains the portrait visibility and lock state.
			if (!keepStudioComposition && obs_sceneitem_visible(vItem) != h.visible)
				obs_sceneitem_set_visible(vItem, h.visible);
			if (!keepStudioComposition && obs_sceneitem_locked(vItem) != h.locked)
				obs_sceneitem_set_locked(vItem, h.locked);
			continue;
		}

		// Group mirror. Two shapes, decided per horizontal group source:
		//  - OWNER: this is the first scene to mirror the group source - no other scene has
		//    a vertical shadow group for it yet - so we create a fresh per-scene vertical
		//    group (obs_scene_add_group) and maintain its children below.
		//  - REFERENCE: the same group source already has a vertical shadow group in another
		//    scene. Embed a nested reference to that SHARED group_V source (obs_scene_add),
		//    symmetric with how the horizontal side references the shared group_H: both
		//    scenes then render the same shared vertical group. The shared sub-scene owns
		//    the children, so this scene only carries per-scene item state (position etc.)
		//    and must NOT descend into the shared children - a second scene diffing them
		//    would mutate the owner's vertical layout.
		const LayoutSnapshot *pasteGroupSnap = nullptr; // set when a pasted group consumed a clipboard snapshot
		OBSSource sharedGroupVHolder;
		obs_sceneitem_t *sharedVGroup = findSharedGroupVItem(sourceUuid(h.source), hSceneUuid, sharedGroupVHolder);
		const bool groupIsReference = (sharedVGroup != nullptr);
		// Fresh groups have no settled draw transform yet (deferred update). A group the
		// boundary pre-pass created counts as fresh too: the diff finds it by paired id and
		// would otherwise skip this guard, and if the pre-pass ended up moving nothing into
		// it the group is still empty (cx/cy 0), which is exactly the degenerate matrix the
		// guard exists for.
		bool groupJustCreated = preCreatedGroups.contains(h.id);
		bool groupLayoutApplied = false;
		if (!vItem) {
			groupJustCreated = true;
			if (groupIsReference) {
				// Reference scenes never add a suffix: the shared group_V keeps the source
				// name the owner synced, so obs_scene_add must embed the un-suffixed name.
				vItem = obs_scene_add(shadow, obs_sceneitem_get_source(sharedVGroup));
			} else {
				vItem = obs_scene_add_group(shadow, h.groupName.toUtf8().constData());
			}
			if (!vItem)
				continue;
			setMirroredItemPairedId(vItem, h.id);
			applySnapshotItemProperties(vItem, h); // scale filter / blending seed (P1-7)
			stats.created++;
			if (auto it = carried.constFind(transformKeyGroup(h.id)); it != carried.constEnd()) {
				applyCarried(vItem, it.value());
				stats.carried++;
				groupLayoutApplied = true;
			} else if (auto ts = m_tombstones.find(tombstoneKey(hSceneUuid, -1, h.id, QStringLiteral("group"))); ts != m_tombstones.end()) {
				// Undo of a group removal: the group's own vertical transform is back
				// (children restore through their identity tombstones below).
				const CarriedLayout layout = ts.value();
				m_tombstones.erase(ts);
				applyCarried(vItem, layout);
				stats.tombstone++;
				groupLayoutApplied = true;
			} else if (m_pasteWindowArmed && hSceneUuid == m_pasteWindowSceneUuid) {
				// Whole-group paste: reference pastes share the group source (exact
				// uuid); duplicated groups get a fresh source - clipboard order.
				const QString groupUuid = sourceUuid(h.source);
				LayoutSnapshot *hit = nullptr;
				for (auto &snap : m_copiedLayouts) {
					if (!snap.used && snap.isGroup && snap.hasLayout && snap.sourceUuid == groupUuid) {
						hit = &snap;
						break;
					}
				}
				if (!hit && m_pasteWindowDuplicate) {
					for (auto &snap : m_copiedLayouts) {
						if (!snap.used && snap.isGroup && snap.hasLayout) {
							hit = &snap;
							break;
						}
					}
				}
				if (hit) {
					hit->used = true;
					applyCarried(vItem, hit->layout);
					pasteGroupSnap = hit;
					stats.pasted++;
					groupLayoutApplied = true;
				}
			}
			if (!groupLayoutApplied && restorePersistedLayout(vItem, obs_scene_find_sceneitem_by_id(horizontalScene, h.id)))
				stats.persisted++;
		} else if (!groupIsReference) {
			// Keep the shadow group name following the horizontal one (covers group rename).
			// References share the owner's source, whose name the owner already syncs, so
			// rename on a reference scene is skipped to avoid touching the shared sub-scene.
			obs_source_t *vGroupSource = obs_sceneitem_get_source(vItem);
			if (h.groupName != QString::fromUtf8(obs_source_get_name(vGroupSource)))
				obs_source_set_name(vGroupSource, h.groupName.toUtf8().constData());
		}
		if (!keepStudioComposition && obs_sceneitem_visible(vItem) != h.visible)
			obs_sceneitem_set_visible(vItem, h.visible);
		if (!keepStudioComposition && obs_sceneitem_locked(vItem) != h.locked)
			obs_sceneitem_set_locked(vItem, h.locked);

		shadowTopById.insert(key, vItem);
		hookShadowGroup(obs_sceneitem_get_source(vItem), shadowUuid);
		if (m_active) {
			rehookGroupFilters(h.source);
			syncGroupFilterChain(h.source, obs_sceneitem_get_source(vItem));
		}

		obs_scene_t *vGroupScene = obs_sceneitem_group_get_scene(vItem);
		obs_scene_t *horizontalGroupScene = obs_group_from_source(h.source);
		if (!vGroupScene)
			continue;

		// Reference only: the shared sub-scene is owned by the first scene - its children
		// are that owner's responsibility. Descending here (tombstoning "missing" children,
		// re-embedding, reordering) would clobber the owner's vertical layout, so a
		// reference scene stops after setting its own per-scene item state above.
		if (groupIsReference)
			continue;

		// Children diff within the group scope.
		for (const auto &cs : collectShadowItems(vGroupScene)) {
			const auto alive = std::any_of(h.children.begin(), h.children.end(), [&cs](const ItemSnapshot &c) { return c.id == cs.pairedId; });
			if (!alive) {
				recordTombstone(cs.item, hSceneUuid, h.id, cs.pairedId);
				obs_sceneitem_remove(cs.item);
				stats.removed++;
			}
		}
		// Build after removals; reuse for child matching and ordering.
		QHash<int64_t, obs_sceneitem_t *> shadowChildrenById;
		shadowChildrenById.reserve(h.children.size());
		for (const auto &cs : collectShadowItems(vGroupScene)) {
			if (!shadowChildrenById.contains(cs.pairedId))
				shadowChildrenById.insert(cs.pairedId, cs.item);
		}
		int childIndex = -1;
		for (const auto &c : h.children) {
			childIndex++;
			obs_sceneitem_t *vChild = shadowChildrenById.value(c.id, nullptr);
			if (!vChild) {
				obs_source_t *childSource = c.source;
				obs_source_t *nestedShadow = resolveShadowNestedSource(c.source); // may be null
				if (nestedShadow)
					childSource = nestedShadow;
				vChild = obs_scene_add(vGroupScene, childSource);
				if (!vChild) {
					if (nestedShadow)
						obs_source_release(nestedShadow);
					continue;
				}
				if (nestedShadow)
					obs_source_release(nestedShadow);
				setMirroredItemPairedId(vChild, c.id);
				applySnapshotItemProperties(vChild, c); // scale filter / blending seed (P1-7)
				// Default: keep the horizontal in-group layout (crop and properties included).
				CarriedLayout layout;
				layout.info = c.info;
				layout.crop = c.crop;
				layout.scaleFilter = c.scaleFilter;
				layout.blendingMethod = c.blendingMethod;
				layout.blendingMode = c.blendingMode;
				bool restored = false;
				const CarriedLayout *fromPaste = nullptr;
				if (pasteGroupSnap) {
					// Child of a pasted group: exact child id first (reference paste
					// shares the sub-scene), group order for duplicated groups. Takes
					// precedence over the by-id carry: a same-scene reference paste
					// sees the ORIGINAL group's child ids in carriedById, but this
					// new group's draw transform is not settled yet for the unfold.
					for (const auto &pc : pasteGroupSnap->children) {
						if (pc.first == c.id) {
							fromPaste = &pc.second;
							break;
						}
					}
					if (!fromPaste && childIndex < pasteGroupSnap->children.size())
						fromPaste = &pasteGroupSnap->children[childIndex].second;
				}
				stats.created++;
				if (auto it = carried.constFind(transformKeyChild(h.id, c.id)); it != carried.constEnd()) {
					layout = it.value();
					stats.carried++;
				} else if (fromPaste) {
					layout = *fromPaste;
					stats.pasted++;
				} else if (const CarriedById *byId = uniqueCarriedById(c.id, sourceUuid(c.source), stats.idAmbiguous); byId) {
					// Cross-context move (top level or another group -> this group):
					// map the canvas-space capture into THIS group's local space. The
					// unfold needs the group's settled draw transform - a group
					// created this resync defers it to the next tick (do_update_
					// transform), so those keep the horizontal seed instead.
					obs_transform_info localInfo = byId->canvasInfo;
					if (groupJustCreated) {
						// A group created this resync can only be a new
						// instance of an EXISTING shared group source (add-existing,
						// or a reference/duplicate paste that missed the paste window):
						// a boundary drag into a group can never target a group that
						// did not exist yet. Same source means the shared sub-scene and
						// its in-group coordinate space are identical, so apply the
						// captured in-group layout directly - no unfold and no settled
						// group matrix required (PRISM dual-output bug: added-existing
						// group children fell through to the horizontal in-group seed).
						layout = byId->layout;
						stats.byId++;
					} else if (unfoldIntoGroup(vItem, localInfo)) {
						layout = byId->layout;
						layout.info = localInfo;
						stats.byId++;
						stats.folded++;
					} else {
						// Kept the horizontal seed: the group matrix is not usable yet
						// (created this resync - the draw transform lands next tick) or
						// is degenerate. This is the P1-8 fallback; worth seeing.
						stats.foldSkipped++;
						stats.seeded++;
					}
				} else if (const char *via = nullptr; restoreCarriedLayout(vChild, c.source, false, hSceneUuid, h.id, c.id, &via)) { // tombstone: undo-restored children
					restored = true;
					stats.tombstone++;
				} else if (restorePersistedLayout(vChild, horizontalGroupScene ? obs_scene_find_sceneitem_by_id(horizontalGroupScene, c.id) : nullptr)) {
					restored = true;
					stats.persisted++;
				} else {
					stats.seeded++;
				}
				if (!restored)
					applyCarried(vChild, layout);
			} else {
				vChild = repairNestedSceneSource(vChild, c.source);
			}
			// Nested scene repair may replace the item; ordering must use the returned pointer.
			shadowChildrenById.insert(c.id, vChild);
			if (!keepStudioComposition && obs_sceneitem_visible(vChild) != c.visible)
				obs_sceneitem_set_visible(vChild, c.visible);
			if (!keepStudioComposition && obs_sceneitem_locked(vChild) != c.locked)
				obs_sceneitem_set_locked(vChild, c.locked);
		}

		if (!keepStudioComposition) {
			// Child order within the group.
			int childPos = 0;
			for (const auto &c : h.children) {
				if (obs_sceneitem_t *item = shadowChildrenById.value(c.id, nullptr))
					obs_sceneitem_set_order_position(item, childPos++);
			}
		}

		// No group default composition (decision 15.3 = old PRISM): a fresh shadow group
		// keeps the identity transform, so children render at their horizontal-relative
		// layout until the user rearranges them.
	}

	if (!keepStudioComposition) {
		// Top-level order.
		int position = 0;
		for (const auto &h : hItems) {
			if (obs_sceneitem_t *item = shadowTopById.value(qMakePair(h.id, h.isGroup), nullptr))
				obs_sceneitem_set_order_position(item, position++);
		}
	}

	obs_scene_release(shadow);

	// One summary line per structural resync, and only when something actually
	// changed - a no-op resync (the common case: signals fire for unrelated reasons)
	// stays silent. This is the primary diagnostic for composition-loss reports: it
	// says which ledger answered for every new mirror.
	if (stats.created || stats.removed || stats.movedIn || stats.movedOut) {
		PLS_INFO(DUAL_OUTPUT_MODULE,
			 "resync '%s': h=%d items -> created %d, removed %d, moved %d in / %d out | layout: carried %d, byId %d (folded %d, skipped %d, ambiguous %d), ungrouped %d, pasted %d, tombstone %d, persisted %d, default %d, h-seed %d",
			 obs_source_get_name(hSource), int(hItems.size()), stats.created, stats.removed, stats.movedIn, stats.movedOut, stats.carried, stats.byId, stats.folded, stats.foldSkipped,
			 stats.idAmbiguous, stats.bySource, stats.pasted, stats.tombstone, stats.persisted, stats.defaulted, stats.seeded);
	}

	// A paste window lives exactly until the TARGET scene's first resync (the paste's
	// own item_add queued that resync before the window was armed); resyncs of other
	// scenes that happen to drain first must leave it armed.
	if (m_pasteWindowArmed && (m_pasteWindowSceneUuid.isEmpty() || m_pasteWindowSceneUuid == hSceneUuid)) {
		m_pasteWindowArmed = false;
		// Unconsumed entries mean the paste did not match what we snapshotted at copy
		// time (extreme ordering, group/child mix) - exactly the "pasted layout did
		// not come along" report, so name the shortfall.
		const int unused = int(std::count_if(m_copiedLayouts.begin(), m_copiedLayouts.end(), [](const LayoutSnapshot &s) { return !s.used && s.hasLayout; }));
		PLS_INFO(DUAL_OUTPUT_MODULE, "paste window closed on scene '%s': %d of %d snapshots consumed%s", obs_source_get_name(hSource), int(m_copiedLayouts.size()) - unused,
			 int(m_copiedLayouts.size()), unused ? " (unconsumed entries - pasted items may have fallen back to the default composition)" : "");
	}

	// Every obs_scene_add above registered show/hide hotkey pairs on the shadow
	// side; sweep them so the hotkeys settings page never lists vertical entries.
	unregisterShadowHotkeys();
}

bool PLSDualOutputMirror::isShadowHotkeyRegisterer(obs_source_t *source) const
{
	if (!source)
		return false;
	if (m_transition && source == m_transition)
		return true;
	if (!obs_source_is_scene(source) && !obs_source_is_group(source))
		return false;
	const QString uuid = sourceUuid(source);
	if (m_hookedShadows.contains(uuid) || m_shadowGroupToScene.contains(uuid))
		return true;
	// Marker fallback: a shadow scene the current pass has not hooked yet.
	if (!shadowPairedUuid(source).isEmpty())
		return true;
	// Canvas fallback, required when sweeping with mirroring OFF (both maps above are
	// empty then): shadow GROUPS carry no pairing marker of their own, but every scene
	// and group of the dual-output canvas is mirror-managed - groups inherit the canvas
	// at creation (obs_scene_insert_group) and loading restores it via canvas_uuid.
	obs_canvas_t *canvas = obs_source_get_canvas(source);
	if (!canvas)
		return false;
	const char *canvasName = obs_canvas_get_name(canvas);
	const bool ours = canvasName && strcmp(canvasName, PLSDualOutputManager::dualOutputCanvasName()) == 0;
	obs_canvas_release(canvas);
	return ours;
}

void PLSDualOutputMirror::unregisterShadowHotkeys()
{
	if (m_deferShadowHotkeyCleanup)
		return;

	// libobs registers a show/hide hotkey pair for every item of a non-private scene;
	// the mirrored items must not surface in the hotkeys settings page (the
	// vertical side reuses the horizontal hotkeys, which the visible hard-sync already
	// delivers). Enum-lock discipline: collect ids inside the enumeration, unregister
	// after. The pair bookkeeping tolerates missing members - unregister_hotkey and a
	// later obs_hotkey_pair_unregister both no-op on absent ids (verified in libobs).
	struct Ctx {
		const PLSDualOutputMirror *self;
		QSet<obs_source_t *> transitionSources;
		std::vector<obs_hotkey_id> ids;
	} ctx{this, {}, {}};

	if (m_transition) {
		ctx.transitionSources.insert(m_transition);
		// Keep idle Stinger media, but exclude scene contents shared with horizontal output.
		obs_source_enum_full_tree(
			m_transition,
			[](obs_source_t *parent, obs_source_t *child, void *param) {
				auto ctx = static_cast<Ctx *>(param);
				if (parent != ctx->self->m_transition || !obs_obj_is_private(child) || obs_source_is_scene(child) || obs_source_is_group(child))
					return;
				ctx->transitionSources.insert(child);
			},
			&ctx);
	}

	obs_enum_hotkeys(
		[](void *param, obs_hotkey_id id, obs_hotkey_t *key) {
			auto ctx = static_cast<Ctx *>(param);
			if (obs_hotkey_get_registerer_type(key) != OBS_HOTKEY_REGISTERER_SOURCE)
				return true;
			auto weak = static_cast<obs_weak_source_t *>(obs_hotkey_get_registerer(key));
			OBSSourceAutoRelease source = OBSGetStrongRef(weak);
			if (source && (ctx->transitionSources.contains(source) || ctx->self->isShadowHotkeyRegisterer(source)))
				ctx->ids.push_back(id);
			return true;
		},
		&ctx);
	for (obs_hotkey_id id : ctx.ids)
		obs_hotkey_unregister(id);
	if (!ctx.ids.empty())
		PLS_INFO(DUAL_OUTPUT_MODULE, "unregistered %d shadow-scene hotkeys", int(ctx.ids.size()));
}

void PLSDualOutputMirror::syncGroupFilters(const QString &groupUuid, const GroupFilterChanges &changes)
{
	const QSet<QString> owners = m_groupToScene.value(groupUuid);
	if (owners.isEmpty())
		return; // A queued filter event can outlive its group's last scene item.
	OBSSourceAutoRelease group = obs_get_source_by_uuid(groupUuid.toUtf8().constData());
	if (!group || obs_source_removed(group))
		return;
	if (changes.rehook)
		rehookGroupFilters(group);
	QHash<QString, OBSSource> changedFilters;
	if (!changes.rehook && !changes.filters.isEmpty()) {
		for (const auto &filter : snapshotFilters(group)) {
			const QString uuid = sourceUuid(filter);
			if (changes.filters.contains(uuid))
				changedFilters.insert(uuid, filter);
		}
	}
	QSet<QString> synchronized;
	for (const auto &sceneUuid : owners) {
		OBSSourceAutoRelease horizontal = obs_get_source_by_uuid(sceneUuid.toUtf8().constData());
		OBSSceneAutoRelease shadow = findShadowScene(sceneUuid);
		obs_scene_t *scene = horizontal ? obs_scene_from_source(horizontal) : nullptr;
		if (!scene || !shadow)
			continue;
		// Enumerate each scene once; per-item ID lookups scan libobs's linked list.
		// Retain target sources and update filters only after releasing scene locks.
		struct Targets {
			obs_source_t *group;
			QSet<int64_t> ids;
			std::vector<OBSSource> sources;
		} targets{group.Get(), {}, {}};
		obs_scene_enum_items(
			scene,
			[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
				auto &targets = *static_cast<Targets *>(param);
				if (obs_sceneitem_is_group(item) && obs_sceneitem_get_source(item) == targets.group)
					targets.ids.insert(obs_sceneitem_get_id(item));
				return true;
			},
			&targets);
		obs_scene_enum_items(
			shadow,
			[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
				auto &targets = *static_cast<Targets *>(param);
				if (obs_sceneitem_is_group(item) && targets.ids.contains(mirroredItemPairedId(item)))
					targets.sources.emplace_back(obs_sceneitem_get_source(item));
				return true;
			},
			&targets);
		for (const auto &vertical : targets.sources) {
			if (vertical == group.Get())
				continue;
			const QString uuid = sourceUuid(vertical);
			if (synchronized.contains(uuid))
				continue;
			synchronized.insert(uuid);
			if (changes.chain)
				syncGroupFilterChain(group, vertical, changes.rehook);
			if (!changedFilters.isEmpty()) {
				for (const auto &filter : snapshotFilters(vertical)) {
					OBSDataAutoRelease priv = obs_source_get_private_settings(filter);
					const QString pairedUuid = QString::fromUtf8(obs_data_get_string(priv, PRIV_KEY_H_GROUP_FILTER_UUID));
					const auto horizontalFilter = changedFilters.constFind(pairedUuid);
					if (horizontalFilter != changedFilters.constEnd())
						syncGroupFilterState(horizontalFilter.value(), filter, changes.filters.value(pairedUuid));
				}
			}
		}
		// Staging may change, but never write Preview filter state into Program clones.
		// Actual Program changes retain their existing hookStudioProgramTree route.
		if (m_studioMode && sceneUuid == m_studioPreviewSceneUuid)
			refreshStudioPreview(sceneUuid, false, false);
	}
}

void PLSDualOutputMirror::resyncSceneFilters(const QString &hSceneUuid)
{
	OBSSourceAutoRelease hSource = obs_get_source_by_uuid(hSceneUuid.toUtf8().constData());
	if (!hSource)
		return;
	obs_scene_t *shadow = findShadowScene(hSceneUuid);
	if (!shadow)
		return;
	obs_source_t *shadowSource = obs_scene_get_source(shadow);

	// The shadow scene is fully mirror-managed: wipe its filters and re-copy from the
	// horizontal scene (obs_source_copy_filters preserves order and enabled state).
	std::vector<OBSSource> oldFilters;
	obs_source_enum_filters(
		shadowSource, [](obs_source_t *, obs_source_t *filter, void *param) { static_cast<std::vector<OBSSource> *>(param)->emplace_back(filter); }, &oldFilters);
	for (const auto &filter : oldFilters)
		obs_source_filter_remove(shadowSource, filter);

	obs_source_copy_filters(shadowSource, hSource);
	rehookFilters(hSource);
	obs_scene_release(shadow);
}

void PLSDualOutputMirror::syncFilterState(const QString &hSceneUuid, const QString &filterName)
{
	OBSSourceAutoRelease hSource = obs_get_source_by_uuid(hSceneUuid.toUtf8().constData());
	if (!hSource)
		return;
	obs_scene_t *shadow = findShadowScene(hSceneUuid);
	if (!shadow)
		return;
	obs_source_t *shadowSource = obs_scene_get_source(shadow);

	OBSSourceAutoRelease hFilter = obs_source_get_filter_by_name(hSource, filterName.toUtf8().constData());
	OBSSourceAutoRelease vFilter = obs_source_get_filter_by_name(shadowSource, filterName.toUtf8().constData());
	if (hFilter && vFilter) {
		OBSDataAutoRelease settings = obs_source_get_settings(hFilter);
		obs_source_update(vFilter, settings);
		obs_source_set_enabled(vFilter, obs_source_enabled(hFilter));
	}
	obs_scene_release(shadow);
}

void PLSDualOutputMirror::reconcile()
{
	// Scene resyncs and transition creation register hotkeys throughout this pass.
	// Sweep once on exit, including hotkeys restored while loading the collection.
	const bool wasDeferred = std::exchange(m_deferShadowHotkeyCleanup, true);
	const auto hotkeyCleanup = qScopeGuard([this, wasDeferred]() {
		m_deferShadowHotkeyCleanup = wasDeferred;
		unregisterShadowHotkeys();
	});

	struct obs_frontend_source_list list = {};
	obs_frontend_get_scenes(&list);

	QSet<QString> liveUuids;
	for (size_t i = 0; i < list.sources.num; i++) {
		obs_source_t *sceneSource = list.sources.array[i];
		if (!isHorizontalScene(sceneSource))
			continue;
		const QString uuid = sourceUuid(sceneSource);
		liveUuids.insert(uuid);
		// Reconciliation establishes the baseline for loaded/legacy collections.
		// Persisted provenance (including regenerated UUIDs) is not a new copy event.
		prepareShadowForScene(uuid, false);
	}
	// nested scenes may follow their parents in the frontend list.
	// Make every shadow available before resolving any nested scene references.
	for (size_t i = 0; i < list.sources.num; i++) {
		obs_source_t *sceneSource = list.sources.array[i];
		if (isHorizontalScene(sceneSource))
			ensureShadowForScene(sourceUuid(sceneSource));
	}
	obs_frontend_source_list_free(&list);

	// Remove shadows (ours only - marked with the pairing key) whose partner is gone.
	int orphans = 0;
	for (const auto &sceneSource : collectCanvasScenes(m_canvas)) {
		if (isStudioProgramClone(sceneSource))
			continue;
		const QString paired = shadowPairedUuid(sceneSource);
		if (paired.isEmpty() || liveUuids.contains(paired))
			continue;
		obs_scene_t *orphan = obs_scene_from_source(sceneSource);
		if (!orphan)
			continue;
		// Scenes deleted while mirroring was OFF never went through
		// removeShadowForScene, so this is the ONLY chance to keep their vertical
		// layouts: undoing the horizontal deletion afterwards must not silently
		// rebuild the mirrors from the default composition.
		recordSceneTombstones(orphan, paired);
		obs_canvas_scene_remove(orphan);
		orphans++;
	}
	if (orphans)
		PLS_INFO(DUAL_OUTPUT_MODULE, "reconcile removed %d orphan shadow scene(s) (layouts tombstoned for undo)", orphans);

	bindCurrentScene();
	PLS_INFO(DUAL_OUTPUT_MODULE, "reconcile done: %d horizontal scenes mirrored", int(liveUuids.size()));
}

void PLSDualOutputMirror::ensureTransition(obs_source_t *templateTransition)
{
	if (m_transition)
		return;
	OBSSourceAutoRelease frontendTransition;
	if (!templateTransition) {
		frontendTransition = obs_frontend_get_current_transition();
		templateTransition = frontendTransition;
	}
	if (templateTransition) {
		OBSDataAutoRelease settings = obs_source_get_settings(templateTransition);
		m_transition = obs_source_create_private(obs_source_get_id(templateTransition), "prism_dual_output_transition", settings);
	}
	if (!m_transition)
		m_transition = obs_source_create_private("fade_transition", "prism_dual_output_transition", nullptr);
	if (!m_transition) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "vertical transition unavailable, scene switches will hard-cut");
		return;
	}

	// Pre-bind current shadow scene so SOURCE_A is populated on frame 1 (prevents startup white flash)
	OBSSourceAutoRelease currentScene = currentShadowSceneSource();
	if (currentScene)
		obs_transition_set(m_transition, currentScene);

	// Forced activation makes media-driven transitions (stinger) actually play their
	// internal media on the plugin canvas; muted so the clone's audio does not double
	// the main transition's audio in the mix.
	obs_source_set_muted(m_transition, true);
	obs_source_inc_showing(m_transition);
	obs_source_inc_active(m_transition);
	m_transitionRefsHeld = true;

	signal_handler_connect(obs_source_get_signal_handler(m_transition), "update", onTransitionUpdate, this);
	signal_handler_connect(obs_source_get_signal_handler(m_transition), "transition_stop", onVerticalTransitionStop, this);

	// Sweep and unregister any hotkeys registered by m_transition (Stinger media hotkeys)
	unregisterShadowHotkeys();
}

void PLSDualOutputMirror::releaseTransition()
{
	stopAutomaticTransition();
	if (!m_transition)
		return;
	signal_handler_disconnect(obs_source_get_signal_handler(m_transition), "update", onTransitionUpdate, this);
	signal_handler_disconnect(obs_source_get_signal_handler(m_transition), "transition_stop", onVerticalTransitionStop, this);
	// Neutralize any lingering transitioning state before tearing down. A cut transition
	// stuck mid-transition keeps both A and B (and their active children) alive; if those
	// are released in a bad order during exit the canvas teardown / OBS resource reclamation
	// can touch a freed source (access violation). obs_transition_set forces the
	// transitioning flags off and detaches B, so only A remains by the time we release.
	obs_transition_set(m_transition, nullptr);
	if (m_transitionRefsHeld) {
		obs_source_dec_active(m_transition);
		obs_source_dec_showing(m_transition);
		m_transitionRefsHeld = false;
	}
	obs_source_release(m_transition);
	m_transition = nullptr;
}

void PLSDualOutputMirror::forceTransitionTarget(obs_source_t *target, const char *via)
{
	if (!m_transition)
		return;
	// The A slot is the authority for what the canvas ACTUALLY composites when the
	// transition is idle. This heal exists for a stuck cut transition (transitioning_video
	// lingers because its zero-time completion render never runs once the vertical canvas
	// stops rendering) that leaves canvas compositing a stale A slot while get_active_source
	// reports the destination - so comparing against the active source would see "already
	// there" and no-op.
	//
	// Critical: only heal an IDLE transition. While a transition is ACTIVE (a legitimate
	// in-flight switch, e.g. a non-zero fade just started), the A slot still holds the scene
	// we are leaving, so A != target is the normal mid-animation state, NOT evidence the
	// canvas is stuck. Neutralizing here would snap a real cross-fade into a hard cut and
	// break the "animate in lockstep with the main canvas" guarantee. A lingering stuck
	// transition is cleared by the caller's obs_transition_start itself (obs-source-
	// transition.c: obs_transition_start force-parks sources[1] when ALREADY active before
	// launching the new one), so the active path needs no intercession from this heal.
	OBSSourceAutoRelease shown = obs_transition_get_source(m_transition, OBS_TRANSITION_SOURCE_A);
	if (shown.Get() == target)
		return;
	if (obs_transition_is_active(m_transition))
		return;
	obs_transition_set(m_transition, target);
	PLS_WARN(DUAL_OUTPUT_MODULE, "vertical transition (%s) did not take: canvas was showing '%s', forced to '%s' - it would otherwise have kept rendering the previous shadow scene",
		 via, shown ? obs_source_get_name(shown) : "(none)", target ? obs_source_get_name(target) : "(none)");
}

void PLSDualOutputMirror::bindCurrentScene()
{
	if (!m_active)
		return;
	OBSSourceAutoRelease current = obs_frontend_get_current_scene();
	obs_scene_t *shadow = current ? findShadowScene(sourceUuid(current)) : nullptr;
	obs_source_t *target = shadow ? obs_scene_get_source(shadow) : nullptr;
	const QString targetUuid = target ? sourceUuid(target) : QString();

	ensureTransition();
	if (!m_transition) {
		obs_canvas_set_channel(m_canvas, 0, target);
	} else {
		obs_source_t *channel0 = obs_canvas_get_channel(m_canvas, 0);
		const bool transitionBound = (channel0 == m_transition);
		if (channel0)
			obs_source_release(channel0);

		if (!transitionBound) {
			// First bind (or channel was cleared): set the target without animating.
			obs_transition_set(m_transition, target);
			obs_canvas_set_channel(m_canvas, 0, m_transition);
		} else if (m_boundShadowUuid != targetUuid) {
			OBSSourceAutoRelease mainTransition = obs_get_output_source(0);
			if (mainTransition && obs_source_get_type(mainTransition) == OBS_SOURCE_TYPE_TRANSITION) {
				rebuildVerticalTransitionFor(mainTransition);
				startAutomaticTransition(mainTransition, target);
			} else {
				obs_transition_set(m_transition, target);
			}
		}
		// Runs even when neither branch fired: this queued fallback exists to repair a
		// missed bind, and the same-frame path may have advanced m_boundShadowUuid to
		// this very target without the destination slot following (see the header note).
		// Checking the slot rather than the cached uuid is what makes the fallback able
		// to heal instead of trusting the value that is already wrong.
		forceTransitionTarget(target, "scene-changed");
	}
	m_boundShadowUuid = targetUuid;

	if (shadow)
		obs_scene_release(shadow);
}
