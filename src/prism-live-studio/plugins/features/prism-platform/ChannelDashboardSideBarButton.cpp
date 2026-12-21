/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "ChannelDashboardSideBarButton.h"

#include <IChannelDashboard.h>
#include <InstanceManager.h>
#include <libprism.h>
#include <libutils-api.h>

pls::SideBarButtonPosition ChannelDashboardSideBarButton::position() const
{
	return pls::SideBarButtonPosition::Top;
}

pls::SideBarButtonIndex ChannelDashboardSideBarButton::index() const
{
	return pls::SideBarButtonIndex::ChannelDashboard;
}

QString ChannelDashboardSideBarButton::name() const
{
	return QString::fromUtf8(pls::IChannelDashboard::CHANNEL_DOCK_TITLE);
}

QString ChannelDashboardSideBarButton::objectName() const
{
	return QStringLiteral("channelDashboardSideBarBtn");
}

QString ChannelDashboardSideBarButton::styleSheet() const
{
	return pls_theme_button_style_sheet(QStringLiteral("prism-platform"), QStringLiteral("channel-dashboard/multistream-normal.svg"),
								      QStringLiteral("channel-dashboard/multistream-hover.svg"), QStringLiteral("channel-dashboard/multistream-click.svg"),
								      QStringLiteral("channel-dashboard/multistream-disable.svg"), QStringLiteral("channel-dashboard/multistream-on.svg"),
								      QStringLiteral("channel-dashboard/multistream-on.svg"), QStringLiteral("channel-dashboard/multistream-on.svg"),
								      QStringLiteral("channel-dashboard/multistream-on-disable.svg"));
}

bool ChannelDashboardSideBarButton::isCheckable() const
{
	return true;
}

bool ChannelDashboardSideBarButton::isChecked() const
{
	const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard);
	return dashboard && dashboard->isDashboardVisible();
}

bool ChannelDashboardSideBarButton::isEnabled() const
{
	const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard);
	return dashboard != nullptr;
}

QString ChannelDashboardSideBarButton::tooltip() const
{
	return QString::fromUtf8(pls::IChannelDashboard::CHANNEL_DOCK_TITLE);
}

void ChannelDashboardSideBarButton::onClicked(bool) const
{
	pls_check_app_exiting();
	const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard);
	const auto sideBar = pls_query_instance<pls::ISideBar>(pls::IID::SideBar);
	if (!dashboard) {
		if (sideBar)
			sideBar->setChecked(index(), false);
		return;
	}
	dashboard->toggleVisible();
	if (sideBar)
		sideBar->setChecked(index(), dashboard->isDashboardVisible());
}
