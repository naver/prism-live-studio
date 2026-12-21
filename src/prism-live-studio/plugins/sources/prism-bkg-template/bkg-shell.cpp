/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "bkg-shell.hpp"

#include <pls-source.h>
#include "source-property-dialog.hpp"
#include "ISideBar.h"
#include "InstanceManager.h"

#include <obs-module.h>

#include <memory>

#include <QString>

#include <libprism.h>

namespace {
const char *const kSourceId = "prism_background_template_source";

class BackgroundTemplateSideBarButton : public pls::ISideBarToolButton {
public:
	pls::SideBarButtonPosition position() const override { return pls::SideBarButtonPosition::Top; }
	pls::SideBarButtonIndex index() const override { return pls::SideBarButtonIndex::BackgroundTemplate; }
	QString name() const override { return QString::fromUtf8(obs_module_text("VirtualBackground.SourceName")); }
	QString objectName() const override { return QStringLiteral("backgroundTemplateSideBarBtn"); }

	QString styleSheet() const override
	{
		return pls_side_bar_button_style_sheet(QStringLiteral("prism-bkg-template"), QStringLiteral("background-template/icon-source-bgtemplate-off-normal.svg"),
								      QStringLiteral("background-template/icon-source-bgtemplate-off-over.svg"), QStringLiteral("background-template/icon-source-bgtemplate-off-click.svg"),
								      QStringLiteral("background-template/icon-source-bgtemplate-off-disable.svg"), QStringLiteral("background-template/icon-source-bgtemplate-on-normal.svg"),
								      QStringLiteral("background-template/icon-source-bgtemplate-on-over.svg"), QStringLiteral("background-template/icon-source-bgtemplate-on-click.svg"),
								      QStringLiteral("background-template/icon-source-bgtemplate-on-disable.svg"));
	}
	bool isCheckable() const override { return true; }
	bool isChecked() const override { return PLSSourcePropertyDialog::hasVisibleForSourceId(kSourceId); }
	QString tooltip() const override { return name(); }
	void onClicked(bool checked) const override { PLSSourcePropertyDialog::openSidebarProperty(kSourceId, checked); }
};

std::shared_ptr<BackgroundTemplateSideBarButton> g_sidebarButton;

}

void bkg_shell::registerShellEntries()
{
	if (!g_sidebarButton) {
		g_sidebarButton = std::make_shared<BackgroundTemplateSideBarButton>();
		pls_register_instance(g_sidebarButton);
	}
}

void bkg_shell::unregisterShellEntries()
{
	if (g_sidebarButton) {
		pls_unregister_instance(g_sidebarButton);
		g_sidebarButton.reset();
	}
}
