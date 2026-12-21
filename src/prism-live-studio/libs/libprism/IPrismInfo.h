/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef IPRISMINFO_H
#define IPRISMINFO_H

#include "IInterface.h"

class QAction;
class QMenu;
class QRect;
class QWidget;

namespace pls {
struct IPrismInfo;
using IPrismInfoPtr = std::shared_ptr<IPrismInfo>;
using IPrismInfos = QList<IPrismInfoPtr>;
struct IPrismInfoButtonBadge;
using IPrismInfoButtonBadgePtr = std::shared_ptr<IPrismInfoButtonBadge>;
using IPrismInfoButtonBadges = QList<IPrismInfoButtonBadgePtr>;

struct IPrismInfo : public IInterface {
	ENABLE_SHARED_FROM_THIS(IPrismInfo)

	~IPrismInfo() override = default;

	IID iid() const override { return IID::PrismInfo; }

	virtual void setBadgeVisible(PrismInfoButtonBadgeId id, bool visible) = 0;
	virtual void hideAllBadges() = 0;
};
struct IPrismInfoButtonBadge : public IInterface {
	ENABLE_SHARED_FROM_THIS(IPrismInfoButtonBadge)

	~IPrismInfoButtonBadge() override = default;

	IID iid() const override { return IID::PrismInfoButtonBadge; }

	virtual PrismInfoButtonBadgeId id() const = 0;
	virtual QRect geometry(const QRect &rect) const = 0;
	virtual QWidget *widget(QWidget *parent) const = 0;
};
struct IPrismInfoMenuItems : public IInterface {
	ENABLE_SHARED_FROM_THIS(IPrismInfoMenuItems)

	~IPrismInfoMenuItems() override = default;

	IID iid() const override { return IID::PrismInfoMenuItems; }

	virtual QList<QPair<PrismInfoMenuItemId, QAction *>> items(QMenu *menu) const = 0;
};
}

#endif // IPRISMINFO_H
