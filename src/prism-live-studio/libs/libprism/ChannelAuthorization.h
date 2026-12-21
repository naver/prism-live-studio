/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "libprism-globals.h"

#include <QUrl>
#include <QUrlQuery>
#include <functional>

class QDialog;
class QWidget;

namespace pls {
struct ChannelAuthorizationResult {
	bool success = false;
	bool canceled = false;
	QString code;
	QString redirectUri;
	QString errorMessage;
};

enum class ChannelAuthorizationState { Query, RedirectPath };

LIBPRISM_API QUrl channelAuthorizationRedirect();
LIBPRISM_API QDialog *authorizeChannel(QWidget *parent, const QUrl &authorizationUrl, const QString &clientId, const QString &scope, QUrlQuery parameters,
				       std::function<void(const ChannelAuthorizationResult &)> completed, ChannelAuthorizationState stateMode = ChannelAuthorizationState::Query);
}
