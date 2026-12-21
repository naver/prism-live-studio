/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "sp-source-model.hpp"

#include <obs-frontend-api.h>
#include <obs.hpp>

#include <QApplication>
#include <QEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMetaObject>
#include <QMouseEvent>
#include <QObject>
#include <QHash>
#include <QString>

#include <algorithm>
#include <memory>
#include <vector>

namespace {

bool collectSceneItems(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
	auto &items = *static_cast<std::vector<obs_sceneitem_t *> *>(data);
	if (obs_sceneitem_is_group(item))
		obs_sceneitem_group_enum_items(item, collectSceneItems, data);
	items.push_back(item);
	return true;
}

std::vector<obs_sceneitem_t *> currentSceneItems()
{
	std::vector<obs_sceneitem_t *> items;
	OBSSourceAutoRelease sceneSource = sp_source_model::currentSceneSource();
	if (obs_scene_t *scene = obs_scene_from_source(sceneSource))
		obs_scene_enum_items(scene, collectSceneItems, &items);
	return items;
}

class AddSourcePlacementController final : public QObject {
public:
	void start()
	{
		qApp->installEventFilter(this);
		obs_frontend_add_event_callback(frontendEvent, this);
		reconnectSceneSignals();
	}

	void stop()
	{
		qApp->removeEventFilter(this);
		obs_frontend_remove_event_callback(frontendEvent, this);
		sceneSignals.clear();
		sceneSources.clear();
	}

	void addHandler(const QString &sourceId, sp_source_model::AddSourceHandler handler) { handlers.insert(sourceId, handler); }
	void removeHandler(const QString &sourceId) { handlers.remove(sourceId); }
	bool empty() const { return handlers.isEmpty(); }

private:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		if (auto *menu = qobject_cast<QMenu *>(watched); menu) {
			if (event->type() == QEvent::Show)
				markAddSourceMenu(menu);
			else if (menu->property("spAddSourceMenu").toBool() && event->type() == QEvent::MouseButtonRelease)
				armAddSource(menu->actionAt(static_cast<QMouseEvent *>(event)->position().toPoint()));
			else if (menu->property("spAddSourceMenu").toBool() && event->type() == QEvent::KeyPress) {
				auto *key = static_cast<QKeyEvent *>(event);
				if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter || key->key() == Qt::Key_Space)
					armAddSource(menu->activeAction());
			}
		} else if (event->type() == QEvent::Show) {
			if (!pendingSourceId.isEmpty() && watched->inherits("OBSBasicSourceSelect"))
				sourceSelectOpen = true;
		} else if (!pendingSourceId.isEmpty() && sourceSelectOpen && watched->inherits("OBSBasicSourceSelect") &&
			   (event->type() == QEvent::Hide || event->type() == QEvent::Close)) {
			sourceSelectOpen = false;
			pendingSourceId.clear();
		}
		return QObject::eventFilter(watched, event);
	}

	static QString frontendText(const char *key)
	{
		const char *text = obs_frontend_get_locale_string(key);
		return QString::fromUtf8(text ? text : "");
	}

	static bool hasAction(const QMenu *menu, const QString &text)
	{
		return std::any_of(menu->actions().cbegin(), menu->actions().cend(), [&text](const QAction *action) { return action->text() == text; });
	}

	void markAddSourceMenu(QMenu *menu)
	{
		const bool isAddSourceMenu = menu->title() == frontendText("AddSource") && hasAction(menu, frontendText("Basic.Scene")) && hasAction(menu, frontendText("Group"));
		menu->setProperty("spAddSourceMenu", isAddSourceMenu);
	}

	void armAddSource(QAction *action)
	{
		if (!action)
			return;
		for (const QString &sourceId : handlers.keys()) {
			const QByteArray id = sourceId.toUtf8();
			if (action->text() == QString::fromUtf8(obs_source_get_display_name(id.constData()))) {
				pendingSourceId = sourceId;
				sourceSelectOpen = false;
				return;
			}
		}
	}

	static void frontendEvent(enum obs_frontend_event event, void *data)
	{
		auto *self = static_cast<AddSourcePlacementController *>(data);
		switch (event) {
		case OBS_FRONTEND_EVENT_FINISHED_LOADING:
			self->frontendLoaded = true;
			self->reconnectSceneSignals();
			break;
		// currentSceneSource() flips the hooked scene on any of these
		//: the previewed scene changing, or Studio Mode
		// toggling program/preview as the add target.
		case OBS_FRONTEND_EVENT_PREVIEW_SCENE_CHANGED:
		case OBS_FRONTEND_EVENT_SCENE_CHANGED:
		case OBS_FRONTEND_EVENT_STUDIO_MODE_ENABLED:
		case OBS_FRONTEND_EVENT_STUDIO_MODE_DISABLED:
			self->reconnectSceneSignals();
			break;
		case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
			self->sceneSignals.clear();
			self->sceneSources.clear();
			break;
		default:
			break;
		}
	}

	static void itemAdded(void *data, calldata_t *params)
	{
		auto *self = static_cast<AddSourcePlacementController *>(data);
		auto *item = static_cast<obs_sceneitem_t *>(calldata_ptr(params, "item"));
		obs_source_t *source = item ? obs_sceneitem_get_source(item) : nullptr;
		const char *id = source ? obs_source_get_unversioned_id(source) : nullptr;
		if (self->frontendLoaded && !self->pendingSourceId.isEmpty() && id && self->pendingSourceId == QString::fromUtf8(id)) {
			const auto handler = self->handlers.value(self->pendingSourceId, nullptr);
			self->pendingSourceId.clear();
			if (handler)
				handler(item);
		}
		self->queueReconnect();
	}

	static void sceneChanged(void *data, calldata_t *) { static_cast<AddSourcePlacementController *>(data)->queueReconnect(); }

	void queueReconnect()
	{
		QMetaObject::invokeMethod(
			this, [this]() { reconnectSceneSignals(); }, Qt::QueuedConnection);
	}

	void addSceneSignals(obs_source_t *sceneSource)
	{
		if (!sceneSource)
			return;
		sceneSources.emplace_back(sceneSource);
		signal_handler_t *handler = obs_source_get_signal_handler(sceneSource);
		sceneSignals.emplace_back(std::make_unique<OBSSignal>(handler, "item_add", itemAdded, this));
		sceneSignals.emplace_back(std::make_unique<OBSSignal>(handler, "item_remove", sceneChanged, this));
	}

	void reconnectSceneSignals()
	{
		sceneSignals.clear();
		sceneSources.clear();

		// Studio Mode adds sources to the previewed scene, so item_add fires on
		// its signal handler, not the program scene's. Hook the
		// same scene the property dialog edits; re-runs on PREVIEW_SCENE_CHANGED /
		// SCENE_CHANGED / STUDIO_MODE_ENABLED / STUDIO_MODE_DISABLED (frontendEvent).
		OBSSourceAutoRelease current = sp_source_model::currentSceneSource();
		addSceneSignals(current);
		for (obs_sceneitem_t *item : currentSceneItems()) {
			if (!obs_sceneitem_is_group(item))
				continue;
			obs_scene_t *groupScene = obs_sceneitem_group_get_scene(item);
			addSceneSignals(groupScene ? obs_scene_get_source(groupScene) : nullptr);
		}
	}

	bool frontendLoaded = false;
	bool sourceSelectOpen = false;
	QHash<QString, sp_source_model::AddSourceHandler> handlers;
	QString pendingSourceId;
	std::vector<std::unique_ptr<OBSSignal>> sceneSignals;
	std::vector<OBSSource> sceneSources;
};

std::unique_ptr<AddSourcePlacementController> controller;

} // namespace

void sp_source_model::registerAddSourceHandler(const char *unversionedTypeId, AddSourceHandler handler)
{
	if (!unversionedTypeId || !*unversionedTypeId || !handler)
		return;
	if (!controller) {
		controller = std::make_unique<AddSourcePlacementController>();
		controller->addHandler(QString::fromUtf8(unversionedTypeId), handler);
		controller->start();
		return;
	}
	controller->addHandler(QString::fromUtf8(unversionedTypeId), handler);
}

void sp_source_model::unregisterAddSourceHandler(const char *unversionedTypeId)
{
	if (!controller || !unversionedTypeId)
		return;
	controller->removeHandler(QString::fromUtf8(unversionedTypeId));
	if (controller->empty()) {
		controller->stop();
		controller.reset();
	}
}
