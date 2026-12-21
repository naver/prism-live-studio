/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "TwitchErrorPresenter.h"

#include <QDialogButtonBox>

#include <libprism.h>
#include <obs-module.h>

void TwitchErrorPresenter::show(QWidget *parent, const QString &prismCode, const QString &message)
{
	const auto titleText = obs_module_text("Twitch.Alert.Title");
	const auto buttonText = obs_module_text("Twitch.Button.OK");
	const auto title = titleText && QString::fromUtf8(titleText) != QStringLiteral("Twitch.Alert.Title")
			  ? QString::fromUtf8(titleText)
			  : QStringLiteral("Notice");
	const auto button = buttonText && QString::fromUtf8(buttonText) != QStringLiteral("Twitch.Button.OK")
			   ? QString::fromUtf8(buttonText)
			   : QStringLiteral("OK");
	QString text = message;
	const auto code = prismCode.toUtf8();
	if (const auto translated = obs_module_text(code.constData()); translated && *translated && QString::fromUtf8(translated) != prismCode)
		text = QString::fromUtf8(translated);
	if (text.isEmpty())
		text = QStringLiteral("Twitch request failed.");
	pls_alert_view(parent, title, text, {{QDialogButtonBox::Ok, button}}, QDialogButtonBox::Ok);
}
