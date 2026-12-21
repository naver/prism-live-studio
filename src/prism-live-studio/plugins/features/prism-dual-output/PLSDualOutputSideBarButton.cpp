/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSDualOutputSideBarButton.h"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <libprism.h>
#include <InstanceManager.h>

#include <qguiapplication.h>
#include <qicon.h>
#include <qpainter.h>
#include <qpixmap.h>
#include <qscreen.h>
#include <qsvgrenderer.h>
#include <qwidget.h>

#include "PLSDualOutputManager.h"

QString PLSDualOutputSideBarButton::styleSheet() const
{
	return pls_side_bar_button_style_sheet(QStringLiteral("prism-dual-output"), QStringLiteral("dual-output/ic_dualoutput_off_normal.svg"),
								      QStringLiteral("dual-output/ic_dualoutput_off_over.svg"), QStringLiteral("dual-output/ic_dualoutput_off_click.svg"),
								      QStringLiteral("dual-output/ic_dualoutput_off_disable.svg"), QStringLiteral("dual-output/ic_dualoutput_on_normal.svg"),
								      QStringLiteral("dual-output/ic_dualoutput_on_over.svg"), QStringLiteral("dual-output/ic_dualoutput_on_click.svg"),
								      QStringLiteral("dual-output/ic_dualoutput_on_disable.svg"));
}

bool PLSDualOutputSideBarButton::isChecked() const
{
	return PLSDualOutputManager::instance()->isEnabled();
}

QString PLSDualOutputSideBarButton::tooltip() const
{
	return QString::fromUtf8(obs_module_text("DualOutput.Title"));
}

void PLSDualOutputSideBarButton::onClicked(bool checked) const
{
	const bool actual = PLSDualOutputManager::instance()->setEnabled(checked);
	if (actual == checked)
		return;

	// The toggle was refused (e.g. user kept Studio Mode) - snap the button back.
	if (auto sideBar = pls_query_instance<pls::ISideBar>(pls::IID::SideBar); sideBar)
		sideBar->setChecked(this, actual);
}
