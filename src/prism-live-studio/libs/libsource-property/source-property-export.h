/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — export macro.
 *
 * Shared library providing the reusable "source property page" base dialog
 * (PLSSourcePropertyDialog) and the common UI controls used by source
 * property pages. Mirrors the export pattern of the other PRISM libraries.
 */

#pragma once

#ifdef _WIN32
#ifdef LIBSOURCE_PROPERTY_LIB
#define LIBSOURCE_PROPERTY_API __declspec(dllexport)
#else
#define LIBSOURCE_PROPERTY_API __declspec(dllimport)
#endif
#else
#define LIBSOURCE_PROPERTY_API __attribute__((visibility("default")))
#endif
