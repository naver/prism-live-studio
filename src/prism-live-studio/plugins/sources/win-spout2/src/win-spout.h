/**
 * Copyright Off World Live Ltd (https://offworld.live), 2019-2021
 *
 * and licenced under the GPL v2 (https://www.gnu.org/licenses/old-licenses/gpl-2.0.en.html)
 *
 * Many thanks to authors of https://github.com/baffler/OBS-OpenVR-Input-Plugin which
 * was used as guidance to working with the OBS Studio APIs
 */

#ifndef WINSPOUT_H
#define WINSPOUT_H

#include <liblog.h>

#include "pls-source.h"
#include "util/platform.h"

#define SPOUT_LOG_MODULE "win-spout2"

// settings key shared by the output's update/properties and the settings dialog path
#define SPOUT_OUTPUT_SENDER_NAME "senderName"

bool spout_output_start(const char *SpoutName);
void spout_output_stop();

#endif // WINSPOUT_H
