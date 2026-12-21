/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef COMMONCSS_H
#define COMMONCSS_H

#include <qcolor.h>
#include <qfileinfo.h>
#include <qobject.h>

#include "libprism-globals.h"

class QWidget;

#define PLS_COMMON_CSS_NAME QStringLiteral("libprism")

namespace pls {
struct Css {
	QString name;
	QStringList cssNames;
};
using CssList = QList<Css>;

struct LIBPRISM_API ICommonCSS {
	virtual ~ICommonCSS() = default;
	virtual bool hasName(const QString &name) const = 0;
	virtual void addName(const QString &name, std::function<QString(const char *name)> &&file) = 0;
	virtual QString loadCss(const pls::CssList &cssList, const QStringList &commonCss = QStringList()) const = 0;
};
}

LIBPRISM_API pls::ICommonCSS *pls_common_css();
LIBPRISM_API void pls_set_widget_css(QWidget *widget, const pls::CssList &cssList, const QStringList &commonCss);

inline void pls_use_common_css(QWidget *widget, const QStringList &cssNames)
{
	pls_set_widget_css(widget, {}, cssNames);
}
inline void pls_use_common_css(QWidget *widget, const QString &cssName)
{
	pls_use_common_css(widget, QStringList{cssName});
}

// get theme information
LIBPRISM_API QString pls_theme_get_id();
LIBPRISM_API QString pls_theme_get_name();
LIBPRISM_API bool pls_theme_is_dark();
LIBPRISM_API bool pls_theme_is_light();
LIBPRISM_API bool pls_theme_is_prism();
// get theme variable value
LIBPRISM_API QColor pls_theme_get_color(const QString &var, const QColor &defval = QColor());
LIBPRISM_API int pls_theme_get_integer(const QString &var, int defval = 0);
LIBPRISM_API double pls_theme_get_number(const QString &var, double defval = 0.0);
LIBPRISM_API QString pls_theme_get_string(const QString &var, const QString &defval = QString());
// fill theme variable value
LIBPRISM_API QString pls_theme_prepare_css(const QString &css);
LIBPRISM_API QString pls_theme_prepare_css(const QStringList &css);
LIBPRISM_API QString pls_theme_fill(const QString &text);

#endif // COMMONCSS_H
