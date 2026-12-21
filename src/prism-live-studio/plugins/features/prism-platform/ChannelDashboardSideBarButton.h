/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef CHANNELDASHBOARDSIDEBARBUTTON_H
#define CHANNELDASHBOARDSIDEBARBUTTON_H

#include <ISideBar.h>

class ChannelDashboardSideBarButton final : public pls::ISideBarToolButton {
public:
	pls::SideBarButtonPosition position() const override;
	pls::SideBarButtonIndex index() const override;
	QString name() const override;
	QString objectName() const override;
	QString styleSheet() const override;
	bool isCheckable() const override;
	bool isChecked() const override;
	bool isEnabled() const override;
	QString tooltip() const override;
	void onClicked(bool checked) const override;
};

#endif // CHANNELDASHBOARDSIDEBARBUTTON_H
