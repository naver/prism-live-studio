/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QList>
#include <QPair>
#include <QString>

namespace CustomRtmpServerUtils {

QList<QPair<QString, QString>> twitchIngestServers();
QList<QPair<QString, QString>> obsServiceServers(const QString &serviceName);
QList<QPair<QString, QString>> initTwitchServer();
QList<QPair<QString, QString>> rtmpPresets();

extern bool g_isUsingTwitchIngestServers;
} // namespace CustomRtmpServerUtils
