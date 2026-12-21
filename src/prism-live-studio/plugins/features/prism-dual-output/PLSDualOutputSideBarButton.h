/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <ISideBar.h>

// Sidebar toggle for dual output. Position and iconography follow the approved
// Figma design: first Top-area button below the user profile, dual-display glyph,
// PRISM accent yellow when checked.
class PLSDualOutputSideBarButton : public pls::ISideBarToolButton {
public:
	pls::SideBarButtonPosition position() const override { return pls::SideBarButtonPosition::Top; }
	pls::SideBarButtonIndex index() const override { return pls::SideBarButtonIndex::DualOutput; }
	QString name() const override { return QStringLiteral("DualOutput"); }
	QString objectName() const override { return QStringLiteral("dualOutputBtn"); }
	QString styleSheet() const override;
	bool isCheckable() const override { return true; }
	bool isChecked() const override;
	QString tooltip() const override;
	void onClicked(bool checked) const override;
};
