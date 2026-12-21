/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — C-style export API.
 *
 * Free-function entry points for consumers that drive source-property dialogs
 * without linking the C++ dialog class directly.
 */

#pragma once

#include "source-property-export.h"
#include <functional>

class PLSSourcePropertyDialog;

/*
 * Ask every shown PLSSourcePropertyDialog to run its standard close flow (the
 * X / Esc path, which may prompt to save/discard). Visited in creation order;
 * stops at the first the user declines to close. all_closed -> true only if
 * every shown dialog closed. UI thread only.
 */
void notify_close_prism_property_dialog(bool *all_closed);
