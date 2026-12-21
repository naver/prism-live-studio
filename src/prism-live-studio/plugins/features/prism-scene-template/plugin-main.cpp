/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "SceneTemplateContainer.h"
#include "SceneTemplateWidgets.h"
#include "SceneTemplateMediaManage.h"
#include "SceneTemplateInstaller.h"
#include "SceneTemplateHelpers.h"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <libprism.h>
#include <ISideBar.h>
#include <InstanceManager.h>

#include <QPointer>
#include <QCoreApplication>
#include <QMetaObject>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QWidget>

#include <memory>

#include "PLSSceneTemplateResourceMgr.h"
#include "liblog.h"

static const char *MODULE_NAME = "prism-scene-template";

struct SceneTemplateLifecycleState {
	int activeInstallCount = 0;
	bool shutdownPending = false;
};

class SceneTemplate : public pls::ISideBarToolButton {
public:
	pls::SideBarButtonPosition position() const override { return pls::SideBarButtonPosition::Top; }
	pls::SideBarButtonIndex index() const override { return pls::SideBarButtonIndex::SceneTemplate; }
	QString name() const override { return QStringLiteral("Scene Template"); }
	QString objectName() const override { return QStringLiteral("sceneTemplateSideBarBtn"); }
	QString styleSheet() const override
	{
		return pls_theme_button_style_sheet(QStringLiteral("prism-scene-template"), QStringLiteral("sidebar/scene-template/ic_scenetemplate_off_normal.svg"),
						    QStringLiteral("sidebar/scene-template/ic_scenetemplate_off_hover.svg"), QStringLiteral("sidebar/scene-template/ic_scenetemplate_off_click.svg"),
						    QStringLiteral("sidebar/scene-template/ic_scenetemplate_off_disable.svg"), QStringLiteral("sidebar/scene-template/ic_scenetemplate_on_normal.svg"),
						    QStringLiteral("sidebar/scene-template/ic_scenetemplate_on_hover.svg"), QStringLiteral("sidebar/scene-template/ic_scenetemplate_on_click.svg"),
						    QStringLiteral("sidebar/scene-template/ic_scenetemplate_on_disable.svg"));
	}
	bool isCheckable() const override { return true; }
	QString tooltip() const override { return QString::fromUtf8(obs_module_text("SceneTemplate.Tooltip")); }

	void onClicked(bool checked) const override
	{
		if (checked) {
			if (!m_dialog) {
				// No parent: this window used to be owned by the OBS main window (Qt::Window +
				// parent=main window), which on Windows makes it an "owned window" that the OS
				// always keeps above its owner -- the main window could never raise() above it.
				// Making it parent-less removes that owner/owned z-order constraint. See shutdown()
				// for the explicit cleanup this now requires (no longer destroyed via parent-child
				// ownership when the main window is destroyed).
				m_dialog = new SceneTemplateContainer(nullptr);

				// Connect install signal to perform actual OBS template installation.
				QPointer<SceneTemplateContainer> dialog = m_dialog;
				const auto lifecycle = m_lifecycleState;
				m_installRequestedConnection = QObject::connect(
					PLS_SCENE_TEMPLATE_MEDIA_MANAGE, &SceneTemplateMediaManage::installRequested, m_dialog,
					[lifecycle, dialog](const SceneTemplateItem &item, SceneInstallButton *button) {
						if (lifecycle->shutdownPending) {
							if (button)
								button->endInstall();
							return;
						}
						if (lifecycle->activeInstallCount > 0) {
							PLS_INFO(MODULE_NAME, "scene template installation request ignored: another template is still installing, requested_item=%s",
								 qUtf8Printable(item.itemId()));
							if (button)
								button->endInstall();
							return;
						}
						const SceneTemplateItem installItem = item;
						const QPointer<SceneInstallButton> installButton(button);
						++lifecycle->activeInstallCount;
						installSceneTemplate(installItem, [lifecycle, dialog, installButton](SceneTemplateInstallResult result) {
							pls_async_call_mt(qApp, [lifecycle, dialog, installButton, result]() {
								if (installButton)
									installButton->endInstall();
								if (!lifecycle->shutdownPending && result == SceneTemplateInstallResult::Success && dialog) {
									dialog->showMainSceneTemplatePage();
								} else if (!lifecycle->shutdownPending && result == SceneTemplateInstallResult::Failed) {
									if (dialog) {
										dialog->showInstallFailureAlert();
									} else {
										auto *mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
										sceneTemplateAlertView(mainWindow, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Install.Common.Error"),
												 {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
									}
								}
								if (lifecycle->activeInstallCount > 0)
									--lifecycle->activeInstallCount;
								if (lifecycle->shutdownPending && lifecycle->activeInstallCount == 0 && dialog) {
									// Let the direct signal emission return before deleting its sending widget.
									QTimer::singleShot(0, dialog.data(), [dialog]() {
										if (dialog)
											delete dialog.data();
									});
								}
							});
						});
					});
				m_visibilityConnection = QObject::connect(m_dialog, &SceneTemplateContainer::visibilityChanged, m_dialog, [this](bool visible) {
					if (auto sideBar = pls_query_instance<pls::ISideBar>(pls::IID::SideBar); sideBar)
						sideBar->setChecked(this, visible);
				});
			}
			m_dialog->show();
			m_dialog->raise();
			m_dialog->activateWindow();
		} else {
			if (m_dialog)
				m_dialog->close();
		}
	}

	// Explicit teardown for the now-parent-less dialog (see onClicked()): with no parent, it's no
	// longer destroyed automatically via Qt's parent-child ownership when the main window is
	// destroyed, so obs_module_unload() must delete it itself.
	void beginShutdown() const
	{
		QObject::disconnect(m_installRequestedConnection);
		QObject::disconnect(m_visibilityConnection);
		if (m_lifecycleState->activeInstallCount > 0 || m_lifecycleState->shutdownPending) {
			m_lifecycleState->shutdownPending = true;
		} else if (m_dialog) {
			delete m_dialog;
		}
		if (auto *mediaManage = SceneTemplateMediaManage::instanceIfCreated())
			mediaManage->beginShutdown();
	}

	void finalizeShutdown() const
	{
		if (m_lifecycleState->activeInstallCount > 0) {
			beginShutdown();
		} else if (m_dialog) {
			delete m_dialog;
		}
		if (auto *mediaManage = SceneTemplateMediaManage::instanceIfCreated())
			mediaManage->finalizeShutdown();
	}

private:
	mutable QPointer<SceneTemplateContainer> m_dialog;
	mutable std::shared_ptr<SceneTemplateLifecycleState> m_lifecycleState = std::make_shared<SceneTemplateLifecycleState>();
	mutable QMetaObject::Connection m_installRequestedConnection;
	mutable QMetaObject::Connection m_visibilityConnection;
};

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-scene-template", "en-US")
MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM scene template";
}

static void preloadSceneTemplateThumbnails();
static bool g_startupThumbnailPrefetchStarted = false;

static void onFrontendEvent(enum obs_frontend_event event, void *data)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		if (!g_startupThumbnailPrefetchStarted && QCoreApplication::instance()) {
			g_startupThumbnailPrefetchStarted = true;
			preloadSceneTemplateThumbnails();
		}
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
		beginSceneTemplateCollectionChange();
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
		finishSceneTemplateCollectionChange();
		checkSceneTemplateSourceUpdate();
		break;
	case OBS_FRONTEND_EVENT_EXIT:
		static_cast<SceneTemplate *>(data)->beginShutdown();
		break;
	default:
		break;
	}
}

const char *obs_module_name()
{
	return "prism-scene-template";
}

// Kept alongside the InstanceManager's own registration (which just holds another shared_ptr to
// the same object) so obs_module_unload() can reach SceneTemplate::shutdown() to explicitly
// destroy the now-parent-less dialog. See onClicked()/shutdown() in the SceneTemplate class above.
static std::shared_ptr<SceneTemplate> g_sceneTemplateButton;

struct StartupThumbnailPrefetchState {
	QStringList itemIds;
	QSet<QString> activeItemIds;
	int nextIndex = 0;
	QMetaObject::Connection connection;
};

static void downloadNextStartupThumbnails(const std::shared_ptr<StartupThumbnailPrefetchState> &state)
{
	constexpr int kMaxConcurrentDownloads = 4;
	while (state->activeItemIds.size() < kMaxConcurrentDownloads && state->nextIndex < state->itemIds.size()) {
		const auto itemId = state->itemIds[state->nextIndex++];
		state->activeItemIds.insert(itemId);
		PLS_SCENE_TEMPLATE_RESOURCE->downloadItem(itemId, pls::rsm::ResourceType::Thumbnail);
	}
	if (state->nextIndex >= state->itemIds.size() && state->activeItemIds.isEmpty())
		QObject::disconnect(state->connection);
}

static void preloadSceneTemplateThumbnails()
{
	auto *app = QCoreApplication::instance();
	if (!app)
		return;
	const QPointer<QObject> receiver(app);
	pls::rsm::getResourceManager()->loadCategoryMetadata(PLS_RSM_CID_SCENE_TEMPLATES_V2, receiver, [receiver](bool ok) {
		if (!receiver)
			return;
		if (!ok) {
			PLS_WARN(MODULE_NAME, "scene template startup thumbnail preload skipped: v2 metadata unavailable");
			return;
		}

		PLS_SCENE_TEMPLATE_RESOURCE->getGroups(receiver, [receiver](const std::list<pls::rsm::Group> &groups) {
			if (!receiver)
				return;
			PLS_INFO(MODULE_NAME, "scene template startup thumbnail preload groups received: group_count=%d", static_cast<int>(groups.size()));
			auto state = std::make_shared<StartupThumbnailPrefetchState>();
			QSet<QString> seenItemIds;
			for (const auto &group : groups) {
				auto items = group.items();
				items.sort([&group](const pls::rsm::Item &left, const pls::rsm::Item &right) {
					return PLS_SCENE_TEMPLATE_RESOURCE->getOrder(group.groupId(), left.itemId()) < PLS_SCENE_TEMPLATE_RESOURCE->getOrder(group.groupId(), right.itemId());
				});
				for (const auto &item : items) {
					if (state->itemIds.size() >= kSceneTemplateInitialVisibleItemCount)
						break;
					if (!seenItemIds.contains(item.itemId())) {
						seenItemIds.insert(item.itemId());
						state->itemIds.append(item.itemId());
					}
				}
				if (state->itemIds.size() >= kSceneTemplateInitialVisibleItemCount)
					break;
			}
			state->connection = QObject::connect(PLS_SCENE_TEMPLATE_RESOURCE, &CategorySceneTemplate::onItemResourcesDownloaded, receiver,
								     [state](const SceneTemplateItem &item, pls::rsm::ResourceType resourceType, pls::rsm::State) {
									     if (resourceType != pls::rsm::ResourceType::Thumbnail || !state->activeItemIds.remove(item.itemId()))
										     return;
									     downloadNextStartupThumbnails(state);
								     });
			PLS_INFO(MODULE_NAME, "scene template startup thumbnail preload requested: item_count=%d", static_cast<int>(state->itemIds.size()));
			downloadNextStartupThumbnails(state);
		});
	});
}

bool obs_module_load(void)
{
	pls_init_css();
	g_sceneTemplateButton = std::make_shared<SceneTemplate>();
	pls_register_instance(g_sceneTemplateButton);
	registerSceneTemplateCollectionDataCallback();
	obs_frontend_add_event_callback(onFrontendEvent, g_sceneTemplateButton.get());
	// Initialize the scene template resource category before startup downloads use its registration.
	PLS_SCENE_TEMPLATE_RESOURCE_V1;
	PLS_SCENE_TEMPLATE_RESOURCE;

	if (isObsSupportExportTemplates()) {
		obs_frontend_add_tools_menu_item(
			obs_module_text("SceneTemplate.Tools.ImportOverlay"),
			[](void *) {
				auto *win = static_cast<QWidget *>(obs_frontend_get_main_window());
				importLocalOverlay(win);
			},
			nullptr);
		obs_frontend_add_tools_menu_item(
			obs_module_text("SceneTemplate.Tools.ExportOverlay"),
			[](void *) {
				auto *win = static_cast<QWidget *>(obs_frontend_get_main_window());
				exportCurrentScenes(win);
			},
			nullptr);
	}

	return true;
}

void obs_module_unload(void)
{
	unregisterSceneTemplateCollectionDataCallback();
	obs_frontend_remove_event_callback(onFrontendEvent, g_sceneTemplateButton.get());
	if (g_sceneTemplateButton) {
		g_sceneTemplateButton->finalizeShutdown();
	}
	SceneTemplateImageView::shutdownImageDecodePool();
	pls_unregister_instance(g_sceneTemplateButton);
	g_sceneTemplateButton.reset();
}
