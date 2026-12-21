/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "sticker-sidebar.h"

#include <ISideBar.h>
#include <InstanceManager.h>
#include <libprism.h>
#include <source-property-dialog.hpp>
#include <sp-source-model.hpp>
#include <properties-view.hpp>

#include <obs-module.h>
#include <util/config-file.h>

#include <QAction>
#include <QPointer>

namespace {
class StickerProperties final : public PLSSourcePropertyDialog {
public:
	using PLSSourcePropertyDialog::PLSSourcePropertyDialog;

private:
	void onEditSourceChanged(obs_source_t *source) override
	{
		if (view) {
			view->hide();
			view->deleteLater();
			view = nullptr;
		}
		if (!source)
			return;

		OBSDataAutoRelease settings = obs_source_get_settings(source);
		view = new OBSPropertiesView(settings.Get(), source,
			[](void *object) { return obs_source_properties(static_cast<obs_source_t *>(object)); }, nullptr,
			[](void *object, obs_data_t *values) { obs_source_update(static_cast<obs_source_t *>(object), values); });
		setContentWidget(view);
	}

	void onRestoreDefaults() override { onEditSourceChanged(source()); }

	OBSPropertiesView *view = nullptr;
};

class StickerSidebarButton final : public pls::ISideBarToolButton {
public:
	StickerSidebarButton(const char *currentId, const char *legacyId) : currentId(currentId), legacyId(legacyId) {}

	pls::SideBarButtonPosition position() const override { return pls::SideBarButtonPosition::Top; }
	pls::SideBarButtonIndex index() const override { return pls::SideBarButtonIndex::Sticker; }
	QString name() const override { return QString::fromUtf8(obs_module_text("Sticker.SourceName")); }
	QString objectName() const override { return QStringLiteral("prismStickerSideBarBtn"); }
	QString styleSheet() const override
	{
		return pls_side_bar_button_style_sheet(QStringLiteral("prism-sticker"), QStringLiteral("sticker/ic_sticker_off_normal.svg"),
			QStringLiteral("sticker/ic_sticker_off_over.svg"), QStringLiteral("sticker/ic_sticker_off_click.svg"),
			QStringLiteral("sticker/ic_sticker_off_disable.svg"), QStringLiteral("sticker/ic_sticker_on_normal.svg"),
			QStringLiteral("sticker/ic_sticker_on_over.svg"), QStringLiteral("sticker/ic_sticker_on_click.svg"),
			QStringLiteral("sticker/ic_sticker_on_disable.svg"));
	}
	bool isCheckable() const override { return true; }
	bool isChecked() const override { return PLSSourcePropertyDialog::hasVisibleForSourceId(currentId) || PLSSourcePropertyDialog::hasVisibleForSourceId(legacyId); }
	QString tooltip() const override { return name(); }
	void onClicked(bool checked) const override
	{
		const char *id = currentId;
		if (PLSSourcePropertyDialog::hasVisibleForSourceId(legacyId))
			id = legacyId;
		else if (!PLSSourcePropertyDialog::hasVisibleForSourceId(currentId)) {
			if (auto target = sp_source_model::resolveTarget({currentId, legacyId}, nullptr, true))
				id = obs_source_get_unversioned_id(target);
		}
		PLSSourcePropertyDialog::openSidebarProperty(id, checked);
	}

private:
	const char *currentId;
	const char *legacyId;
};

std::shared_ptr<StickerSidebarButton> sidebarButton;
QPointer<QAction> preferenceAction;
}

bool registerStickerTools(const char *currentId, const char *legacyId)
{
	const auto factory = [](obs_source_t *source) { return new StickerProperties(source, static_cast<QWidget *>(obs_frontend_get_main_window())); };
	for (const auto *id : {currentId, legacyId})
		PLSSourcePropertyDialog::registerFactory(QString::fromUtf8(id), factory, pls::SideBarButtonIndex::Sticker);

	auto *config = obs_frontend_get_user_config();
	if (!config)
		return false;
	const bool enabled = config_get_bool(config, "LocalStickers", "Enabled");
	preferenceAction = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction(obs_module_text("Sticker.EnableLocal")));
	if (preferenceAction) {
		preferenceAction->setCheckable(true);
		preferenceAction->setChecked(enabled);
		QObject::connect(preferenceAction.data(), &QAction::toggled, preferenceAction.data(), [config](bool checked) {
			config_set_bool(config, "LocalStickers", "Enabled", checked);
			if (config_save_safe(config, "tmp", nullptr) != CONFIG_SUCCESS)
				blog(LOG_WARNING, "[prism-sticker] Could not save the local sticker preference");
		});
	}
	if (!enabled)
		return false;
	sidebarButton = std::make_shared<StickerSidebarButton>(currentId, legacyId);
	pls_register_instance(sidebarButton);
	return true;
}

void unregisterStickerTools()
{
	delete preferenceAction.data();
	pls_unregister_instance(sidebarButton);
	sidebarButton.reset();
}
