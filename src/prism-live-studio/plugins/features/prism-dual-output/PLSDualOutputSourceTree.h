/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <cstdint>
#include <vector>

#include <obs.hpp>
#include <qabstractitemview.h>
#include <qpair.h>
#include <qset.h>
#include <qstring.h>

namespace PLSDualOutputSourceTree {

using ItemKey = QPair<QString, int64_t>;
using ItemKeys = QSet<ItemKey>;

// A snapshot is only used synchronously on the UI thread, after native ReorderItems.
struct Snapshot {
	OBSSource sceneSource;
	std::vector<OBSSceneItem> rows;
	uint64_t revision = 0;
	bool valid = false;
};

ItemKey itemKey(obs_sceneitem_t *item);
std::vector<OBSSceneItem> selectedItems(obs_scene_t *scene);
void invalidateStructure();
Snapshot synchronize(QAbstractItemView *view);
bool selectItems(QAbstractItemView *view, const Snapshot &snapshot, const ItemKeys &items);
bool selectHorizontalItems(QAbstractItemView *view, obs_scene_t *expectedScene);

} // namespace PLSDualOutputSourceTree
