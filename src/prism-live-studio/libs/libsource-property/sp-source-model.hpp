/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — scene source model
 *
 * Data source for the property dialog's "Source" dropdown. It enumerates the current scene's
 * same-type sources in the main Sources list's visual order, and drives the dropdown -> main-list
 * selection linkage.
 */

#pragma once

#include "source-property-export.h"

#include <obs.hpp>

#include <QByteArray>
#include <QString>
#include <QVector>

namespace sp_source_model {

struct Entry {
	OBSWeakSource source; // weak: the scene owns the source's lifetime
	QString name;
	bool selected = false;
};

// The scene the property dialog operates on: the previewed scene while Studio
// Mode (preview/program mode) is active, otherwise the program (output) scene.
// Returns an addref'd source (caller releases via OBSSourceAutoRelease); may be
// null. UI thread only. Not exported: used only inside the library.
OBSSourceAutoRelease currentSceneSource();

// Same-type sources in the current scene, in the main Sources list's
// top-to-bottom visual order. Recurses into groups and includes group rows,
// hidden items, and locked items. Each unique source
// is represented by one entry in visual order; when multiple scene items reference
// the same source, the entry is marked selected if any of those items is selected.
LIBSOURCE_PROPERTY_API QVector<Entry> enumCurrentScene(const char *unversionedTypeId);

// Returns entries matching any of the source types in scene order, including group
// rows when "group" is accepted. Group recursion follows the single-type overload.
LIBSOURCE_PROPERTY_API QVector<Entry> enumCurrentScene(const QVector<QByteArray> &unversionedTypeIds);

// The first selected source in the current scene whose type matches one of the accepted ids,
// or null when there is no selected match. UI thread only.
LIBSOURCE_PROPERTY_API OBSSource selectedSource(const QVector<QByteArray> &unversionedTypeIds);

// The source a property page should be editing right now: `prefer` when it is still
// listed in the current scene, otherwise the first entry, otherwise null. In scene-item
// selection mode, a selected entry wins; when no item is selected, the first entry is used.
// UI thread only.
LIBSOURCE_PROPERTY_API OBSSource resolveTarget(const char *unversionedTypeId, obs_source_t *prefer);
LIBSOURCE_PROPERTY_API OBSSource resolveTarget(const char *unversionedTypeId, obs_source_t *prefer, bool preferSelected);

// Multi-id counterpart of resolveTarget(), for the same reason as the enumCurrentScene()
// overload above.
LIBSOURCE_PROPERTY_API OBSSource resolveTarget(const QVector<QByteArray> &unversionedTypeIds, obs_source_t *prefer);
LIBSOURCE_PROPERTY_API OBSSource resolveTarget(const QVector<QByteArray> &unversionedTypeIds, obs_source_t *prefer, bool preferSelected);

// Topmost scene item referencing `source` in the current scene, or null. The
// item is owned by the scene: UI thread only, use immediately, do not store.
LIBSOURCE_PROPERTY_API obs_sceneitem_t *topmostItemFor(obs_source_t *source);

// Center `item` on the base canvas and, only when it exceeds the canvas, scale
// it down uniformly to fit without cropping. UI thread only.
LIBSOURCE_PROPERTY_API void centerAndFit(obs_sceneitem_t *item);

using AddSourceHandler = void (*)(obs_sceneitem_t *item);

// Run `handler` for the exact item created through OBS's native Add Source
// dialog. Calls and callbacks run on the UI thread.
LIBSOURCE_PROPERTY_API void registerAddSourceHandler(const char *unversionedTypeId, AddSourceHandler handler);
LIBSOURCE_PROPERTY_API void unregisterAddSourceHandler(const char *unversionedTypeId);

// Select `source`'s topmost reference in the main Sources list and canvas,
// deselecting every other item in the scene (the list rows track the
// item_select/item_deselect scene signals). No-op when that reference sits inside a
// collapsed group: this keeps the group collapsed and the main list and
// canvas selection untouched, and only the Sidebar's edit target follows.
LIBSOURCE_PROPERTY_API void selectInMainList(obs_source_t *source);

} // namespace sp_source_model
