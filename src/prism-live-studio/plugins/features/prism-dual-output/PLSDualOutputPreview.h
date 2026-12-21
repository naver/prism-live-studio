/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include <obs.h>
#include <obs.hpp>

#include <OBSQTDisplay.hpp>

#include <graphics/matrix4.h>
#include <graphics/vec2.h>
#include <graphics/vec3.h>
#include <graphics/vec4.h>

#include <qpoint.h>

class QMenu;

// Vertical-canvas preview dock content. Subclasses OBSQTDisplay (like the main
// preview does) so mouse events arrive natively. The preview renders a letterboxed canvas, draws selection
// outlines, and supports click selection, dragging, stretching, rotation, cropping,
// snapping and a context menu.
class PLSDualOutputPreview : public OBSQTDisplay {
	Q_OBJECT

public:
	explicit PLSDualOutputPreview(QWidget *parent = nullptr);
	~PLSDualOutputPreview() override;

	// Swaps the rendered canvas. Safe against the in-flight draw callback: the
	// callback is removed (synchronized by libobs) before the reference changes.
	void setCanvas(obs_canvas_t *canvas);

	// Menu "Enable Preview" parity: detaches/reattaches the draw callback so the pane
	// falls back to the plain background while disabled. State lives in the manager.
	void applyDisplayEnabled(bool enabled);
	// UI-thread only: suspend this dock's display without changing the user preference or canvas.
	void updateDisplayVisibility();

	// True once the display existed and is now gone: distinguishes "native surface destroyed
	// by a hide" from "never created yet" (OBSQTDisplay::destroying is private, so the manager
	// derives the same state from DisplayCreated history + GetDisplay).
	bool displayDestroyed() const { return m_displayOnceCreated && GetDisplay() == nullptr; }

	// Stops in-flight screenshot tasks (global tick callback + save worker thread)
	// before the module's code unloads. Call from obs_module_unload only.
	static void shutdownScreenshots();

	// Dismisses an open vertical context menu (no-op when none is up). Called when the
	// current scene changes: QMenu::exec runs a nested event loop, and every action in
	// that menu holds the scene items resolved when it opened.
	static void closeContextMenu();

	// Drops a mouse gesture's strong shadow-scene reference before its canvas is torn
	// down (scene collection switch, exit, or module unload).
	void cancelGestureForTeardown();

	// qApp-level filter that rewires the horizontal source menus' Group/Ungroup entries
	// onto the cross-side union path while a vertical selection exists (decision 15.4).
	// Install at FINISHED_LOADING; remove from obs_module_unload - qApp outlives the DLL.
	static void installSourceMenuUnionizer();
	static void removeSourceMenuUnionizer();

	// Rewires the persistent native actionPasteTransform onto a last-copy-wins
	// dispatcher so a vertical Copy Transform can be pasted from the horizontal UI
	// (decision 15.6). Install at FINISHED_LOADING; remove from obs_module_unload.
	static void installPasteTransformDispatcher();
	static void removePasteTransformDispatcher();

protected:
	bool event(QEvent *event) override;
	bool eventFilter(QObject *watched, QEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;
	void keyReleaseEvent(QKeyEvent *event) override;
	void wheelEvent(QWheelEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void leaveEvent(QEvent *event) override;
	void contextMenuEvent(QContextMenuEvent *event) override;

private:
	enum class DragKind { Stretch, Crop, Rotate };

	// In-progress handle drag (stretch, Alt-crop or rotate). The item is held via RAII
	// so a concurrent mirror resync removing it mid-drag cannot leave a dangling pointer.
	struct StretchState {
		bool active = false;
		DragKind kind = DragKind::Stretch;
		uint32_t handle = 0; // ITEM_LEFT/RIGHT/TOP/BOTTOM flag combination
		OBSSceneItem item;
		OBSSceneItem groupItem; // set when the item is a group child
		bool inGroup = false;
		matrix4 itemToScreen = {};
		matrix4 screenToItem = {};
		matrix4 invGroupTransform = {};
		vec2 startSize = {}; // native GetItemSize at grab: bounds size, or (source - crop) * scale (SIGNED - flips carry through)
		uint32_t alignment = 0;
		enum obs_bounds_type boundsType = OBS_BOUNDS_NONE;
		obs_sceneitem_crop startCrop = {};
		float startAngle = 0.0f; // rotation at grab; the plain rotate drag magnets back to it
		vec2 rotatePoint = {};   // box center, item-parent space
		vec2 offsetPoint = {};   // item pos relative to rotatePoint, un-rotated
	};

	static void drawVerticalCanvas(void *data, uint32_t cx, uint32_t cy);
	static void drawSelectionOverlay(PLSDualOutputPreview *self, obs_canvas_t *canvas, float previewScale);
	static void drawCanvasBackdrop(uint32_t baseWidth, uint32_t baseHeight);
	// Safe-area guides (View menu's ShowSafeAreas config, main-preview order: drawn
	// before the selection overlay; shown even while the preview is locked).
	static void drawSafeAreas(PLSDualOutputPreview *self, const obs_video_info &ovi);
	// Diagonal-stripe pattern over the parts of sources lying outside the canvas
	// (main preview's DrawOverflow; same BasicWindow config gates).
	static void drawOverflow(PLSDualOutputPreview *self, obs_canvas_t *canvas, float previewScale);
	// Red edge-distance lines with px labels for a single selected item (main
	// preview's DrawSpacingHelpers; gated by BasicWindow/SpacingHelpersEnabled).
	static void drawSpacingHelpers(PLSDualOutputPreview *self, obs_canvas_t *canvas, float previewScale);
	void renderSpacingHelper(int index, vec3 &start, vec3 &end, vec3 &viewport, float previewScale, float pixelRatio, const vec4 &lineColor);
	void addDrawCallback();
	void removeDrawCallback();

	// Single source of truth for canvas placement inside the display, physical px:
	// window mode letterboxes to fit; fixed mode uses m_scalingAmount plus the pan
	// offset (main-preview "Preview Scaling" semantics).
	struct ViewTransform {
		int x = 0;
		int y = 0;
		float scale = 0.0f;
	};
	ViewTransform viewTransform(uint32_t baseWidth, uint32_t baseHeight, int displayWidth, int displayHeight) const;

	// Everything the render thread needs from the UI-thread-owned view/box state,
	// published as ONE unit. Reading the members directly (the previous shape, and what
	// the native preview still does) is a data race in the standard sense and can also
	// pair a new scale with an old pan offset - so the callback takes a locked copy and
	// then works from that copy only.
	struct RenderState {
		bool fixedScaling = false;
		float scalingAmount = 1.0f;
		vec2 scrollingOffset = {};
		bool boxSelecting = false;
		vec2 boxStart = {};
		vec2 boxEnd = {};
	};
	// UI thread, after every mutation of the members below.
	void publishRenderState();
	RenderState renderState() const; // any thread

	// Maps a widget-local mouse position into canvas coordinates using the same view
	// transform the draw callback uses; false when the canvas is unavailable.
	bool mapToCanvas(const QPointF &widgetPos, vec2 &canvasPos) const;
	// Physical-pixels-per-canvas-pixel of the current view transform; 0 when unavailable.
	float previewScale() const;

	// "Preview Scaling" menu operations (main-preview parity).
	void buildPreviewScalingMenu(QMenu &parent);
	void setScalingWindow();
	void setScalingCanvas();
	void setScalingOutput();
	void zoomStep(int delta); // enters fixed mode from the current fit scale when needed
	void resetZoom();
	void applyScalingLevel(int level); // clamps, rescales the pan offset, re-clamps
	void clampScrollingOffset();
	void persistScaling() const;

	// Item hotkeys applied to the vertical selection while the preview has focus
	// (old-PRISM parity: the shared main-window actions covered vertical items):
	// transforms (Ctrl+E/R/F/S/D, Ctrl+Shift+C/V), copy/paste (Ctrl+C/V), remove
	// (Delete) and order (Ctrl+Up/Down/Home/End). The ShortcutOverride acceptance in
	// event() keeps the docked main window's actions from swallowing the keys first.
	static bool isEditShortcut(const QKeyEvent *event);
	bool handleEditShortcut(const QKeyEvent *event);

	// Cross-side operations, horizontal->vertical direction: the main window's
	// nudge and transform actions also apply to the vertical selection (old-PRISM
	// enum_items_all). Hooked once at construction; handlers self-gate on dual
	// output being active and the vertical preview being editable.
	void hookHorizontalEditActions();

	bool tryBeginStretch(const vec2 &canvasPos, bool cropModifier);
	void updateStretch(const vec2 &canvasPos, bool shiftDown);
	// Canvas-edge/center snap for the in-progress handle drag (native
	// SnapStretchingToScreen; Ctrl bypasses at the call site).
	void snapStretchingToScreen(vec2 &tl, vec2 &br);
	void updateCrop(const vec2 &canvasPos);
	void updateRotate(const vec2 &canvasPos, bool step15, bool freeRotate);
	void endStretch();
	void updateHoverCursor(const vec2 &canvasPos);
	// Adjusts a move offset with screen-edge/center snapping (OBS user config), using
	// a carried remainder so a snapped selection can escape the edge again.
	vec2 snapMoveOffset(obs_scene_t *scene, const vec2 &offset);

	// Refreshes the box candidates (native BoxItems: candidates only HOVER-highlight
	// during the drag; the selection is applied at release with the modifier rules).
	void updateBoxHover(obs_scene_t *scene);

	obs_canvas_t *m_canvas = nullptr;
	bool m_callbackAdded = false;
	bool m_displayOnceCreated = false; // set at DisplayCreated; backs displayDestroyed()

	// Hover highlight (main-preview parity: hovered unselected top-level items draw a
	// blue outline; during a rubber band the box candidates fill this instead, exactly
	// like the native hoveredPreviewItems). Written on the UI thread, read by the draw
	// callback under the mutex; stale ids match nothing and self-correct on mouse move.
	mutable std::mutex m_hoverMutex;
	std::vector<int64_t> m_hoveredIds;
	// QWidget::devicePixelRatioF is UI-thread-only; cached for the draw callback so
	// outline thickness and handle sizes stay constant physical-pixel sizes on HiDPI.
	std::atomic<float> m_devicePixelRatio{1.0f};

	// Graphics-domain assets owned by the draw callback (created lazily there, like
	// the main preview); released in the destructor inside the graphics context.
	gs_texture_t *m_overflowTexture = nullptr;
	bool m_overflowTextureFailed = false; // one warn, no per-frame retry spam
	obs_source_t *m_spacerLabel[4] = {};  // private text sources for the px labels
	int m_spacerPx[4] = {0, 0, 0, 0};
	gs_effect_t *m_stripedLineEffect = nullptr; // crop-edge stripes (frontend effect copy)
	bool m_stripedLineEffectFailed = false;
	gs_vertbuffer_t *m_safeAreaBuffers[6] = {}; // action/graphics/4:3 margins + 3 center lines
	bool m_safeAreaBuffersBuilt = false;        // one-shot: a partial build must not be retried per frame (leak)

	// Transform snapshot taken on left press (native mousePress save_transform_states);
	// compared on release to push one vertical undo entry.
	std::string m_undoSnapshot;

	bool m_dragging = false;
	bool m_dragMoved = false;    // any drag movement suppresses the release-time click selection
	bool m_pressPending = false; // press on an unselected spot: the selection change is deferred
	                             // to the first movement (drag start) or a no-movement release
	vec2 m_lastDragPos = {};
	vec2 m_snapDebt = {};
	StretchState m_stretch;

	// Preview scaling state. UI thread owns these; the render thread never touches them
	// directly - it reads the published m_renderState snapshot instead.
	bool m_fixedScaling = false;
	int m_scalingLevel = 0;
	float m_scalingAmount = 1.0f;
	vec2 m_scrollingOffset = {}; // physical px, clamped against the current view
	bool m_scrollMode = false;   // Space held: left-drag pans, wheel zooms
	bool m_panning = false;      // left button down while in scroll mode
	QPointF m_panFrom;

	// Rubber-band state. UI thread owns it; the overlay reads the published snapshot. A
	// box only ever starts on the first drag movement, so no separate "moved" flag is
	// needed.
	bool m_boxSelecting = false;
	vec2 m_boxStart = {};
	vec2 m_boxEnd = {};
	// Top-level ids selected at press time while Alt/Shift/Ctrl was held; re-selected
	// when the box applies (native selectedItems snapshot).
	std::vector<int64_t> m_boxPriorSelection;

	mutable std::mutex m_renderStateMutex;
	RenderState m_renderState;

	// Shadow scene pinned at mouse press: the whole gesture (move / stretch / crop /
	// rotate / rubber band) belongs to the scene it started on. A strong ref keeps it
	// alive, the uuid detects a scene switch mid-gesture (hotkey, obs-websocket, API) -
	// re-querying the CURRENT scene per event would edit the wrong objects and pair an
	// undo "before" from one scene with an "after" from another.
	OBSSource m_gestureScene;
	std::string m_gestureSceneUuid;
	// Pins the current shadow scene for a new gesture; false when there is none.
	bool beginGesture();
	// The pinned scene, or null when it is gone / no longer current (the caller cancels).
	obs_scene_t *gestureScene() const;
	// Drops the whole in-flight gesture without committing anything (no undo entry).
	void cancelGesture();
};

void copySelectionViaHorizontal(obs_scene_t *vScene);
void removeSelectionViaHorizontal(obs_scene_t *vScene);
