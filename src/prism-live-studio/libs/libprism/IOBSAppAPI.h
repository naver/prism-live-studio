/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef IOBSAPPAPI_H
#define IOBSAPPAPI_H

#include <functional>

#include <pls-object-factory.h>

#include "IInterface.h"

namespace pls {
struct IOBSAppAPI;
using IOBSAppAPIPtr = std::shared_ptr<IOBSAppAPI>;
using IOBSAppAPIs = QList<IOBSAppAPIPtr>;

namespace details {
struct IOBSApp;
using IOBSAppPtr = std::shared_ptr<IOBSApp>;

struct IOBSApp : public pls::IObject {
	~IOBSApp() override = default;

	virtual QString getSystemLocale() const = 0;
};
}

struct IOBSAppAPI : public IInterface {
	~IOBSAppAPI() override = default;

	IID iid() const override { return IID::OBSAppAPI; }

	virtual QString getSystemLocale() const = 0;

	virtual void styleChanging() const = 0;
};
}

#endif // IOBSAPPAPI_H
