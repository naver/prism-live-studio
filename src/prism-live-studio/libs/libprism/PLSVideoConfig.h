/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLS_VIDEO_CONFIG_H
#define PLS_VIDEO_CONFIG_H

#include <QSize>
#include <QString>

class QWidget;

#include "libprism-globals.h"

// Returns the output resolution stored in the current OBS Profile, or an
// invalid QSize when the Profile configuration is unavailable or invalid.
LIBPRISM_API QSize pls_get_output_resolution();

// Returns the effective horizontal streaming resolution, including Advanced
// Output rescaling when enabled. The vertical dual-output encoder does not use
// this rescale setting.
LIBPRISM_API QSize pls_get_streaming_output_resolution();

// Returns the FPS stored in the current OBS Profile, or 0.0 when the Profile
// configuration is unavailable or invalid.
LIBPRISM_API double pls_get_fps();

// Returns the exact FPS rational (numerator/denominator) from the OBS Profile.
// The return value is the same double as pls_get_fps() for convenience.
// Sets numerator/denominator to 0/1 when unavailable or invalid.
LIBPRISM_API double pls_get_fps_exact(uint64_t &numerator, uint64_t &denominator);

LIBPRISM_API void pls_show_introduce_tip(QWidget *parent, const QString &platform, const QString &tipText, int y = 110);
#endif // PLS_VIDEO_CONFIG_H
