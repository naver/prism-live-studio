/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef IOBSTHEMEAPI_H
#define IOBSTHEMEAPI_H

#include <functional>

#include <pls-object-factory.h>

#include "IInterface.h"

namespace pls {
struct IOBSThemeAPI;
using IOBSThemeAPIPtr = std::shared_ptr<IOBSThemeAPI>;
using IOBSThemeAPIs = QList<IOBSThemeAPIPtr>;

namespace details {
struct IOBSTheme;
using IOBSThemePtr = std::shared_ptr<IOBSTheme>;

struct IOBSTheme : public pls::IObject {
	virtual ~IOBSTheme() = default;

	virtual QString id() const = 0;
	virtual QString name() const = 0;
	virtual bool isDark() const = 0;
	virtual QColor color(const QString &var, const QColor &defval = QColor()) const = 0;
	virtual QString prepareCSS(const QStringList &css) const = 0;
};
}

struct IOBSThemeAPI : public IInterface {
	~IOBSThemeAPI() override = default;

	IID iid() const override { return IID::OBSThemeAPI; }

	virtual QString id() const = 0;
	virtual QString name() const = 0;
	virtual bool isDark() const = 0;
	virtual bool isLight() const = 0;
	virtual bool isPrism() const = 0;
	virtual QColor color(const QString &var, const QColor &defval = QColor()) const = 0;
	virtual int integer(const QString &var, int defval = 0) const = 0;
	virtual double number(const QString &var, double defval = 0.0) const = 0;
	virtual QString string(const QString &var, const QString &defval = QString()) const = 0;
	virtual QString prepareCSS(const QStringList &css, const QString &defval = QString()) const = 0;
};
}

#endif // IOBSTHEMEAPI_H
