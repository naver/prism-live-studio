/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

// Portions of this file are derived from https://github.com/obsproject/obs-studio, GPL-2.0-or-later

#include "PLSDualOutputPreview.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <obs.hpp>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <display-helpers.hpp>
#include <graphics/math-defs.h>
#include <graphics/matrix4.h>
#include <graphics/vec3.h>
#include <graphics/vec4.h>
#include <util/config-file.h>

#include <util/platform.h>

#include <liblog.h>
#include <libprism.h>
#include <libutils-api.h>

#include <qabstractitemview.h>
#include <qaction.h>
#include <qdialog.h>
#include <qdialogbuttonbox.h>
#include <qdir.h>
#include <qevent.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qapplication.h>
#include <qguiapplication.h>
#include <qimage.h>
#include <qkeysequence.h>
#include <qscreen.h>
#include <qmainwindow.h>
#include <qmenu.h>
#include <qmessagebox.h>
#include <qpointer.h>
#include <qpushbutton.h>
#include <qstatusbar.h>

#include "PLSDualOutputManager.h"
#include "PLSDualOutputMirror.h"
#include "PLSDualOutputProjector.h"
#include "PLSDualOutputSourceTree.h"

namespace {
constexpr const char *DUAL_OUTPUT_MODULE = "DualOutput";

// Handle geometry constants, physical pixels (same values as the main preview).
constexpr float HANDLE_RADIUS = 4.0f;
constexpr float HANDLE_SEL_RADIUS = HANDLE_RADIUS * 1.5f;
// Canvas-to-widget margin (main preview uses 10; the UI design asks for 8 on the
// vertical pane). This band MUST stay inside the display: everything drawn outside the
// canvas - overflow stripes, edge handles, spacing labels, the off-canvas part of a
// dragged source - renders into it, and a display sized exactly to the canvas would
// show none of it. Applied unscaled to the physical target size (upstream quirk).
// Uppercase matches the OBS macro.
constexpr int PREVIEW_EDGE_SIZE = 8;

// Safe-area geometry (display-helpers values; the lib ships an older header copy
// without InitSafeAreas/RenderSafeAreas, so both are inlined here).
constexpr uint32_t SAFE_AREA_OUTLINE_COLOR = 0xFFD0D0D0;
constexpr float SAFE_AREA_LINE_LENGTH = 0.1f;
constexpr float ACTION_SAFE_PERCENT = 0.035f;
constexpr float GRAPHICS_SAFE_PERCENT = 0.05f;
constexpr float FOURBYTHREE_SAFE_PERCENT = 0.1625f;
constexpr float SPACER_LABEL_MARGIN = 6.0f;      // spacing-helper label offset (main-preview value)
constexpr float HELPER_ROT_BREAKPOINT = 45.0f;   // spacing-helper side-swap threshold (deg)

// Preview zoom notches (main-preview values): amount = 8^(level/32), level in ±32.
constexpr int PREVIEW_MAX_SCALING_LEVEL = 32;
constexpr float PREVIEW_MAX_SCALING_AMOUNT = 8.0f;

float zoomSensitivity()
{
	static const float value = std::pow(PREVIEW_MAX_SCALING_AMOUNT, 1.0f / float(PREVIEW_MAX_SCALING_LEVEL));
	return value;
}

vec2 rotateVec2(const vec2 &value, float radians)
{
	vec2 result;
	vec2_set(&result, value.x * cosf(radians) - value.y * sinf(radians), value.x * sinf(radians) + value.y * cosf(radians));
	return result;
}

// Rotation-knob center in canvas space, matching drawRotationHandle's geometry:
// the circle sits HANDLE_RADIUS*8*DPR physical px from the anchor (box top-center,
// or bottom-center when the item is y-flipped) along the item's rotated up axis.
vec2 rotationHandlePos(const matrix4 &boxTransform, float rot, bool invert, float previewScale, float pixelRatio)
{
	vec3 anchor;
	vec3_set(&anchor, 0.5f, invert ? 1.0f : 0.0f, 0.0f);
	vec3_transform(&anchor, &anchor, &boxTransform);

	vec2 offset;
	vec2_set(&offset, 0.0f, -(HANDLE_RADIUS * 8.0f) * pixelRatio / previewScale);
	offset = rotateVec2(offset, RAD(rot));

	vec2 result;
	vec2_set(&result, anchor.x + offset.x, anchor.y + offset.y);
	return result;
}

// Edge flags identifying which sides a handle moves (main-preview ItemHandle encoding).
enum : uint32_t {
	ITEM_LEFT = 1 << 0,
	ITEM_RIGHT = 1 << 1,
	ITEM_TOP = 1 << 2,
	ITEM_BOTTOM = 1 << 3,
};

struct HandlePoint {
	float x, y;
	uint32_t flags;
};
constexpr HandlePoint HANDLE_POINTS[] = {
	{0.0f, 0.0f, ITEM_TOP | ITEM_LEFT},  {0.5f, 0.0f, ITEM_TOP},    {1.0f, 0.0f, ITEM_TOP | ITEM_RIGHT},    {0.0f, 0.5f, ITEM_LEFT},
	{1.0f, 0.5f, ITEM_RIGHT},            {0.0f, 1.0f, ITEM_BOTTOM | ITEM_LEFT}, {0.5f, 1.0f, ITEM_BOTTOM}, {1.0f, 1.0f, ITEM_BOTTOM | ITEM_RIGHT},
};

// A selected item eligible for handle interaction, with its parent-group transform
// (identity for top-level items).
struct SelectedCandidate {
	obs_sceneitem_t *item = nullptr;
	obs_sceneitem_t *groupItem = nullptr; // null for top-level
	matrix4 parentTransform;
	bool inGroup = false;
};

// includeLocked: menu structure and structure-level operations (copy/remove/order/
// group) count locked items like the native menu does; transform-level operations
// keep the default and skip them (native operation semantics).
std::vector<SelectedCandidate> collectSelectedCandidates(obs_scene_t *scene, bool includeLocked = false)
{
	struct Result {
		std::vector<SelectedCandidate> items;
		bool includeLocked = false;
	} result;
	result.includeLocked = includeLocked;
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			auto out = static_cast<Result *>(param);
			if (obs_sceneitem_selected(item) && (out->includeLocked || !obs_sceneitem_locked(item))) {
				SelectedCandidate cand;
				cand.item = item;
				matrix4_identity(&cand.parentTransform);
				out->items.push_back(cand);
			}
			if (obs_sceneitem_is_group(item)) {
				obs_scene_t *groupScene = obs_sceneitem_group_get_scene(item);
				if (!groupScene)
					return true;
				struct Ctx {
					Result *out;
					obs_sceneitem_t *groupItem;
					matrix4 groupTransform;
				} ctx{out, item, {}};
				obs_sceneitem_get_draw_transform(item, &ctx.groupTransform);
				obs_scene_enum_items(
					groupScene,
					[](obs_scene_t *, obs_sceneitem_t *child, void *param) {
						auto ctx = static_cast<Ctx *>(param);
						if (obs_sceneitem_selected(child) && (ctx->out->includeLocked || !obs_sceneitem_locked(child))) {
							SelectedCandidate cand;
							cand.item = child;
							cand.groupItem = ctx->groupItem;
							cand.parentTransform = ctx->groupTransform;
							cand.inGroup = true;
							ctx->out->items.push_back(cand);
						}
						return true;
					},
					&ctx);
			}
			return true;
		},
		&result);
	return result.items;
}

QString frontendText(const char *key, const char *fallback)
{
	const char *text = obs_frontend_get_locale_string(key);
	return (text && *text) ? QString::fromUtf8(text) : QString::fromUtf8(fallback);
}

/* ------------------------------------------------------------------------- */
/* Vertical undo: the vertical canvas shares the frontend's single undo   */
/* stack via the exported obs_frontend_add_undo_redo_action, so Ctrl+Z walks  */
/* horizontal and vertical edits on one interleaved timeline (old-PRISM UX,   */
/* zero OBS modification). Transform edits reuse obs_scene_save/load_transform */
/* _states exactly like the native OBSBasicPreview does.                      */

// Frontend Undo.* string with the format args filled (matches native QTStr().arg()).
QString undoName(const char *key, const QString &a1, const QString &a2 = QString())
{
	QString s = frontendText(key, key);
	// The " - Dual Output" suffix keeps plugin entry names distinct from the native
	// ones: the undo stack merges repeatable entries purely BY NAME (undo_stack.cpp),
	// and the shadow scene shares its horizontal partner's name - without the suffix
	// a native horizontal nudge entry and a plugin entry merge into one entry whose
	// undo and redo carry different data shapes (one side's component is lost).
	if (!a1.isNull() && s.contains(QStringLiteral("%1")))
		s = s.arg(a1 + QStringLiteral(" - ") + QString::fromUtf8(obs_module_text("DualOutput.Title")));
	if (!a2.isNull() && s.contains(QStringLiteral("%2")))
		s = s.arg(a2);
	return s;
}

QString sceneDisplayName(obs_scene_t *scene)
{
	return scene ? QString::fromUtf8(obs_source_get_name(obs_scene_get_source(scene))) : QString();
}

// Snapshot a shadow scene's transforms (native format) plus the shadow scene uuid,
// so the undo callback can switch the horizontal scene the way native undo does.
// allItems=false mirrors the native menu/dialog ops; true mirrors mouse/nudge.
std::string saveShadowTransformStates(obs_scene_t *scene, bool allItems)
{
	if (!scene)
		return {};
	OBSDataAutoRelease wrapper = obs_scene_save_transform_states(scene, allItems);
	if (!wrapper)
		return {};
	// Extra top-level key ignored by obs_scene_load_transform_states (it reads only
	// "scenes_and_groups"); used purely to resolve the paired horizontal scene.
	obs_data_set_string(wrapper, "prism_shadow_scene_uuid", obs_source_get_uuid(obs_scene_get_source(scene)));
	return std::string(obs_data_get_json(wrapper));
}

// Undo/redo callback for shadow transform snapshots: switch the horizontal scene to
// the one paired with the snapshot's shadow scene (the mirror rebinds the vertical
// preview to it), then load the transforms. Native undo switches scenes the same way.
void shadowTransformUndoRedo(const char *data)
{
	if (!data || !*data)
		return;
	OBSDataAutoRelease dat = obs_data_create_from_json(data);
	if (dat) {
		if (obs_source_t *hScene = PLSDualOutputMirror::instance()->pairedHorizontalScene(obs_data_get_string(dat, "prism_shadow_scene_uuid"))) {
			obs_frontend_set_current_scene(hScene);
			obs_source_release(hScene);
		}
	}
	obs_scene_load_transform_states(data);
}

// Pushes one transform undo entry if the snapshot actually changed (native compares
// undo_data != redo_data). before is captured by the caller before the mutation.
void pushTransformUndo(obs_scene_t *scene, const QString &name, const std::string &before, bool allItems, bool repeatable = false)
{
	const std::string after = saveShadowTransformStates(scene, allItems);
	if (before.empty() || after.empty() || before == after)
		return;
	obs_frontend_add_undo_redo_action(name.toUtf8().constData(), shadowTransformUndoRedo, shadowTransformUndoRedo, before.c_str(), after.c_str(), repeatable);
}

// Item-property undo: {scene_uuid, item_id, val} - the item's own (group or) scene
// uuid resolves the item on undo (native SetScaleFilter/SetBlending* pattern). No
// scene switch, matching the native property callbacks.
std::string itemPropData(obs_sceneitem_t *item, int val)
{
	obs_scene_t *itemScene = obs_sceneitem_get_scene(item);
	OBSDataAutoRelease d = obs_data_create();
	obs_data_set_string(d, "scene_uuid", itemScene ? obs_source_get_uuid(obs_scene_get_source(itemScene)) : "");
	obs_data_set_int(d, "item_id", obs_sceneitem_get_id(item));
	obs_data_set_int(d, "val", val);
	return std::string(obs_data_get_json(d));
}

obs_sceneitem_t *resolveItemProp(const char *data, int &val)
{
	OBSDataAutoRelease d = obs_data_create_from_json(data);
	if (!d)
		return nullptr;
	OBSSourceAutoRelease sceneSrc = obs_get_source_by_uuid(obs_data_get_string(d, "scene_uuid"));
	obs_scene_t *sc = obs_group_or_scene_from_source(sceneSrc);
	val = int(obs_data_get_int(d, "val"));
	return sc ? obs_scene_find_sceneitem_by_id(sc, obs_data_get_int(d, "item_id")) : nullptr;
}

void scaleFilterUndoRedo(const char *data)
{
	int val = 0;
	if (obs_sceneitem_t *si = resolveItemProp(data, val))
		obs_sceneitem_set_scale_filter(si, (enum obs_scale_type)val);
}
void blendModeUndoRedo(const char *data)
{
	int val = 0;
	if (obs_sceneitem_t *si = resolveItemProp(data, val))
		obs_sceneitem_set_blending_mode(si, (enum obs_blending_type)val);
}
void blendMethodUndoRedo(const char *data)
{
	int val = 0;
	if (obs_sceneitem_t *si = resolveItemProp(data, val))
		obs_sceneitem_set_blending_method(si, (enum obs_blending_method)val);
}

// Source-property undo (deinterlace): {source_uuid, val}. Shared source, so undo
// affects both previews - native SetDeinterlacing* semantics.
std::string sourcePropData(obs_source_t *source, int val)
{
	OBSDataAutoRelease d = obs_data_create();
	obs_data_set_string(d, "source_uuid", source ? obs_source_get_uuid(source) : "");
	obs_data_set_int(d, "val", val);
	return std::string(obs_data_get_json(d));
}
obs_source_t *resolveSourceProp(const char *data, int &val) // addref'd, caller releases
{
	OBSDataAutoRelease d = obs_data_create_from_json(data);
	if (!d)
		return nullptr;
	val = int(obs_data_get_int(d, "val"));
	return obs_get_source_by_uuid(obs_data_get_string(d, "source_uuid"));
}
void deinterlaceModeUndoRedo(const char *data)
{
	int val = 0;
	OBSSourceAutoRelease s = resolveSourceProp(data, val);
	if (s)
		obs_source_set_deinterlace_mode(s, (enum obs_deinterlace_mode)val);
}
void deinterlaceOrderUndoRedo(const char *data)
{
	int val = 0;
	OBSSourceAutoRelease s = resolveSourceProp(data, val);
	if (s)
		obs_source_set_deinterlace_field_order(s, (enum obs_deinterlace_field_order)val);
}

// old != new item-property change pushed as one entry (name reuses the frontend key).
void pushItemPropUndo(obs_sceneitem_t *item, int oldVal, int newVal, const undo_redo_cb cb, const char *nameKey, const QString &sourceName, const QString &sceneName)
{
	if (oldVal == newVal || !item)
		return;
	const std::string undoData = itemPropData(item, oldVal);
	const std::string redoData = itemPropData(item, newVal);
	obs_frontend_add_undo_redo_action(undoName(nameKey, sourceName, sceneName).toUtf8().constData(), cb, cb, undoData.c_str(), redoData.c_str(), false);
}
void pushSourcePropUndo(obs_source_t *source, int oldVal, int newVal, const undo_redo_cb cb, const char *nameKey, const QString &sourceName)
{
	if (oldVal == newVal || !source)
		return;
	const std::string undoData = sourcePropData(source, oldVal);
	const std::string redoData = sourcePropData(source, newVal);
	obs_frontend_add_undo_redo_action(undoName(nameKey, sourceName).toUtf8().constData(), cb, cb, undoData.c_str(), redoData.c_str(), false);
}

/* Cross-side operations: with a Ctrl-built selection spanning both canvases,
 * nudges and transform ops touch both sides at once (old-PRISM enum_items_all).
 * Both sides snapshot into ONE undo entry, like old PRISM's single interleaved one. */

// The horizontal current scene (owned by holder for the caller's scope).
obs_scene_t *currentHorizontalScene(OBSSourceAutoRelease &holder)
{
	holder = obs_frontend_get_current_scene();
	return holder ? obs_scene_from_source(holder) : nullptr;
}

struct DualSnapshot {
	std::string h; // horizontal current scene (tagged with prism_h_scene_uuid)
	std::string v; // shadow scene (tagged with prism_shadow_scene_uuid)
};

DualSnapshot saveDualTransformStates(obs_scene_t *vScene, bool allItems)
{
	DualSnapshot snap;
	snap.v = saveShadowTransformStates(vScene, allItems);
	OBSSourceAutoRelease hHolder;
	if (obs_scene_t *hScene = currentHorizontalScene(hHolder)) {
		OBSDataAutoRelease wrapper = obs_scene_save_transform_states(hScene, allItems);
		if (wrapper) {
			obs_data_set_string(wrapper, "prism_h_scene_uuid", obs_source_get_uuid(hHolder));
			snap.h = std::string(obs_data_get_json(wrapper));
		}
	}
	return snap;
}

// Undo/redo for a dual snapshot: switch to the entry's horizontal scene (the mirror
// rebinds the vertical preview to its shadow), then load both sides' transforms.
void dualTransformUndoRedo(const char *data)
{
	OBSDataAutoRelease d = obs_data_create_from_json(data);
	if (!d)
		return;
	const char *hJson = obs_data_get_string(d, "h");
	const char *vJson = obs_data_get_string(d, "v");
	if (hJson && *hJson) {
		OBSDataAutoRelease hd = obs_data_create_from_json(hJson);
		if (hd) {
			OBSSourceAutoRelease hScene = obs_get_source_by_uuid(obs_data_get_string(hd, "prism_h_scene_uuid"));
			if (hScene)
				obs_frontend_set_current_scene(hScene);
		}
		obs_scene_load_transform_states(hJson);
	}
	if (vJson && *vJson)
		obs_scene_load_transform_states(vJson);
}

void pushDualTransformUndo(obs_scene_t *vScene, const QString &name, const DualSnapshot &before, bool allItems, bool repeatable = false)
{
	const DualSnapshot after = saveDualTransformStates(vScene, allItems);
	if (before.h == after.h && before.v == after.v)
		return;
	const auto composite = [](const DualSnapshot &s) {
		OBSDataAutoRelease d = obs_data_create();
		obs_data_set_string(d, "h", s.h.c_str());
		obs_data_set_string(d, "v", s.v.c_str());
		return std::string(obs_data_get_json(d));
	};
	const std::string undoData = composite(before);
	const std::string redoData = composite(after);
	obs_frontend_add_undo_redo_action(name.toUtf8().constData(), dualTransformUndoRedo, dualTransformUndoRedo, undoData.c_str(), redoData.c_str(), repeatable);
}

struct SnapSettings {
	bool enabled = true;
	bool screen = true;
	bool center = true;
	bool sources = true;
	float distance = 10.0f;
};

SnapSettings snapSettings()
{
	SnapSettings settings;
	if (config_t *config = obs_frontend_get_user_config(); config) {
		settings.enabled = config_get_bool(config, "BasicWindow", "SnappingEnabled");
		settings.screen = config_get_bool(config, "BasicWindow", "ScreenSnapping");
		settings.center = config_get_bool(config, "BasicWindow", "CenterSnapping");
		settings.sources = config_get_bool(config, "BasicWindow", "SourceSnapping");
		settings.distance = float(config_get_double(config, "BasicWindow", "SnapDistance"));
	}
	return settings;
}

// Port of the native GetSnapOffset: screen-edge and center snap for a canvas-space
// bounding box (EPSILON guards and the size-vs-screen center guard kept verbatim).
vec2 canvasSnapOffset(const vec2 &tl, const vec2 &br, const SnapSettings &settings, float screenW, float screenH, float clampDist)
{
	vec2 clampOffset;
	vec2_zero(&clampOffset);
	const float centerX = br.x - (br.x - tl.x) / 2.0f;
	const float centerY = br.y - (br.y - tl.y) / 2.0f;

	if (settings.screen && fabsf(tl.x) < clampDist)
		clampOffset.x = -tl.x;
	if (settings.screen && fabsf(clampOffset.x) < EPSILON && fabsf(screenW - br.x) < clampDist)
		clampOffset.x = screenW - br.x;
	if (settings.center && fabsf(screenW - (br.x - tl.x)) > clampDist && fabsf(screenW / 2.0f - centerX) < clampDist)
		clampOffset.x = screenW / 2.0f - centerX;

	if (settings.screen && fabsf(tl.y) < clampDist)
		clampOffset.y = -tl.y;
	if (settings.screen && fabsf(clampOffset.y) < EPSILON && fabsf(screenH - br.y) < clampDist)
		clampOffset.y = screenH - br.y;
	if (settings.center && fabsf(screenH - (br.y - tl.y)) > clampDist && fabsf(screenH / 2.0f - centerY) < clampDist)
		clampOffset.y = screenH / 2.0f - centerY;

	return clampOffset;
}

// Canvas-space bounding box of the current selection (top-level and group children).
bool selectionBounds(obs_scene_t *scene, vec2 &tl, vec2 &br)
{
	const auto candidates = collectSelectedCandidates(scene);
	if (candidates.empty())
		return false;
	vec2_set(&tl, FLT_MAX, FLT_MAX);
	vec2_set(&br, -FLT_MAX, -FLT_MAX);
	for (const auto &cand : candidates) {
		matrix4 transform;
		obs_sceneitem_get_box_transform(cand.item, &transform);
		matrix4_mul(&transform, &transform, &cand.parentTransform);
		constexpr float corners[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}};
		for (const auto &corner : corners) {
			vec3 point;
			vec3_set(&point, corner[0], corner[1], 0.0f);
			vec3_transform(&point, &point, &transform);
			tl.x = fminf(tl.x, point.x);
			tl.y = fminf(tl.y, point.y);
			br.x = fmaxf(br.x, point.x);
			br.y = fmaxf(br.y, point.y);
		}
	}
	return true;
}

// Local (parent-space) top-left of an item's box - used to keep an item anchored
// through rotate/flip (main preview's GetItemTL/SetItemTL).
vec2 getItemLocalTL(obs_sceneitem_t *item)
{
	matrix4 transform;
	obs_sceneitem_get_box_transform(item, &transform);
	vec2 tl;
	vec2_set(&tl, FLT_MAX, FLT_MAX);
	constexpr float corners[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}};
	for (const auto &corner : corners) {
		vec3 point;
		vec3_set(&point, corner[0], corner[1], 0.0f);
		vec3_transform(&point, &point, &transform);
		tl.x = fminf(tl.x, point.x);
		tl.y = fminf(tl.y, point.y);
	}
	return tl;
}

void setItemLocalTL(obs_sceneitem_t *item, const vec2 &oldTL)
{
	const vec2 newTL = getItemLocalTL(item);
	vec2 pos;
	obs_sceneitem_get_pos(item, &pos);
	pos.x += oldTL.x - newTL.x;
	pos.y += oldTL.y - newTL.y;
	obs_sceneitem_set_pos(item, &pos);
}

/* Per-candidate transform cores. The vertical menu/shortcut entry points apply them
 * to BOTH canvases' selections (old-PRISM enum_items_all: a Ctrl-built cross-side
 * selection transforms together, each side against its own canvas) and push ONE
 * composite undo entry; the horizontal-action hooks reuse the cores vertical-only. */

void rotateCandidates(const std::vector<SelectedCandidate> &cands, float delta)
{
	for (const auto &cand : cands) {
		const vec2 tl = getItemLocalTL(cand.item);
		float rot = obs_sceneitem_get_rot(cand.item) + delta;
		if (rot >= 360.0f)
			rot -= 360.0f;
		else if (rot <= -360.0f)
			rot += 360.0f;
		obs_sceneitem_set_rot(cand.item, rot);
		obs_sceneitem_force_update_transform(cand.item);
		setItemLocalTL(cand.item, tl);
	}
}

void flipCandidates(const std::vector<SelectedCandidate> &cands, float sx, float sy)
{
	for (const auto &cand : cands) {
		const vec2 tl = getItemLocalTL(cand.item);
		vec2 scale;
		obs_sceneitem_get_scale(cand.item, &scale);
		scale.x *= sx;
		scale.y *= sy;
		obs_sceneitem_set_scale(cand.item, &scale);
		obs_sceneitem_force_update_transform(cand.item);
		setItemLocalTL(cand.item, tl);
	}
}

void resetCandidates(const std::vector<SelectedCandidate> &cands)
{
	for (const auto &cand : cands) {
		obs_sceneitem_defer_update_begin(cand.item);
		obs_transform_info info = {};
		vec2_set(&info.pos, 0.0f, 0.0f);
		vec2_set(&info.scale, 1.0f, 1.0f);
		info.rot = 0.0f;
		info.alignment = OBS_ALIGN_TOP | OBS_ALIGN_LEFT;
		info.bounds_type = OBS_BOUNDS_NONE;
		info.bounds_alignment = OBS_ALIGN_CENTER;
		info.crop_to_bounds = false;
		vec2_set(&info.bounds, 0.0f, 0.0f);
		obs_sceneitem_set_info2(cand.item, &info);
		obs_sceneitem_crop crop = {};
		obs_sceneitem_set_crop(cand.item, &crop);
		obs_sceneitem_defer_update_end(cand.item);
	}
}

// Applies to every selected item, group children included, to match the horizontal
// preview exactly (it does not special-case group membership).
void fitCandidatesToScreen(const std::vector<SelectedCandidate> &cands, float width, float height, enum obs_bounds_type type)
{
	for (const auto &cand : cands) {
		obs_transform_info info = {};
		vec2_set(&info.pos, 0.0f, 0.0f);
		vec2_set(&info.scale, 1.0f, 1.0f);
		info.rot = 0.0f;
		info.alignment = OBS_ALIGN_TOP | OBS_ALIGN_LEFT;
		info.bounds_type = type;
		info.bounds_alignment = OBS_ALIGN_CENTER;
		info.crop_to_bounds = obs_sceneitem_get_bounds_crop(cand.item); // native keeps the current value
		vec2_set(&info.bounds, width, height);
		obs_sceneitem_set_info2(cand.item, &info);
	}
}

void centerSceneSelection(obs_scene_t *scene, float width, float height, bool horizontal, bool vertical)
{
	vec2 tl, br;
	if (!selectionBounds(scene, tl, br))
		return;
	const float dx = width / 2.0f - (tl.x + br.x) / 2.0f;
	const float dy = height / 2.0f - (tl.y + br.y) / 2.0f;
	for (const auto &cand : collectSelectedCandidates(scene)) {
		// Group children move in group-local space; convert the canvas offset.
		vec2 localOffset;
		vec2_set(&localOffset, dx, dy);
		if (cand.inGroup) {
			matrix4 invParent;
			matrix4_inv(&invParent, &cand.parentTransform);
			vec4 t = invParent.t;
			vec4_zero(&invParent.t);
			vec3 off3;
			vec3_set(&off3, dx, dy, 0.0f);
			vec3_transform(&off3, &off3, &invParent);
			vec2_set(&localOffset, off3.x, off3.y);
			invParent.t = t;
		}
		vec2 pos;
		obs_sceneitem_get_pos(cand.item, &pos);
		if (horizontal)
			pos.x += localOffset.x;
		if (vertical)
			pos.y += localOffset.y;
		obs_sceneitem_set_pos(cand.item, &pos);
	}
}

void rotateSelected(obs_scene_t *scene, float delta)
{
	const DualSnapshot before = saveDualTransformStates(scene, false);
	rotateCandidates(collectSelectedCandidates(scene), delta);
	OBSSourceAutoRelease hHolder;
	if (obs_scene_t *hScene = currentHorizontalScene(hHolder))
		rotateCandidates(collectSelectedCandidates(hScene), delta);
	pushDualTransformUndo(scene, undoName("Undo.Transform.Rotate", sceneDisplayName(scene)), before, false);
}

void flipSelected(obs_scene_t *scene, float sx, float sy)
{
	const DualSnapshot before = saveDualTransformStates(scene, false);
	flipCandidates(collectSelectedCandidates(scene), sx, sy);
	OBSSourceAutoRelease hHolder;
	if (obs_scene_t *hScene = currentHorizontalScene(hHolder))
		flipCandidates(collectSelectedCandidates(hScene), sx, sy);
	pushDualTransformUndo(scene, undoName(sx < 0.0f ? "Undo.Transform.HFlip" : "Undo.Transform.VFlip", sceneDisplayName(scene)), before, false);
}

void resetTransformSelected(obs_scene_t *scene)
{
	const DualSnapshot before = saveDualTransformStates(scene, false);
	resetCandidates(collectSelectedCandidates(scene));
	OBSSourceAutoRelease hHolder;
	if (obs_scene_t *hScene = currentHorizontalScene(hHolder))
		resetCandidates(collectSelectedCandidates(hScene));
	pushDualTransformUndo(scene, undoName("Undo.Transform.Reset", sceneDisplayName(scene)), before, false);
}

// The vertical canvas is derived from the scene at CALL time, never captured: menu
// lambdas run after QMenu::exec spun the event loop, where a collection switch may
// have released the canvas a captured raw pointer would still name (use-after-free).
obs_video_info sceneCanvasVideoInfo(obs_scene_t *scene, bool &ok)
{
	obs_video_info ovi = {};
	obs_canvas_t *canvas = scene ? obs_source_get_canvas(obs_scene_get_source(scene)) : nullptr;
	ok = canvas && obs_canvas_get_video_info(canvas, &ovi);
	obs_canvas_release(canvas);
	return ovi;
}

void fitSelectedToScreen(obs_scene_t *scene, enum obs_bounds_type type)
{
	bool haveOvi = false;
	const obs_video_info ovi = sceneCanvasVideoInfo(scene, haveOvi);
	if (!haveOvi)
		return;
	const DualSnapshot before = saveDualTransformStates(scene, false);
	fitCandidatesToScreen(collectSelectedCandidates(scene), float(ovi.base_width), float(ovi.base_height), type);
	OBSSourceAutoRelease hHolder;
	obs_video_info hOvi;
	if (obs_scene_t *hScene = currentHorizontalScene(hHolder); hScene && obs_get_video_info(&hOvi))
		fitCandidatesToScreen(collectSelectedCandidates(hScene), float(hOvi.base_width), float(hOvi.base_height), type);
	pushDualTransformUndo(scene, undoName(type == OBS_BOUNDS_STRETCH ? "Undo.Transform.StretchToScreen" : "Undo.Transform.FitToScreen", sceneDisplayName(scene)), before, false);
}

void centerSelectedToScreen(obs_scene_t *scene, bool horizontal, bool vertical)
{
	bool haveOvi = false;
	const obs_video_info ovi = sceneCanvasVideoInfo(scene, haveOvi);
	if (!haveOvi)
		return;
	const DualSnapshot before = saveDualTransformStates(scene, false);
	centerSceneSelection(scene, float(ovi.base_width), float(ovi.base_height), horizontal, vertical);
	OBSSourceAutoRelease hHolder;
	obs_video_info hOvi;
	if (obs_scene_t *hScene = currentHorizontalScene(hHolder); hScene && obs_get_video_info(&hOvi))
		centerSceneSelection(hScene, float(hOvi.base_width), float(hOvi.base_height), horizontal, vertical);
	const char *key = (horizontal && vertical) ? "Undo.Transform.Center" : (vertical ? "Undo.Transform.VCenter" : "Undo.Transform.HCenter");
	pushDualTransformUndo(scene, undoName(key, sceneDisplayName(scene)), before, false);
}

// Segment-intersection helpers, ported verbatim from the main preview
// (CounterClockwise / IntersectLine / IntersectBox, OBSBasicPreview.cpp:1002-1056).
bool counterClockwise(float x1, float x2, float x3, float y1, float y2, float y3)
{
	return (y3 - y1) * (x2 - x1) > (y2 - y1) * (x3 - x1);
}

bool intersectLine(float x1, float x2, float x3, float x4, float y1, float y2, float y3, float y4)
{
	const bool a = counterClockwise(x1, x2, x3, y1, y2, y3);
	const bool b = counterClockwise(x1, x2, x4, y1, y2, y4);
	const bool c = counterClockwise(x3, x4, x1, y3, y4, y1);
	const bool d = counterClockwise(x3, x4, x2, y3, y4, y2);
	return (a != b) && (c != d);
}

bool intersectBox(const matrix4 &transform, float x1, float x2, float y1, float y2)
{
	float x3 = transform.t.x;
	float y3 = transform.t.y;
	float x4 = x3 + transform.x.x;
	float y4 = y3 + transform.x.y;

	if (intersectLine(x1, x1, x3, x4, y1, y2, y3, y4) || intersectLine(x1, x2, x3, x4, y1, y1, y3, y4) || intersectLine(x2, x2, x3, x4, y1, y2, y3, y4) ||
	    intersectLine(x1, x2, x3, x4, y2, y2, y3, y4))
		return true;

	x4 = x3 + transform.y.x;
	y4 = y3 + transform.y.y;

	if (intersectLine(x1, x1, x3, x4, y1, y2, y3, y4) || intersectLine(x1, x2, x3, x4, y1, y1, y3, y4) || intersectLine(x2, x2, x3, x4, y1, y2, y3, y4) ||
	    intersectLine(x1, x2, x3, x4, y2, y2, y3, y4))
		return true;

	x3 = transform.t.x + transform.x.x;
	y3 = transform.t.y + transform.x.y;
	x4 = x3 + transform.y.x;
	y4 = y3 + transform.y.y;

	if (intersectLine(x1, x1, x3, x4, y1, y2, y3, y4) || intersectLine(x1, x2, x3, x4, y1, y1, y3, y4) || intersectLine(x2, x2, x3, x4, y1, y2, y3, y4) ||
	    intersectLine(x1, x2, x3, x4, y2, y2, y3, y4))
		return true;

	x3 = transform.t.x + transform.y.x;
	y3 = transform.t.y + transform.y.y;
	x4 = x3 + transform.x.x;
	y4 = y3 + transform.x.y;

	if (intersectLine(x1, x1, x3, x4, y1, y2, y3, y4) || intersectLine(x1, x2, x3, x4, y1, y1, y3, y4) || intersectLine(x2, x2, x3, x4, y1, y2, y3, y4) ||
	    intersectLine(x1, x2, x3, x4, y2, y2, y3, y4))
		return true;

	return false;
}

// Rubber-band intersection: point-containment both ways PLUS the native edge-line
// test - a thin rotated item crossing the band with no vertex inside would otherwise
// be missed (natively selected via IntersectBox).
bool itemIntersectsRect(obs_sceneitem_t *item, const vec2 &rectTL, const vec2 &rectBR)
{
	matrix4 transform, invTransform;
	obs_sceneitem_get_box_transform(item, &transform);
	matrix4_inv(&invTransform, &transform);

	constexpr float unitPoints[5][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}, {0.5f, 0.5f}};
	for (const auto &up : unitPoints) {
		vec3 point;
		vec3_set(&point, up[0], up[1], 0.0f);
		vec3_transform(&point, &point, &transform);
		if (point.x >= rectTL.x && point.x <= rectBR.x && point.y >= rectTL.y && point.y <= rectBR.y)
			return true;
	}

	const float rectPoints[5][2] = {{rectTL.x, rectTL.y}, {rectBR.x, rectTL.y}, {rectTL.x, rectBR.y}, {rectBR.x, rectBR.y}, {(rectTL.x + rectBR.x) / 2.0f, (rectTL.y + rectBR.y) / 2.0f}};
	for (const auto &rp : rectPoints) {
		vec3 point;
		vec3_set(&point, rp[0], rp[1], 0.0f);
		vec3_transform(&point, &point, &invTransform);
		if (point.x >= 0.0f && point.x <= 1.0f && point.y >= 0.0f && point.y <= 1.0f)
			return true;
	}

	return intersectBox(transform, rectTL.x, rectBR.x, rectTL.y, rectBR.y);
}

// Same semantics as the main preview's FindItemAtPos: topmost unlocked, video-
// bearing item whose unit-space box contains the point; groups hit as one box.
// selectBelow (plain click only): clicking a spot whose topmost hit is already
// selected picks the item below it instead - repeated clicks walk down the stack
// and wrap back to the top (native behavior).
struct HitTestContext {
	vec2 pos;
	bool selectBelow = false;
	obs_sceneitem_t *hit = nullptr;
};

bool closeFloat(float a, float b)
{
	return fabsf(a - b) <= 0.01f;
}

bool findItemAtPos(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	auto ctx = static_cast<HitTestContext *>(param);
	// No visibility filter: the native FindItemAtPos lets hidden items be clicked
	// and hovered (upstream quirk, kept for parity).
	if (obs_sceneitem_locked(item))
		return true;
	obs_source_t *source = obs_sceneitem_get_source(item);
	if (!source || !(obs_source_get_output_flags(source) & OBS_SOURCE_VIDEO))
		return true;

	matrix4 transform, invTransform;
	obs_sceneitem_get_box_transform(item, &transform);
	matrix4_inv(&invTransform, &transform);

	vec3 pos3, itemPos, roundTrip;
	vec3_set(&pos3, ctx->pos.x, ctx->pos.y, 0.0f);
	vec3_transform(&itemPos, &pos3, &invTransform);
	vec3_transform(&roundTrip, &itemPos, &transform);
	if (!closeFloat(pos3.x, roundTrip.x) || !closeFloat(pos3.y, roundTrip.y))
		return true;

	if (itemPos.x >= 0.0f && itemPos.x <= 1.0f && itemPos.y >= 0.0f && itemPos.y <= 1.0f) {
		// Enumeration is bottom-to-top: the last hit wins (= topmost). With
		// selectBelow, stopping at an already-selected hit keeps the one below it.
		if (ctx->selectBelow && obs_sceneitem_selected(item)) {
			if (ctx->hit)
				return false;
			ctx->selectBelow = false;
		}
		ctx->hit = item;
	}
	return true;
}

struct SelectionSnapshot {
	std::vector<int64_t> ids;
};

bool collectItemIds(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	static_cast<SelectionSnapshot *>(param)->ids.push_back(obs_sceneitem_get_id(item));
	return true;
}

// Deselects everything in the scene (recursing into groups) except the target, then
// selects the target. The target may be a top-level item or a group child.
void selectExclusively(obs_scene_t *scene, obs_sceneitem_t *target)
{
	SelectionSnapshot snapshot;
	obs_scene_enum_items(scene, collectItemIds, &snapshot);
	for (int64_t id : snapshot.ids) {
		obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
		if (!item)
			continue;
		if (item != target && obs_sceneitem_selected(item))
			obs_sceneitem_select(item, false);
		if (obs_sceneitem_is_group(item)) {
			obs_scene_t *groupScene = obs_sceneitem_group_get_scene(item);
			if (groupScene)
				selectExclusively(groupScene, target); // recursion also selects target if inside
		}
	}
	if (target && !obs_sceneitem_selected(target))
		obs_sceneitem_select(target, true);
}

// Moves selected items by the canvas-space offset. Selected group children receive the
// offset transformed into group-local space (inverse group draw transform, translation
// zeroed) - same math as the main preview's move_items.
void moveSelectedItems(obs_scene_t *scene, const vec2 &offset)
{
	SelectionSnapshot snapshot;
	obs_scene_enum_items(scene, collectItemIds, &snapshot);
	for (int64_t id : snapshot.ids) {
		obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
		if (!item)
			continue;
		// Native move_items skips locked items entirely - a locked GROUP also blocks
		// its selected children from moving (no recursion).
		if (obs_sceneitem_locked(item))
			continue;
		if (obs_sceneitem_selected(item)) {
			vec2 pos;
			obs_sceneitem_get_pos(item, &pos);
			vec2_add(&pos, &pos, &offset);
			obs_sceneitem_set_pos(item, &pos);
			continue;
		}
		if (!obs_sceneitem_is_group(item))
			continue;
		obs_scene_t *groupScene = obs_sceneitem_group_get_scene(item);
		if (!groupScene)
			continue;
		matrix4 groupTransform;
		obs_sceneitem_get_draw_transform(item, &groupTransform);
		vec4_set(&groupTransform.t, 0.0f, 0.0f, 0.0f, 1.0f);
		matrix4 invGroup;
		matrix4_inv(&invGroup, &groupTransform);
		vec3 offset3, localOffset3;
		vec3_set(&offset3, offset.x, offset.y, 0.0f);
		vec3_transform(&localOffset3, &offset3, &invGroup);
		vec2 localOffset;
		vec2_set(&localOffset, localOffset3.x, localOffset3.y);
		moveSelectedItems(groupScene, localOffset);
	}
}

// Port of the native SelectedAtPos: is any SELECTED item (locked included, group
// children composed with the group transform) under the point? A press there must
// start a drag without touching the selection.
bool selectedItemAtPos(obs_scene_t *scene, const vec2 &pos)
{
	for (const auto &cand : collectSelectedCandidates(scene, true)) {
		matrix4 transform, invTransform;
		obs_sceneitem_get_box_transform(cand.item, &transform);
		matrix4_mul(&transform, &transform, &cand.parentTransform);
		matrix4_inv(&invTransform, &transform);

		vec3 pos3, itemPos, roundTrip;
		vec3_set(&pos3, pos.x, pos.y, 0.0f);
		vec3_transform(&itemPos, &pos3, &invTransform);
		vec3_transform(&roundTrip, &itemPos, &transform);
		if (!closeFloat(pos3.x, roundTrip.x) || !closeFloat(pos3.y, roundTrip.y))
			continue;
		if (itemPos.x >= 0.0f && itemPos.x <= 1.0f && itemPos.y >= 0.0f && itemPos.y <= 1.0f)
			return true;
	}
	return false;
}

// Click-target hit test: topmost item at the point (selectBelow cycles down
// overlapping stacks). A group hits as one box and is returned whole - the native
// preview click never drills into group children (they are selected only via the
// sources list); once list-selected, a child is still handle-manipulable here.
obs_sceneitem_t *hitTestForClick(obs_scene_t *scene, const vec2 &pos, bool selectBelow)
{
	HitTestContext ctx;
	ctx.pos = pos;
	ctx.selectBelow = selectBelow;
	obs_scene_enum_items(scene, findItemAtPos, &ctx);
	return ctx.hit;
}

// Selection visual colors follow the frontend's accessibility overrides (the same
// user-config keys the main preview reads); defaults match stock OBS.
struct SelectionColors {
	vec4 select;
	vec4 crop;
	vec4 hover;
};

vec4 colorFromInt(long long value) // same byte layout as the frontend's color_from_int
{
	vec4 color;
	vec4_set(&color, float(value & 0xFF) / 255.0f, float((value >> 8) & 0xFF) / 255.0f, float((value >> 16) & 0xFF) / 255.0f, 1.0f);
	return color;
}

SelectionColors selectionColors()
{
	SelectionColors colors;
	vec4_set(&colors.select, 1.0f, 0.0f, 0.0f, 1.0f);
	vec4_set(&colors.crop, 0.0f, 1.0f, 0.0f, 1.0f);
	vec4_set(&colors.hover, 0.0f, 127.0f / 255.0f, 1.0f, 1.0f);
	config_t *config = obs_frontend_get_user_config();
	if (config && config_get_bool(config, "Accessibility", "OverrideColors")) {
		colors.select = colorFromInt(config_get_int(config, "Accessibility", "SelectRed"));
		colors.crop = colorFromInt(config_get_int(config, "Accessibility", "SelectGreen"));
		colors.hover = colorFromInt(config_get_int(config, "Accessibility", "SelectBlue"));
	}
	return colors;
}

// Item box scale in physical px (the main preview's boxScale, group scale folded in
// with the same x.x/y.y approximation) - converts a px thickness into box units.
vec2 physicalBoxScale(obs_sceneitem_t *item, const matrix4 *parentTransform, float previewScale)
{
	vec2 scale;
	obs_sceneitem_get_box_scale(item, &scale);
	if (parentTransform) {
		scale.x *= parentTransform->x.x;
		scale.y *= parentTransform->y.y;
	}
	scale.x *= previewScale;
	scale.y *= previewScale;
	return scale;
}

// Port of the main preview's DrawLine: an axis-aligned unit-box edge drawn as a quad
// whose on-screen thickness stays constant (thickness is physical px, boxScale is the
// item box size in physical px).
void drawThickEdge(float x1, float y1, float x2, float y2, float thickness, vec2 boxScale)
{
	vec2_abs(&boxScale, &boxScale);
	if (boxScale.x <= 0.0f || boxScale.y <= 0.0f)
		return;
	vec2 rel;
	vec2_set(&rel, thickness / boxScale.x, thickness / boxScale.y);
	const bool xAxis = fabsf(x1 - x2) > 1e-4f || fabsf(y1 - y2) <= 1e-4f;
	float cx, cy;
	if (xAxis) {
		cx = fabsf(x2 - x1) + rel.x;
		cy = rel.y;
	} else {
		cy = fabsf(y2 - y1) + rel.y;
		cx = rel.x;
	}
	gs_matrix_push();
	gs_matrix_translate3f(fminf(x1, x2) - rel.x * 0.5f, fminf(y1, y2) - rel.y * 0.5f, 0.0f);
	gs_draw_quadf(nullptr, 0, cx, cy);
	gs_matrix_pop();
}

// Plain constant-width rectangle in the caller-set solid color (its own Solid
// effect loop - the overlay has no outer technique, matching the main preview).
void drawItemOutline(obs_sceneitem_t *item, const matrix4 *parentTransform, float thickness, float previewScale, gs_effect_t *solid)
{
	matrix4 transform;
	obs_sceneitem_get_box_transform(item, &transform);
	if (parentTransform)
		matrix4_mul(&transform, &transform, parentTransform);
	const vec2 boxScale = physicalBoxScale(item, parentTransform, previewScale);

	gs_matrix_push();
	gs_matrix_mul(&transform);
	while (gs_effect_loop(solid, "Solid")) {
		drawThickEdge(0.0f, 0.0f, 1.0f, 0.0f, thickness, boxScale);
		drawThickEdge(1.0f, 0.0f, 1.0f, 1.0f, thickness, boxScale);
		drawThickEdge(0.0f, 1.0f, 1.0f, 1.0f, thickness, boxScale);
		drawThickEdge(0.0f, 0.0f, 0.0f, 1.0f, thickness, boxScale);
	}
	gs_matrix_pop();
}

// Port of the main preview's DrawStripedLine (crop edges): a constant-width quad
// drawn with the StripedLine effect, stripe length = edge length / 15.
void drawStripedThickEdge(gs_effect_t *striped, float x1, float y1, float x2, float y2, float thickness, vec2 boxScale)
{
	vec2_abs(&boxScale, &boxScale);
	if (boxScale.x <= 0.0f || boxScale.y <= 0.0f)
		return;
	vec2 rel;
	vec2_set(&rel, thickness / boxScale.x, thickness / boxScale.y);
	const bool xAxis = fabsf(x1 - x2) > 1e-4f || fabsf(y1 - y2) <= 1e-4f;
	float cx, cy, dist, distScaled;
	if (xAxis) {
		dist = fabsf(x2 - x1);
		distScaled = dist * boxScale.x;
		cx = dist + rel.x;
		cy = rel.y;
	} else {
		dist = fabsf(y2 - y1);
		distScaled = dist * boxScale.y;
		cy = dist + rel.y;
		cx = rel.x;
	}
	if (distScaled <= 0.0f)
		return;

	const float stripeLength = distScaled / 15.0f;
	const float stripesInv = 1.0f / (distScaled / stripeLength);
	vec2 size, countInv;
	if (xAxis) {
		vec2_set(&size, distScaled, 0.0f);
		vec2_set(&countInv, stripesInv, 0.0f);
	} else {
		vec2_set(&size, 0.0f, distScaled);
		vec2_set(&countInv, 0.0f, stripesInv);
	}
	gs_effect_set_vec2(gs_effect_get_param_by_name(striped, "size"), &size);
	gs_effect_set_vec2(gs_effect_get_param_by_name(striped, "count_inv"), &countInv);

	gs_matrix_push();
	gs_matrix_translate3f(fminf(x1, x2) - rel.x * 0.5f, fminf(y1, y2) - rel.y * 0.5f, 0.0f);
	while (gs_effect_loop(striped, "StripedLine")) {
		gs_draw_quadf(nullptr, 0, cx, cy);
	}
	gs_matrix_pop();
}

// Port of the main preview's DrawRotationHandle: a stem quad plus a filled circle
// knob, anchored at the box top-center (bottom-center when y-flipped), rotated with
// the item, constant on-screen size.
void drawRotationHandle(const matrix4 &transform, float rot, bool invert, float previewScale, float pixelRatio)
{
	vec3 anchor;
	vec3_set(&anchor, 0.5f, invert ? 1.0f : 0.0f, 0.0f);
	vec3_transform(&anchor, &anchor, &transform);

	constexpr float thickness = 0.68f;

	gs_matrix_push();
	gs_matrix_translate3f(anchor.x, anchor.y, 0.0f);
	gs_matrix_rotaa4f(0.0f, 0.0f, 1.0f, RAD(rot));
	// Physical-px units below (the main preview draws this part in screen space).
	gs_matrix_scale3f(1.0f / previewScale, 1.0f / previewScale, 1.0f);
	gs_matrix_translate3f(-HANDLE_RADIUS * 1.5f * pixelRatio, -HANDLE_RADIUS * 1.5f * pixelRatio, 0.0f);
	gs_matrix_scale3f(HANDLE_RADIUS * 3.0f * pixelRatio, HANDLE_RADIUS * 3.0f * pixelRatio, 1.0f);

	gs_matrix_push();
	gs_matrix_translate3f(0.5f - thickness / 2.0f / HANDLE_RADIUS, -2.0f, 0.0f);
	gs_draw_quadf(nullptr, 0, thickness / HANDLE_RADIUS, 2.5f);
	gs_matrix_pop();

	gs_matrix_translate3f(0.0f, -HANDLE_RADIUS * 2.0f / 3.0f, 0.0f);

	// Filled circle knob (the main preview's circleFill geometry, immediate mode).
	gs_render_start(false);
	float angle = 180.0f;
	for (int i = 0; i < 40; i++) {
		gs_vertex2f(sinf(RAD(angle)) / 2.0f + 0.5f, cosf(RAD(angle)) / 2.0f + 0.5f);
		angle += 9.0f;
		gs_vertex2f(sinf(RAD(angle)) / 2.0f + 0.5f, cosf(RAD(angle)) / 2.0f + 0.5f);
		gs_vertex2f(0.5f, 1.0f);
	}
	gs_render_stop(GS_TRISTRIP);

	gs_matrix_pop();
}

// Draws the 8 resize handles plus the rotation handle as constant-screen-size marks
// (own Solid effect loop; the caller sets the color param first).
void drawItemHandles(obs_sceneitem_t *item, const matrix4 *parentTransform, float groupRot, float previewScale, float pixelRatio, gs_effect_t *solid)
{
	matrix4 transform;
	obs_sceneitem_get_box_transform(item, &transform);
	if (parentTransform)
		matrix4_mul(&transform, &transform, parentTransform);

	obs_transform_info info;
	obs_sceneitem_get_info2(item, &info);
	const bool invert = info.scale.y < 0.0f && info.bounds_type == OBS_BOUNDS_NONE;

	const float handleSize = HANDLE_RADIUS * pixelRatio * 2.0f / previewScale;
	while (gs_effect_loop(solid, "Solid")) {
		for (const auto &hp : HANDLE_POINTS) {
			vec3 pos;
			vec3_set(&pos, hp.x, hp.y, 0.0f);
			vec3_transform(&pos, &pos, &transform);

			gs_matrix_push();
			gs_matrix_translate3f(pos.x, pos.y, 0.0f);
			gs_matrix_scale3f(handleSize, handleSize, 1.0f);
			gs_render_start(false);
			gs_vertex2f(-0.5f, -0.5f);
			gs_vertex2f(0.5f, -0.5f);
			gs_vertex2f(-0.5f, 0.5f);
			gs_vertex2f(0.5f, 0.5f);
			gs_render_stop(GS_TRISTRIP);
			gs_matrix_pop();
		}
		drawRotationHandle(transform, info.rot + groupRot, invert, previewScale, pixelRatio);
	}
}

struct OutlineContext {
	float previewScale;
	float pixelRatio;
	float thickness; // physical px (HANDLE_RADIUS * DPR / 2, main-preview value)
	std::vector<int64_t> hoveredIds; // per-frame snapshot of the hover set
	SelectionColors colors;
	gs_effect_t *solid;
	gs_eparam_t *solidColor;
	gs_effect_t *striped; // null when the effect failed to load (crop falls back to solid)
	gs_eparam_t *stripedColor;
};

// Selected-item outline with cropped edges drawn as crop-color stripes (main
// preview semantics; per-edge effect loops like DrawSelectedItem's DRAW_SIDE).
void drawItemOutlineWithCrop(obs_sceneitem_t *item, const matrix4 *parentTransform, const OutlineContext *ctx)
{
	matrix4 transform;
	obs_sceneitem_get_box_transform(item, &transform);
	if (parentTransform)
		matrix4_mul(&transform, &transform, parentTransform);
	const vec2 boxScale = physicalBoxScale(item, parentTransform, ctx->previewScale);

	obs_sceneitem_crop crop;
	obs_sceneitem_get_crop(item, &crop);

	struct Edge {
		float x1, y1, x2, y2;
		bool cropped;
	};
	const Edge edges[4] = {
		{0.0f, 0.0f, 1.0f, 0.0f, crop.top > 0},
		{1.0f, 0.0f, 1.0f, 1.0f, crop.right > 0},
		{1.0f, 1.0f, 0.0f, 1.0f, crop.bottom > 0},
		{0.0f, 1.0f, 0.0f, 0.0f, crop.left > 0},
	};

	gs_matrix_push();
	gs_matrix_mul(&transform);
	for (const auto &edge : edges) {
		if (edge.cropped && ctx->striped) {
			gs_effect_set_vec4(ctx->stripedColor, &ctx->colors.crop);
			drawStripedThickEdge(ctx->striped, edge.x1, edge.y1, edge.x2, edge.y2, ctx->thickness, boxScale);
		} else {
			gs_effect_set_vec4(ctx->solidColor, edge.cropped ? &ctx->colors.crop : &ctx->colors.select);
			while (gs_effect_loop(ctx->solid, "Solid")) {
				drawThickEdge(edge.x1, edge.y1, edge.x2, edge.y2, ctx->thickness, boxScale);
			}
		}
	}
	gs_matrix_pop();
}

bool drawSelectedOutline(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	auto ctx = static_cast<const OutlineContext *>(param);
	// Native DrawSelectedItem gates: locked items draw NOTHING (no outline even when
	// list-selected, groups don't recurse); non-video items draw nothing; visibility
	// is NOT checked - a hidden selected/hovered item still shows its frame.
	if (obs_sceneitem_locked(item))
		return true;
	obs_source_t *source = obs_sceneitem_get_source(item);
	if (!source || !(obs_source_get_output_flags(source) & OBS_SOURCE_VIDEO))
		return true;

	if (obs_sceneitem_selected(item)) {
		drawItemOutlineWithCrop(item, nullptr, ctx);
		gs_effect_set_vec4(ctx->solidColor, &ctx->colors.select);
		drawItemHandles(item, nullptr, 0.0f, ctx->previewScale, ctx->pixelRatio, ctx->solid);
	} else if (std::find(ctx->hoveredIds.begin(), ctx->hoveredIds.end(), obs_sceneitem_get_id(item)) != ctx->hoveredIds.end()) {
		// Hovered unselected item: plain outline in the hover color (the main
		// preview's blue frame - single hover, or the rubber-band candidates).
		gs_effect_set_vec4(ctx->solidColor, &ctx->colors.hover);
		drawItemOutline(item, nullptr, ctx->thickness, ctx->previewScale, ctx->solid);
	}

	// Selected group children draw with the composed group transform.
	if (obs_sceneitem_is_group(item)) {
		obs_scene_t *groupScene = obs_sceneitem_group_get_scene(item);
		if (groupScene) {
			struct ChildCtx {
				matrix4 groupTransform;
				float groupRot;
				const OutlineContext *outer;
			} childCtx{{}, obs_sceneitem_get_rot(item), ctx};
			obs_sceneitem_get_draw_transform(item, &childCtx.groupTransform);
			obs_scene_enum_items(
				groupScene,
				[](obs_scene_t *, obs_sceneitem_t *child, void *param) {
					auto ctx = static_cast<const ChildCtx *>(param);
					if (obs_sceneitem_selected(child) && !obs_sceneitem_locked(child)) {
						drawItemOutlineWithCrop(child, &ctx->groupTransform, ctx->outer);
						gs_effect_set_vec4(ctx->outer->solidColor, &ctx->outer->colors.select);
						drawItemHandles(child, &ctx->groupTransform, ctx->groupRot, ctx->outer->previewScale, ctx->outer->pixelRatio, ctx->outer->solid);
					}
					return true;
				},
				&childCtx);
		}
	}
	return true;
}

// Scene currently rendered on the canvas' channel 0, unwrapping an in-flight
// transition; the two holders keep it alive for the caller's scope.
obs_scene_t *canvasChannelScene(obs_canvas_t *canvas, OBSSourceAutoRelease &channel, OBSSourceAutoRelease &active)
{
	channel = obs_canvas_get_channel(canvas, 0);
	if (!channel)
		return nullptr;
	obs_source_t *sceneSource = channel;
	if (obs_source_get_type(channel) == OBS_SOURCE_TYPE_TRANSITION) {
		active = obs_transition_get_active_source(channel);
		sceneSource = active;
	}
	return sceneSource ? obs_scene_from_source(sceneSource) : nullptr;
}

// Per-item overflow stripes (port of the main preview's DrawSelectedOverflow):
// the repeating texture covers the whole item box; the canvas render drawn on top
// afterwards leaves the stripes visible only outside the canvas.
struct OverflowContext {
	gs_texture_t *texture;
	bool selectionHidden;
	bool alwaysVisible;
};

bool drawOverflowItem(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	auto ctx = static_cast<const OverflowContext *>(param);
	if (obs_sceneitem_locked(item))
		return true;
	obs_source_t *source = obs_sceneitem_get_source(item);
	if (!source || !(obs_source_get_output_flags(source) & OBS_SOURCE_VIDEO))
		return true;
	if (!ctx->selectionHidden && !obs_sceneitem_visible(item))
		return true;

	if (obs_sceneitem_is_group(item)) {
		matrix4 mat;
		obs_sceneitem_get_draw_transform(item, &mat);
		gs_matrix_push();
		gs_matrix_mul(&mat);
		obs_sceneitem_group_enum_items(item, drawOverflowItem, param);
		gs_matrix_pop();
	}

	if (!ctx->alwaysVisible && !obs_sceneitem_selected(item))
		return true;

	matrix4 boxTransform, invBoxTransform;
	obs_sceneitem_get_box_transform(item, &boxTransform);
	matrix4_inv(&invBoxTransform, &boxTransform);
	constexpr float corners[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}};
	for (const auto &corner : corners) {
		vec3 pos, roundTrip;
		vec3_set(&pos, corner[0], corner[1], 0.0f);
		vec3_transform(&roundTrip, &pos, &boxTransform);
		vec3_transform(&roundTrip, &roundTrip, &invBoxTransform);
		if (!closeFloat(pos.x, roundTrip.x) || !closeFloat(pos.y, roundTrip.y))
			return true;
	}

	gs_effect_t *repeat = obs_get_base_effect(OBS_EFFECT_REPEAT);
	gs_eparam_t *image = gs_effect_get_param_by_name(repeat, "image");
	gs_eparam_t *scale = gs_effect_get_param_by_name(repeat, "scale");

	// Stripes tile every 96 canvas px (main-preview value; they zoom with the view).
	vec2 tiling;
	vec2_set(&tiling, boxTransform.x.x / 96.0f, boxTransform.y.y / 96.0f);
	gs_effect_set_vec2(scale, &tiling);
	gs_effect_set_texture_srgb(image, ctx->texture);

	gs_matrix_push();
	gs_matrix_mul(&boxTransform);
	const bool previousSrgb = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(true);
	while (gs_effect_loop(repeat, "Draw")) {
		gs_draw_sprite(ctx->texture, 0, 1, 1);
	}
	gs_enable_framebuffer_srgb(previousSrgb);
	gs_matrix_pop();
	return true;
}

// Private text source for one spacing-helper px label (main-preview CreateLabel).
obs_source_t *createSpacingLabel(float pixelRatio, int index)
{
	OBSDataAutoRelease settings = obs_data_create();
	OBSDataAutoRelease font = obs_data_create();

	obs_data_set_string(font, "face", "Arial");
	obs_data_set_int(font, "flags", 1); // bold
	obs_data_set_int(font, "size", int(16 * pixelRatio));

	obs_data_set_obj(settings, "font", font);
	obs_data_set_bool(settings, "outline", true);
	obs_data_set_int(settings, "outline_color", 0x000000);
	obs_data_set_int(settings, "outline_size", 3);

	const std::string name = "Dual output spacing label " + std::to_string(index);
	return obs_source_create_private("text_gdiplus", name.c_str(), settings);
}

// The spacing lines and labels are computed in physical px (main-preview math);
// the 1/previewScale pre-scale maps them into this pass' canvas-unit ortho.
void drawSpacingLine(vec3 &start, vec3 &end, vec3 &viewport, float previewScale, float pixelRatio, const vec4 &color)
{
	matrix4 transform;
	matrix4_identity(&transform);
	transform.x.x = viewport.x;
	transform.y.y = viewport.y;

	gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	gs_technique_t *tech = gs_effect_get_technique(solid, "Solid");
	gs_effect_set_vec4(gs_effect_get_param_by_name(solid, "color"), &color);

	gs_technique_begin(tech);
	gs_technique_begin_pass(tech, 0);

	gs_matrix_push();
	gs_matrix_identity();
	gs_matrix_scale3f(1.0f / previewScale, 1.0f / previewScale, 1.0f);
	gs_matrix_mul(&transform);

	vec2 scale;
	vec2_set(&scale, viewport.x, viewport.y);
	drawThickEdge(start.x, start.y, end.x, end.y, pixelRatio * (HANDLE_RADIUS / 2.0f), scale);

	gs_matrix_pop();
	gs_technique_end_pass(tech);
	gs_technique_end(tech);
}

void drawSpacingLabel(obs_source_t *source, vec3 &pos, vec3 &viewport, float previewScale)
{
	if (!source)
		return;
	vec3_mul(&pos, &pos, &viewport); // normalized -> physical px
	gs_matrix_push();
	gs_matrix_identity();
	gs_matrix_scale3f(1.0f / previewScale, 1.0f / previewScale, 1.0f);
	gs_matrix_translate(&pos);
	obs_source_video_render(source);
	gs_matrix_pop();
}

// Rubber-band visuals (main preview's DrawSelectionBox): gray translucent fill plus
// a white constant-width border, physical-px coordinates rounded.
void drawSelectionBoxVisual(gs_effect_t *solid, gs_eparam_t *color, const vec2 &startCanvas, const vec2 &endCanvas, float previewScale, float pixelRatio)
{
	const float x1 = std::round(startCanvas.x * previewScale);
	const float y1 = std::round(startCanvas.y * previewScale);
	const float x2 = std::round(endCanvas.x * previewScale);
	const float y2 = std::round(endCanvas.y * previewScale);

	vec4 fillColor, borderColor;
	vec4_set(&fillColor, 0.7f, 0.7f, 0.7f, 0.5f);
	vec4_set(&borderColor, 1.0f, 1.0f, 1.0f, 1.0f);

	gs_matrix_push();
	gs_matrix_identity();
	gs_matrix_scale3f(1.0f / previewScale, 1.0f / previewScale, 1.0f); // px space under the canvas ortho
	gs_matrix_translate3f(x1, y1, 0.0f);
	gs_matrix_scale3f(x2 - x1, y2 - y1, 1.0f);

	gs_effect_set_vec4(color, &fillColor);
	while (gs_effect_loop(solid, "Solid")) {
		gs_render_start(false);
		gs_vertex2f(0.0f, 0.0f);
		gs_vertex2f(1.0f, 0.0f);
		gs_vertex2f(0.0f, 1.0f);
		gs_vertex2f(1.0f, 1.0f);
		gs_render_stop(GS_TRISTRIP);
	}

	vec2 scale;
	vec2_set(&scale, fabsf(x2 - x1), fabsf(y2 - y1));
	gs_effect_set_vec4(color, &borderColor);
	while (gs_effect_loop(solid, "Solid")) {
		drawThickEdge(0.0f, 0.0f, 1.0f, 0.0f, HANDLE_RADIUS * pixelRatio / 2.0f, scale);
		drawThickEdge(1.0f, 0.0f, 1.0f, 1.0f, HANDLE_RADIUS * pixelRatio / 2.0f, scale);
		drawThickEdge(0.0f, 1.0f, 1.0f, 1.0f, HANDLE_RADIUS * pixelRatio / 2.0f, scale);
		drawThickEdge(0.0f, 0.0f, 0.0f, 1.0f, HANDLE_RADIUS * pixelRatio / 2.0f, scale);
	}
	gs_matrix_pop();
}

// Inlined InitSafeAreas (display-helpers): normalized-geometry line strips, built
// inside the graphics context of the draw callback.
void buildSafeAreaBuffers(gs_vertbuffer_t *buffers[6])
{
	gs_render_start(true);
	gs_vertex2f(ACTION_SAFE_PERCENT, ACTION_SAFE_PERCENT);
	gs_vertex2f(ACTION_SAFE_PERCENT, 1 - ACTION_SAFE_PERCENT);
	gs_vertex2f(1 - ACTION_SAFE_PERCENT, 1 - ACTION_SAFE_PERCENT);
	gs_vertex2f(1 - ACTION_SAFE_PERCENT, ACTION_SAFE_PERCENT);
	gs_vertex2f(ACTION_SAFE_PERCENT, ACTION_SAFE_PERCENT);
	buffers[0] = gs_render_save();

	gs_render_start(true);
	gs_vertex2f(GRAPHICS_SAFE_PERCENT, GRAPHICS_SAFE_PERCENT);
	gs_vertex2f(GRAPHICS_SAFE_PERCENT, 1 - GRAPHICS_SAFE_PERCENT);
	gs_vertex2f(1 - GRAPHICS_SAFE_PERCENT, 1 - GRAPHICS_SAFE_PERCENT);
	gs_vertex2f(1 - GRAPHICS_SAFE_PERCENT, GRAPHICS_SAFE_PERCENT);
	gs_vertex2f(GRAPHICS_SAFE_PERCENT, GRAPHICS_SAFE_PERCENT);
	buffers[1] = gs_render_save();

	gs_render_start(true);
	gs_vertex2f(FOURBYTHREE_SAFE_PERCENT, GRAPHICS_SAFE_PERCENT);
	gs_vertex2f(1 - FOURBYTHREE_SAFE_PERCENT, GRAPHICS_SAFE_PERCENT);
	gs_vertex2f(1 - FOURBYTHREE_SAFE_PERCENT, 1 - GRAPHICS_SAFE_PERCENT);
	gs_vertex2f(FOURBYTHREE_SAFE_PERCENT, 1 - GRAPHICS_SAFE_PERCENT);
	gs_vertex2f(FOURBYTHREE_SAFE_PERCENT, GRAPHICS_SAFE_PERCENT);
	buffers[2] = gs_render_save();

	gs_render_start(true);
	gs_vertex2f(0.0f, 0.5f);
	gs_vertex2f(SAFE_AREA_LINE_LENGTH, 0.5f);
	buffers[3] = gs_render_save();

	gs_render_start(true);
	gs_vertex2f(0.5f, 0.0f);
	gs_vertex2f(0.5f, SAFE_AREA_LINE_LENGTH);
	buffers[4] = gs_render_save();

	gs_render_start(true);
	gs_vertex2f(1.0f, 0.5f);
	gs_vertex2f(1 - SAFE_AREA_LINE_LENGTH, 0.5f);
	buffers[5] = gs_render_save();
}

// Inlined RenderSafeAreas (display-helpers).
void renderSafeAreaBuffer(gs_vertbuffer_t *vb, int cx, int cy)
{
	if (!vb)
		return;

	matrix4 transform;
	matrix4_identity(&transform);
	transform.x.x = float(cx);
	transform.y.y = float(cy);

	gs_load_vertexbuffer(vb);
	gs_matrix_push();
	gs_matrix_mul(&transform);

	gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	gs_effect_set_color(gs_effect_get_param_by_name(solid, "color"), SAFE_AREA_OUTLINE_COLOR);
	while (gs_effect_loop(solid, "Solid"))
		gs_draw(GS_LINESTRIP, 0, 0);

	gs_matrix_pop();
}

void ensureTransformClipboardHook(); // defined with the clipboard section below
}

PLSDualOutputPreview::PLSDualOutputPreview(QWidget *parent) : OBSQTDisplay(parent)
{
	setObjectName(QStringLiteral("dualOutputPreview"));
	// Free dock per the UI design: no fixed size here - the manager pins the design
	// minimum width (304) at dock creation; the view transform absorbs any widget size.
	setMouseTracking(true);
	setFocusPolicy(Qt::StrongFocus); // arrow-key nudge needs keyboard focus on click
	// Constructor-time default only: the theme's OBSQTDisplay rule overrides it via
	// qproperty-displayBackgroundColor (--bg_preview) once the style sheet applies.
	SetDisplayBackgroundColor(QColor(0x4C, 0x4C, 0x4C));
	m_devicePixelRatio = float(devicePixelRatioF()); // refreshed on resize + DevicePixelRatioChange

	// Restore the persisted scaling mode/notch; the pan offset starts centered.
	m_fixedScaling = PLSDualOutputManager::instance()->previewFixedScaling();
	m_scalingLevel = std::clamp(PLSDualOutputManager::instance()->previewScalingLevel(), -PREVIEW_MAX_SCALING_LEVEL, PREVIEW_MAX_SCALING_LEVEL);
	m_scalingAmount = std::pow(zoomSensitivity(), float(m_scalingLevel));
	publishRenderState(); // the first frame may draw before any mutation happens

	// Install at construction, not first menu open: a horizontal Copy Transform made
	// before the vertical menu is ever opened must already land in our clipboard.
	ensureTransformClipboardHook();

	connect(this, &OBSQTDisplay::DisplayCreated, this, [this]() {
		// The display can be destroyed and recreated (window hide/show on some
		// platforms) - the stale flag would block re-adding the callback.
		m_callbackAdded = false;
		m_displayOnceCreated = true;
		updateDisplayVisibility();
		addDrawCallback();
	});
	if (auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window()))
		mainWindow->installEventFilter(this);

	// Cross-side operations, horizontal->vertical direction (connections are context-
	// bound to this preview and die with it).
	hookHorizontalEditActions();
}

PLSDualOutputPreview::~PLSDualOutputPreview()
{
	setCanvas(nullptr);
	for (obs_source_t *&label : m_spacerLabel) {
		obs_source_release(label);
		label = nullptr;
	}
	const bool anySafeAreaBuffer = std::any_of(std::begin(m_safeAreaBuffers), std::end(m_safeAreaBuffers), [](gs_vertbuffer_t *vb) { return vb != nullptr; });
	if (m_overflowTexture || m_stripedLineEffect || anySafeAreaBuffer) {
		obs_enter_graphics();
		gs_texture_destroy(m_overflowTexture);
		gs_effect_destroy(m_stripedLineEffect);
		for (gs_vertbuffer_t *&vb : m_safeAreaBuffers) {
			gs_vertexbuffer_destroy(vb);
			vb = nullptr;
		}
		obs_leave_graphics();
		m_overflowTexture = nullptr;
		m_stripedLineEffect = nullptr;
	}
}

void PLSDualOutputPreview::setCanvas(obs_canvas_t *canvas)
{
	removeDrawCallback();
	if (m_canvas) {
		obs_canvas_release(m_canvas);
		m_canvas = nullptr;
	}
	if (canvas)
		m_canvas = obs_canvas_get_ref(canvas);
	if (m_canvas) {
		// A canvas rebuild can change the base resolution (video_reset follow-up):
		// re-clamp the fixed-scaling pan offset or the canvas may sit outside the
		// visible area (the main preview re-clamps on every ResizePreview).
		clampScrollingOffset();
		addDrawCallback();
	}
	updateDisplayVisibility();
}

void PLSDualOutputPreview::addDrawCallback()
{
	// The persisted "Enable Preview" state gates every attach path (setCanvas and
	// DisplayCreated re-adds included), so a disabled pane survives display rebuilds.
	if (m_callbackAdded || !m_canvas || !GetDisplay() || !PLSDualOutputManager::instance()->previewDisplayEnabled())
		return;
	obs_display_add_draw_callback(GetDisplay(), drawVerticalCanvas, this);
	m_callbackAdded = true;
}

void PLSDualOutputPreview::applyDisplayEnabled(bool enabled)
{
	if (enabled)
		addDrawCallback();
	else
		removeDrawCallback();
	updateDisplayVisibility();
}

void PLSDualOutputPreview::updateDisplayVisibility()
{
	const auto manager = PLSDualOutputManager::instance();
	const auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	const bool enabled = m_canvas && manager->previewDisplayEnabled() && manager->previewDockVisible() && isVisible() && mainWindow && mainWindow->isVisible() && !mainWindow->isMinimized();
	obs_display_set_enabled(GetDisplay(), enabled);
}

void PLSDualOutputPreview::removeDrawCallback()
{
	if (!m_callbackAdded)
		return;
	if (GetDisplay())
		obs_display_remove_draw_callback(GetDisplay(), drawVerticalCanvas, this);
	m_callbackAdded = false;
}

void PLSDualOutputPreview::drawSelectionOverlay(PLSDualOutputPreview *self, obs_canvas_t *canvas, float previewScale)
{
	// The main preview hides every editing visual while the preview is locked.
	if (PLSDualOutputManager::instance()->previewLocked())
		return;
	OBSSourceAutoRelease channel, active;
	obs_scene_t *scene = canvasChannelScene(canvas, channel, active);
	if (!scene || previewScale <= 0.0f)
		return;

	// Crop edges render with the frontend's striped-line effect (a copy shipped in
	// the plugin data); missing effect degrades to solid crop-color edges.
	if (!self->m_stripedLineEffect && !self->m_stripedLineEffectFailed) {
		if (char *path = obs_module_file("striped_line.effect"); path) {
			self->m_stripedLineEffect = gs_effect_create_from_file(path, nullptr);
			bfree(path);
		}
		if (!self->m_stripedLineEffect) {
			self->m_stripedLineEffectFailed = true;
			PLS_WARN(DUAL_OUTPUT_MODULE, "striped_line.effect missing; crop edges fall back to solid lines");
		}
	}

	gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	gs_eparam_t *solidColor = gs_effect_get_param_by_name(solid, "color");
	gs_eparam_t *stripedColor = self->m_stripedLineEffect ? gs_effect_get_param_by_name(self->m_stripedLineEffect, "color") : nullptr;
	const SelectionColors colors = selectionColors();

	const float pixelRatio = self->m_devicePixelRatio;
	OutlineContext ctx{previewScale, pixelRatio, HANDLE_RADIUS * pixelRatio / 2.0f, {}, colors, solid, solidColor, self->m_stripedLineEffect, stripedColor};
	{
		std::lock_guard<std::mutex> lock(self->m_hoverMutex);
		ctx.hoveredIds = self->m_hoveredIds;
	}
	obs_scene_enum_items(scene, drawSelectedOutline, &ctx);

	// Rubber band from the published snapshot (start and end must belong to one frame).
	if (const RenderState state = self->renderState(); state.boxSelecting)
		drawSelectionBoxVisual(solid, solidColor, state.boxStart, state.boxEnd, previewScale, pixelRatio);
}

void PLSDualOutputPreview::drawSafeAreas(PLSDualOutputPreview *self, const obs_video_info &ovi)
{
	config_t *config = obs_frontend_get_user_config();
	if (!config || !config_get_bool(config, "BasicWindow", "ShowSafeAreas"))
		return;
	if (!self->m_safeAreaBuffersBuilt) {
		// One-shot flag rather than a buffers[0] null-check: a partially failed build
		// retried every frame would overwrite (and leak) the buffers that did succeed.
		buildSafeAreaBuffers(self->m_safeAreaBuffers);
		self->m_safeAreaBuffersBuilt = true;
	}
	for (gs_vertbuffer_t *vb : self->m_safeAreaBuffers)
		renderSafeAreaBuffer(vb, int(ovi.base_width), int(ovi.base_height));
	gs_load_vertexbuffer(nullptr);
}

// Solid black over the canvas rect so the canvas area is visually distinct from the
// display's gray dead space (same contrast the main preview provides).
void PLSDualOutputPreview::drawCanvasBackdrop(uint32_t baseWidth, uint32_t baseHeight)
{
	gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	gs_eparam_t *color = gs_effect_get_param_by_name(solid, "color");
	struct vec4 black;
	vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
	gs_effect_set_vec4(color, &black);

	gs_technique_t *tech = gs_effect_get_technique(solid, "Solid");
	gs_technique_begin(tech);
	gs_technique_begin_pass(tech, 0);
	gs_render_start(false);
	gs_vertex2f(0.0f, 0.0f);
	gs_vertex2f(float(baseWidth), 0.0f);
	gs_vertex2f(0.0f, float(baseHeight));
	gs_vertex2f(float(baseWidth), float(baseHeight));
	gs_render_stop(GS_TRISTRIP);
	gs_technique_end_pass(tech);
	gs_technique_end(tech);
}

void PLSDualOutputPreview::drawOverflow(PLSDualOutputPreview *self, obs_canvas_t *canvas, float previewScale)
{
	if (previewScale <= 0.0f || PLSDualOutputManager::instance()->previewLocked())
		return;
	config_t *config = obs_frontend_get_user_config();
	if (config && config_get_bool(config, "BasicWindow", "OverflowHidden"))
		return;

	if (!self->m_overflowTexture && !self->m_overflowTextureFailed) {
		if (char *path = obs_module_file("images/overflow.png"); path) {
			self->m_overflowTexture = gs_texture_create_from_file(path);
			bfree(path);
		}
		if (!self->m_overflowTexture) {
			self->m_overflowTextureFailed = true;
			PLS_WARN(DUAL_OUTPUT_MODULE, "overflow texture missing; out-of-canvas stripes disabled");
		}
	}
	if (!self->m_overflowTexture)
		return;

	OBSSourceAutoRelease channel, active;
	obs_scene_t *scene = canvasChannelScene(canvas, channel, active);
	if (!scene)
		return;

	OverflowContext ctx{self->m_overflowTexture, config && config_get_bool(config, "BasicWindow", "OverflowSelectionHidden"),
			    config && config_get_bool(config, "BasicWindow", "OverflowAlwaysVisible")};
	obs_scene_enum_items(scene, drawOverflowItem, &ctx);
	gs_load_vertexbuffer(nullptr);
}

void PLSDualOutputPreview::drawSpacingHelpers(PLSDualOutputPreview *self, obs_canvas_t *canvas, float previewScale)
{
	if (previewScale <= 0.0f || PLSDualOutputManager::instance()->previewLocked())
		return;
	config_t *config = obs_frontend_get_user_config();
	if (!config || !config_get_bool(config, "BasicWindow", "SpacingHelpersEnabled"))
		return;
	obs_video_info ovi;
	if (!obs_canvas_get_video_info(canvas, &ovi))
		return;

	OBSSourceAutoRelease channel, active;
	obs_scene_t *scene = canvasChannelScene(canvas, channel, active);
	if (!scene)
		return;

	// Main-preview conditions: exactly one selected TOP-LEVEL item (the native
	// FindSelected only walks the top level, so group children never show helpers;
	// selected children are ignored for the count too), and it is not locked.
	obs_sceneitem_t *item = nullptr;
	int topLevelCount = 0;
	for (const auto &cand : collectSelectedCandidates(scene, true)) {
		if (cand.inGroup)
			continue;
		topLevelCount++;
		item = cand.item;
	}
	if (topLevelCount != 1 || !item)
		return;
	if (obs_sceneitem_locked(item))
		return;
	vec2 boxScale;
	obs_sceneitem_get_box_scale(item, &boxScale);
	if (boxScale.x == 0.0f || boxScale.y == 0.0f)
		return;

	matrix4 boxTransform;
	obs_sceneitem_get_box_transform(item, &boxTransform);
	obs_transform_info oti;
	obs_sceneitem_get_info2(item, &oti);
	const float rot = oti.rot;

	vec3 size;
	vec3_set(&size, float(ovi.base_width), float(ovi.base_height), 1.0f);

	vec3 left, right, top, bottom;
	vec3_set(&left, 0.0f, 0.5f, 1.0f);
	vec3_set(&right, 1.0f, 0.5f, 1.0f);
	vec3_set(&top, 0.5f, 0.0f, 1.0f);
	vec3_set(&bottom, 0.5f, 1.0f, 1.0f);

	// Side selection follows flip and coarse rotation (main-preview logic verbatim).
	if (oti.scale.x < 0.0f && oti.bounds_type == OBS_BOUNDS_NONE)
		std::swap(left, right);
	if (oti.scale.y < 0.0f && oti.bounds_type == OBS_BOUNDS_NONE)
		std::swap(top, bottom);

	if (rot >= HELPER_ROT_BREAKPOINT) {
		for (float i = HELPER_ROT_BREAKPOINT; i <= 360.0f; i += 90.0f) {
			if (rot < i)
				break;
			const vec3 l = left, r = right, t = top, b = bottom;
			top = l;
			right = t;
			bottom = r;
			left = b;
		}
	} else if (rot <= -HELPER_ROT_BREAKPOINT) {
		for (float i = -HELPER_ROT_BREAKPOINT; i >= -360.0f; i -= 90.0f) {
			if (rot > i)
				break;
			const vec3 l = left, r = right, t = top, b = bottom;
			top = r;
			right = b;
			bottom = l;
			left = t;
		}
	}

	const auto transformed = [&boxTransform](vec3 &v) {
		vec3 result;
		vec3_set(&result, v.x, v.y, 0.0f);
		vec3_transform(&result, &result, &boxTransform);
		result.z = 1.0f;
		v = result;
	};
	transformed(left);
	transformed(right);
	transformed(top);
	transformed(bottom);

	bottom.y = size.y - bottom.y;
	right.x = size.x - right.x;

	vec3 viewport;
	vec3_set(&viewport, float(ovi.base_width) * previewScale, float(ovi.base_height) * previewScale, 1.0f);

	vec3_div(&left, &left, &viewport);
	vec3_div(&right, &right, &viewport);
	vec3_div(&top, &top, &viewport);
	vec3_div(&bottom, &bottom, &viewport);

	vec3_mulf(&left, &left, previewScale);
	vec3_mulf(&right, &right, previewScale);
	vec3_mulf(&top, &top, previewScale);
	vec3_mulf(&bottom, &bottom, previewScale);

	const float pixelRatio = self->m_devicePixelRatio;
	for (int i = 0; i < 4; i++) {
		if (!self->m_spacerLabel[i])
			self->m_spacerLabel[i] = createSpacingLabel(pixelRatio, i);
	}
	const vec4 lineColor = selectionColors().select;

	vec3 start, end;
	vec3_set(&start, top.x, 0.0f, 1.0f);
	vec3_set(&end, top.x, top.y, 1.0f);
	self->renderSpacingHelper(0, start, end, viewport, previewScale, pixelRatio, lineColor);

	vec3_set(&start, bottom.x, 1.0f - bottom.y, 1.0f);
	vec3_set(&end, bottom.x, 1.0f, 1.0f);
	self->renderSpacingHelper(1, start, end, viewport, previewScale, pixelRatio, lineColor);

	vec3_set(&start, 0.0f, left.y, 1.0f);
	vec3_set(&end, left.x, left.y, 1.0f);
	self->renderSpacingHelper(2, start, end, viewport, previewScale, pixelRatio, lineColor);

	vec3_set(&start, 1.0f - right.x, right.y, 1.0f);
	vec3_set(&end, 1.0f, right.y, 1.0f);
	self->renderSpacingHelper(3, start, end, viewport, previewScale, pixelRatio, lineColor);
}

void PLSDualOutputPreview::renderSpacingHelper(int index, vec3 &start, vec3 &end, vec3 &viewport, float previewScale, float pixelRatio, const vec4 &lineColor)
{
	const bool horizontal = (index == 2 || index == 3);
	// Skip when the item side lies outside the canvas (main-preview behavior).
	if (!((horizontal && (end.x >= start.x)) || (!horizontal && (end.y >= start.y))))
		return;

	const float length = vec3_dist(&start, &end);
	// viewport = canvas px * previewScale, so this recovers canvas px distances.
	const float px = length * (horizontal ? viewport.x : viewport.y) / previewScale;
	if (px <= 0.0f)
		return;

	obs_source_t *source = m_spacerLabel[index];
	if (!source)
		return;

	if (int(px) != m_spacerPx[index]) {
		const std::string text = std::to_string(int(px)) + " px";
		OBSDataAutoRelease settings = obs_data_create();
		obs_data_set_string(settings, "text", text.c_str());
		obs_source_update(source, settings); // merges over the font settings
		m_spacerPx[index] = int(px);
	}

	vec3 labelSize;
	vec3_set(&labelSize, float(obs_source_get_width(source)), float(obs_source_get_height(source)), 1.0f);
	vec3_div(&labelSize, &labelSize, &viewport);

	vec3 labelMargin;
	vec3_set(&labelMargin, SPACER_LABEL_MARGIN * pixelRatio, SPACER_LABEL_MARGIN * pixelRatio, 1.0f);
	vec3_div(&labelMargin, &labelMargin, &viewport);

	vec3 labelPos;
	vec3_set(&labelPos, end.x, end.y, end.z);
	if (horizontal) {
		labelPos.x -= (end.x - start.x) / 2;
		labelPos.x -= labelSize.x / 2;
		labelPos.y -= labelMargin.y + (labelSize.y / 2) + (HANDLE_RADIUS / viewport.y);
	} else {
		labelPos.y -= (end.y - start.y) / 2;
		labelPos.y -= labelSize.y / 2;
		labelPos.x += labelMargin.x;
	}

	drawSpacingLine(start, end, viewport, previewScale, pixelRatio, lineColor);
	drawSpacingLabel(source, labelPos, viewport, previewScale);
}

void PLSDualOutputPreview::drawVerticalCanvas(void *data, uint32_t cx, uint32_t cy)
{
	auto self = static_cast<PLSDualOutputPreview *>(data);
	obs_canvas_t *canvas = self->m_canvas; // only swapped while the callback is removed

	obs_video_info ovi;
	if (!canvas || !obs_canvas_get_video_info(canvas, &ovi))
		return;

	const ViewTransform vt = self->viewTransform(ovi.base_width, ovi.base_height, int(cx), int(cy));
	if (vt.scale <= 0.0f)
		return;
	const int newCX = int(vt.scale * float(ovi.base_width));
	const int newCY = int(vt.scale * float(ovi.base_height));

	gs_viewport_push();
	gs_projection_push();
	const bool previous = gs_set_linear_srgb(true);
	// Overflow stripes first, on the FULL display viewport: the canvas render below
	// covers the in-canvas part, leaving stripes only outside (main-preview order).
	gs_set_viewport(0, 0, int(cx), int(cy));
	gs_ortho(-float(vt.x) / vt.scale, (float(cx) - float(vt.x)) / vt.scale, -float(vt.y) / vt.scale, (float(cy) - float(vt.y)) / vt.scale, -100.0f, 100.0f);
	drawOverflow(self, canvas, vt.scale);
	gs_ortho(0.0f, float(ovi.base_width), 0.0f, float(ovi.base_height), -100.0f, 100.0f);
	gs_set_viewport(vt.x, vt.y, newCX, newCY);
	drawCanvasBackdrop(ovi.base_width, ovi.base_height);
	obs_render_canvas_texture(canvas);
	// Overlay pass on the FULL display viewport (canvas coordinates extended across
	// the whole widget): outlines, handles and the rotation knob of items sitting on
	// or beyond the canvas edge would be clipped by the canvas viewport - a
	// canvas-sized item would show no selection cue at all (main-preview behavior
	// draws its overlay over the letterbox area the same way).
	gs_set_viewport(0, 0, int(cx), int(cy));
	gs_ortho(-float(vt.x) / vt.scale, (float(cx) - float(vt.x)) / vt.scale, -float(vt.y) / vt.scale, (float(cy) - float(vt.y)) / vt.scale, -100.0f, 100.0f);
	drawSafeAreas(self, ovi); // main-preview order: guides under the editing overlay
	drawSelectionOverlay(self, canvas, vt.scale);
	drawSpacingHelpers(self, canvas, vt.scale);
	gs_set_linear_srgb(previous);
	gs_projection_pop();
	gs_viewport_pop();
}

void PLSDualOutputPreview::publishRenderState()
{
	RenderState state;
	state.fixedScaling = m_fixedScaling;
	state.scalingAmount = m_scalingAmount;
	state.scrollingOffset = m_scrollingOffset;
	state.boxSelecting = m_boxSelecting;
	state.boxStart = m_boxStart;
	state.boxEnd = m_boxEnd;
	std::lock_guard<std::mutex> lock(m_renderStateMutex);
	m_renderState = state;
}

PLSDualOutputPreview::RenderState PLSDualOutputPreview::renderState() const
{
	std::lock_guard<std::mutex> lock(m_renderStateMutex);
	return m_renderState;
}

PLSDualOutputPreview::ViewTransform PLSDualOutputPreview::viewTransform(uint32_t baseWidth, uint32_t baseHeight, int displayWidth, int displayHeight) const
{
	// The main preview reserves PREVIEW_EDGE_SIZE around the canvas in both modes
	// (ResizePreview); the tiny-display clamp mirrors old PRISM's vertical resize.
	int targetWidth = displayWidth - PREVIEW_EDGE_SIZE * 2;
	int targetHeight = displayHeight - PREVIEW_EDGE_SIZE * 2;
	if (targetWidth < 1)
		targetWidth = 1;
	if (targetHeight < 1)
		targetHeight = 1;

	// Snapshot, not the raw members: this runs on the render thread too (draw callback)
	// and a mixed scale/offset read would misplace the canvas by the pan delta.
	const RenderState state = renderState();
	ViewTransform vt;
	if (state.fixedScaling) {
		vt.scale = state.scalingAmount;
		// Same centering the frontend's GetCenterPosFromFixedScale performs - that
		// helper is missing from the display-helpers.hpp copy this plugin links.
		vt.x = int((float(targetWidth) - float(baseWidth) * vt.scale) / 2.0f) + int(state.scrollingOffset.x);
		vt.y = int((float(targetHeight) - float(baseHeight) * vt.scale) / 2.0f) + int(state.scrollingOffset.y);
	} else {
		GetScaleAndCenterPos(int(baseWidth), int(baseHeight), targetWidth, targetHeight, vt.x, vt.y, vt.scale);
	}
	vt.x += PREVIEW_EDGE_SIZE;
	vt.y += PREVIEW_EDGE_SIZE;
	return vt;
}

float PLSDualOutputPreview::previewScale() const
{
	obs_video_info ovi;
	if (!m_canvas || !obs_canvas_get_video_info(m_canvas, &ovi))
		return 0.0f;
	const QSize displaySize = size() * devicePixelRatioF();
	return viewTransform(ovi.base_width, ovi.base_height, displaySize.width(), displaySize.height()).scale;
}

void PLSDualOutputPreview::applyScalingLevel(int level)
{
	level = std::clamp(level, -PREVIEW_MAX_SCALING_LEVEL, PREVIEW_MAX_SCALING_LEVEL);
	const float amount = std::pow(zoomSensitivity(), float(level));
	// Rescaling the pan offset keeps the canvas point at the widget center fixed
	// across the zoom (main-preview rule).
	if (m_scalingAmount > 0.0f) {
		m_scrollingOffset.x *= amount / m_scalingAmount;
		m_scrollingOffset.y *= amount / m_scalingAmount;
	}
	m_scalingLevel = level;
	m_scalingAmount = amount;
	clampScrollingOffset();
}

void PLSDualOutputPreview::clampScrollingOffset()
{
	obs_video_info ovi;
	if (!m_canvas || !obs_canvas_get_video_info(m_canvas, &ovi))
		return;
	// Main-preview clamp: per axis, overhang half plus half the window - the canvas
	// edge can pan up to the window center but no further.
	const QSizeF target = QSizeF(size()) * devicePixelRatioF();
	const float limitX = std::max(0.0f, (float(ovi.base_width) * m_scalingAmount - float(target.width())) / 2.0f) + float(target.width()) / 2.0f;
	const float limitY = std::max(0.0f, (float(ovi.base_height) * m_scalingAmount - float(target.height())) / 2.0f) + float(target.height()) / 2.0f;
	m_scrollingOffset.x = std::clamp(m_scrollingOffset.x, -limitX, limitX);
	m_scrollingOffset.y = std::clamp(m_scrollingOffset.y, -limitY, limitY);
	// Tail of nearly every view mutation (applyScalingLevel, pan, resize) - publishing
	// here covers those paths; the ones that do not clamp publish themselves.
	publishRenderState();
}

void PLSDualOutputPreview::setScalingWindow()
{
	m_fixedScaling = false;
	vec2_zero(&m_scrollingOffset);
	publishRenderState();
	persistScaling();
}

void PLSDualOutputPreview::setScalingCanvas()
{
	m_fixedScaling = true;
	applyScalingLevel(0); // amount 1.0: one canvas pixel per physical pixel
	persistScaling();
}

void PLSDualOutputPreview::setScalingOutput()
{
	obs_video_info ovi;
	if (!m_canvas || !obs_canvas_get_video_info(m_canvas, &ovi) || ovi.base_width == 0)
		return;
	m_fixedScaling = true;
	// Exact output ratio; the stored level is the nearest zoom notch (main-preview
	// approximation), so subsequent zoom steps continue from that notch.
	const float amount = float(ovi.output_width) / float(ovi.base_width);
	if (m_scalingAmount > 0.0f) {
		m_scrollingOffset.x *= amount / m_scalingAmount;
		m_scrollingOffset.y *= amount / m_scalingAmount;
	}
	m_scalingLevel = std::clamp(int(std::lround(std::log(amount) / std::log(zoomSensitivity()))), -PREVIEW_MAX_SCALING_LEVEL, PREVIEW_MAX_SCALING_LEVEL);
	m_scalingAmount = amount;
	clampScrollingOffset();
	persistScaling();
}

void PLSDualOutputPreview::zoomStep(int delta)
{
	if (!m_fixedScaling) {
		// Enter fixed mode from the current fit scale so the zoom continues from what
		// is on screen (the main preview keeps its level synced to the fit the same way).
		const float fit = previewScale();
		if (fit <= 0.0f)
			return;
		m_fixedScaling = true;
		m_scalingAmount = fit;
		m_scalingLevel = int(std::lround(std::log(fit) / std::log(zoomSensitivity())));
		vec2_zero(&m_scrollingOffset);
	}
	applyScalingLevel(m_scalingLevel + delta);
	persistScaling();
}

void PLSDualOutputPreview::resetZoom()
{
	// Main-preview semantics: level back to 0 and the pan recentered; the mode
	// (window/fixed) stays as it is.
	applyScalingLevel(0);
	vec2_zero(&m_scrollingOffset);
	publishRenderState();
	persistScaling();
}

void PLSDualOutputPreview::persistScaling() const
{
	PLSDualOutputManager::instance()->setPreviewScaling(m_fixedScaling, m_scalingLevel);
}

// Native GetItemSize: bounds items report the bounds; free items report
// (source - crop) * scale with the scale SIGN preserved, so flips carry through
// the stretch math (dragging an edge past the opposite one mirrors the item).
static vec2 itemSize(obs_sceneitem_t *item)
{
	vec2 size;
	if (obs_sceneitem_get_bounds_type(item) != OBS_BOUNDS_NONE) {
		obs_sceneitem_get_bounds(item, &size);
	} else {
		obs_source_t *source = obs_sceneitem_get_source(item);
		obs_sceneitem_crop crop;
		vec2 scale;
		obs_sceneitem_get_scale(item, &scale);
		obs_sceneitem_get_crop(item, &crop);
		size.x = fmaxf(float(int(source ? obs_source_get_width(source) : 0) - crop.left - crop.right), 0.0f);
		size.y = fmaxf(float(int(source ? obs_source_get_height(source) : 0) - crop.top - crop.bottom), 0.0f);
		vec2_mul(&size, &size, &scale);
	}
	return size;
}

bool PLSDualOutputPreview::tryBeginStretch(const vec2 &canvasPos, bool cropModifier)
{
	const float scale = previewScale();
	if (scale <= 0.0f)
		return false;
	// DPR-scaled like the drawn handles, so grab targets match the visuals on HiDPI.
	const float dpr = float(devicePixelRatioF());
	const float hitRadius = HANDLE_SEL_RADIUS * dpr / scale;

	// Called from mousePressEvent only, after the gesture scene was pinned.
	obs_scene_t *scene = gestureScene();
	if (!scene)
		return false;

	vec3 mouse3;
	vec3_set(&mouse3, canvasPos.x, canvasPos.y, 0.0f);

	// Native FindHandleAtPos: every selected item's handles (rotation knob included)
	// compete on distance and the closest one wins - not the first item in range.
	struct Best {
		bool valid = false;
		bool rotate = false;
		uint32_t handle = 0;
		SelectedCandidate cand;
	} best;
	float bestDist = hitRadius;

	for (const auto &cand : collectSelectedCandidates(scene)) {
		matrix4 transform;
		obs_sceneitem_get_box_transform(cand.item, &transform);
		matrix4_mul(&transform, &transform, &cand.parentTransform);

		for (const auto &hp : HANDLE_POINTS) {
			vec3 handlePos;
			vec3_set(&handlePos, hp.x, hp.y, 0.0f);
			vec3_transform(&handlePos, &handlePos, &transform);
			const float dist = vec3_dist(&handlePos, &mouse3);
			if (dist < bestDist) {
				bestDist = dist;
				best = {true, false, hp.flags, cand};
			}
		}

		// Rotation knob (same geometry the draw side uses: rot/flip-aware anchor
		// plus a DPR-scaled offset), competing in the same closest-distance pass.
		obs_transform_info candInfo;
		obs_sceneitem_get_info2(cand.item, &candInfo);
		const float candRot = candInfo.rot + (cand.inGroup && cand.groupItem ? obs_sceneitem_get_rot(cand.groupItem) : 0.0f);
		const bool candInvert = candInfo.scale.y < 0.0f && candInfo.bounds_type == OBS_BOUNDS_NONE;
		const vec2 knob = rotationHandlePos(transform, candRot, candInvert, scale, dpr);
		vec3 knob3;
		vec3_set(&knob3, knob.x, knob.y, 0.0f);
		const float knobDist = vec3_dist(&knob3, &mouse3);
		if (knobDist < bestDist) {
			bestDist = knobDist;
			best = {true, true, 0, cand};
		}
	}

	if (!best.valid)
		return false;

	matrix4 boxTransform;
	obs_sceneitem_get_box_transform(best.cand.item, &boxTransform);

	m_stretch = {};
	m_stretch.active = true;
	m_stretch.item = OBSSceneItem(best.cand.item);
	m_stretch.inGroup = best.cand.inGroup;
	if (best.cand.inGroup) {
		m_stretch.groupItem = OBSSceneItem(best.cand.groupItem);
		matrix4_inv(&m_stretch.invGroupTransform, &best.cand.parentTransform);
		obs_sceneitem_defer_group_resize_begin(best.cand.groupItem);
	}

	if (best.rotate) {
		m_stretch.kind = DragKind::Rotate;
		// The plain rotate drag magnets back to the grab angle (native rotateAngle).
		m_stretch.startAngle = obs_sceneitem_get_rot(best.cand.item);
		// Box center and the un-rotated pos offset seed the rotation math
		// (main preview's rotatePoint/offsetPoint), all in item-parent space.
		vec3 center;
		vec3_set(&center, 0.5f, 0.5f, 0.0f);
		vec3_transform(&center, &center, &boxTransform);
		vec2_set(&m_stretch.rotatePoint, center.x, center.y);
		vec2 itemPos;
		obs_sceneitem_get_pos(best.cand.item, &itemPos);
		vec2 offset;
		vec2_set(&offset, itemPos.x - center.x, itemPos.y - center.y);
		m_stretch.offsetPoint = rotateVec2(offset, RAD(-obs_sceneitem_get_rot(best.cand.item)));
		return true;
	}

	// Build the item-space matrices from the item's OWN box transform (parent
	// handled by transforming the mouse into group-local space on update).
	const float rot = obs_sceneitem_get_rot(best.cand.item);
	m_stretch.handle = best.handle;

	matrix4_identity(&m_stretch.itemToScreen);
	matrix4_rotate_aa4f(&m_stretch.itemToScreen, &m_stretch.itemToScreen, 0.0f, 0.0f, 1.0f, RAD(rot));
	matrix4_translate3f(&m_stretch.itemToScreen, &m_stretch.itemToScreen, boxTransform.t.x, boxTransform.t.y, 0.0f);

	matrix4_identity(&m_stretch.screenToItem);
	matrix4_translate3f(&m_stretch.screenToItem, &m_stretch.screenToItem, -boxTransform.t.x, -boxTransform.t.y, 0.0f);
	matrix4_rotate_aa4f(&m_stretch.screenToItem, &m_stretch.screenToItem, 0.0f, 0.0f, 1.0f, RAD(-rot));

	m_stretch.startSize = itemSize(best.cand.item);
	m_stretch.alignment = obs_sceneitem_get_alignment(best.cand.item);
	m_stretch.boundsType = obs_sceneitem_get_bounds_type(best.cand.item);
	obs_sceneitem_get_crop(best.cand.item, &m_stretch.startCrop);
	// Alt at press = crop, decided here only (native cropping flag). Bounds-typed
	// items crop too - the native CropItem adjusts their crop without moving them.
	if (cropModifier)
		m_stretch.kind = DragKind::Crop;
	return true;
}

namespace {
// Alignment-aware anchor point after a stretch (main preview's CalculateStretchPos).
vec3 calculateStretchPos(const vec2 &tl, const vec2 &br, uint32_t alignment)
{
	vec3 pos;
	vec3_zero(&pos);
	if (alignment & OBS_ALIGN_LEFT)
		pos.x = tl.x;
	else if (alignment & OBS_ALIGN_RIGHT)
		pos.x = br.x;
	else
		pos.x = (tl.x + br.x) * 0.5f;
	if (alignment & OBS_ALIGN_TOP)
		pos.y = tl.y;
	else if (alignment & OBS_ALIGN_BOTTOM)
		pos.y = br.y;
	else
		pos.y = (tl.y + br.y) * 0.5f;
	return pos;
}

// Keeps the drag aspect-locked around the moving edges (main preview's ClampAspect).
// Verbatim port of the native ClampAspect: size is adjusted toward the base aspect
// (quadrant-sign aware), ROUNDED, and only the dragged edges move.
void clampAspect(vec2 &tl, vec2 &br, vec2 &size, const vec2 &baseSize, uint32_t handle)
{
	const float baseAspect = baseSize.x / baseSize.y;
	const float aspect = size.x / size.y;
	const bool movesX = (handle & (ITEM_LEFT | ITEM_RIGHT)) != 0;
	const bool movesY = (handle & (ITEM_TOP | ITEM_BOTTOM)) != 0;
	const bool sameSign = (size.y >= 0.0f && size.x >= 0.0f) || (size.y <= 0.0f && size.x <= 0.0f);

	if (movesX && movesY) {
		if (aspect < baseAspect)
			size.x = size.y * baseAspect * (sameSign ? 1.0f : -1.0f);
		else
			size.y = size.x / baseAspect * (sameSign ? 1.0f : -1.0f);
	} else if (movesY) {
		size.x = size.y * baseAspect * (sameSign ? 1.0f : -1.0f);
	} else if (movesX) {
		size.y = size.x / baseAspect * (sameSign ? 1.0f : -1.0f);
	}

	size.x = std::round(size.x);
	size.y = std::round(size.y);

	if (handle & ITEM_LEFT)
		tl.x = br.x - size.x;
	else if (handle & ITEM_RIGHT)
		br.x = tl.x + size.x;

	if (handle & ITEM_TOP)
		tl.y = br.y - size.y;
	else if (handle & ITEM_BOTTOM)
		br.y = tl.y + size.y;
}
}

// Verbatim port of the native StretchItem. Notable native semantics kept exactly:
// bounds-typed items stretch FREELY and Shift enables the aspect clamp, free items
// clamp by default and Shift releases it; the scale sign flows straight from the
// signed size, so dragging an edge past the opposite one mirrors the item.
void PLSDualOutputPreview::updateStretch(const vec2 &canvasPos, bool shiftDown)
{
	if (!m_stretch.active || !m_stretch.item)
		return;

	vec3 pos3;
	vec3_set(&pos3, canvasPos.x, canvasPos.y, 0.0f);
	if (m_stretch.inGroup)
		vec3_transform(&pos3, &pos3, &m_stretch.invGroupTransform);
	vec3_transform(&pos3, &pos3, &m_stretch.screenToItem);

	vec2 tl, br;
	vec2_set(&tl, 0.0f, 0.0f);
	vec2_set(&br, m_stretch.startSize.x, m_stretch.startSize.y);
	if (m_stretch.handle & ITEM_LEFT)
		tl.x = pos3.x;
	else if (m_stretch.handle & ITEM_RIGHT)
		br.x = pos3.x;
	if (m_stretch.handle & ITEM_TOP)
		tl.y = pos3.y;
	else if (m_stretch.handle & ITEM_BOTTOM)
		br.y = pos3.y;

	if (!(QGuiApplication::keyboardModifiers() & Qt::ControlModifier))
		snapStretchingToScreen(tl, br);

	obs_source_t *source = obs_sceneitem_get_source(m_stretch.item);
	const uint32_t sourceCx = source ? obs_source_get_width(source) : 0;
	const uint32_t sourceCy = source ? obs_source_get_height(source) : 0;
	// Native guard: a source reporting 0 mid-resize must not be scaled by it or the
	// item would be stuck invisible until a full transform reset.
	if (!sourceCx || !sourceCy)
		return;

	vec2 baseSize;
	vec2_set(&baseSize, float(sourceCx), float(sourceCy));

	vec2 size;
	vec2_set(&size, br.x - tl.x, br.y - tl.y);

	if (m_stretch.boundsType != OBS_BOUNDS_NONE) {
		if (shiftDown)
			clampAspect(tl, br, size, baseSize, m_stretch.handle);

		if (tl.x > br.x)
			std::swap(tl.x, br.x);
		if (tl.y > br.y)
			std::swap(tl.y, br.y);

		vec2_abs(&size, &size);
		obs_sceneitem_set_bounds(m_stretch.item, &size);
	} else {
		obs_sceneitem_crop crop;
		obs_sceneitem_get_crop(m_stretch.item, &crop);
		baseSize.x -= float(crop.left + crop.right);
		baseSize.y -= float(crop.top + crop.bottom);

		if (!shiftDown)
			clampAspect(tl, br, size, baseSize, m_stretch.handle);

		vec2_div(&size, &size, &baseSize);
		obs_sceneitem_set_scale(m_stretch.item, &size);
	}

	vec3 anchor = calculateStretchPos(tl, br, m_stretch.alignment);
	vec3_transform(&anchor, &anchor, &m_stretch.itemToScreen);
	vec2 newPos;
	vec2_set(&newPos, roundf(anchor.x), roundf(anchor.y));
	obs_sceneitem_set_pos(m_stretch.item, &newPos);
}

// Port of the native SnapStretchingToScreen: the dragged box maps into canvas
// space, its bounding box snaps to the canvas edges/center, and the correction
// lands only on the dragged edges (tl/br are in item space).
void PLSDualOutputPreview::snapStretchingToScreen(vec2 &tl, vec2 &br)
{
	const SnapSettings settings = snapSettings();
	const float scale = previewScale();
	obs_video_info ovi;
	if (!settings.enabled || scale <= 0.0f || !m_canvas || !obs_canvas_get_video_info(m_canvas, &ovi))
		return;

	matrix4 toCanvas = m_stretch.itemToScreen;
	if (m_stretch.inGroup) {
		matrix4 groupTransform;
		matrix4_inv(&groupTransform, &m_stretch.invGroupTransform);
		matrix4_mul(&toCanvas, &toCanvas, &groupTransform);
	}

	const auto corner = [&toCanvas](float x, float y) {
		vec3 pos;
		vec3_set(&pos, x, y, 0.0f);
		vec3_transform(&pos, &pos, &toCanvas);
		return pos;
	};
	const vec3 newTL = corner(tl.x, tl.y);
	const vec3 newTR = corner(br.x, tl.y);
	const vec3 newBL = corner(tl.x, br.y);
	const vec3 newBR = corner(br.x, br.y);

	vec2 boundingTL, boundingBR;
	vec2_set(&boundingTL, fminf(fminf(newTL.x, newTR.x), fminf(newBL.x, newBR.x)), fminf(fminf(newTL.y, newTR.y), fminf(newBL.y, newBR.y)));
	vec2_set(&boundingBR, fmaxf(fmaxf(newTL.x, newTR.x), fmaxf(newBL.x, newBR.x)), fmaxf(fmaxf(newTL.y, newTR.y), fmaxf(newBL.y, newBR.y)));

	const vec2 snap = canvasSnapOffset(boundingTL, boundingBR, settings, float(ovi.base_width), float(ovi.base_height), settings.distance / scale);

	vec3 offset;
	vec3_set(&offset, snap.x + newTL.x, snap.y + newTL.y, 0.0f);
	matrix4 fromCanvas;
	matrix4_inv(&fromCanvas, &toCanvas);
	vec3_transform(&offset, &offset, &fromCanvas);
	offset.x -= tl.x;
	offset.y -= tl.y;

	if (m_stretch.handle & ITEM_LEFT)
		tl.x += offset.x;
	else if (m_stretch.handle & ITEM_RIGHT)
		br.x += offset.x;
	if (m_stretch.handle & ITEM_TOP)
		tl.y += offset.y;
	else if (m_stretch.handle & ITEM_BOTTOM)
		br.y += offset.y;
}

// Verbatim port of the native CropItem. Notable native semantics kept exactly:
// bounds-typed items crop too (scale taken as abs, position untouched); negative
// scales flip the min/max clamps; at least 2 source pixels stay visible; the item
// only repositions when its alignment matches the dragged edge, otherwise the
// anchored edge/center holds.
void PLSDualOutputPreview::updateCrop(const vec2 &canvasPos)
{
	if (!m_stretch.active || !m_stretch.item)
		return;

	const obs_bounds_type boundsType = m_stretch.boundsType;
	const uint32_t stretchFlags = m_stretch.handle;
	const uint32_t align = m_stretch.alignment;
	vec3 tl, br, pos3;

	vec3_zero(&tl);
	vec3_set(&br, m_stretch.startSize.x, m_stretch.startSize.y, 0.0f);

	vec3_set(&pos3, canvasPos.x, canvasPos.y, 0.0f);
	if (m_stretch.inGroup)
		vec3_transform(&pos3, &pos3, &m_stretch.invGroupTransform);
	vec3_transform(&pos3, &pos3, &m_stretch.screenToItem);

	obs_sceneitem_crop crop = m_stretch.startCrop;
	vec2 scale, rawscale;

	obs_sceneitem_get_scale(m_stretch.item, &rawscale);
	vec2_set(&scale, boundsType == OBS_BOUNDS_NONE ? rawscale.x : fabsf(rawscale.x), boundsType == OBS_BOUNDS_NONE ? rawscale.y : fabsf(rawscale.y));

	vec2 max_tl;
	vec2 max_br;
	vec2_set(&max_tl, float(-crop.left) * scale.x, float(-crop.top) * scale.y);
	vec2_set(&max_br, m_stretch.startSize.x + crop.right * scale.x, m_stretch.startSize.y + crop.bottom * scale.y);

	using MinMaxFunc = float (*)(float, float);
	const MinMaxFunc minFunc = [](float x, float y) { return x < y ? x : y; };
	const MinMaxFunc maxFunc = [](float x, float y) { return x > y ? x : y; };
	MinMaxFunc min_x = scale.x < 0.0f && boundsType == OBS_BOUNDS_NONE ? maxFunc : minFunc;
	MinMaxFunc min_y = scale.y < 0.0f && boundsType == OBS_BOUNDS_NONE ? maxFunc : minFunc;
	MinMaxFunc max_x = scale.x < 0.0f && boundsType == OBS_BOUNDS_NONE ? minFunc : maxFunc;
	MinMaxFunc max_y = scale.y < 0.0f && boundsType == OBS_BOUNDS_NONE ? minFunc : maxFunc;

	pos3.x = min_x(pos3.x, max_br.x);
	pos3.x = max_x(pos3.x, max_tl.x);
	pos3.y = min_y(pos3.y, max_br.y);
	pos3.y = max_y(pos3.y, max_tl.y);

	if (stretchFlags & ITEM_LEFT) {
		const float maxX = m_stretch.startSize.x - (2.0f * scale.x);
		pos3.x = tl.x = min_x(pos3.x, maxX);
	} else if (stretchFlags & ITEM_RIGHT) {
		const float minX = 2.0f * scale.x;
		pos3.x = br.x = max_x(pos3.x, minX);
	}

	if (stretchFlags & ITEM_TOP) {
		const float maxY = m_stretch.startSize.y - (2.0f * scale.y);
		pos3.y = tl.y = min_y(pos3.y, maxY);
	} else if (stretchFlags & ITEM_BOTTOM) {
		const float minY = 2.0f * scale.y;
		pos3.y = br.y = max_y(pos3.y, minY);
	}

	constexpr uint32_t alignX = ITEM_LEFT | ITEM_RIGHT;
	constexpr uint32_t alignY = ITEM_TOP | ITEM_BOTTOM;
	vec3 newPos;
	vec3_zero(&newPos);

	const uint32_t align_x = align & alignX;
	const uint32_t align_y = align & alignY;
	if (align_x == (stretchFlags & alignX) && align_x != 0)
		newPos.x = pos3.x;
	else if (align & ITEM_RIGHT)
		newPos.x = m_stretch.startSize.x;
	else if (!(align & ITEM_LEFT))
		newPos.x = m_stretch.startSize.x * 0.5f;

	if (align_y == (stretchFlags & alignY) && align_y != 0)
		newPos.y = pos3.y;
	else if (align & ITEM_BOTTOM)
		newPos.y = m_stretch.startSize.y;
	else if (!(align & ITEM_TOP))
		newPos.y = m_stretch.startSize.y * 0.5f;

	crop = m_stretch.startCrop;

	if (stretchFlags & ITEM_LEFT)
		crop.left += int(std::round(tl.x / scale.x));
	else if (stretchFlags & ITEM_RIGHT)
		crop.right += int(std::round((m_stretch.startSize.x - br.x) / scale.x));

	if (stretchFlags & ITEM_TOP)
		crop.top += int(std::round(tl.y / scale.y));
	else if (stretchFlags & ITEM_BOTTOM)
		crop.bottom += int(std::round((m_stretch.startSize.y - br.y) / scale.y));

	vec3_transform(&newPos, &newPos, &m_stretch.itemToScreen);
	newPos.x = std::round(newPos.x);
	newPos.y = std::round(newPos.y);

	obs_sceneitem_defer_update_begin(m_stretch.item);
	obs_sceneitem_set_crop(m_stretch.item, &crop);
	if (boundsType == OBS_BOUNDS_NONE) {
		vec2 pos2;
		vec2_set(&pos2, newPos.x, newPos.y);
		obs_sceneitem_set_pos(m_stretch.item, &pos2);
	}
	obs_sceneitem_defer_update_end(m_stretch.item);
}

void PLSDualOutputPreview::updateRotate(const vec2 &canvasPos, bool step15, bool freeRotate)
{
	if (!m_stretch.active || !m_stretch.item)
		return;

	vec3 pos3;
	vec3_set(&pos3, canvasPos.x, canvasPos.y, 0.0f);
	if (m_stretch.inGroup)
		vec3_transform(&pos3, &pos3, &m_stretch.invGroupTransform);

	float angle = atan2f(pos3.y - m_stretch.rotatePoint.y, pos3.x - m_stretch.rotatePoint.x) + RAD(90.0f);
	if (step15) {
		const float step = RAD(15.0f);
		angle = roundf(angle / step) * step;
	} else if (!freeRotate) {
		// Native ROT_SNAP order: the grab angle is sticky first, then the closest
		// 45-degree multiple, both within 5 degrees.
		if (fabsf(angle - RAD(m_stretch.startAngle)) < RAD(5.0f))
			angle = RAD(m_stretch.startAngle);
		const float multiple = RAD(45.0f);
		const float nearest = roundf(angle / multiple) * multiple;
		if (fabsf(angle - nearest) < RAD(5.0f))
			angle = nearest;
	}

	const vec2 rotated = rotateVec2(m_stretch.offsetPoint, angle);
	vec2 newPos;
	vec2_set(&newPos, m_stretch.rotatePoint.x + rotated.x, m_stretch.rotatePoint.y + rotated.y);
	obs_sceneitem_set_rot(m_stretch.item, DEG(angle));
	obs_sceneitem_set_pos(m_stretch.item, &newPos);
}

void PLSDualOutputPreview::endStretch()
{
	if (m_stretch.active && m_stretch.inGroup && m_stretch.groupItem)
		obs_sceneitem_defer_group_resize_end(m_stretch.groupItem);
	m_stretch = {};
}

void PLSDualOutputPreview::updateHoverCursor(const vec2 &canvasPos)
{
	const float scale = previewScale();
	OBSSourceAutoRelease sceneSource = PLSDualOutputMirror::instance()->currentShadowSceneSource();
	obs_scene_t *scene = sceneSource ? obs_scene_from_source(sceneSource) : nullptr;
	if (!scene || scale <= 0.0f) {
		unsetCursor();
		return;
	}
	const float dpr = float(devicePixelRatioF());
	const float hitRadius = HANDLE_SEL_RADIUS * dpr / scale;

	for (const auto &cand : collectSelectedCandidates(scene)) {
		matrix4 transform;
		obs_sceneitem_get_box_transform(cand.item, &transform);
		matrix4_mul(&transform, &transform, &cand.parentTransform);

		// Rotation knob shows the open hand (main preview's ITEM_ROT cursor); it
		// naturally persists through the rotate drag.
		obs_transform_info candInfo;
		obs_sceneitem_get_info2(cand.item, &candInfo);
		const float candRot = candInfo.rot + (cand.inGroup && cand.groupItem ? obs_sceneitem_get_rot(cand.groupItem) : 0.0f);
		const bool candInvert = candInfo.scale.y < 0.0f && candInfo.bounds_type == OBS_BOUNDS_NONE;
		const vec2 knob = rotationHandlePos(transform, candRot, candInvert, scale, dpr);
		vec3 knobPos, knobMouse;
		vec3_set(&knobPos, knob.x, knob.y, 0.0f);
		vec3_set(&knobMouse, canvasPos.x, canvasPos.y, 0.0f);
		if (vec3_dist(&knobPos, &knobMouse) <= hitRadius) {
			setCursor(Qt::OpenHandCursor);
			return;
		}

		for (const auto &hp : HANDLE_POINTS) {
			vec3 handlePos;
			vec3_set(&handlePos, hp.x, hp.y, 0.0f);
			vec3_transform(&handlePos, &handlePos, &transform);
			vec3 mouse3;
			vec3_set(&mouse3, canvasPos.x, canvasPos.y, 0.0f);
			if (vec3_dist(&handlePos, &mouse3) > hitRadius)
				continue;

			// Native UpdateCursor: the size cursor direction follows the item's
			// rotation octant and flips (group rotation excluded, like upstream).
			uint32_t flags = hp.flags;
			float rotation = obs_sceneitem_get_rot(cand.item);
			vec2 itemScale;
			obs_sceneitem_get_scale(cand.item, &itemScale);
			if (rotation < 0.0f)
				rotation = 360.0f + rotation;
			const int octant = int(std::round(rotation / 45.0f));
			const bool isCorner = (flags & (flags - 1)) != 0;

			if (itemScale.x < 0.0f && isCorner)
				flags ^= ITEM_LEFT | ITEM_RIGHT;
			if (itemScale.y < 0.0f && isCorner)
				flags ^= ITEM_TOP | ITEM_BOTTOM;

			if (octant % 4 >= 2) {
				if (isCorner)
					flags ^= ITEM_TOP | ITEM_BOTTOM;
				else
					flags = (flags >> 2) | (flags << 2);
			}
			if (octant % 2 == 1) {
				if (isCorner)
					flags &= (flags % 3 == 0) ? ~ITEM_TOP & ~ITEM_BOTTOM : ~ITEM_LEFT & ~ITEM_RIGHT;
				else
					flags = (flags % 4 == 0) ? flags | flags >> ((flags / 2) - 1) : flags | ((flags >> 2) | (flags << 2));
			}

			if ((flags & ITEM_LEFT && flags & ITEM_TOP) || (flags & ITEM_RIGHT && flags & ITEM_BOTTOM))
				setCursor(Qt::SizeFDiagCursor);
			else if ((flags & ITEM_LEFT && flags & ITEM_BOTTOM) || (flags & ITEM_RIGHT && flags & ITEM_TOP))
				setCursor(Qt::SizeBDiagCursor);
			else if (flags & ITEM_LEFT || flags & ITEM_RIGHT)
				setCursor(Qt::SizeHorCursor);
			else if (flags & ITEM_TOP || flags & ITEM_BOTTOM)
				setCursor(Qt::SizeVerCursor);
			return;
		}
	}
	unsetCursor();
}

bool PLSDualOutputPreview::mapToCanvas(const QPointF &widgetPos, vec2 &canvasPos) const
{
	obs_video_info ovi;
	if (!m_canvas || !obs_canvas_get_video_info(m_canvas, &ovi))
		return false;

	const qreal dpr = devicePixelRatioF();
	const QSize displaySize = size() * dpr;
	const ViewTransform vt = viewTransform(ovi.base_width, ovi.base_height, displaySize.width(), displaySize.height());
	if (vt.scale <= 0.0f)
		return false;

	vec2_set(&canvasPos, (float(widgetPos.x() * dpr) - float(vt.x)) / vt.scale, (float(widgetPos.y() * dpr) - float(vt.y)) / vt.scale);
	return true;
}

bool PLSDualOutputPreview::beginGesture()
{
	OBSSourceAutoRelease sceneSource = PLSDualOutputMirror::instance()->currentShadowSceneSource();
	if (!sceneSource)
		return false;
	const char *uuid = obs_source_get_uuid(sceneSource);
	m_gestureScene = OBSSource(static_cast<obs_source_t *>(sceneSource));
	m_gestureSceneUuid = uuid ? uuid : "";
	return !m_gestureSceneUuid.empty();
}

obs_scene_t *PLSDualOutputPreview::gestureScene() const
{
	if (!m_gestureScene || m_gestureSceneUuid.empty())
		return nullptr;
	// Void as soon as the vertical canvas shows a different scene: the switch can arrive
	// mid-drag from a hotkey, obs-websocket or the frontend API, and continuing would
	// edit the new scene with the old scene's undo snapshot.
	OBSSourceAutoRelease current = PLSDualOutputMirror::instance()->currentShadowSceneSource();
	const char *currentUuid = current ? obs_source_get_uuid(current) : nullptr;
	if (!currentUuid || m_gestureSceneUuid != currentUuid)
		return nullptr;
	return obs_scene_from_source(m_gestureScene);
}

void PLSDualOutputPreview::cancelGesture()
{
	const bool wasInteracting = m_dragging || m_pressPending || m_boxSelecting || m_stretch.active;
	endStretch(); // keeps obs_sceneitem_defer_group_resize_begin/end paired
	m_dragging = false;
	m_dragMoved = false;
	m_pressPending = false;
	m_boxSelecting = false;
	m_boxPriorSelection.clear();
	vec2_set(&m_snapDebt, 0.0f, 0.0f);
	m_undoSnapshot.clear(); // the "before" belongs to the scene we left - never commit it
	publishRenderState();
	m_gestureScene = nullptr;
	m_gestureSceneUuid.clear();
	unsetCursor();
	{
		std::lock_guard<std::mutex> lock(m_hoverMutex);
		m_hoveredIds.clear();
	}
	if (wasInteracting)
		PLS_INFO(DUAL_OUTPUT_MODULE, "gesture cancelled: the vertical scene changed mid-interaction (nothing applied, no transform undo recorded)");
}

void PLSDualOutputPreview::cancelGestureForTeardown()
{
	if (m_gestureScene)
		PLS_INFO(DUAL_OUTPUT_MODULE, "releasing pinned shadow scene '%s' before teardown", obs_source_get_name(m_gestureScene));
	cancelGesture();
}

void PLSDualOutputPreview::mousePressEvent(QMouseEvent *event)
{
	// Space-held panning wins over everything and also works while locked
	// (main-preview parity); a right press drops scroll mode before the menu shows.
	if (m_scrollMode && m_fixedScaling && event->button() == Qt::LeftButton && PLSDualOutputManager::instance()->previewDisplayEnabled()) {
		setCursor(Qt::ClosedHandCursor);
		m_panning = true;
		m_panFrom = event->position();
		return;
	}
	if (event->button() == Qt::RightButton && m_scrollMode) {
		m_scrollMode = false;
		setCursor(Qt::ArrowCursor);
	}
	if (event->button() == Qt::RightButton && PLSDualOutputMirror::instance()->studioModeActive()) {
		event->accept();
		return;
	}

	// Locked/disabled preview keeps the context menu but drops all editing input
	// (main-preview parity: a locked preview never selects or moves items).
	if (!PLSDualOutputManager::instance()->previewDisplayEnabled() || PLSDualOutputManager::instance()->previewLocked()) {
		OBSQTDisplay::mousePressEvent(event);
		return;
	}

	if (event->button() != Qt::LeftButton) {
		OBSQTDisplay::mousePressEvent(event);
		return;
	}

	vec2 pos;
	if (!mapToCanvas(event->position(), pos))
		return;

	// Pin the shadow scene for the entire gesture: every later step (move, stretch,
	// release, undo push) uses THIS scene, not whatever is current by then.
	if (!beginGesture()) {
		m_undoSnapshot.clear();
		return;
	}
	obs_scene_t *scene = gestureScene();
	if (!scene) {
		m_undoSnapshot.clear();
		return;
	}

	// Snapshot the vertical transforms before any manipulation (native mousePress
	// save_transform_states, all items); the release pushes one undo entry if it
	// changed. Covers stretch/crop/rotate and move drags alike.
	m_undoSnapshot = saveShadowTransformStates(scene, true);

	// Handles win over selection/move when the press lands on one (Alt = crop).
	// The handle test uses the exact position; everything after works on the ROUNDED
	// canvas position (native press: integral deltas keep item positions integral).
	if (tryBeginStretch(pos, (event->modifiers() & Qt::AltModifier) != 0))
		return;
	pos.x = roundf(pos.x);
	pos.y = roundf(pos.y);

	// Modifier press: snapshot the currently selected top-level items (the native
	// selectedItems) - re-selected when a rubber band applies with a modifier held.
	m_boxPriorSelection.clear();
	if (event->modifiers() & (Qt::AltModifier | Qt::ShiftModifier | Qt::ControlModifier)) {
		SelectionSnapshot snapshot;
		obs_scene_enum_items(scene, collectItemIds, &snapshot);
		for (int64_t id : snapshot.ids) {
			obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
			if (item && obs_sceneitem_selected(item))
				m_boxPriorSelection.push_back(id);
		}
	}

	// Native press semantics: a press NEVER changes the selection. On an already-
	// selected spot it only starts the drag; anywhere else the change is deferred
	// to the first movement (drag start) or to a no-movement release (ProcessClick),
	// so a clean click changes the selection exactly once.
	if (selectedItemAtPos(scene, pos)) {
		m_dragging = true;
		m_dragMoved = false;
		m_lastDragPos = pos;
		vec2_set(&m_snapDebt, 0.0f, 0.0f);
		return;
	}

	m_pressPending = true;
	m_dragMoved = false;
	m_lastDragPos = pos;
	vec2_set(&m_snapDebt, 0.0f, 0.0f);
}

void PLSDualOutputPreview::updateBoxHover(obs_scene_t *scene)
{
	vec2 rectTL, rectBR;
	vec2_set(&rectTL, fminf(m_boxStart.x, m_boxEnd.x), fminf(m_boxStart.y, m_boxEnd.y));
	vec2_set(&rectBR, fmaxf(m_boxStart.x, m_boxEnd.x), fmaxf(m_boxStart.y, m_boxEnd.y));

	// Native FindItemsInBox filters: video-bearing, visible, unlocked top-level items.
	std::vector<int64_t> candidates;
	SelectionSnapshot snapshot;
	obs_scene_enum_items(scene, collectItemIds, &snapshot);
	for (int64_t id : snapshot.ids) {
		obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
		if (!item || !obs_sceneitem_visible(item) || obs_sceneitem_locked(item))
			continue;
		obs_source_t *source = obs_sceneitem_get_source(item);
		if (!source || !(obs_source_get_output_flags(source) & OBS_SOURCE_VIDEO))
			continue;
		if (itemIntersectsRect(item, rectTL, rectBR))
			candidates.push_back(id);
	}
	std::lock_guard<std::mutex> lock(m_hoverMutex);
	m_hoveredIds = std::move(candidates);
}

void PLSDualOutputPreview::mouseMoveEvent(QMouseEvent *event)
{
	if (m_panning && (event->buttons() & Qt::LeftButton)) {
		const qreal dpr = devicePixelRatioF();
		m_scrollingOffset.x += float((event->position().x() - m_panFrom.x()) * dpr);
		m_scrollingOffset.y += float((event->position().y() - m_panFrom.y()) * dpr);
		m_panFrom = event->position();
		clampScrollingOffset();
		return;
	}
	if (m_scrollMode && m_fixedScaling) {
		// While Space is held the pane is in pan mode: keep the hand cursor and skip
		// every editing interaction (main-preview parity).
		if (!m_panning)
			setCursor(Qt::OpenHandCursor);
		OBSQTDisplay::mouseMoveEvent(event);
		return;
	}

	if (!PLSDualOutputManager::instance()->previewDisplayEnabled() || PLSDualOutputManager::instance()->previewLocked()) {
		setCursor(Qt::ArrowCursor); // a sizing cursor must not survive a mid-hover lock
		{
			std::lock_guard<std::mutex> lock(m_hoverMutex);
			m_hoveredIds.clear();
		}
		OBSQTDisplay::mouseMoveEvent(event);
		return;
	}

	vec2 pos;
	if (!mapToCanvas(event->position(), pos)) {
		OBSQTDisplay::mouseMoveEvent(event);
		return;
	}
	// Drag interactions run on the ROUNDED canvas position (native GetMouseEventPos
	// call sites round before the drag math); hover keeps the exact position.
	vec2 dragPos;
	vec2_set(&dragPos, roundf(pos.x), roundf(pos.y));

	// One check for every gesture branch below: if the pinned scene is gone or no longer
	// current, the whole interaction is void.
	const bool gestureInFlight = m_stretch.active || m_dragging || m_pressPending || m_boxSelecting;
	obs_scene_t *pinnedScene = gestureInFlight ? gestureScene() : nullptr;
	if (gestureInFlight && !pinnedScene) {
		cancelGesture();
		OBSQTDisplay::mouseMoveEvent(event);
		return;
	}

	if (m_stretch.active) {
		// Native mid-drag guard: the item getting locked stops the manipulation.
		if (m_stretch.item && obs_sceneitem_locked(m_stretch.item))
			return;
		switch (m_stretch.kind) {
		case DragKind::Stretch:
			updateStretch(dragPos, (event->modifiers() & Qt::ShiftModifier) != 0);
			break;
		case DragKind::Crop:
			updateCrop(dragPos);
			break;
		case DragKind::Rotate:
			updateRotate(dragPos, (event->modifiers() & Qt::ShiftModifier) != 0, (event->modifiers() & Qt::ControlModifier) != 0);
			setCursor(Qt::ClosedHandCursor); // native RotateItem cursor
			break;
		}
		return;
	}

	// Deferred press resolution (native drag-start timing): the first movement
	// applies the pending click selection at the press position, then either drags
	// the new selection or falls into a rubber band when the press hit nothing.
	if (m_pressPending) {
		m_pressPending = false;
		obs_scene_t *pressScene = pinnedScene;
		{
			const bool ctrl = (event->modifiers() & Qt::ControlModifier) != 0;
			// selectBelow cannot apply here: the press-on-selected case took the
			// drag-prep path, so nothing under this position is selected.
			if (obs_sceneitem_t *hit = hitTestForClick(pressScene, m_lastDragPos, false)) {
				if (ctrl)
					obs_sceneitem_select(hit, !obs_sceneitem_selected(hit));
				else
					selectExclusively(pressScene, hit);
			}
			if (selectedItemAtPos(pressScene, m_lastDragPos)) {
				m_dragging = true;
			} else {
				// Native box start (DoSelect on empty): the band begins from a
				// clean slate regardless of modifiers; a modifier press brings
				// the prior selection back when the box applies at release.
				m_boxSelecting = true;
				m_boxStart = m_lastDragPos;
				m_boxEnd = m_lastDragPos;
				publishRenderState();
				selectExclusively(pressScene, nullptr);
			}
		}
	}

	if (m_boxSelecting) {
		m_boxEnd = dragPos;
		publishRenderState();
		if (cursor().shape() != Qt::CrossCursor)
			setCursor(Qt::CrossCursor); // native BoxItems cursor
		updateBoxHover(pinnedScene);
		return;
	}

	if (!m_dragging) {
		updateHoverCursor(pos);
		// Hover highlight (top-level semantics: a group hits as one box, like the
		// main preview's blue frame). selectBelow like the native hover: hovering
		// a spot whose topmost item is selected frames the item a click would pick.
		OBSSourceAutoRelease hoverSceneSource = PLSDualOutputMirror::instance()->currentShadowSceneSource();
		std::vector<int64_t> hovered;
		if (obs_scene_t *hoverScene = hoverSceneSource ? obs_scene_from_source(hoverSceneSource) : nullptr) {
			HitTestContext hit;
			hit.pos = pos;
			hit.selectBelow = true;
			obs_scene_enum_items(hoverScene, findItemAtPos, &hit);
			if (hit.hit)
				hovered.push_back(obs_sceneitem_get_id(hit.hit));
		}
		{
			std::lock_guard<std::mutex> lock(m_hoverMutex);
			m_hoveredIds = std::move(hovered);
		}
		OBSQTDisplay::mouseMoveEvent(event);
		return;
	}

	obs_scene_t *scene = pinnedScene;
	m_dragMoved = true; // a moved drag suppresses the release-time click selection
	if (cursor().shape() != Qt::SizeAllCursor)
		setCursor(Qt::SizeAllCursor); // native MoveItems cursor

	vec2 offset;
	vec2_sub(&offset, &dragPos, &m_lastDragPos);
	if (!(event->modifiers() & Qt::ControlModifier))
		offset = snapMoveOffset(scene, offset);
	moveSelectedItems(scene, offset);
	m_lastDragPos = dragPos;
}

vec2 PLSDualOutputPreview::snapMoveOffset(obs_scene_t *scene, const vec2 &offset)
{
	const SnapSettings settings = snapSettings();
	const float scale = previewScale();
	obs_video_info ovi;
	if (!settings.enabled || scale <= 0.0f || !m_canvas || !obs_canvas_get_video_info(m_canvas, &ovi))
		return offset;

	// The debt carries the un-applied remainder while snapped to an edge, so the
	// selection escapes once the accumulated mouse travel exceeds the snap distance.
	vec2 desired;
	vec2_add(&desired, &offset, &m_snapDebt);

	vec2 tl, br;
	if (!selectionBounds(scene, tl, br)) {
		vec2_set(&m_snapDebt, 0.0f, 0.0f);
		return offset;
	}
	tl.x += desired.x;
	tl.y += desired.y;
	br.x += desired.x;
	br.y += desired.y;

	const float clampDist = settings.distance / scale;
	const float screenW = float(ovi.base_width);
	const float screenH = float(ovi.base_height);
	vec2 snap = canvasSnapOffset(tl, br, settings, screenW, screenH, clampDist);

	// "Snap sources to other sources": edges of unselected items attract the moved
	// box; a source hit replaces the screen/center snap (native SnapItemMovement
	// rule; the EDGE_SNAP conditions are ported verbatim, upstream quirks included).
	if (settings.sources) {
		struct SourceSnapCtx {
			float clampDist;
			vec2 tl, br;
			vec2 offset;
		} ctx{clampDist, tl, br, snap};
		obs_scene_enum_items(
			scene,
			[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
				auto ctx = static_cast<SourceSnapCtx *>(param);
				if (obs_sceneitem_selected(item))
					return true;

				matrix4 boxTransform;
				obs_sceneitem_get_box_transform(item, &boxTransform);
				vec2 otherTL, otherBR;
				vec2_set(&otherTL, FLT_MAX, FLT_MAX);
				vec2_set(&otherBR, -FLT_MAX, -FLT_MAX);
				constexpr float corners[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}};
				for (const auto &corner : corners) {
					vec3 pos;
					vec3_set(&pos, corner[0], corner[1], 0.0f);
					vec3_transform(&pos, &pos, &boxTransform);
					otherTL.x = fminf(otherTL.x, pos.x);
					otherTL.y = fminf(otherTL.y, pos.y);
					otherBR.x = fmaxf(otherBR.x, pos.x);
					otherBR.y = fmaxf(otherBR.y, pos.y);
				}

				const auto edgeSnapX = [ctx, &otherTL, &otherBR](float otherEdge, float selEdge) {
					const float dist = fabsf(otherEdge - selEdge);
					if (dist < ctx->clampDist && fabsf(ctx->offset.x) < EPSILON && ctx->tl.y < otherBR.y && ctx->br.y > otherTL.y &&
					    (fabsf(ctx->offset.x) > dist || ctx->offset.x < EPSILON))
						ctx->offset.x = otherEdge - selEdge;
				};
				const auto edgeSnapY = [ctx, &otherTL, &otherBR](float otherEdge, float selEdge) {
					const float dist = fabsf(otherEdge - selEdge);
					if (dist < ctx->clampDist && fabsf(ctx->offset.y) < EPSILON && ctx->tl.x < otherBR.x && ctx->br.x > otherTL.x &&
					    (fabsf(ctx->offset.y) > dist || ctx->offset.y < EPSILON))
						ctx->offset.y = otherEdge - selEdge;
				};
				edgeSnapX(otherTL.x, ctx->br.x);
				edgeSnapY(otherTL.y, ctx->br.y);
				edgeSnapX(otherBR.x, ctx->tl.x);
				edgeSnapY(otherBR.y, ctx->tl.y);
				return true;
			},
			&ctx);
		if (fabsf(ctx.offset.x) > EPSILON || fabsf(ctx.offset.y) > EPSILON)
			snap = ctx.offset;
	}

	vec2 adjusted;
	vec2_set(&adjusted, desired.x + snap.x, desired.y + snap.y);
	vec2_set(&m_snapDebt, desired.x - adjusted.x, desired.y - adjusted.y);
	return adjusted;
}

void PLSDualOutputPreview::keyPressEvent(QKeyEvent *event)
{
	// Space enters pan mode in fixed scaling only (main-preview parity) and also
	// works while the preview is locked.
	if (event->key() == Qt::Key_Space && !event->isAutoRepeat() && m_fixedScaling && PLSDualOutputManager::instance()->previewDisplayEnabled()) {
		setCursor(Qt::OpenHandCursor);
		m_scrollMode = true;
		OBSQTDisplay::keyPressEvent(event);
		return;
	}
	if (PLSDualOutputMirror::instance()->studioModeActive()) {
		event->accept();
		return;
	}

	if (!PLSDualOutputManager::instance()->previewDisplayEnabled() || PLSDualOutputManager::instance()->previewLocked()) {
		OBSQTDisplay::keyPressEvent(event);
		return;
	}

	if (handleEditShortcut(event)) {
		event->accept();
		return;
	}

	// Nudge accepts plain and Shift-only arrows (the native nudge actions are exact
	// key sequences; Ctrl+arrows belong to the order shortcuts).
	if (event->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier)) {
		OBSQTDisplay::keyPressEvent(event);
		return;
	}

	float dx = 0.0f, dy = 0.0f;
	switch (event->key()) {
	case Qt::Key_Left:
		dx = -1.0f;
		break;
	case Qt::Key_Right:
		dx = 1.0f;
		break;
	case Qt::Key_Up:
		dy = -1.0f;
		break;
	case Qt::Key_Down:
		dy = 1.0f;
		break;
	default:
		OBSQTDisplay::keyPressEvent(event);
		return;
	}
	const float dist = (event->modifiers() & Qt::ShiftModifier) ? 10.0f : 1.0f;

	OBSSourceAutoRelease sceneSource = PLSDualOutputMirror::instance()->currentShadowSceneSource();
	obs_scene_t *scene = sceneSource ? obs_scene_from_source(sceneSource) : nullptr;
	if (!scene)
		return;
	// Old-PRISM nudge semantics: arrows move the selected items of BOTH canvases
	// (cross-side Ctrl selections move together; the opposite side is normally
	// deselected, making this a plain single-side nudge). Repeatable undo: the
	// frontend stack merges same-named repeatable entries within its 3s window, so a
	// burst collapses to one composite entry (native Nudge coalesces via a timer).
	const DualSnapshot before = saveDualTransformStates(scene, true);
	vec2 offset;
	vec2_set(&offset, dx * dist, dy * dist);
	moveSelectedItems(scene, offset);
	OBSSourceAutoRelease hHolder;
	if (obs_scene_t *hScene = currentHorizontalScene(hHolder))
		moveSelectedItems(hScene, offset);
	pushDualTransformUndo(scene, undoName("Undo.Transform", sceneDisplayName(scene)), before, true, true);
	event->accept();
}

void PLSDualOutputPreview::keyReleaseEvent(QKeyEvent *event)
{
	if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
		m_scrollMode = false;
		if (!m_panning)
			setCursor(Qt::ArrowCursor);
	}
	OBSQTDisplay::keyReleaseEvent(event);
}

void PLSDualOutputPreview::wheelEvent(QWheelEvent *event)
{
	// Main-preview parity: the wheel zooms only while Space is held in fixed scaling.
	if (m_scrollMode && m_fixedScaling) {
		const int delta = event->angleDelta().y();
		if (delta != 0)
			zoomStep(delta > 0 ? 1 : -1);
	}
	OBSQTDisplay::wheelEvent(event);
}

void PLSDualOutputPreview::resizeEvent(QResizeEvent *event)
{
	OBSQTDisplay::resizeEvent(event);
	m_devicePixelRatio = float(devicePixelRatioF());
	clampScrollingOffset();
}

void PLSDualOutputPreview::leaveEvent(QEvent *event)
{
	// No hover frame while the cursor is outside the pane; an active rubber band
	// keeps its candidates (native leaveEvent).
	if (!m_boxSelecting) {
		std::lock_guard<std::mutex> lock(m_hoverMutex);
		m_hoveredIds.clear();
	}
	OBSQTDisplay::leaveEvent(event);
}

/* ------------------------------------------------------------------------- */
/* Context menu: full structural parity with the horizontal preview.    */
/* Labels reuse the frontend's translated menu keys - no plugin locale needed. */

namespace {
// Session clipboard for transforms. OBS keeps its equivalent in a private frontend
// member a plugin cannot reach, so this one interoperates only inside the vertical
// preview (documented limitation; filters route through the native clipboard).
bool s_hasCopiedTransform = false;
obs_transform_info s_copiedTransform = {};
obs_sceneitem_crop s_copiedCrop = {};
// Last-copy-wins dispatch for the SHARED horizontal Paste Transform action (decision
// 15.6, old-PRISM single-buffer semantics): true when the most recent Copy Transform
// came from the vertical preview, so the rewired native action pastes the plugin
// buffer; false when the native horizontal copy was the latest, which routes back to
// the native slot and its own private buffer.
bool s_lastCopyVertical = false;

// Every vertical Copy Transform goes through here: records the plugin buffer as the
// freshest copy and lights the shared native action up. UpdateEditMenu re-disables it
// whenever the NATIVE buffer is empty (its enable term is the private
// hasCopiedTransform) - the QAction::changed hook in the dispatcher re-asserts.
void noteVerticalTransformCopied()
{
	s_hasCopiedTransform = true;
	s_lastCopyVertical = true;
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	QAction *paste = mainWindow ? mainWindow->findChild<QAction *>(QStringLiteral("actionPasteTransform")) : nullptr;
	if (paste)
		paste->setEnabled(true);
}

// Paste the clipboard transform onto every selected item on BOTH canvases (old-PRISM
// enum_items_all), as one composite undo entry. Shared by the Transform submenu entry
// and the Ctrl+Shift+V shortcut.
void pasteTransformToSelection(obs_scene_t *scene)
{
	if (!scene || !s_hasCopiedTransform)
		return;
	const DualSnapshot before = saveDualTransformStates(scene, false);
	// Native paste transform applies to TOP-LEVEL items only (its enum does not
	// recurse into groups) and defers each item's update around the two setters.
	const auto apply = [](const std::vector<SelectedCandidate> &cands) {
		for (const auto &cand : cands) {
			if (cand.inGroup)
				continue;
			obs_sceneitem_defer_update_begin(cand.item);
			obs_sceneitem_set_info2(cand.item, &s_copiedTransform);
			obs_sceneitem_set_crop(cand.item, &s_copiedCrop);
			obs_sceneitem_defer_update_end(cand.item);
		}
	};
	apply(collectSelectedCandidates(scene));
	OBSSourceAutoRelease hHolder;
	if (obs_scene_t *hScene = currentHorizontalScene(hHolder))
		apply(collectSelectedCandidates(hScene));
	pushDualTransformUndo(scene, undoName("Undo.Transform.Paste", sceneDisplayName(scene)), before, false);
}
// Best-effort mirror of "the native filters clipboard holds something": the real
// flag lives in a private member, and its QAction enabled state also depends on the
// LIST selection (empty when the selection originated in the vertical preview).
// The weak ref tracks the copied source's lifetime - the native clipboard goes stale
// when the source is deleted, and pasting then would only push an empty undo entry.
// "Unresolved" covers copies whose source could not be identified (multi-select or
// scenes-dock paths); those keep the previous sticky-enable behavior.
OBSWeakSource s_filtersClipboardSource;
bool s_filtersClipboardUnresolved = false;

// Main-window QActions borrowed for native flows (add source, clipboard, remove).
// objectName coupling to the frontend: degrade to a disabled entry and log when an
// OBS upgrade renames them.
QAction *mainWindowAction(const char *objectName)
{
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	QAction *action = mainWindow ? mainWindow->findChild<QAction *>(QString::fromUtf8(objectName)) : nullptr;
	if (!action)
		PLS_WARN(DUAL_OUTPUT_MODULE, "main window action '%s' not found; the menu entry degrades to disabled", objectName);
	return action;
}

template<typename Fn> void withCurrentShadowScene(Fn fn)
{
	OBSSourceAutoRelease sceneSource = PLSDualOutputMirror::instance()->currentShadowSceneSource();
	obs_scene_t *scene = sceneSource ? obs_scene_from_source(sceneSource) : nullptr;
	if (scene)
		fn(scene);
}

// Horizontal counterparts of the current vertical selection, addressed by scene +
// item id so a native remove cannot leave dangling pointers. Locked items ride
// along - the native structure operations (copy/remove/order/group) take them too.
// Bystanders are horizontal items that are selected but NOT borrow targets: with
// cross-side multi-select both previews can hold selections at once, and any
// bystander left selected would leak into the native slot - a borrowed Remove would
// DELETE it. They are deselected for the borrow and restored afterwards.
struct BorrowedSelection {
	std::vector<OBSSource> holders; // keep the counterpart scenes alive
	std::vector<std::pair<obs_scene_t *, int64_t>> items;
	std::vector<bool> wasSelected; // pre-borrow state, for an exact restore
	std::vector<std::pair<obs_scene_t *, int64_t>> bystanders;
};

BorrowedSelection borrowHorizontalSelection(obs_scene_t *vScene)
{
	BorrowedSelection result;
	for (const auto &cand : collectSelectedCandidates(vScene, true)) {
		OBSSource holder;
		obs_sceneitem_t *hItem = PLSDualOutputMirror::instance()->horizontalCounterpart(cand.item, holder);
		if (!hItem) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "no horizontal counterpart for a selected vertical item; skipped");
			continue;
		}
		result.holders.push_back(holder);
		result.items.emplace_back(obs_sceneitem_get_scene(hItem), obs_sceneitem_get_id(hItem));
		result.wasSelected.push_back(obs_sceneitem_selected(hItem));
	}
	OBSSource hHolder;
	if (obs_scene_t *hScene = currentHorizontalScene(hHolder)) {
		result.holders.push_back(hHolder);
		for (const auto &cand : collectSelectedCandidates(hScene, true)) {
			obs_scene_t *itemScene = obs_sceneitem_get_scene(cand.item);
			const int64_t id = obs_sceneitem_get_id(cand.item);
			bool isTarget = false;
			for (const auto &[targetScene, targetId] : result.items) {
				if (targetScene == itemScene && targetId == id) {
					isTarget = true;
					break;
				}
			}
			if (!isTarget)
				result.bystanders.emplace_back(itemScene, id);
		}
	}
	return result;
}

void setBorrowedSelected(const BorrowedSelection &borrowed, bool select)
{
	if (select) {
		for (const auto &[scene, id] : borrowed.bystanders) {
			obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
			if (item && obs_sceneitem_selected(item))
				obs_sceneitem_select(item, false);
		}
	}
	for (const auto &[scene, id] : borrowed.items) {
		obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
		if (item && obs_sceneitem_selected(item) != select)
			obs_sceneitem_select(item, select);
	}
}

// Restores every borrowed counterpart to its pre-borrow selection state (a list-
// originated selection keeps its rows selected, a vertical-originated one goes back
// to deselected) and re-selects the bystanders that were parked for the borrow.
void restoreBorrowedSelection(const BorrowedSelection &borrowed)
{
	for (size_t i = 0; i < borrowed.items.size(); i++) {
		const auto &[scene, id] = borrowed.items[i];
		obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
		if (item && obs_sceneitem_selected(item) != borrowed.wasSelected[i])
			obs_sceneitem_select(item, borrowed.wasSelected[i]);
	}
	for (const auto &[scene, id] : borrowed.bystanders) {
		obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
		if (item && !obs_sceneitem_selected(item))
			obs_sceneitem_select(item, true);
	}
}

bool setAdditiveBorrowedSelected(const BorrowedSelection &borrowed)
{
	PLSDualOutputMirror::ScopedEchoSuppression suppress;
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	auto sourcesView = mainWindow ? mainWindow->findChild<QAbstractItemView *>(QStringLiteral("sources")) : nullptr;

	for (const auto &[scene, id] : borrowed.items) {
		obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
		if (item && !obs_sceneitem_selected(item))
			obs_sceneitem_select(item, true);
	}
	// Native copy reads the selected list rows. Synchronize once for the complete
	// union, so a model reset cannot drop earlier borrow targets or bystanders.
	OBSSourceAutoRelease horizontal;
	return PLSDualOutputSourceTree::selectHorizontalItems(sourcesView, currentHorizontalScene(horizontal));
}

void restoreAdditiveBorrowedSelection(const BorrowedSelection &borrowed)
{
	PLSDualOutputMirror::ScopedEchoSuppression suppress;
	for (size_t i = 0; i < borrowed.items.size(); i++) {
		const auto &[scene, id] = borrowed.items[i];
		obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
		if (item && obs_sceneitem_selected(item) != borrowed.wasSelected[i])
			obs_sceneitem_select(item, borrowed.wasSelected[i]);
	}
	PLSDualOutputMirror::instance()->scheduleSourceTreeHighlight();
}

} // namespace

// Copy: UNION semantics: covers BOTH sides' selections -
// additively selects the vertical selection's horizontal counterparts alongside horizontal
// bystanders, triggers native copy, and restores additive selections.
void copySelectionViaHorizontal(obs_scene_t *vScene)
{
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	const BorrowedSelection borrowed = borrowHorizontalSelection(vScene);
	if (!mainWindow || (borrowed.items.empty() && borrowed.bystanders.empty())) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "copy skipped: nothing selected on either side");
		return;
	}
	if (!setAdditiveBorrowedSelected(borrowed)) {
		restoreAdditiveBorrowedSelection(borrowed);
		PLS_WARN(DUAL_OUTPUT_MODULE, "copy skipped: sources list could not be synchronized");
		return;
	}
	if (!QMetaObject::invokeMethod(mainWindow, "on_actionCopySource_triggered", Qt::DirectConnection))
		PLS_WARN(DUAL_OUTPUT_MODULE, "main window slot on_actionCopySource_triggered not invokable; copy degraded to no-op");
	PLSDualOutputMirror::instance()->snapshotClipboardLayouts();
	{
		PLSDualOutputMirror::ScopedEchoSuppression suppress;
		restoreAdditiveBorrowedSelection(borrowed);
	}
}

// Remove: UNION semantics: covers BOTH sides' selections -
// additively selects the vertical selection's horizontal counterparts alongside horizontal
// bystanders, invokes native remove confirmation flow, and restores additive survivors.
void removeSelectionViaHorizontal(obs_scene_t *vScene)
{
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	const BorrowedSelection borrowed = borrowHorizontalSelection(vScene);
	if (!mainWindow || (borrowed.items.empty() && borrowed.bystanders.empty())) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "remove skipped: nothing selected on either side");
		return;
	}
	if (!setAdditiveBorrowedSelected(borrowed)) {
		restoreAdditiveBorrowedSelection(borrowed);
		PLS_WARN(DUAL_OUTPUT_MODULE, "remove skipped: sources list could not be synchronized");
		return;
	}
	if (!QMetaObject::invokeMethod(mainWindow, "on_actionRemoveSource_triggered", Qt::DirectConnection))
		PLS_WARN(DUAL_OUTPUT_MODULE, "main window slot on_actionRemoveSource_triggered not invokable; remove degraded to no-op");
	{
		PLSDualOutputMirror::ScopedEchoSuppression suppress;
		restoreAdditiveBorrowedSelection(borrowed);
	}
}

namespace {

// Order routes through the native slots for the undo entry and the exact native
// semantics (MoveSceneItem moves the TOP selected item only, like the horizontal
// menu). Unsuppressed invoke: the mirror must see the reorder signal to resync.
void reorderSelectionViaNative(obs_scene_t *vScene, const char *slotName)
{
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	const BorrowedSelection borrowed = borrowHorizontalSelection(vScene);
	if (!mainWindow || borrowed.items.empty()) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "reorder (%s) skipped: no horizontal counterpart for the vertical selection", slotName);
		return;
	}
	{
		PLSDualOutputMirror::ScopedEchoSuppression suppress;
		setBorrowedSelected(borrowed, true);
	}
	if (!QMetaObject::invokeMethod(mainWindow, slotName, Qt::DirectConnection))
		PLS_WARN(DUAL_OUTPUT_MODULE, "main window slot %s not invokable; reorder degraded to no-op", slotName);
	{
		PLSDualOutputMirror::ScopedEchoSuppression suppress;
		restoreBorrowedSelection(borrowed);
	}
}

// Group/Ungroup route through the sources list's public slots (native undo entry,
// native "Group N" naming). The slot runs unsuppressed: it reselects the result and
// the mirror must resync the structural change - no selection restore, the native
// flow leaves the result selected.
//
// UNION semantics: the action
// covers BOTH sides' selections - the vertical selection's horizontal counterparts
// are selected IN ADDITION to whatever is already selected horizontally, and the
// native slot then groups/ungroups the union. Old PRISM had a single shared
// selection, so grouping there always took everything selected anywhere; the earlier
// park-the-bystanders behaviour (32(5)/P2-2, "A restored afterwards") is superseded.
void groupSelectionViaSourcesList(obs_scene_t *vScene, const char *slotName)
{
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	QWidget *sources = mainWindow ? mainWindow->findChild<QWidget *>(QStringLiteral("sources")) : nullptr;
	if (!sources) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "sources list widget not found; group/ungroup degraded to no-op");
		return;
	}
	const BorrowedSelection borrowed = borrowHorizontalSelection(vScene);
	if (borrowed.items.empty() && borrowed.bystanders.empty()) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "group/ungroup (%s) skipped: nothing selected on either side", slotName);
		return;
	}
	{
		// Select the counterparts additively; bystanders (horizontal-only selections)
		// keep their selection and join the operation.
		PLSDualOutputMirror::ScopedEchoSuppression suppress;
		for (const auto &[scene, id] : borrowed.items) {
			obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id);
			if (item && !obs_sceneitem_selected(item))
				obs_sceneitem_select(item, true);
		}
	}
	if (!QMetaObject::invokeMethod(sources, slotName, Qt::DirectConnection)) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "sources list slot %s not invokable; group/ungroup degraded to no-op", slotName);
		// Nothing ran - undo only the additive borrow (bystanders were never touched).
		PLSDualOutputMirror::ScopedEchoSuppression suppress;
		for (size_t i = 0; i < borrowed.items.size(); i++) {
			if (borrowed.wasSelected[i])
				continue;
			obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(borrowed.items[i].first, borrowed.items[i].second);
			if (item && obs_sceneitem_selected(item))
				obs_sceneitem_select(item, false);
		}
	}
}

// ---- Horizontal source-menu union rewiring (decision 15.4 follow-up) ----
// The horizontal context menus (preview and source list) build "Group Selected
// Items" / "Ungroup" as transient QActions wired straight to the SourceTree slots
// (OBSBasic_SceneItems.cpp:693), so they only ever act on the horizontal selection
// and a cross-side Ctrl multi-select loses its vertical half. A qApp-level filter
// catches the popup's QEvent::Show, identifies OBS's source menu by the persistent
// actionCopySource inside it, and rewires EXACTLY those two entries onto the
// plugin's union path. Scope stays per-action - Remove/transform/order entries are
// untouched, which is why this is safe where injecting the union SELECTION at
// menu-open time was not (that would have widened every selection-driven entry,
// Remove included). Runs only while a vertical selection exists; otherwise the
// native wiring is already correct and the menu is left alone.
class PLSDualOutputSourceMenuUnionizer : public QObject {
public:
	using QObject::QObject;

protected:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		if (event->type() == QEvent::Show) {
			if (QMenu *menu = qobject_cast<QMenu *>(watched))
				adaptSourcePopupMenu(menu);
		}
		return QObject::eventFilter(watched, event);
	}

private:
	static void adaptSourcePopupMenu(QMenu *menu)
	{
		if (menu->property("plsDualOutputUnionized").toBool())
			return; // a re-shown popup is already rewired
		// Studio Mode's bound portrait scene is an isolated Program clone, not a
		// regular shadow scene with horizontal counterparts.  Group/Ungroup is a
		// horizontal Preview structural operation there, so retain OBS's native
		// source-list binding instead of routing it through the cross-side union.
		if (PLSDualOutputMirror::instance()->studioModeActive())
			return;
		OBSSourceAutoRelease shadowSource = PLSDualOutputMirror::instance()->currentShadowSceneSource();
		obs_scene_t *vScene = shadowSource ? obs_scene_from_source(shadowSource) : nullptr;
		if (!vScene || collectSelectedCandidates(vScene, true).empty())
			return; // no vertical selection - the native scope is already right
		QAction *copyAction = mainWindowAction("actionCopySource");
		if (!copyAction || !menu->actions().contains(copyAction))
			return; // not OBS's source popup
		auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
		QWidget *sources = mainWindow ? mainWindow->findChild<QWidget *>(QStringLiteral("sources")) : nullptr;
		if (!sources)
			return;
		// The entries are transient and carry no objectName; their text comes from the
		// same locale table obs_frontend_get_locale_string reads, so the comparison is
		// language-stable (fragile only against an upstream locale-KEY rename - C-list).
		const QString groupText = QString::fromUtf8(obs_frontend_get_locale_string("Basic.Main.GroupItems"));
		const QString ungroupText = QString::fromUtf8(obs_frontend_get_locale_string("Basic.Main.Ungroup"));
		for (QAction *action : menu->actions()) {
			const bool isGroup = action->text() == groupText;
			const bool isUngroup = action->text() == ungroupText;
			if (isGroup || isUngroup) {
				QObject::disconnect(action, &QAction::triggered, sources, nullptr);
				const char *slot = isGroup ? "GroupSelectedItems" : "UngroupSelectedGroups";
				QObject::connect(action, &QAction::triggered, menu, [slot]() {
					withCurrentShadowScene([slot](obs_scene_t *scene) { groupSelectionViaSourcesList(scene, slot); });
				});
				menu->setProperty("plsDualOutputUnionized", true);
				PLS_INFO(DUAL_OUTPUT_MODULE, "horizontal source menu '%s' rewired to the cross-side union path", slot);
			}
			// Remove/Copy are deliberately NOT rewired here: the popup holds the shared
			// main-window actions (actionRemoveSource / actionCopySource), and the
			// mirror's persistent hooks already route them to the union path whenever a
			// vertical selection exists - exactly the condition that gates this filter.
			// Rewiring them would disconnect(action, null, null) the shared action,
			// wiping the mirror hooks that the sources-dock toolbar buttons also depend
			// on, leaving the dock remove/copy icons dead after the transient menu dies.
		}
	}
};

namespace {
QPointer<QObject> s_sourceMenuUnionizer;
}

// Deselects everything in the horizontal scene (group children included) except the
// kept item, so EditSceneItemName targets exactly the row we borrow-select.
void deselectHorizontalExcept(obs_scene_t *hScene, obs_sceneitem_t *keep)
{
	struct Ctx {
		obs_sceneitem_t *keep;
		std::vector<obs_sceneitem_t *> deselect; // borrowed; used before the enum scene dies
	} ctx{keep, {}};
	obs_scene_enum_items(
		hScene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			auto ctx = static_cast<Ctx *>(param);
			if (item != ctx->keep && obs_sceneitem_selected(item))
				ctx->deselect.push_back(item);
			if (obs_sceneitem_is_group(item)) {
				if (obs_scene_t *groupScene = obs_sceneitem_group_get_scene(item)) {
					obs_scene_enum_items(
						groupScene,
						[](obs_scene_t *, obs_sceneitem_t *child, void *param) {
							auto ctx = static_cast<Ctx *>(param);
							if (child != ctx->keep && obs_sceneitem_selected(child))
								ctx->deselect.push_back(child);
							return true;
						},
						param);
				}
			}
			return true;
		},
		&ctx);
	for (obs_sceneitem_t *item : ctx.deselect)
		obs_sceneitem_select(item, false);
}

// Rename goes through the sources list's inline editor - the same EditSceneItemName
// flow the horizontal preview uses (old-PRISM parity, native name validation):
// borrow-select the horizontal counterpart (the list row updates in this call stack)
// and invoke the slot by name. The selection intentionally stays on the list row
// while the user edits, exactly like a native rename.
void renameSelectionViaSourcesList(obs_sceneitem_t *vTarget)
{
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	if (!mainWindow || !vTarget)
		return;
	OBSSource holder;
	obs_sceneitem_t *hItem = PLSDualOutputMirror::instance()->horizontalCounterpart(vTarget, holder);
	if (!hItem) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "no horizontal counterpart for the rename target; skipped");
		return;
	}
	{
		PLSDualOutputMirror::ScopedEchoSuppression suppress;
		// EditSceneItemName edits the TOPMOST selected row - make ours the only one.
		if (obs_scene_t *hScene = obs_sceneitem_get_scene(hItem))
			deselectHorizontalExcept(hScene, hItem);
		if (!obs_sceneitem_selected(hItem))
			obs_sceneitem_select(hItem, true);
	}
	if (!QMetaObject::invokeMethod(mainWindow, "EditSceneItemName", Qt::DirectConnection))
		PLS_WARN(DUAL_OUTPUT_MODULE, "main window slot EditSceneItemName not invokable; rename skipped");
}

// Exact selection snapshot of a horizontal scene (top level + group children) so a
// sole-selection borrow can restore what the user had.
struct SavedSelection {
	OBSSource sceneHolder;
	std::vector<std::pair<obs_scene_t *, int64_t>> items;
};

SavedSelection saveHorizontalSelection(obs_scene_t *hScene)
{
	SavedSelection saved;
	saved.sceneHolder = OBSSource(obs_scene_get_source(hScene));
	obs_scene_enum_items(
		hScene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			auto saved = static_cast<SavedSelection *>(param);
			if (obs_sceneitem_selected(item))
				saved->items.emplace_back(obs_sceneitem_get_scene(item), obs_sceneitem_get_id(item));
			if (obs_sceneitem_is_group(item)) {
				if (obs_scene_t *groupScene = obs_sceneitem_group_get_scene(item)) {
					obs_scene_enum_items(
						groupScene,
						[](obs_scene_t *, obs_sceneitem_t *child, void *param) {
							auto saved = static_cast<SavedSelection *>(param);
							if (obs_sceneitem_selected(child))
								saved->items.emplace_back(obs_sceneitem_get_scene(child), obs_sceneitem_get_id(child));
							return true;
						},
						param);
				}
			}
			return true;
		},
		&saved);
	return saved;
}

// Copy/Paste Filters borrow the native slots so the vertical preview shares the
// frontend's filters clipboard (both directions) and the paste records an undo
// entry. The native slots act on the TOP selected list row - borrow-select the
// target as the only selection, invoke, then restore the previous selection.
void filtersViaSourcesListSlot(obs_sceneitem_t *vTarget, const char *slotName)
{
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	if (!mainWindow || !vTarget)
		return;
	OBSSource holder;
	obs_sceneitem_t *hItem = PLSDualOutputMirror::instance()->horizontalCounterpart(vTarget, holder);
	if (!hItem) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "no horizontal counterpart for the filters target; skipped");
		return;
	}
	obs_scene_t *hScene = obs_sceneitem_get_scene(hItem);
	const SavedSelection saved = saveHorizontalSelection(hScene);
	{
		PLSDualOutputMirror::ScopedEchoSuppression suppress;
		deselectHorizontalExcept(hScene, hItem);
		if (!obs_sceneitem_selected(hItem))
			obs_sceneitem_select(hItem, true);
	}
	if (!QMetaObject::invokeMethod(mainWindow, slotName, Qt::DirectConnection))
		PLS_WARN(DUAL_OUTPUT_MODULE, "main window slot %s not invokable; filters op skipped", slotName);
	{
		PLSDualOutputMirror::ScopedEchoSuppression suppress;
		const auto target = std::make_pair(hScene, obs_sceneitem_get_id(hItem));
		if (std::find(saved.items.begin(), saved.items.end(), target) == saved.items.end())
			obs_sceneitem_select(hItem, false);
		for (const auto &[scene, id] : saved.items) {
			if (obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id); item && !obs_sceneitem_selected(item))
				obs_sceneitem_select(item, true);
		}
	}
}

// Horizontal-side "Copy Transform" also fills the plugin's transform clipboard, so a
// vertical Paste Transform works after a horizontal copy (old PRISM's shared
// clipboard, h->v half). v->h stays impossible - the native paste reads a
// frontend-private struct (recorded limitation A2).
void ensureTransformClipboardHook()
{
	static bool hooked = false;
	if (hooked)
		return;
	if (QAction *action = mainWindowAction("actionCopyTransform")) {
		QObject::connect(action, &QAction::triggered, action, []() {
			// Mirror what the native copy just captured; it acts on the single
			// selected item (the action is enabled for exactly one).
			OBSSourceAutoRelease sceneSource = obs_frontend_get_current_scene();
			if (obs_scene_t *scene = sceneSource ? obs_scene_from_source(sceneSource) : nullptr) {
				const auto cands = collectSelectedCandidates(scene, true);
				if (cands.size() == 1 && cands[0].item) {
					obs_sceneitem_get_info2(cands[0].item, &s_copiedTransform);
					obs_sceneitem_get_crop(cands[0].item, &s_copiedCrop);
					s_hasCopiedTransform = true;
					s_lastCopyVertical = false; // the native buffer is the freshest again
				}
			}
		});
		hooked = true;
	}
}

// Horizontal-side "Copy Filters" must light up the vertical "Paste Filters" too;
// hook the shared action once (context = the action, so the hook lives with it).
void ensureFiltersClipboardHook()
{
	static bool hooked = false;
	if (hooked)
		return;
	if (QAction *action = mainWindowAction("actionCopyFilters")) {
		QObject::connect(action, &QAction::triggered, action, []() {
			// Resolve what the native copy just captured so the paste enable can
			// track the source's lifetime; the native copy only fires on a single
			// selection, so one candidate is the expected case.
			s_filtersClipboardSource = nullptr;
			s_filtersClipboardUnresolved = true;
			OBSSourceAutoRelease sceneSource = obs_frontend_get_current_scene();
			if (obs_scene_t *scene = sceneSource ? obs_scene_from_source(sceneSource) : nullptr) {
				const auto cands = collectSelectedCandidates(scene, true);
				if (cands.size() == 1 && cands[0].item) {
					s_filtersClipboardSource = OBSGetWeakRef(obs_sceneitem_get_source(cands[0].item));
					s_filtersClipboardUnresolved = false;
				}
			}
		});
		hooked = true;
	}
}

// The native edit-transform dialog's Reset button is hard-wired to the main
// window's HORIZONTAL reset slot (OBSBasicTransform ctor), which would reset the
// horizontal selection from a vertical dialog. Rewire it to the vertical reset.
// The frontend creates a fresh dialog per open, so this never touches a dialog
// opened from the horizontal side. Class-name coupling: degrade to a warning.
void rewireEditTransformReset()
{
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	if (!mainWindow)
		return;
	QDialog *dialog = nullptr;
	for (QDialog *cand : mainWindow->findChildren<QDialog *>()) {
		if (strcmp(cand->metaObject()->className(), "OBSBasicTransform") == 0 && cand->isVisible())
			dialog = cand;
	}
	QDialogButtonBox *buttonBox = dialog ? dialog->findChild<QDialogButtonBox *>() : nullptr;
	QPushButton *reset = buttonBox ? buttonBox->button(QDialogButtonBox::Reset) : nullptr;
	if (!reset) {
		// Fail safe: without the rewire the dialog keeps the horizontal Reset slot
		// AND the silent retarget-to-horizontal behavior (the exact hazards this
		// function removes) - close it rather than leave it half-wired.
		if (dialog) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "edit transform dialog reset button not found; closing the dialog (cannot be made vertical-safe)");
			dialog->close();
		} else {
			PLS_WARN(DUAL_OUTPUT_MODULE, "edit transform dialog not found; nothing to rewire");
		}
		return;
	}
	QObject::disconnect(reset, &QPushButton::clicked, nullptr, nullptr);
	QObject::connect(reset, &QPushButton::clicked, dialog, []() { withCurrentShadowScene([](obs_scene_t *scene) { resetTransformSelected(scene); }); });

	// The native dialog retargets itself when the horizontal scene or selection
	// changes (it listens to the H scene's item_select and follows scene switches) -
	// a vertical-opened dialog would silently start editing a HORIZONTAL item while
	// Reset and the undo snapshot below stay vertical. Its internal OBSSignal hookups
	// cannot be severed from outside, so close the dialog when its targeting basis
	// changes instead (old PRISM disabled the equivalent connection in-tree).
	if (QWidget *scenesList = mainWindow->findChild<QWidget *>(QStringLiteral("scenes")))
		QObject::connect(scenesList, SIGNAL(currentItemChanged(QListWidgetItem *, QListWidgetItem *)), dialog, SLOT(close()));
	if (auto sourcesList = mainWindow->findChild<QAbstractItemView *>(QStringLiteral("sources")); sourcesList && sourcesList->selectionModel())
		QObject::connect(sourcesList->selectionModel(), &QItemSelectionModel::selectionChanged, dialog, [dialog]() { dialog->close(); });

	// The dialog edits the vertical item, but the native dtor compares the HORIZONTAL
	// current scene (unchanged) so it records no undo entry for vertical edits. Capture
	// the shadow snapshot now and push the diff when the dialog closes.
	if (OBSSourceAutoRelease shadowSrc = PLSDualOutputMirror::instance()->currentShadowSceneSource()) {
		const std::string before = saveShadowTransformStates(obs_scene_from_source(shadowSrc), false);
		const std::string shadowUuid = obs_source_get_uuid(shadowSrc);
		QObject::connect(dialog, &QObject::destroyed, mainWindow, [before, shadowUuid]() {
			OBSSourceAutoRelease s = obs_get_source_by_uuid(shadowUuid.c_str());
			if (!s)
				return;
			pushTransformUndo(obs_scene_from_source(s), undoName("Undo.Transform", QString::fromUtf8(obs_source_get_name(s))), before, false);
		});
	}
}

void resizeOutputToSource(QWidget *parent, obs_source_t *source)
{
	// Same effect as the frontend slot: round like ResizeOutputSizeOfSource (width up
	// to a multiple of 4, height to a multiple of 2 - the raw value would persist an
	// odd size libobs then masks differently), persist the four Video keys, reset the
	// main video, and fit the vertical selection like the native FitToScreen step.
	// The plugin's video_reset hook flips the vertical canvas to follow. NOT
	// replicated (frontend-private, no plugin entry point): ResetOutputs().
	// The VERTICAL canvas is the flipped main canvas, and this entry point sizes the
	// VERTICAL output to the source - so the main configuration gets the SWAPPED
	// source size (writing it unswapped would give the vertical canvas the source's
	// opposite orientation). Rounding applies to the main values being persisted.
	uint32_t width = ((obs_source_get_height(source) + 3) / 4) * 4;
	uint32_t height = ((obs_source_get_width(source) + 1) / 2) * 2;
	if (width < 32 || height < 32 || width > 16384 || height > 16384) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "resize output rejected: source size %ux%u out of range", width, height);
		return;
	}
	// Same wording as the landscape (native OBSBasic) resize-output prompt: the Text
	// line plus the Continue sentence, so both sides of dual output read identically.
	const auto clicked = pls_alert_view(parent, frontendText("ResizeOutputSizeOfSource", "Resize output (source size)"),
					    frontendText("ResizeOutputSizeOfSource.Text", "The base and output resolutions will be resized to the size of the current source.") +
						    QStringLiteral("\n\n") +
						    frontendText("ResizeOutputSizeOfSource.Continue", "Do you want to continue?"),
					    {{QDialogButtonBox::Yes, frontendText("Yes", "Yes")}, {QDialogButtonBox::No, frontendText("No", "No")}}, QDialogButtonBox::No);
	if (clicked != QDialogButtonBox::Yes)
		return;
	obs_video_info ovi;
	if (!obs_get_video_info(&ovi))
		return;
	const uint32_t prevBaseW = ovi.base_width, prevBaseH = ovi.base_height;
	const uint32_t prevOutW = ovi.output_width, prevOutH = ovi.output_height;
	config_t *config = obs_frontend_get_profile_config();
	const auto persist = [config](uint32_t bw, uint32_t bh, uint32_t ow, uint32_t oh) {
		if (!config)
			return;
		config_set_uint(config, "Video", "BaseCX", bw);
		config_set_uint(config, "Video", "BaseCY", bh);
		config_set_uint(config, "Video", "OutputCX", ow);
		config_set_uint(config, "Video", "OutputCY", oh);
		config_save_safe(config, "tmp", nullptr);
	};
	persist(width, height, width, height);
	ovi.base_width = width;
	ovi.base_height = height;
	ovi.output_width = width;
	ovi.output_height = height;
	if (const int code = obs_reset_video(&ovi); code != OBS_VIDEO_SUCCESS) {
		// Roll the persisted config back - a failed reset must not leave an unusable
		// resolution to be picked up on the next launch.
		persist(prevBaseW, prevBaseH, prevOutW, prevOutH);
		PLS_WARN(DUAL_OUTPUT_MODULE, "resize output to source size failed: obs_reset_video code %d (config rolled back)", code);
		return;
	}
	PLS_INFO(DUAL_OUTPUT_MODULE, "output resized to %ux%u from the vertical preview menu", width, height);
	// Native follow-up: FitToScreen on the selection (vertical entry point -> the
	// vertical selection fits the flipped canvas). Queued: the vertical canvas flip
	// itself runs from the queued video_reset handler and must land first.
	pls_async_call_mt([]() { withCurrentShadowScene([](obs_scene_t *scene) { fitSelectedToScreen(scene, OBS_BOUNDS_SCALE_INNER); }); });
}

/* --- Screenshots ---------------------------------------------------- */
/* Self-contained replica of the frontend's ScreenshotObj (not linkable): tick 0
 * renders into a texrender, tick 1 stages, tick 2 maps + copies, then the save hops
 * to the UI thread. Spreading the stages across ticks avoids stalling the GPU on
 * the staging copy. SDR only (PNG); HDR content is rendered through the canvas/
 * source as-is - documented simplification vs the frontend's JXR path. */

struct ScreenshotTask {
	OBSWeakSource weakSource;       // set for a source screenshot
	obs_canvas_t *canvas = nullptr; // set (owned ref) for a canvas screenshot
	gs_texrender_t *texrender = nullptr;
	gs_stagesurf_t *stagesurf = nullptr;
	uint32_t cx = 0;
	uint32_t cy = 0;
	int stage = 0;
	bool failed = false;
	QImage image;
	QString savePath;       // reserved output path (released in destroyScreenshotTask)
	std::thread saveThread; // joinable PNG encode/write worker (joined before delete)
};

// Module-lifetime registry: a task is referenced by a global tick callback, a save
// thread and queued UI lambdas - none of which libobs cancels at module unload.
// shutdownScreenshots() (obs_module_unload) stops the first two; queued lambdas can
// no longer run once the event loop is gone.
std::mutex s_screenshotTasksMutex;
std::vector<ScreenshotTask *> s_screenshotTasks;
bool s_screenshotsShutdown = false;

// Paths already handed to a save worker but not necessarily written yet. The dedup
// loop below treats them like existing files: the filename format is second-precision,
// so two shots inside the same second would otherwise both pass QFile::exists() (the
// first worker has not created its file yet) and race on one PNG. The frontend has the
// same gap; ours is wider because the encode+write moved off the UI thread.
std::mutex s_screenshotPathsMutex;
std::vector<QString> s_reservedScreenshotPaths;

void releaseScreenshotPath(const QString &path)
{
	if (path.isEmpty())
		return;
	std::lock_guard lock(s_screenshotPathsMutex);
	if (auto it = std::find(s_reservedScreenshotPaths.begin(), s_reservedScreenshotPaths.end(), path); it != s_reservedScreenshotPaths.end())
		s_reservedScreenshotPaths.erase(it);
}

void destroyScreenshotTask(ScreenshotTask *task)
{
	{
		std::lock_guard lock(s_screenshotTasksMutex);
		if (auto it = std::find(s_screenshotTasks.begin(), s_screenshotTasks.end(), task); it != s_screenshotTasks.end())
			s_screenshotTasks.erase(it);
	}
	releaseScreenshotPath(task->savePath);
	if (task->saveThread.joinable())
		task->saveThread.join(); // already finished (the completion lambda is queued as its last step)
	if (task->canvas) {
		obs_canvas_release(task->canvas);
		task->canvas = nullptr;
	}
	pls_delete(task);
}

// Output path per the frontend rules: recording folder, "Screenshot " prefix
// inserted after the format's last path separator, formatted via libobs, " (%d)"
// dedup unless overwrite is enabled. Qt file APIs keep non-ASCII paths safe.
QString screenshotFilePath()
{
	config_t *config = obs_frontend_get_profile_config();
	if (!config)
		return QString();
	const char *mode = config_get_string(config, "Output", "Mode");
	const char *recType = config_get_string(config, "AdvOut", "RecType");
	const char *advPath = (recType && strcmp(recType, "Standard") != 0) ? config_get_string(config, "AdvOut", "FFFilePath") : config_get_string(config, "AdvOut", "RecFilePath");
	const char *recPath = (mode && strcmp(mode, "Advanced") == 0) ? advPath : config_get_string(config, "SimpleOutput", "FilePath");
	const bool noSpace = config_get_bool(config, "SimpleOutput", "FileNameWithoutSpace");
	const char *format = config_get_string(config, "Output", "FilenameFormatting");
	const bool overwrite = config_get_bool(config, "Output", "OverwriteIfExists");
	if (!recPath || !*recPath || !QDir(QString::fromUtf8(recPath)).exists()) {
		// Frontend parity: a missing recording folder warns and aborts; only
		// format-introduced subfolders are auto-created further down. Native
		// QMessageBox so the dialog looks exactly like the horizontal one.
		PLS_WARN(DUAL_OUTPUT_MODULE, "screenshot aborted: recording path missing or invalid");
		auto parent = static_cast<QWidget *>(obs_frontend_get_main_window());
		QMessageBox::warning(parent, frontendText("Output.BadPath.Title", "Bad Path"),
				     frontendText("Output.BadPath.Text", "The configured file output path is invalid. Please select a valid file output path in Settings."));
		return QString();
	}

	QString fmt = QString::fromUtf8(format && *format ? format : "%CCYY-%MM-%DD %hh-%mm-%ss");
	const int insertPos = qMax(fmt.lastIndexOf(QLatin1Char('/')), fmt.lastIndexOf(QLatin1Char('\\'))) + 1;
	fmt.insert(insertPos, QStringLiteral("Screenshot "));

	char *filename = os_generate_formatted_filename("png", !noSpace, fmt.toUtf8().constData());
	QString path = QString::fromUtf8(recPath);
	if (!path.endsWith(QLatin1Char('/')) && !path.endsWith(QLatin1Char('\\')))
		path += QLatin1Char('/');
	path += QString::fromUtf8(filename);
	bfree(filename);

	QDir().mkpath(QFileInfo(path).absolutePath()); // the format may introduce subfolders
	const QFileInfo info(path);
	const QString dir = info.absolutePath();
	const QString stem = info.completeBaseName();
	// Check and reserve under one lock, or two shots could still agree on a path
	// between the check and the reservation. An in-flight path is skipped even with
	// overwrite enabled: overwriting a FINISHED file is what the user asked for, two
	// workers writing one file at once is corruption.
	std::lock_guard lock(s_screenshotPathsMutex);
	const auto reserved = [](const QString &candidate) {
		return std::find(s_reservedScreenshotPaths.begin(), s_reservedScreenshotPaths.end(), candidate) != s_reservedScreenshotPaths.end();
	};
	int index = 1;
	while ((!overwrite && QFile::exists(path)) || reserved(path))
		path = dir + QLatin1Char('/') + stem + (noSpace ? QStringLiteral("_(%1)") : QStringLiteral(" (%1)")).arg(++index) + QStringLiteral(".png");
	s_reservedScreenshotPaths.push_back(path);
	return path;
}

void finishScreenshot(ScreenshotTask *task)
{
	// UI thread: config reads (and the bad-path dialog) stay off the graphics thread.
	if (task->failed || task->image.isNull()) {
		destroyScreenshotTask(task);
		return;
	}
	const QString path = screenshotFilePath();
	if (path.isEmpty()) {
		destroyScreenshotTask(task);
		return;
	}
	task->savePath = path; // reserved by screenshotFilePath; destroyScreenshotTask releases it
	// Frontend parity (ScreenshotObj::Save -> MuxAndFinish worker thread): the PNG
	// encode + disk write would stall the UI thread on large canvases, so they run
	// on their own thread; only the toast hops back. Joinable (not detached) so
	// shutdownScreenshots can wait it out at module unload.
	task->saveThread = std::thread([task, path]() {
		const bool saved = task->image.save(path);
		pls_async_call_mt([task, path, saved]() {
			if (saved) {
				PLS_INFO(DUAL_OUTPUT_MODULE, "screenshot saved (%ux%u)", task->cx, task->cy);
				// Frontend parity: same status-bar toast, same translated key, 10 s.
				// The frontend status bar SHADOWS QStatusBar::showMessage with its own
				// public slot writing into a custom message label (the base-class message
				// area sits behind its permanent widget) - invoke the derived slot by
				// name (same-thread direct call, not a thread hop).
				auto mainWindow = qobject_cast<QMainWindow *>(static_cast<QWidget *>(obs_frontend_get_main_window()));
				if (QStatusBar *statusBar = mainWindow ? mainWindow->statusBar() : nullptr; statusBar) {
					const QString message = frontendText("Basic.StatusBar.ScreenshotSavedTo", "Screenshot saved to '%1'").arg(path);
					if (!QMetaObject::invokeMethod(statusBar, "showMessage", Qt::DirectConnection, Q_ARG(QString, message), Q_ARG(int, 10000)))
						PLS_WARN(DUAL_OUTPUT_MODULE, "status bar showMessage slot not invokable; toast skipped");
				}
			} else {
				PLS_WARN(DUAL_OUTPUT_MODULE, "screenshot save failed");
			}
			destroyScreenshotTask(task);
		});
	});
}

void screenshotTick(void *param, float)
{
	auto task = static_cast<ScreenshotTask *>(param);

	obs_enter_graphics();
	switch (task->stage) {
	case 0: {
		OBSSourceAutoRelease source = OBSGetStrongRef(task->weakSource);
		if (source) {
			task->cx = obs_source_get_width(source);
			task->cy = obs_source_get_height(source);
		} else if (task->canvas) {
			obs_video_info ovi;
			if (obs_canvas_get_video_info(task->canvas, &ovi)) {
				task->cx = ovi.base_width;
				task->cy = ovi.base_height;
			}
		}
		if (!task->cx || !task->cy) {
			PLS_WARN(DUAL_OUTPUT_MODULE, "screenshot skipped: invalid target size");
			task->failed = true;
			break;
		}
		task->texrender = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		task->stagesurf = gs_stagesurface_create(task->cx, task->cy, GS_RGBA);
		// GPU allocation can fail (device removed / OOM); staging a null texture next
		// tick would hand invalid handles to the graphics API.
		if (!task->texrender || !task->stagesurf || !gs_texrender_begin(task->texrender, task->cx, task->cy)) {
			task->failed = true;
			break;
		}
		{
			vec4 zero;
			vec4_zero(&zero);
			gs_clear(GS_CLEAR_COLOR, &zero, 0.0f, 0);
			gs_ortho(0.0f, float(task->cx), 0.0f, float(task->cy), -100.0f, 100.0f);
			gs_blend_state_push();
			gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
			if (source) {
				// The activation chain drives async sources (same as the frontend).
				obs_source_inc_showing(source);
				obs_source_video_render(source);
				obs_source_dec_showing(source);
			} else {
				obs_render_canvas_texture(task->canvas);
			}
			gs_blend_state_pop();
			gs_texrender_end(task->texrender);
		}
		break;
	}
	case 1:
		gs_stage_texture(task->stagesurf, gs_texrender_get_texture(task->texrender));
		break;
	case 2: {
		uint8_t *data = nullptr;
		uint32_t linesize = 0;
		if (gs_stagesurface_map(task->stagesurf, &data, &linesize)) {
			task->image = QImage(int(task->cx), int(task->cy), QImage::Format_RGBX8888);
			const int rowBytes = task->image.bytesPerLine();
			for (uint32_t y = 0; y < task->cy; y++)
				memcpy(task->image.scanLine(int(y)), data + size_t(y) * linesize, size_t(rowBytes));
			gs_stagesurface_unmap(task->stagesurf);
		} else {
			task->failed = true;
		}
		break;
	}
	}

	const bool done = task->failed || task->stage >= 2;
	if (done) {
		gs_stagesurface_destroy(task->stagesurf);
		gs_texrender_destroy(task->texrender);
		task->stagesurf = nullptr;
		task->texrender = nullptr;
	}
	obs_leave_graphics();

	if (done) {
		obs_remove_tick_callback(screenshotTick, task);
		if (task->canvas) {
			obs_canvas_release(task->canvas);
			task->canvas = nullptr;
		}
		pls_async_call_mt([task]() { finishScreenshot(task); });
	} else {
		task->stage++;
	}
}

void startScreenshot(obs_source_t *source, obs_canvas_t *canvas)
{
	auto task = pls_new<ScreenshotTask>();
	if (source)
		task->weakSource = OBSGetWeakRef(source);
	else if (canvas)
		task->canvas = obs_canvas_get_ref(canvas);
	bool accepted = false;
	{
		std::lock_guard lock(s_screenshotTasksMutex);
		if (!s_screenshotsShutdown) {
			s_screenshotTasks.push_back(task);
			accepted = true;
		}
	}
	if (!accepted) { // module unload already started
		if (task->canvas)
			obs_canvas_release(task->canvas);
		pls_delete(task);
		return;
	}
	obs_add_tick_callback(screenshotTick, task);
}
}

void PLSDualOutputPreview::shutdownScreenshots()
{
	std::vector<ScreenshotTask *> tasks;
	{
		std::lock_guard lock(s_screenshotTasksMutex);
		s_screenshotsShutdown = true;
		tasks = s_screenshotTasks;
	}
	// Runs on the main thread after the event loop ended (obs_module_unload): the
	// queued UI lambdas owning in-flight tasks can never run again, so only the
	// module-unsafe holders are stopped - the global tick callback and the save
	// thread. The task structs stay owned by their dead lambdas: a bounded one-time
	// leak at exit, deliberately not freed here (freeing would double delete if the
	// queue did run one).
	for (ScreenshotTask *task : tasks) {
		obs_remove_tick_callback(screenshotTick, task); // no-op when already removed
		if (task->saveThread.joinable())
			task->saveThread.join();
	}
}

namespace {

// Selection facts the menu structure depends on. Locked items are included, like
// the native menu (only transform-level entries grey on lock); the enabled-state
// fields mirror the native UpdateEditMenu computation.
struct MenuSelection {
	std::vector<SelectedCandidate> candidates; // locked included
	obs_sceneitem_t *target = nullptr;         // topmost selected item
	obs_source_t *targetSource = nullptr;      // borrowed pointer, valid while the menu builds
	OBSSource retainedTargetSource;            // keeps a rerouted group target alive
	bool hasVideo = false;
	bool hasAudio = false;
	bool isAsyncVideo = false;
	bool hasInteraction = false;
	bool targetLocked = false;
	int totalCount = 0;
	int videoCount = 0;
	bool anyUnlockedVideo = false; // native canTransformMultiple
	// Native grouping conditions: Group when every selected item is a top-level
	// non-group (>= 1 suffices), Ungroup when every selected item is a group.
	bool allTopLevelNonGroup = false;
	bool allTopLevelGroups = false;
};

MenuSelection gatherMenuSelection(obs_scene_t *scene)
{
	MenuSelection sel;
	if (!scene)
		return sel;
	sel.candidates = collectSelectedCandidates(scene, true);
	if (sel.candidates.empty())
		return sel;
	sel.target = sel.candidates.back().item; // enumeration is bottom-up: back() = topmost
	sel.targetSource = obs_sceneitem_get_source(sel.target);
	sel.targetLocked = obs_sceneitem_locked(sel.target);
	if (obs_sceneitem_is_group(sel.target)) {
		// A mirrored group wraps its own vertical group source; source-level entries
		// (rename / filters / resize output) must hit the user's horizontal group or
		// they would edit the shadow implementation detail instead.
		OBSSource holder;
		if (obs_sceneitem_t *hItem = PLSDualOutputMirror::instance()->horizontalCounterpart(sel.target, holder); hItem && obs_sceneitem_get_source(hItem)) {
			sel.retainedTargetSource = OBSSource(obs_sceneitem_get_source(hItem));
			sel.targetSource = sel.retainedTargetSource;
		}
	}
	const uint32_t flags = sel.targetSource ? obs_source_get_output_flags(sel.targetSource) : 0;
	sel.hasVideo = (flags & OBS_SOURCE_VIDEO) != 0;
	sel.hasAudio = (flags & OBS_SOURCE_AUDIO) != 0;
	sel.isAsyncVideo = (flags & OBS_SOURCE_ASYNC_VIDEO) == OBS_SOURCE_ASYNC_VIDEO;
	sel.hasInteraction = (flags & OBS_SOURCE_INTERACTION) != 0;
	sel.totalCount = int(sel.candidates.size());
	sel.allTopLevelNonGroup = true;
	sel.allTopLevelGroups = true;
	for (const auto &cand : sel.candidates) {
		obs_source_t *source = obs_sceneitem_get_source(cand.item);
		const uint32_t candFlags = source ? obs_source_get_output_flags(source) : 0;
		const bool video = (candFlags & OBS_SOURCE_VIDEO) != 0;
		if (video)
			sel.videoCount++;
		if (video && !obs_sceneitem_locked(cand.item))
			sel.anyUnlockedVideo = true;
		if (cand.inGroup) {
			sel.allTopLevelNonGroup = false;
			sel.allTopLevelGroups = false;
		} else if (obs_sceneitem_is_group(cand.item)) {
			sel.allTopLevelNonGroup = false;
		} else {
			sel.allTopLevelGroups = false;
		}
	}
	return sel;
}

QMenu *addDisabledSubmenu(QMenu &parent, const QString &title, const char *objectName)
{
	QMenu *menu = parent.addMenu(title);
	menu->setObjectName(QString::fromUtf8(objectName));
	menu->setEnabled(false);
	return menu;
}

// Preview projector submenu: fullscreen per monitor + windowed, opening our own
// canvas projector windows (frontend projectors cannot target the canvas output).
void buildPreviewProjectorMenu(QMenu &parent)
{
	QMenu *menu = parent.addMenu(frontendText("Projector.Open.Preview", "Open Preview Projector"));
	menu->setObjectName(QStringLiteral("dualOutputPreviewProjectorMenu"));
	const auto screens = QGuiApplication::screens();
	for (int i = 0; i < screens.size(); i++) {
		QAction *action = menu->addAction(PLSDualOutputProjector::formatMonitor(i, screens[i]));
		action->setObjectName(QStringLiteral("dualOutputProjectorFullscreenAction"));
		QObject::connect(action, &QAction::triggered, menu, [i]() { PLSDualOutputManager::instance()->openPreviewProjector(i); });
	}
	menu->addSeparator();
	QAction *windowed = menu->addAction(frontendText("Projector.Window", "Windowed Projector"));
	windowed->setObjectName(QStringLiteral("dualOutputProjectorWindowedAction"));
	QObject::connect(windowed, &QAction::triggered, menu, []() { PLSDualOutputManager::instance()->openPreviewProjector(-1); });
}

void buildProgramProjectorMenu(QMenu &parent)
{
	QMenu *menu = parent.addMenu(frontendText("Projector.Open.Program", "Open Program Projector"));
	menu->setObjectName(QStringLiteral("dualOutputProgramProjectorMenu"));
	const auto screens = QGuiApplication::screens();
	for (int i = 0; i < screens.size(); i++) {
		QAction *action = menu->addAction(PLSDualOutputProjector::formatMonitor(i, screens[i]));
		action->setObjectName(QStringLiteral("dualOutputProgramProjectorFullscreenAction"));
		QObject::connect(action, &QAction::triggered, menu, [i]() { PLSDualOutputManager::instance()->openPreviewProjector(i); });
	}
	menu->addSeparator();
	QAction *windowed = menu->addAction(frontendText("Projector.Window", "Windowed Projector"));
	windowed->setObjectName(QStringLiteral("dualOutputProgramProjectorWindowedAction"));
	QObject::connect(windowed, &QAction::triggered, menu, []() { PLSDualOutputManager::instance()->openPreviewProjector(-1); });
}

void buildScaleFilteringMenu(QMenu &parent, obs_sceneitem_t *item)
{
	QMenu *menu = parent.addMenu(frontendText("ScaleFiltering", "Scale Filtering"));
	menu->setObjectName(QStringLiteral("dualOutputScaleFilteringMenu"));
	const struct {
		const char *key;
		const char *fallback;
		const char *objectName;
		enum obs_scale_type value;
	} entries[] = {
		{"Disable", "Disable", "dualOutputScaleFilterDisableAction", OBS_SCALE_DISABLE},
		{"ScaleFiltering.Point", "Point", "dualOutputScaleFilterPointAction", OBS_SCALE_POINT},
		{"ScaleFiltering.Bilinear", "Bilinear", "dualOutputScaleFilterBilinearAction", OBS_SCALE_BILINEAR},
		{"ScaleFiltering.Bicubic", "Bicubic", "dualOutputScaleFilterBicubicAction", OBS_SCALE_BICUBIC},
		{"ScaleFiltering.Lanczos", "Lanczos", "dualOutputScaleFilterLanczosAction", OBS_SCALE_LANCZOS},
		{"ScaleFiltering.Area", "Area", "dualOutputScaleFilterAreaAction", OBS_SCALE_AREA},
	};
	const enum obs_scale_type current = obs_sceneitem_get_scale_filter(item);
	for (const auto &entry : entries) {
		QAction *action = menu->addAction(frontendText(entry.key, entry.fallback));
		action->setObjectName(QString::fromUtf8(entry.objectName));
		action->setCheckable(true);
		action->setChecked(current == entry.value);
		QObject::connect(action, &QAction::triggered, menu, [target = OBSSceneItem(item), value = entry.value]() {
			const int oldVal = int(obs_sceneitem_get_scale_filter(target));
			obs_sceneitem_set_scale_filter(target, value);
			obs_scene_t *sc = obs_sceneitem_get_scene(target);
			pushItemPropUndo(target, oldVal, int(value), scaleFilterUndoRedo, "Undo.ScaleFiltering", QString::fromUtf8(obs_source_get_name(obs_sceneitem_get_source(target))),
					 sc ? QString::fromUtf8(obs_source_get_name(obs_scene_get_source(sc))) : QString());
		});
	}
}

void buildBlendingModeMenu(QMenu &parent, obs_sceneitem_t *item)
{
	QMenu *menu = parent.addMenu(frontendText("BlendingMode", "Blending Mode"));
	menu->setObjectName(QStringLiteral("dualOutputBlendingModeMenu"));
	const struct {
		const char *key;
		const char *fallback;
		const char *objectName;
		enum obs_blending_type value;
	} entries[] = {
		{"BlendingMode.Normal", "Normal", "dualOutputBlendNormalAction", OBS_BLEND_NORMAL},
		{"BlendingMode.Additive", "Additive", "dualOutputBlendAdditiveAction", OBS_BLEND_ADDITIVE},
		{"BlendingMode.Subtract", "Subtract", "dualOutputBlendSubtractAction", OBS_BLEND_SUBTRACT},
		{"BlendingMode.Screen", "Screen", "dualOutputBlendScreenAction", OBS_BLEND_SCREEN},
		{"BlendingMode.Multiply", "Multiply", "dualOutputBlendMultiplyAction", OBS_BLEND_MULTIPLY},
		{"BlendingMode.Lighten", "Lighten", "dualOutputBlendLightenAction", OBS_BLEND_LIGHTEN},
		{"BlendingMode.Darken", "Darken", "dualOutputBlendDarkenAction", OBS_BLEND_DARKEN},
	};
	const enum obs_blending_type current = obs_sceneitem_get_blending_mode(item);
	for (const auto &entry : entries) {
		QAction *action = menu->addAction(frontendText(entry.key, entry.fallback));
		action->setObjectName(QString::fromUtf8(entry.objectName));
		action->setCheckable(true);
		action->setChecked(current == entry.value);
		QObject::connect(action, &QAction::triggered, menu, [target = OBSSceneItem(item), value = entry.value]() {
			const int oldVal = int(obs_sceneitem_get_blending_mode(target));
			obs_sceneitem_set_blending_mode(target, value);
			obs_scene_t *sc = obs_sceneitem_get_scene(target);
			pushItemPropUndo(target, oldVal, int(value), blendModeUndoRedo, "Undo.BlendingMode", QString::fromUtf8(obs_source_get_name(obs_sceneitem_get_source(target))),
					 sc ? QString::fromUtf8(obs_source_get_name(obs_scene_get_source(sc))) : QString());
		});
	}
}

void buildBlendingMethodMenu(QMenu &parent, obs_sceneitem_t *item)
{
	QMenu *menu = parent.addMenu(frontendText("BlendingMethod", "Blending Method"));
	menu->setObjectName(QStringLiteral("dualOutputBlendingMethodMenu"));
	const struct {
		const char *key;
		const char *fallback;
		const char *objectName;
		enum obs_blending_method value;
	} entries[] = {
		{"BlendingMethod.Default", "Default", "dualOutputBlendMethodDefaultAction", OBS_BLEND_METHOD_DEFAULT},
		{"BlendingMethod.SrgbOff", "SRGB Off", "dualOutputBlendMethodSrgbOffAction", OBS_BLEND_METHOD_SRGB_OFF},
	};
	const enum obs_blending_method current = obs_sceneitem_get_blending_method(item);
	for (const auto &entry : entries) {
		QAction *action = menu->addAction(frontendText(entry.key, entry.fallback));
		action->setObjectName(QString::fromUtf8(entry.objectName));
		action->setCheckable(true);
		action->setChecked(current == entry.value);
		QObject::connect(action, &QAction::triggered, menu, [target = OBSSceneItem(item), value = entry.value]() {
			const int oldVal = int(obs_sceneitem_get_blending_method(target));
			obs_sceneitem_set_blending_method(target, value);
			obs_scene_t *sc = obs_sceneitem_get_scene(target);
			pushItemPropUndo(target, oldVal, int(value), blendMethodUndoRedo, "Undo.BlendingMethod", QString::fromUtf8(obs_source_get_name(obs_sceneitem_get_source(target))),
					 sc ? QString::fromUtf8(obs_source_get_name(obs_scene_get_source(sc))) : QString());
		});
	}
}

void buildDeinterlacingMenu(QMenu &parent, obs_source_t *source)
{
	// Deinterlacing lives on the shared source, so it intentionally affects both
	// previews (native semantics: the same source object everywhere).
	QMenu *menu = parent.addMenu(frontendText("Deinterlacing", "Deinterlacing"));
	menu->setObjectName(QStringLiteral("dualOutputDeinterlacingMenu"));
	const struct {
		const char *key;
		const char *fallback;
		const char *objectName;
		enum obs_deinterlace_mode value;
	} modes[] = {
		{"Disable", "Disable", "dualOutputDeinterlaceDisableAction", OBS_DEINTERLACE_MODE_DISABLE},
		{"Deinterlacing.Discard", "Discard", "dualOutputDeinterlaceDiscardAction", OBS_DEINTERLACE_MODE_DISCARD},
		{"Deinterlacing.Retro", "Retro", "dualOutputDeinterlaceRetroAction", OBS_DEINTERLACE_MODE_RETRO},
		{"Deinterlacing.Blend", "Blend", "dualOutputDeinterlaceBlendAction", OBS_DEINTERLACE_MODE_BLEND},
		{"Deinterlacing.Blend2x", "Blend 2x", "dualOutputDeinterlaceBlend2xAction", OBS_DEINTERLACE_MODE_BLEND_2X},
		{"Deinterlacing.Linear", "Linear", "dualOutputDeinterlaceLinearAction", OBS_DEINTERLACE_MODE_LINEAR},
		{"Deinterlacing.Linear2x", "Linear 2x", "dualOutputDeinterlaceLinear2xAction", OBS_DEINTERLACE_MODE_LINEAR_2X},
		{"Deinterlacing.Yadif", "Yadif", "dualOutputDeinterlaceYadifAction", OBS_DEINTERLACE_MODE_YADIF},
		{"Deinterlacing.Yadif2x", "Yadif 2x", "dualOutputDeinterlaceYadif2xAction", OBS_DEINTERLACE_MODE_YADIF_2X},
	};
	const enum obs_deinterlace_mode currentMode = obs_source_get_deinterlace_mode(source);
	for (const auto &entry : modes) {
		QAction *action = menu->addAction(frontendText(entry.key, entry.fallback));
		action->setObjectName(QString::fromUtf8(entry.objectName));
		action->setCheckable(true);
		action->setChecked(currentMode == entry.value);
		QObject::connect(action, &QAction::triggered, menu, [target = OBSSource(source), value = entry.value]() {
			const int oldVal = int(obs_source_get_deinterlace_mode(target));
			obs_source_set_deinterlace_mode(target, value);
			pushSourcePropUndo(target, oldVal, int(value), deinterlaceModeUndoRedo, "Undo.DeinterlacingMode", QString::fromUtf8(obs_source_get_name(target)));
		});
	}
	menu->addSeparator();
	const struct {
		const char *key;
		const char *fallback;
		const char *objectName;
		enum obs_deinterlace_field_order value;
	} orders[] = {
		{"Deinterlacing.TopFieldFirst", "Top Field First", "dualOutputDeinterlaceTopFieldAction", OBS_DEINTERLACE_FIELD_ORDER_TOP},
		{"Deinterlacing.BottomFieldFirst", "Bottom Field First", "dualOutputDeinterlaceBottomFieldAction", OBS_DEINTERLACE_FIELD_ORDER_BOTTOM},
	};
	const enum obs_deinterlace_field_order currentOrder = obs_source_get_deinterlace_field_order(source);
	for (const auto &entry : orders) {
		QAction *action = menu->addAction(frontendText(entry.key, entry.fallback));
		action->setObjectName(QString::fromUtf8(entry.objectName));
		action->setCheckable(true);
		action->setChecked(currentOrder == entry.value);
		QObject::connect(action, &QAction::triggered, menu, [target = OBSSource(source), value = entry.value]() {
			const int oldVal = int(obs_source_get_deinterlace_field_order(target));
			obs_source_set_deinterlace_field_order(target, value);
			pushSourcePropUndo(target, oldVal, int(value), deinterlaceOrderUndoRedo, "Undo.DeinterlacingOrder", QString::fromUtf8(obs_source_get_name(target)));
		});
	}
}

// Shortcut COLUMN parity for the context menu. The native menu reuses the main-window
// QActions, whose shortcuts render as the menu's right-aligned column. Our actions are
// transient menu-locals: a real setShortcut here would duplicate the identical
// main-window binding (Qt ambiguous shortcut - neither action fires), and the keys are
// already functional via handleEditShortcut. So only the display column is replicated
// (the '\t' suffix is what QStyle renders as the shortcut column).
QString withShortcutText(const QString &text, const char *sequence)
{
	return text + QLatin1Char('\t') + QKeySequence(QString::fromUtf8(sequence)).toString(QKeySequence::NativeText);
}

void buildOrderMenu(QMenu &parent)
{
	QMenu *menu = parent.addMenu(frontendText("Basic.MainMenu.Edit.Order", "Order"));
	menu->setObjectName(QStringLiteral("dualOutputOrderMenu"));
	const struct {
		const char *key;
		const char *fallback;
		const char *objectName;
		const char *slotName; // native slot: undo entry + native top-item semantics
		const char *shortcut; // OBSBasic.ui binding, display only
		bool separatorBefore;
	} entries[] = {
		{"Basic.MainMenu.Edit.Order.MoveUp", "Move Up", "dualOutputOrderMoveUpAction", "on_actionMoveUp_triggered", "Ctrl+Up", false},
		{"Basic.MainMenu.Edit.Order.MoveDown", "Move Down", "dualOutputOrderMoveDownAction", "on_actionMoveDown_triggered", "Ctrl+Down", false},
		{"Basic.MainMenu.Edit.Order.MoveToTop", "Move to Top", "dualOutputOrderMoveToTopAction", "on_actionMoveToTop_triggered", "Ctrl+Home", true},
		{"Basic.MainMenu.Edit.Order.MoveToBottom", "Move to Bottom", "dualOutputOrderMoveToBottomAction", "on_actionMoveToBottom_triggered", "Ctrl+End", false},
	};
	for (const auto &entry : entries) {
		if (entry.separatorBefore)
			menu->addSeparator();
		QAction *action = menu->addAction(withShortcutText(frontendText(entry.key, entry.fallback), entry.shortcut));
		action->setObjectName(QString::fromUtf8(entry.objectName));
		QObject::connect(action, &QAction::triggered, menu,
				 [slotName = entry.slotName]() { withCurrentShadowScene([slotName](obs_scene_t *scene) { reorderSelectionViaNative(scene, slotName); }); });
	}
}

void buildTransformMenu(QMenu &parent, const MenuSelection &sel)
{
	QMenu *transformMenu = parent.addMenu(frontendText("Basic.MainMenu.Edit.Transform", "Transform"));
	transformMenu->setObjectName(QStringLiteral("dualOutputTransformMenu"));

	const auto addAction = [transformMenu](const char *key, const char *fallback, const char *objectName, auto handler, const char *shortcut = nullptr) {
		QString text = frontendText(key, fallback);
		if (shortcut)
			text = withShortcutText(text, shortcut); // display only, see withShortcutText
		QAction *action = transformMenu->addAction(text);
		action->setObjectName(QString::fromUtf8(objectName));
		QObject::connect(action, &QAction::triggered, transformMenu, handler);
		return action;
	};

	// Native UpdateEditMenu semantics: "single" = exactly one selected item and it
	// is a video item; multi-item transforms need at least one unlocked video item.
	const bool single = sel.totalCount == 1 && sel.videoCount == 1;
	const bool multi = sel.anyUnlockedVideo;
	addAction(
		"Basic.MainMenu.Edit.Transform.EditTransform", "Edit Transform", "dualOutputEditTransformAction",
		[item = OBSSceneItem(sel.target)]() {
			obs_frontend_open_sceneitem_edit_transform(item);
			rewireEditTransformReset();
		},
		"Ctrl+E")
		->setEnabled(single && !sel.targetLocked);
	addAction(
		"Basic.MainMenu.Edit.Transform.CopyTransform", "Copy Transform", "dualOutputCopyTransformAction",
		[item = OBSSceneItem(sel.target)]() {
			obs_sceneitem_get_info2(item, &s_copiedTransform);
			obs_sceneitem_get_crop(item, &s_copiedCrop);
			noteVerticalTransformCopied();
		},
		"Ctrl+Shift+C")
		->setEnabled(single);
	addAction(
		"Basic.MainMenu.Edit.Transform.PasteTransform", "Paste Transform", "dualOutputPasteTransformAction",
		[]() { withCurrentShadowScene([](obs_scene_t *scene) { pasteTransformToSelection(scene); }); }, "Ctrl+Shift+V")
		->setEnabled(multi && s_hasCopiedTransform);
	addAction(
		"Basic.MainMenu.Edit.Transform.ResetTransform", "Reset Transform", "dualOutputResetTransformAction",
		[]() { withCurrentShadowScene([](obs_scene_t *scene) { resetTransformSelected(scene); }); }, "Ctrl+R")
		->setEnabled(multi);
	transformMenu->addSeparator();
	addAction("Basic.MainMenu.Edit.Transform.Rotate90CW", "Rotate 90 degrees CW", "dualOutputRotate90CWAction",
		  []() { withCurrentShadowScene([](obs_scene_t *scene) { rotateSelected(scene, 90.0f); }); })
		->setEnabled(multi);
	addAction("Basic.MainMenu.Edit.Transform.Rotate90CCW", "Rotate 90 degrees CCW", "dualOutputRotate90CCWAction",
		  []() { withCurrentShadowScene([](obs_scene_t *scene) { rotateSelected(scene, -90.0f); }); })
		->setEnabled(multi);
	addAction("Basic.MainMenu.Edit.Transform.Rotate180", "Rotate 180 degrees", "dualOutputRotate180Action",
		  []() { withCurrentShadowScene([](obs_scene_t *scene) { rotateSelected(scene, 180.0f); }); })
		->setEnabled(multi);
	transformMenu->addSeparator();
	addAction("Basic.MainMenu.Edit.Transform.FlipHorizontal", "Flip Horizontal", "dualOutputFlipHorizontalAction",
		  []() { withCurrentShadowScene([](obs_scene_t *scene) { flipSelected(scene, -1.0f, 1.0f); }); })
		->setEnabled(multi);
	addAction("Basic.MainMenu.Edit.Transform.FlipVertical", "Flip Vertical", "dualOutputFlipVerticalAction",
		  []() { withCurrentShadowScene([](obs_scene_t *scene) { flipSelected(scene, 1.0f, -1.0f); }); })
		->setEnabled(multi);
	transformMenu->addSeparator();
	addAction(
		"Basic.MainMenu.Edit.Transform.FitToScreen", "Fit to screen", "dualOutputFitToScreenAction",
		[]() { withCurrentShadowScene([](obs_scene_t *scene) { fitSelectedToScreen(scene, OBS_BOUNDS_SCALE_INNER); }); }, "Ctrl+F")
		->setEnabled(multi);
	addAction(
		"Basic.MainMenu.Edit.Transform.StretchToScreen", "Stretch to screen", "dualOutputStretchToScreenAction",
		[]() { withCurrentShadowScene([](obs_scene_t *scene) { fitSelectedToScreen(scene, OBS_BOUNDS_STRETCH); }); }, "Ctrl+S")
		->setEnabled(multi);
	addAction(
		"Basic.MainMenu.Edit.Transform.CenterToScreen", "Center to screen", "dualOutputCenterToScreenAction",
		[]() { withCurrentShadowScene([](obs_scene_t *scene) { centerSelectedToScreen(scene, true, true); }); }, "Ctrl+D")
		->setEnabled(multi);
	addAction("Basic.MainMenu.Edit.Transform.VerticalCenter", "Vertical center", "dualOutputVerticalCenterAction",
		  []() { withCurrentShadowScene([](obs_scene_t *scene) { centerSelectedToScreen(scene, false, true); }); })
		->setEnabled(multi);
	addAction("Basic.MainMenu.Edit.Transform.HorizontalCenter", "Horizontal center", "dualOutputHorizontalCenterAction",
		  []() { withCurrentShadowScene([](obs_scene_t *scene) { centerSelectedToScreen(scene, true, false); }); })
		->setEnabled(multi);
}
}

// The default main-window item shortcuts (OBSBasic.ui): transforms, copy/paste,
// remove and order, plus rename (not a .ui action - OBSBasic.cpp:466-484 puts it on
// the sources dock with the platform key below).
bool PLSDualOutputPreview::isEditShortcut(const QKeyEvent *event)
{
	const Qt::KeyboardModifiers mods = event->modifiers() & ~Qt::KeypadModifier;
	if (mods == Qt::ControlModifier) {
		switch (event->key()) {
		case Qt::Key_E: // Edit Transform
		case Qt::Key_R: // Reset Transform
		case Qt::Key_F: // Fit to screen
		case Qt::Key_S: // Stretch to screen
		case Qt::Key_D: // Center to screen
		case Qt::Key_C: // Copy
		case Qt::Key_V: // Paste (Reference)
		case Qt::Key_Up: // Move Up
		case Qt::Key_Down: // Move Down
		case Qt::Key_Home: // Move to Top
		case Qt::Key_End: // Move to Bottom
			return true;
		default:
			return false;
		}
	}
	if (mods == (Qt::ControlModifier | Qt::ShiftModifier))
		return event->key() == Qt::Key_C || event->key() == Qt::Key_V; // Copy/Paste Transform
	// Remove only - deliberately no rename key. The native preview has none either
	// (renameSource lives on the sources dock with WidgetWithChildrenShortcut scope),
	// and neither did old PRISM's vertical preview: rename is menu-only here.
	if (mods == Qt::NoModifier)
		return event->key() == Qt::Key_Delete;
	return false;
}

// Applies an item hotkey to the vertical selection - the same handlers and
// enabled-state gating as the context menu. Returns true for every matching combo
// (even when gating skips the work): the horizontal action must never fire while
// the vertical preview has focus.
bool PLSDualOutputPreview::handleEditShortcut(const QKeyEvent *event)
{
	if (!isEditShortcut(event))
		return false;

	OBSSourceAutoRelease sceneSource = PLSDualOutputMirror::instance()->currentShadowSceneSource();
	obs_scene_t *scene = sceneSource ? obs_scene_from_source(sceneSource) : nullptr;
	if (!scene)
		return true;

	const Qt::KeyboardModifiers mods = event->modifiers() & ~Qt::KeypadModifier;
	const bool shift = (mods & Qt::ShiftModifier) != 0;
	const MenuSelection sel = gatherMenuSelection(scene);
	const bool single = sel.totalCount == 1 && sel.videoCount == 1;
	const bool multi = sel.anyUnlockedVideo;

	switch (event->key()) {
	case Qt::Key_E:
		if (single && !sel.targetLocked) {
			obs_frontend_open_sceneitem_edit_transform(sel.target);
			rewireEditTransformReset();
		}
		break;
	case Qt::Key_R:
		if (multi)
			resetTransformSelected(scene);
		break;
	case Qt::Key_F:
		if (multi)
			fitSelectedToScreen(scene, OBS_BOUNDS_SCALE_INNER);
		break;
	case Qt::Key_S:
		if (multi)
			fitSelectedToScreen(scene, OBS_BOUNDS_STRETCH);
		break;
	case Qt::Key_D:
		if (multi)
			centerSelectedToScreen(scene, true, true);
		break;
	case Qt::Key_C:
		if (shift) { // Copy Transform
			if (single) {
				obs_sceneitem_get_info2(sel.target, &s_copiedTransform);
				obs_sceneitem_get_crop(sel.target, &s_copiedCrop);
				noteVerticalTransformCopied();
			}
		} else if (sel.totalCount > 0) { // Copy (borrows the native clipboard)
			copySelectionViaHorizontal(scene);
		}
		break;
	case Qt::Key_V:
		if (shift) { // Paste Transform
			if (multi)
				pasteTransformToSelection(scene);
		} else { // Paste (Reference) - same enabled gate as the menu entry
			if (QAction *paste = mainWindowAction("actionPasteRef"); paste && paste->isEnabled())
				paste->trigger();
		}
		break;
	case Qt::Key_Delete:
		if (sel.totalCount > 0)
			removeSelectionViaHorizontal(scene);
		break;
	case Qt::Key_Up:
		if (!PLSDualOutputMirror::instance()->studioModeActive())
			reorderSelectionViaNative(scene, "on_actionMoveUp_triggered");
		break;
	case Qt::Key_Down:
		if (!PLSDualOutputMirror::instance()->studioModeActive())
			reorderSelectionViaNative(scene, "on_actionMoveDown_triggered");
		break;
	case Qt::Key_Home:
		if (!PLSDualOutputMirror::instance()->studioModeActive())
			reorderSelectionViaNative(scene, "on_actionMoveToTop_triggered");
		break;
	case Qt::Key_End:
		if (!PLSDualOutputMirror::instance()->studioModeActive())
			reorderSelectionViaNative(scene, "on_actionMoveToBottom_triggered");
		break;
	}
	return true;
}

bool PLSDualOutputPreview::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == static_cast<QWidget *>(obs_frontend_get_main_window()) && (event->type() == QEvent::WindowStateChange || event->type() == QEvent::Show || event->type() == QEvent::Hide)) {
		// Run after the main window has applied its visibility/state change. The receiver
		// context drops this update if the dock preview is destroyed in the meantime.
		QMetaObject::invokeMethod(this, &PLSDualOutputPreview::updateDisplayVisibility, Qt::QueuedConnection);
	}
	return OBSQTDisplay::eventFilter(watched, event);
}

bool PLSDualOutputPreview::event(QEvent *event)
{
	if (event->type() == QEvent::ShortcutOverride && PLSDualOutputMirror::instance()->studioModeActive()) {
		event->accept();
		return true;
	}
	// The item hotkeys are main-window QAction shortcuts acting on the HORIZONTAL
	// selection; while the docked preview has focus, Qt would fire those before any
	// key event reaches keyPressEvent. Accepting the ShortcutOverride routes the
	// key here instead (a floating dock is its own window and never consults the
	// main-window shortcuts). Locked/disabled previews keep native behavior, like
	// every other editing input.
	if (event->type() == QEvent::ShortcutOverride && PLSDualOutputManager::instance()->previewDisplayEnabled() && !PLSDualOutputManager::instance()->previewLocked() &&
	    isEditShortcut(static_cast<QKeyEvent *>(event))) {
		event->accept();
		return true;
	}
	// Dragging the floating dock between monitors of different DPI does not always
	// resize the widget (the logical size can stay identical), so the cached DPR
	// would go stale for drawing while hit-testing reads the live value.
	if (event->type() == QEvent::DevicePixelRatioChange)
		m_devicePixelRatio = float(devicePixelRatioF());
	const bool result = OBSQTDisplay::event(event);
	if (event->type() == QEvent::Show || event->type() == QEvent::Hide)
		updateDisplayVisibility();
	return result;
}

// Cross-side operations, horizontal->vertical direction (old-PRISM enum_items_all):
// the native slot handles the horizontal items and records its own undo entry; these
// hooks apply the same operation to the VERTICAL selection and push a separate
// vertical entry. Two entries instead of old PRISM's single interleaved one is an
// accepted deviation - a plugin cannot extend the native entry's payload. When the
// vertical preview has focus, its ShortcutOverride consumes the shortcuts first, so
// these hooks and handleEditShortcut never both run.
void PLSDualOutputPreview::hookHorizontalEditActions()
{
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	if (!mainWindow)
		return;

	// Editable-vertical gate + one composite-free vertical undo entry around op.
	const auto verticalOp = [this](const char *undoKey, const std::function<void(obs_scene_t *)> &op, bool allItems, bool repeatable) {
		if (PLSDualOutputMirror::instance()->studioModeActive())
			return;
		if (!PLSDualOutputManager::instance()->previewDisplayEnabled() || PLSDualOutputManager::instance()->previewLocked())
			return;
		OBSSourceAutoRelease sceneSource = PLSDualOutputMirror::instance()->currentShadowSceneSource();
		obs_scene_t *scene = sceneSource ? obs_scene_from_source(sceneSource) : nullptr;
		if (!scene)
			return; // dual output off - the hooks stay dormant
		const std::string before = saveShadowTransformStates(scene, allItems);
		op(scene);
		pushTransformUndo(scene, undoName(undoKey, sceneDisplayName(scene)), before, allItems, repeatable);
	};

	const auto hookTransform = [this, verticalOp](const char *actionName, const char *undoKey, std::function<void(obs_scene_t *)> op) {
		QAction *action = mainWindowAction(actionName); // warns when an OBS upgrade renames it
		if (!action)
			return;
		QObject::connect(action, &QAction::triggered, this, [verticalOp, undoKey, op]() { verticalOp(undoKey, op, false, false); });
	};

	hookTransform("actionResetTransform", "Undo.Transform.Reset", [](obs_scene_t *s) { resetCandidates(collectSelectedCandidates(s)); });
	hookTransform("actionRotate90CW", "Undo.Transform.Rotate", [](obs_scene_t *s) { rotateCandidates(collectSelectedCandidates(s), 90.0f); });
	hookTransform("actionRotate90CCW", "Undo.Transform.Rotate", [](obs_scene_t *s) { rotateCandidates(collectSelectedCandidates(s), -90.0f); });
	hookTransform("actionRotate180", "Undo.Transform.Rotate", [](obs_scene_t *s) { rotateCandidates(collectSelectedCandidates(s), 180.0f); });
	hookTransform("actionFlipHorizontal", "Undo.Transform.HFlip", [](obs_scene_t *s) { flipCandidates(collectSelectedCandidates(s), -1.0f, 1.0f); });
	hookTransform("actionFlipVertical", "Undo.Transform.VFlip", [](obs_scene_t *s) { flipCandidates(collectSelectedCandidates(s), 1.0f, -1.0f); });

	// Fit/center use the VERTICAL canvas dimensions, read at trigger time.
	const auto verticalOvi = [this](obs_video_info &ovi) { return m_canvas && obs_canvas_get_video_info(m_canvas, &ovi); };
	hookTransform("actionFitToScreen", "Undo.Transform.FitToScreen", [verticalOvi](obs_scene_t *s) {
		obs_video_info ovi;
		if (verticalOvi(ovi))
			fitCandidatesToScreen(collectSelectedCandidates(s), float(ovi.base_width), float(ovi.base_height), OBS_BOUNDS_SCALE_INNER);
	});
	hookTransform("actionStretchToScreen", "Undo.Transform.StretchToScreen", [verticalOvi](obs_scene_t *s) {
		obs_video_info ovi;
		if (verticalOvi(ovi))
			fitCandidatesToScreen(collectSelectedCandidates(s), float(ovi.base_width), float(ovi.base_height), OBS_BOUNDS_STRETCH);
	});
	const auto hookCenter = [hookTransform, verticalOvi](const char *actionName, const char *undoKey, bool horizontal, bool vertical) {
		hookTransform(actionName, undoKey, [verticalOvi, horizontal, vertical](obs_scene_t *s) {
			obs_video_info ovi;
			if (verticalOvi(ovi))
				centerSceneSelection(s, float(ovi.base_width), float(ovi.base_height), horizontal, vertical);
		});
	};
	hookCenter("actionCenterToScreen", "Undo.Transform.Center", true, true);
	hookCenter("actionVerticalCenter", "Undo.Transform.VCenter", false, true);
	hookCenter("actionHorizontalCenter", "Undo.Transform.HCenter", true, false);

	// The eight nudge actions are anonymous WidgetShortcut QActions on the horizontal
	// preview widget - identified by their shortcut sequences (fragile coupling: an
	// OBS layout change is logged and only degrades the cross-side nudge).
	QWidget *hPreview = mainWindow->findChild<QWidget *>(QStringLiteral("preview"));
	if (!hPreview) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "main preview widget not found; horizontal arrow nudges will not move the vertical selection");
		return;
	}
	const struct {
		QKeySequence seq;
		float dx, dy;
	} nudges[] = {
		{QKeySequence(Qt::Key_Up), 0.0f, -1.0f},
		{QKeySequence(Qt::Key_Down), 0.0f, 1.0f},
		{QKeySequence(Qt::Key_Left), -1.0f, 0.0f},
		{QKeySequence(Qt::Key_Right), 1.0f, 0.0f},
		{QKeySequence(Qt::SHIFT | Qt::Key_Up), 0.0f, -10.0f},
		{QKeySequence(Qt::SHIFT | Qt::Key_Down), 0.0f, 10.0f},
		{QKeySequence(Qt::SHIFT | Qt::Key_Left), -10.0f, 0.0f},
		{QKeySequence(Qt::SHIFT | Qt::Key_Right), 10.0f, 0.0f},
	};
	int hooked = 0;
	for (QAction *action : hPreview->actions()) {
		for (const auto &n : nudges) {
			if (action->shortcut() != n.seq)
				continue;
			QObject::connect(action, &QAction::triggered, this, [dx = n.dx, dy = n.dy]() {
				if (PLSDualOutputMirror::instance()->studioModeActive())
					return;
				if (!PLSDualOutputManager::instance()->previewDisplayEnabled() || PLSDualOutputManager::instance()->previewLocked())
					return;
				// Native Nudge checks the horizontal preview lock first and no-ops; the
				// QAction still fires triggered, so without this gate the vertical side
				// would move while the locked horizontal side stays put.
				if (QAction *lock = mainWindowAction("actionLockPreview"); lock && lock->isChecked())
					return;
				OBSSourceAutoRelease sceneSource = PLSDualOutputMirror::instance()->currentShadowSceneSource();
				obs_scene_t *scene = sceneSource ? obs_scene_from_source(sceneSource) : nullptr;
				if (!scene)
					return; // dual output off - the hooks stay dormant
				// Dual-shape entry (the h side is before==after: the native slot already
				// moved it and pushes its own entry): repeatable merging then only ever
				// pairs it with the vertical-focus nudge entries, which share this exact
				// shape and name - never with the native horizontal entry.
				const DualSnapshot before = saveDualTransformStates(scene, true);
				vec2 offset;
				vec2_set(&offset, dx, dy);
				moveSelectedItems(scene, offset);
				pushDualTransformUndo(scene, undoName("Undo.Transform", sceneDisplayName(scene)), before, true, true);
			});
			hooked++;
			break;
		}
	}
	if (hooked != 8)
		PLS_WARN(DUAL_OUTPUT_MODULE, "matched %d/8 nudge actions on the main preview; cross-side arrow nudges may be incomplete", hooked);
}

void PLSDualOutputPreview::buildPreviewScalingMenu(QMenu &parent)
{
	QMenu *menu = parent.addMenu(frontendText("Basic.MainMenu.Edit.Scale", "Preview Scaling"));
	menu->setObjectName(QStringLiteral("dualOutputPreviewScalingMenu"));

	obs_video_info ovi = {};
	const bool haveOvi = m_canvas && obs_canvas_get_video_info(m_canvas, &ovi);

	QAction *window = menu->addAction(frontendText("Basic.MainMenu.Edit.Scale.Window", "Scale to Window"));
	window->setObjectName(QStringLiteral("dualOutputScaleWindowAction"));
	window->setCheckable(true);
	window->setChecked(!m_fixedScaling);
	QObject::connect(window, &QAction::triggered, this, [this]() { setScalingWindow(); });

	QAction *canvasAction = menu->addAction(frontendText("Basic.MainMenu.Edit.Scale.Canvas", "Canvas (%1x%2)")
							.arg(QString::number(haveOvi ? ovi.base_width : 0), QString::number(haveOvi ? ovi.base_height : 0)));
	canvasAction->setObjectName(QStringLiteral("dualOutputScaleCanvasAction"));
	canvasAction->setCheckable(true);
	canvasAction->setChecked(m_fixedScaling && m_scalingAmount == 1.0f);
	canvasAction->setEnabled(haveOvi);
	QObject::connect(canvasAction, &QAction::triggered, this, [this]() { setScalingCanvas(); });

	// Hidden when output equals base resolution, like the main preview.
	if (haveOvi && !(ovi.output_width == ovi.base_width && ovi.output_height == ovi.base_height)) {
		QAction *output = menu->addAction(frontendText("Basic.MainMenu.Edit.Scale.Output", "Output (%1x%2)")
							  .arg(QString::number(ovi.output_width), QString::number(ovi.output_height)));
		output->setObjectName(QStringLiteral("dualOutputScaleOutputAction"));
		output->setCheckable(true);
		output->setChecked(m_fixedScaling && ovi.base_width && m_scalingAmount == float(ovi.output_width) / float(ovi.base_width));
		QObject::connect(output, &QAction::triggered, this, [this]() { setScalingOutput(); });
	}

	menu->addSeparator();
	QAction *zoomIn = menu->addAction(frontendText("Basic.MainMenu.Edit.Scale.ZoomIn", "Zoom In"));
	zoomIn->setObjectName(QStringLiteral("dualOutputZoomInAction"));
	zoomIn->setEnabled(!(m_fixedScaling && m_scalingLevel >= PREVIEW_MAX_SCALING_LEVEL));
	QObject::connect(zoomIn, &QAction::triggered, this, [this]() { zoomStep(1); });
	QAction *zoomOut = menu->addAction(frontendText("Basic.MainMenu.Edit.Scale.ZoomOut", "Zoom Out"));
	zoomOut->setObjectName(QStringLiteral("dualOutputZoomOutAction"));
	zoomOut->setEnabled(!(m_fixedScaling && m_scalingLevel <= -PREVIEW_MAX_SCALING_LEVEL));
	QObject::connect(zoomOut, &QAction::triggered, this, [this]() { zoomStep(-1); });
	QAction *reset = menu->addAction(frontendText("Basic.MainMenu.Edit.Scale.ResetZoom", "Reset Zoom"));
	reset->setObjectName(QStringLiteral("dualOutputResetZoomAction"));
	reset->setEnabled(m_scalingLevel != 0);
	QObject::connect(reset, &QAction::triggered, this, [this]() { resetZoom(); });
}

namespace {
// The vertical context menu currently up, if any. QMenu::exec runs a NESTED event loop,
// so a scene switch (hotkey / obs-websocket / frontend API) can land while the menu is
// open - and every action in it captured the scene items resolved at open time. The
// native slots re-resolve GetCurrentSceneItem when triggered; a plugin menu cannot, so it
// is dismissed instead. QPointer self-nulls when the stack QMenu goes away.
QPointer<QMenu> s_openContextMenu;
}

namespace {
QMetaObject::Connection s_pasteDispatchConn;
QMetaObject::Connection s_pasteEnableConn;
}

// ---- Shared Paste Transform dispatcher (decision 15.6, old-PRISM single-buffer) ----
// The native action cannot read the plugin's vertical transform clipboard (its buffer
// is an OBSBasic private member), so v->h paste needs the action itself re-routed.
// Last-copy-wins: the freshest Copy Transform decides which buffer the shared action
// pastes. Re-routing (not overlaying) is essential - the native slot has NO empty-
// buffer guard (OBSBasic_Clipboard.cpp:39 applies copiedTransformInfo verbatim), so
// merely force-enabling the action would paste a zero transform when no horizontal
// copy ever happened, and stacking a second write on top of the native one would
// leave the native undo entry pointing at the intermediate state.
void PLSDualOutputPreview::installPasteTransformDispatcher()
{
	if (s_pasteDispatchConn)
		return;
	auto mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	QAction *paste = mainWindow ? mainWindow->findChild<QAction *>(QStringLiteral("actionPasteTransform")) : nullptr;
	if (!paste) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "actionPasteTransform not found - paste transform stays native-only (v->h interop disabled)");
		return;
	}
	// Break the uic auto-connection (triggered -> on_actionPasteTransform_triggered).
	// Wildcard-by-receiver keeps it macro-free and independent of the signal overload.
	if (!QObject::disconnect(paste, &QAction::triggered, mainWindow, nullptr)) {
		PLS_WARN(DUAL_OUTPUT_MODULE, "actionPasteTransform native connection not found - paste transform stays native-only (v->h interop disabled)");
		return;
	}
	s_pasteDispatchConn = QObject::connect(paste, &QAction::triggered, paste, []() {
		if (s_lastCopyVertical && s_hasCopiedTransform) {
			OBSSourceAutoRelease shadowSource = PLSDualOutputMirror::instance()->currentShadowSceneSource();
			if (obs_scene_t *shadow = shadowSource ? obs_scene_from_source(shadowSource) : nullptr) {
				// Pastes onto the selection of BOTH canvases with a composite undo
				// entry - the same path the vertical menu and Ctrl+Shift+V use.
				pasteTransformToSelection(shadow);
				return;
			}
			// Vertical clipboard is freshest but dual output is off: fail closed
			// instead of falling through to the native slot, whose buffer is stale
			// or zero-initialized.
			PLS_WARN(DUAL_OUTPUT_MODULE, "paste transform skipped: the vertical clipboard is freshest but dual output is off");
			return;
		}
		// The horizontal copy is the freshest (or nothing was ever copied, in which
		// case the action was never enabled): the native slot does the native thing.
		QMetaObject::invokeMethod(static_cast<QWidget *>(obs_frontend_get_main_window()), "on_actionPasteTransform_triggered", Qt::DirectConnection);
	});
	// UpdateEditMenu recomputes the enable from the PRIVATE hasCopiedTransform on every
	// selection change (OBSBasic.cpp:2065), which knows nothing about the vertical
	// clipboard - re-assert. No ping-pong: our setEnabled re-fires changed once and the
	// guard no-ops on the second pass.
	s_pasteEnableConn = QObject::connect(paste, &QAction::changed, paste, [paste]() {
		if (s_lastCopyVertical && s_hasCopiedTransform && !paste->isEnabled())
			paste->setEnabled(true);
	});
	PLS_INFO(DUAL_OUTPUT_MODULE, "paste transform dispatcher installed (last-copy-wins across both canvases)");
}

void PLSDualOutputPreview::removePasteTransformDispatcher()
{
	// The lambdas live in this DLL and the main window outlives it; the app is exiting,
	// so the native connection is not restored - the dispatcher just stops existing.
	QObject::disconnect(s_pasteDispatchConn);
	QObject::disconnect(s_pasteEnableConn);
	s_pasteDispatchConn = QMetaObject::Connection();
	s_pasteEnableConn = QMetaObject::Connection();
}

void PLSDualOutputPreview::installSourceMenuUnionizer()
{
	if (s_sourceMenuUnionizer)
		return;
	// Parented to qApp for normal teardown, but removed explicitly at module unload:
	// qApp outlives this DLL, and a filter left behind would call unloaded code.
	s_sourceMenuUnionizer = new PLSDualOutputSourceMenuUnionizer(qApp);
	qApp->installEventFilter(s_sourceMenuUnionizer);
}

void PLSDualOutputPreview::removeSourceMenuUnionizer()
{
	if (!s_sourceMenuUnionizer)
		return;
	qApp->removeEventFilter(s_sourceMenuUnionizer);
	delete s_sourceMenuUnionizer.data();
}

void PLSDualOutputPreview::closeContextMenu()
{
	if (!s_openContextMenu)
		return;
	PLS_INFO(DUAL_OUTPUT_MODULE, "vertical context menu dismissed: the current scene changed while it was open");
	s_openContextMenu->close(); // ends QMenu::exec; no action is triggered
	s_openContextMenu = nullptr;
}

void PLSDualOutputPreview::contextMenuEvent(QContextMenuEvent *event)
{
	if (PLSDualOutputMirror::instance()->studioModeActive()) {
		QMenu menu(this);
		menu.setObjectName(QStringLiteral("dualOutputProgramMenu"));
		buildProgramProjectorMenu(menu);
		QAction *screenshot = menu.addAction(frontendText("Screenshot.StudioProgram", "Save Program Screenshot"));
		screenshot->setObjectName(QStringLiteral("dualOutputProgramScreenshotAction"));
		screenshot->setEnabled(m_canvas != nullptr);
		QObject::connect(screenshot, &QAction::triggered, &menu, [this]() {
			if (m_canvas)
				startScreenshot(nullptr, m_canvas);
		});
		menu.exec(event->globalPos());
		event->accept();
		return;
	}
	auto manager = PLSDualOutputManager::instance();
	QMenu menu(this);
	menu.setObjectName(QStringLiteral("dualOutputPreviewMenu"));
	s_openContextMenu = &menu; // both exec() paths below are covered; cleared on destruction

	// Enable Preview appears in both the normal and the disabled-preview menu (native
	// locale key spelling "PreviewConextMenu" kept as-is).
	auto enablePreview = new QAction(frontendText("Basic.Main.PreviewConextMenu.Enable", "Enable Preview"), &menu);
	enablePreview->setObjectName(QStringLiteral("dualOutputEnablePreviewAction"));
	enablePreview->setCheckable(true);
	enablePreview->setChecked(manager->previewDisplayEnabled());
	QObject::connect(enablePreview, &QAction::triggered, &menu, [](bool checked) { PLSDualOutputManager::instance()->setPreviewDisplayEnabled(checked); });

	if (!manager->previewDisplayEnabled()) {
		// Frontend parity: a disabled preview only offers re-enabling + its projector.
		menu.addAction(enablePreview);
		buildPreviewProjectorMenu(menu);
		menu.exec(event->globalPos());
		return;
	}

	OBSSourceAutoRelease sceneSource = PLSDualOutputMirror::instance()->currentShadowSceneSource();
	obs_scene_t *scene = sceneSource ? obs_scene_from_source(sceneSource) : nullptr;
	const MenuSelection sel = gatherMenuSelection(scene);
	const bool studioProgram = PLSDualOutputMirror::instance()->studioModeActive();

	if (!studioProgram) {
		// Add Source: the click pops the native add-source menu at the cursor (the frontend
		// submenu builder is internal); the new source lands in the current horizontal scene
		// and the mirror brings it to the vertical canvas.
		QAction *addSource = menu.addAction(frontendText("AddSource", "Add Source"));
		addSource->setObjectName(QStringLiteral("dualOutputAddSourceAction"));
		addSource->setEnabled(scene && mainWindowAction("actionAddSource"));
		QObject::connect(addSource, &QAction::triggered, &menu, []() {
			if (QAction *action = mainWindowAction("actionAddSource"))
				action->trigger();
		});
		menu.addSeparator();
	}

	menu.addAction(enablePreview);
	QAction *lockPreview = menu.addAction(frontendText("Basic.MainMenu.Edit.LockPreview", "Lock Preview"));
	lockPreview->setObjectName(QStringLiteral("dualOutputLockPreviewAction"));
	lockPreview->setCheckable(true);
	lockPreview->setChecked(manager->previewLocked());
	QObject::connect(lockPreview, &QAction::triggered, &menu, [](bool checked) { PLSDualOutputManager::instance()->setPreviewLocked(checked); });
	buildPreviewScalingMenu(menu);
	menu.addSeparator();
	buildPreviewProjectorMenu(menu);
	if (sel.target && sel.hasVideo)
		addDisabledSubmenu(menu, frontendText("Projector.Open.Source", "Open Source Projector"), "dualOutputSourceProjectorMenu"); // greyed by design: old-PRISM vertical parity
	menu.addSeparator();

	QAction *screenshotPreview = menu.addAction(frontendText("Screenshot.Preview", "Save Preview Screenshot"));
	screenshotPreview->setObjectName(QStringLiteral("dualOutputScreenshotPreviewAction"));
	screenshotPreview->setEnabled(m_canvas != nullptr);
	// Read m_canvas at TRIGGER time ('this' outlives the stack-local menu): the exec
	// event loop may see a collection switch release the canvas a capture would keep.
	QObject::connect(screenshotPreview, &QAction::triggered, &menu, [this]() {
		if (m_canvas)
			startScreenshot(nullptr, m_canvas);
	});
	if (sel.target && sel.hasVideo) {
		QAction *screenshotSource = menu.addAction(frontendText("Screenshot.Source", "Save Source Screenshot"));
		screenshotSource->setObjectName(QStringLiteral("dualOutputScreenshotSourceAction"));
		// The ITEM's own source, not sel.targetSource: for a group that was rerouted
		// to the horizontal group (rename/filters), but the screenshot must capture
		// the VERTICAL composition.
		QObject::connect(screenshotSource, &QAction::triggered, &menu, [source = OBSSource(obs_sceneitem_get_source(sel.target))]() { startScreenshot(source, nullptr); });
	}
	menu.addSeparator();
	if (studioProgram) {
		// The portrait surface is Studio Program.  It remains directly transformable,
		// but its context menu must not expose source or structure edits.
		menu.exec(event->globalPos());
		return;
	}

	if (sel.target) {
		if (sel.hasVideo) {
			buildScaleFilteringMenu(menu, sel.target);
			buildBlendingModeMenu(menu, sel.target);
			buildBlendingMethodMenu(menu, sel.target);
		}
		if (sel.isAsyncVideo)
			buildDeinterlacingMenu(menu, sel.targetSource);
		if (sel.hasVideo) {
			addDisabledSubmenu(menu, frontendText("ShowTransition", "Show Transition"), "dualOutputShowTransitionMenu"); // greyed by design: old-PRISM vertical parity
			addDisabledSubmenu(menu, frontendText("HideTransition", "Hide Transition"), "dualOutputHideTransitionMenu");
			menu.addSeparator();
			QAction *resizeOutput = menu.addAction(frontendText("ResizeOutputSizeOfSource", "Resize output (source size)"));
			resizeOutput->setObjectName(QStringLiteral("dualOutputResizeOutputAction"));
			const uint32_t sourceWidth = obs_source_get_width(sel.targetSource);
			const uint32_t sourceHeight = obs_source_get_height(sel.targetSource);
			// Groups disabled like old PRISM: sel.targetSource is the HORIZONTAL group
			// there, whose size must not drive the global video configuration.
			resizeOutput->setEnabled(!obs_video_active() && sourceWidth >= 32 && sourceHeight >= 32 && !obs_sceneitem_is_group(sel.target));
			QObject::connect(resizeOutput, &QAction::triggered, &menu, [this, source = OBSSource(sel.targetSource)]() { resizeOutputToSource(this, source); });
		}
		menu.addSeparator();
		buildOrderMenu(menu);
		if (sel.hasVideo)
			buildTransformMenu(menu, sel);
		menu.addSeparator();
		if (sel.allTopLevelNonGroup) {
			QAction *group = menu.addAction(frontendText("Basic.Main.GroupItems", "Group Selected Items"));
			group->setObjectName(QStringLiteral("dualOutputGroupItemsAction"));
			QObject::connect(group, &QAction::triggered, &menu,
					 []() { withCurrentShadowScene([](obs_scene_t *scene) { groupSelectionViaSourcesList(scene, "GroupSelectedItems"); }); });
		} else if (sel.allTopLevelGroups) {
			QAction *ungroup = menu.addAction(frontendText("Basic.Main.Ungroup", "Ungroup"));
			ungroup->setObjectName(QStringLiteral("dualOutputUngroupAction"));
			QObject::connect(ungroup, &QAction::triggered, &menu,
					 []() { withCurrentShadowScene([](obs_scene_t *scene) { groupSelectionViaSourcesList(scene, "UngroupSelectedGroups"); }); });
		}
		menu.addSeparator();
		QAction *copy = menu.addAction(withShortcutText(frontendText("Copy", "Copy"), "Ctrl+C"));
		copy->setObjectName(QStringLiteral("dualOutputCopyAction"));
		copy->setEnabled(mainWindowAction("actionCopySource") != nullptr);
		QObject::connect(copy, &QAction::triggered, &menu, []() { withCurrentShadowScene([](obs_scene_t *scene) { copySelectionViaHorizontal(scene); }); });
	}

	// Paste borrows the native actions in both branches - the shared clipboard means
	// items copied from the horizontal side paste here too.
	const auto addBorrowedPaste = [&menu](const char *key, const char *fallback, const char *objName, const char *mainName, const char *shortcut = nullptr) {
		QString text = frontendText(key, fallback);
		if (shortcut)
			text = withShortcutText(text, shortcut); // display only, see withShortcutText
		QAction *action = menu.addAction(text);
		action->setObjectName(QString::fromUtf8(objName));
		QAction *mainAction = mainWindowAction(mainName);
		action->setEnabled(mainAction && mainAction->isEnabled());
		QObject::connect(action, &QAction::triggered, &menu, [mainName]() {
			if (QAction *mainAction = mainWindowAction(mainName))
				mainAction->trigger();
		});
	};
	addBorrowedPaste("PasteReference", "Paste (Reference)", "dualOutputPasteRefAction", "actionPasteRef", "Ctrl+V");
	addBorrowedPaste("PasteDuplicate", "Paste (Duplicate)", "dualOutputPasteDupAction", "actionPasteDup");

	if (sel.target) {
		menu.addSeparator();
		if (sel.hasVideo || sel.hasAudio) {
			// Both entries borrow the native slots: the frontend's filters clipboard
			// is shared with the horizontal side and the paste records an undo entry.
			ensureFiltersClipboardHook();
			QAction *copyFilters = menu.addAction(frontendText("Copy.Filters", "Copy Filters"));
			copyFilters->setObjectName(QStringLiteral("dualOutputCopyFiltersAction"));
			// Native gate: single selection only (multi-select stays greyed) with filters present.
			copyFilters->setEnabled(sel.candidates.size() == 1 && obs_source_filter_count(sel.targetSource) > 0);
			QObject::connect(copyFilters, &QAction::triggered, &menu, [target = OBSSceneItem(sel.target)]() {
				filtersViaSourcesListSlot(target, "on_actionCopyFilters_triggered");
				s_filtersClipboardSource = OBSGetWeakRef(obs_sceneitem_get_source(target));
				s_filtersClipboardUnresolved = false;
			});
			QAction *pasteFilters = menu.addAction(frontendText("Paste.Filters", "Paste Filters"));
			pasteFilters->setObjectName(QStringLiteral("dualOutputPasteFiltersAction"));
			QAction *pasteFiltersMain = mainWindowAction("actionPasteFilters");
			const bool clipboardLive = s_filtersClipboardUnresolved || (s_filtersClipboardSource && !obs_weak_source_expired(s_filtersClipboardSource));
			pasteFilters->setEnabled(clipboardLive || (pasteFiltersMain && pasteFiltersMain->isEnabled()));
			QObject::connect(pasteFilters, &QAction::triggered, &menu,
					 [target = OBSSceneItem(sel.target)]() { filtersViaSourcesListSlot(target, "on_actionPasteFilters_triggered"); });
			// Native separator placement: the two filter entries sit adjacent and the
			// separator follows Paste Filters (OBSBasic_SceneItems.cpp:706-710).
			menu.addSeparator();
		}
		QAction *remove = menu.addAction(withShortcutText(frontendText("Remove", "Remove"), "Del"));
		remove->setObjectName(QStringLiteral("dualOutputRemoveAction"));
		QObject::connect(remove, &QAction::triggered, &menu, []() { withCurrentShadowScene([](obs_scene_t *scene) { removeSelectionViaHorizontal(scene); }); });
		QAction *rename = menu.addAction(frontendText("Rename", "Rename"));
		rename->setObjectName(QStringLiteral("dualOutputRenameAction"));
		QObject::connect(rename, &QAction::triggered, &menu, [target = OBSSceneItem(sel.target)]() { renameSelectionViaSourcesList(target); });
		menu.addSeparator();
		if (sel.hasInteraction) {
			QAction *interact = menu.addAction(frontendText("Interact", "Interact"));
			interact->setObjectName(QStringLiteral("dualOutputInteractAction"));
			QObject::connect(interact, &QAction::triggered, &menu, [source = OBSSource(sel.targetSource)]() { obs_frontend_open_source_interaction(source); });
		}
		QAction *filters = menu.addAction(frontendText("Filters", "Filters"));
		filters->setObjectName(QStringLiteral("dualOutputFiltersAction"));
		QObject::connect(filters, &QAction::triggered, &menu, [source = OBSSource(sel.targetSource)]() { obs_frontend_open_source_filters(source); });
		QAction *properties = menu.addAction(frontendText("Properties", "Properties"));
		properties->setObjectName(QStringLiteral("dualOutputPropertiesAction"));
		properties->setEnabled(obs_source_configurable(sel.targetSource));
		QObject::connect(properties, &QAction::triggered, &menu, [source = OBSSource(sel.targetSource)]() { obs_frontend_open_source_properties(source); });
	}

	menu.exec(event->globalPos());
}

void PLSDualOutputPreview::mouseReleaseEvent(QMouseEvent *event)
{
	if (m_panning && event->button() == Qt::LeftButton) {
		m_panning = false;
		setCursor(m_scrollMode ? Qt::OpenHandCursor : Qt::ArrowCursor);
		return;
	}

	const bool wasInteracting = m_dragging || m_pressPending || m_boxSelecting || m_stretch.active;

	// The scene pinned at press must still be the current one, or the whole gesture is
	// void: applying the box / click / undo now would hit the scene we switched TO.
	obs_scene_t *pinnedScene = wasInteracting ? gestureScene() : nullptr;
	if (wasInteracting && !pinnedScene) {
		cancelGesture();
		OBSQTDisplay::mouseReleaseEvent(event);
		return;
	}

	if (m_boxSelecting) {
		// Native box apply: with a modifier held the press-time selection returns
		// first, then every candidate applies - plain/Shift selects, Ctrl toggles,
		// Alt deselects (the modifiers are read at RELEASE time, like upstream).
		const Qt::KeyboardModifiers modifiers = QGuiApplication::keyboardModifiers();
		const bool altDown = (modifiers & Qt::AltModifier) != 0;
		const bool shiftDown = (modifiers & Qt::ShiftModifier) != 0;
		const bool ctrlDown = (modifiers & Qt::ControlModifier) != 0;
		{
			obs_scene_t *boxScene = pinnedScene;
			if (altDown || ctrlDown || shiftDown) {
				for (int64_t id : m_boxPriorSelection) {
					obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(boxScene, id);
					if (item)
						obs_sceneitem_select(item, true);
				}
			}
			std::vector<int64_t> boxed;
			{
				std::lock_guard<std::mutex> lock(m_hoverMutex);
				boxed = m_hoveredIds;
			}
			for (int64_t id : boxed) {
				obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(boxScene, id);
				if (!item)
					continue;
				bool select = true;
				if (altDown)
					select = false;
				else if (ctrlDown)
					select = !obs_sceneitem_selected(item);
				obs_sceneitem_select(item, select);
			}
		}
		m_boxSelecting = false;
		m_boxPriorSelection.clear();
		publishRenderState();
	}

	// No-movement release = the native ProcessClick: selectBelow cycling for plain
	// clicks, toggle for Ctrl, and a plain click on empty space deselects BOTH
	// sides (old PRISM's whole-scene deselect; the horizontal side is cleared here
	// because a pure deselect emits no select signal the mirror could route).
	if ((m_dragging || m_pressPending) && !m_dragMoved && event->button() == Qt::LeftButton) {
		vec2 pos;
		if (mapToCanvas(event->position(), pos)) {
			{
				obs_scene_t *clickScene = pinnedScene;
				const bool ctrl = (event->modifiers() & Qt::ControlModifier) != 0;
				if (obs_sceneitem_t *hit = hitTestForClick(clickScene, pos, !ctrl)) {
					if (ctrl)
						obs_sceneitem_select(hit, !obs_sceneitem_selected(hit));
					else
						selectExclusively(clickScene, hit);
				} else if (!ctrl) {
					selectExclusively(clickScene, nullptr);
					if (!PLSDualOutputMirror::instance()->studioModeActive()) {
						PLSDualOutputMirror::ScopedEchoSuppression suppress;
						OBSSourceAutoRelease hSceneSource = obs_frontend_get_current_scene();
						if (obs_scene_t *hScene = hSceneSource ? obs_scene_from_source(hSceneSource) : nullptr)
							deselectHorizontalExcept(hScene, nullptr);
					}
				}
			}
		}
	}

	endStretch();
	m_dragging = false;
	m_dragMoved = false;
	m_pressPending = false;
	vec2_set(&m_snapDebt, 0.0f, 0.0f);

	// Push one transform undo entry if the press-to-release drag changed anything
	// (native mouseRelease compare; pure clicks / box selects leave it unchanged). The
	// snapshot came from the pinned scene, so the "after" must be read from it too.
	if (event->button() == Qt::LeftButton && !m_undoSnapshot.empty()) {
		if (obs_scene_t *relScene = pinnedScene ? pinnedScene : gestureScene())
			pushTransformUndo(relScene, undoName("Undo.Transform", sceneDisplayName(relScene)), m_undoSnapshot, true);
		m_undoSnapshot.clear();
	}
	m_gestureScene = nullptr; // the gesture ended; the pin must not leak into the next one
	m_gestureSceneUuid.clear();

	// Native release tail: drop any drag cursor and re-seed the hover with the item
	// under the cursor (selectBelow semantics, same as the mouse-move hover).
	if (wasInteracting && event->button() == Qt::LeftButton) {
		unsetCursor();
		std::vector<int64_t> hovered;
		vec2 pos;
		if (mapToCanvas(event->position(), pos)) {
			OBSSourceAutoRelease hoverSceneSource = PLSDualOutputMirror::instance()->currentShadowSceneSource();
			if (obs_scene_t *hoverScene = hoverSceneSource ? obs_scene_from_source(hoverSceneSource) : nullptr) {
				HitTestContext hit;
				hit.pos = pos;
				hit.selectBelow = true;
				obs_scene_enum_items(hoverScene, findItemAtPos, &hit);
				if (hit.hit)
					hovered.push_back(obs_sceneitem_get_id(hit.hit));
			}
		}
		std::lock_guard<std::mutex> lock(m_hoverMutex);
		m_hoveredIds = std::move(hovered);
	}
	OBSQTDisplay::mouseReleaseEvent(event);
}
