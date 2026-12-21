/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef ISIDEBAR_H
#define ISIDEBAR_H

#include <functional>

#include <qicon.h>
#include <qsize.h>

#include "IInterface.h"

class QString;
class QPixmap;
class QWidget;

namespace pls {
struct ISideBar;
struct ISideBarButton;
struct ISideBarToolButton;
struct ISideBarCustomButton;
using ISideBarPtr = std::shared_ptr<ISideBar>;
using ISideBars = QList<ISideBarPtr>;
using ISideBarButtonPtr = std::shared_ptr<ISideBarButton>;
using ISideBarButtons = QList<ISideBarButtonPtr>;
using ISideBarToolButtonPtr = std::shared_ptr<ISideBarToolButton>;
using ISideBarToolButtons = QList<ISideBarToolButtonPtr>;
using ISideBarCustomButtonPtr = std::shared_ptr<ISideBarCustomButton>;
using ISideBarCustomButtons = QList<ISideBarCustomButtonPtr>;

struct ISideBar : public IInterface {
	ENABLE_SHARED_FROM_THIS(ISideBar)

	~ISideBar() override = default;

	IID iid() const override { return IID::SideBar; }

	virtual ISideBarButtonPtr button(SideBarButtonIndex index) const = 0;
	virtual QWidget *widget(SideBarButtonIndex index) const = 0;
	virtual bool isChecked(SideBarButtonIndex index) = 0;
	virtual void setChecked(SideBarButtonIndex index, bool checked) = 0;
	virtual void updateIcon(SideBarButtonIndex index) = 0;
	virtual void setStyleSheet(SideBarButtonIndex index, const QString &styleSheet) = 0;

	bool isChecked(const ISideBarButton *button);
	void setChecked(const ISideBarButton *button, bool checked);
	void setStyleSheet(const ISideBarButton *button, const QString &styleSheet);
};

struct ISideBarButton : public IInterface {
	enum class Type { ToolButton, CustomButton };

	ENABLE_SHARED_FROM_THIS(ISideBarButton)

	~ISideBarButton() override = default;

	IID iid() const override { return IID::SideBarButton; }

	virtual Type type() const = 0;
	virtual SideBarButtonPosition position() const = 0;
	virtual SideBarButtonIndex index() const = 0;
	virtual QString name() const = 0;
	virtual QString objectName() const { return QString(); }
	virtual QString styleSheet() const { return QString(); }
	virtual void onClicked(const ISideBarToolButton *clicked, bool checked) const {}
};
struct ISideBarToolButton : public ISideBarButton {
	ENABLE_SHARED_FROM_THIS(ISideBarToolButton)

	~ISideBarToolButton() override = default;

	Type type() const override { return Type::ToolButton; }

	virtual QIcon icon(bool checked) const { return QIcon(); }
	virtual QSize iconSize() const { return QSize(32, 32); }
	virtual bool isCheckable() const = 0;
	virtual bool isChecked() const { return false; };
	virtual bool isEnabled() const { return true; }
	virtual QString tooltip() const = 0;
	virtual void onClicked(bool checked) const {}
};
struct ISideBarCustomButton : public ISideBarButton {
	ENABLE_SHARED_FROM_THIS(ISideBarCustomButton)

	~ISideBarCustomButton() override = default;

	Type type() const override { return Type::CustomButton; }

	virtual QWidget *button() const = 0;
};

inline bool ISideBar::isChecked(const ISideBarButton *button)
{
	return isChecked(button->index());
}
inline void ISideBar::setChecked(const ISideBarButton *button, bool checked)
{
	setChecked(button->index(), checked);
}
inline void ISideBar::setStyleSheet(const ISideBarButton *button, const QString &styleSheet)
{
	setStyleSheet(button->index(), styleSheet);
}
}

#endif // ISIDEBAR_H
