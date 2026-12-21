/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLUGINCSS_H
#define PLUGINCSS_H

#include <obs-module.h>
#include <util/util.hpp>

#include "CommonCSS.h"

inline void pls_init_css()
{
	QString pluginName = obs_module_name();
	if (auto impl = pls_common_css(); !impl->hasName(pluginName)) {
		impl->addName(pluginName, [](const char *name) {
			BPtr<char> path = obs_module_file(name);
			return QString::fromUtf8(path.Get());
		});
	}
}

inline void pls_use_css(QWidget *widget, const QStringList &pluginCss, const QStringList &commonCss = QStringList())
{
	pls_set_widget_css(widget, {pls::Css{obs_module_name(), pluginCss}}, commonCss);
}
inline void pls_use_css(QWidget *widget, const QString &pluginCss)
{
	pls_use_css(widget, QStringList{pluginCss});
}

#endif // PLUGINCSS_H
