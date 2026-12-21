/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — UI string lookup.
 *
 * libsource-property is a plain shared library (not an OBS module), so it
 * cannot use obs_module_text(). These helpers read the library's own locale
 * INI files (data/prism-studio/libsource-property/locale/<locale>.ini) with
 * OBS's own text-lookup parser — same semantics as obs_module_text (flat
 * dotted keys, quote stripping, "\n" escapes) — layering the current locale
 * over the en-US fallback.
 */

#pragma once

#include "sp-css.hpp" // sp_module_file

#include <obs.h>
#include <util/text-lookup.h>

#include <QString>

// Localized UI string for `key`, or the key itself when it is not found in the
// current locale nor en-US.
inline QString sp_tr(const char *key)
{
	QString result = QString::fromUtf8(key);

	const QString enUS = sp_module_file(QStringLiteral("locale/en-US.ini"));
	lookup_t *lookup = text_lookup_create(enUS.toUtf8().constData());
	if (!lookup)
		return result;

	// Layer the active locale on top of the en-US baseline (missing keys fall
	// through to en-US).
	if (const char *locale = obs_get_locale(); locale && *locale) {
		const QString path = sp_module_file(QStringLiteral("locale/") + QString::fromUtf8(locale) + QStringLiteral(".ini"));
		text_lookup_add(lookup, path.toUtf8().constData());
	}

	const char *out = nullptr;
	if (text_lookup_getstr(lookup, key, &out) && out)
		result = QString::fromUtf8(out);

	text_lookup_destroy(lookup);
	return result;
}
