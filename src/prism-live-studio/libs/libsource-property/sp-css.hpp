/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — non-module CSS/resource loading.
 *
 * libsource-property is deployed as a plain shared library (DLL in bin/64bit,
 * data in data/prism-studio/libsource-property/), NOT as an OBS module. It
 * therefore cannot use pls_init_css()/pls_use_css() from <PluginCSS.h>, which
 * resolve paths through the OBS module context (obs_module_file / obs_module_name).
 *
 * These helpers mirror that behavior for a plain library: resource paths resolve
 * under data/prism-studio/libsource-property/ via pls_get_app_data_path_pn(), and
 * the "libsource-property:" QDir search prefix (used by CSS url() and by image
 * paths such as "libsource-property:images/...") is registered on first use.
 */

#pragma once

#include <CommonCSS.h>    // pls_set_widget_css(), pls::Css
#include <libutils-api.h> // pls_get_app_data_path_pn

#include <QDir>
#include <QString>
#include <QStringList>
#include <QWidget>

// Resolve a resource-relative name (e.g. "resources" or
// "resources/css/foo.css") to its deployed absolute path under
// data/prism-studio/libsource-property/. Plays the role PluginContext::moduleFile
// plays for OBS modules, but without a module context.
inline QString sp_module_file(const QString &name)
{
	return pls_get_app_data_path_pn(QStringLiteral("/libsource-property/") + name);
}

// Register the "libsource-property:" QDir search prefix so CSS url() and image
// paths resolve. Idempotent; called by the unified source-property stylesheet
// loader because there is no obs_module_load() to do it once at startup.
inline void sp_init_css()
{
	QString pluginName = QStringLiteral("libsource-property");
	if (auto impl = pls_common_css(); !impl->hasName(pluginName)) {
		impl->addName(pluginName, [](const char *name) { return sp_module_file(name); });
	}
}
