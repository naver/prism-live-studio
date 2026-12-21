/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSDualOutputSourceTree.h"

#include <algorithm>
#include <atomic>

#include <obs-frontend-api.h>
#include <liblog.h>
#include <qguiapplication.h>
#include <qitemselectionmodel.h>
#include <qobject.h>
#include <qthread.h>

namespace PLSDualOutputSourceTree {
namespace {
std::atomic<uint64_t> s_structureRevision{0};

obs_source_t *sourceTreeScene()
{
	return obs_frontend_preview_program_mode_active() ? obs_frontend_get_current_preview_scene() : obs_frontend_get_current_scene();
}

bool collectVisibleItems(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
	if (obs_source_removed(obs_sceneitem_get_source(item)))
		return true;
	if (obs_sceneitem_is_group(item)) {
		OBSDataAutoRelease settings = obs_sceneitem_get_private_settings(item);
		if (!obs_data_get_bool(settings, "collapsed"))
			obs_scene_enum_items(obs_sceneitem_group_get_scene(item), collectVisibleItems, data);
	}
	static_cast<std::vector<OBSSceneItem> *>(data)->emplace_back(item);
	return true;
}

std::vector<OBSSceneItem> visibleItems(obs_scene_t *scene)
{
	std::vector<OBSSceneItem> items;
	obs_scene_enum_items(scene, collectVisibleItems, &items);
	// SourceTree prepends each item after visiting its expanded group children.
	std::reverse(items.begin(), items.end());
	return items;
}

bool collectSelectedItems(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
	if (obs_sceneitem_selected(item))
		static_cast<std::vector<OBSSceneItem> *>(data)->emplace_back(item);
	if (obs_sceneitem_is_group(item))
		obs_scene_enum_items(obs_sceneitem_group_get_scene(item), collectSelectedItems, data);
	return true;
}
} // namespace

ItemKey itemKey(obs_sceneitem_t *item)
{
	obs_scene_t *scene = item ? obs_sceneitem_get_scene(item) : nullptr;
	return scene ? ItemKey{QString::fromUtf8(obs_source_get_uuid(obs_scene_get_source(scene))), obs_sceneitem_get_id(item)} : ItemKey{};
}

std::vector<OBSSceneItem> selectedItems(obs_scene_t *scene)
{
	std::vector<OBSSceneItem> items;
	if (scene)
		obs_scene_enum_items(scene, collectSelectedItems, &items);
	return items;
}

void invalidateStructure()
{
	++s_structureRevision;
}

Snapshot synchronize(QAbstractItemView *view)
{
	Snapshot snapshot;
	if (!view || !view->model() || !view->selectionModel() || QThread::currentThread() != view->thread())
		return snapshot;
	if (QGuiApplication::mouseButtons() != Qt::NoButton)
		return snapshot;
	OBSSourceAutoRelease current = sourceTreeScene();
	obs_scene_t *scene = current ? obs_scene_from_source(current) : nullptr;
	if (!scene)
		return snapshot;
	snapshot.sceneSource = OBSSource(current);
	snapshot.revision = s_structureRevision.load();
	const auto before = visibleItems(scene);
	// ReorderItems compares actual item pointers, so even equal-name swaps are
	// resolved by the frontend before we associate rows with the scene snapshot.
	QSignalBlocker blocker(view->selectionModel());
	if (!QMetaObject::invokeMethod(view, "ReorderItems", Qt::DirectConnection)) {
		PLS_WARN("DualOutput", "sources list ReorderItems slot unavailable; source-tree synchronization skipped");
		return snapshot;
	}
	snapshot.rows = visibleItems(scene);
	OBSSourceAutoRelease after = sourceTreeScene();
	if (current != after || snapshot.revision != s_structureRevision.load() || before != snapshot.rows || view->model()->rowCount() != static_cast<int>(snapshot.rows.size()))
		return snapshot;
	snapshot.valid = true;
	return snapshot;
}

bool selectItems(QAbstractItemView *view, const Snapshot &snapshot, const ItemKeys &items)
{
	if (!snapshot.valid || !view || !view->model() || !view->selectionModel() || snapshot.revision != s_structureRevision.load())
		return false;
	OBSSourceAutoRelease current = sourceTreeScene();
	if (current != snapshot.sceneSource || view->model()->rowCount() != static_cast<int>(snapshot.rows.size()))
		return false;
	QItemSelection selection;
	for (size_t row = 0; row < snapshot.rows.size(); ++row) {
		if (items.contains(itemKey(snapshot.rows[row]))) {
			const QModelIndex index = view->model()->index(static_cast<int>(row), 0);
			selection.select(index, index);
		}
	}
	if (snapshot.revision != s_structureRevision.load())
		return false;
	QSignalBlocker blocker(view->selectionModel());
	view->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
	if (!selection.isEmpty() && !view->selectionModel()->isSelected(view->currentIndex()))
		view->selectionModel()->setCurrentIndex(selection.first().topLeft(), QItemSelectionModel::NoUpdate);
	view->viewport()->update();
	return true;
}

bool selectHorizontalItems(QAbstractItemView *view, obs_scene_t *expectedScene)
{
	OBSSourceAutoRelease current = sourceTreeScene();
	// In Studio Mode the list belongs to Preview, while borrowed items may belong
	// to Program. Never execute a native operation on another scene's rows.
	if (!expectedScene || current != obs_scene_get_source(expectedScene))
		return false;
	const auto snapshot = synchronize(view);
	if (snapshot.sceneSource != current)
		return false;
	ItemKeys selected;
	for (const auto &item : snapshot.rows) {
		if (obs_sceneitem_selected(item))
			selected.insert(itemKey(item));
	}
	return selectItems(view, snapshot, selected);
}

} // namespace PLSDualOutputSourceTree
