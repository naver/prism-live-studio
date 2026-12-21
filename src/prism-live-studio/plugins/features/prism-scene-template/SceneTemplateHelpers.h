/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include <QCoreApplication>
#include <QWidget>
#include <QPixmap>
#include <QDialogButtonBox>

#include <obs-module.h>
#include <InstanceManager.h>
#include <libprism.h>
#include "libutils-api.h"
#include "PLSLoadingAnimation.h"

#include "liblog.h"

inline bool isSceneTemplateAppClosing()
{
	return pls_is_app_exiting() || QCoreApplication::closingDown();
}

inline QDialogButtonBox::StandardButton sceneTemplateAlertView(QWidget *parent, const QString &title, const QString &content,
							       const QMap<QDialogButtonBox::StandardButton, QString> &buttons,
							       QDialogButtonBox::StandardButton defaultButton = QDialogButtonBox::NoButton, bool dismissable = true)
{
	if (isSceneTemplateAppClosing())
		return QDialogButtonBox::NoButton;
	return pls_alert_view_with_parent_destroy_guard(parent, title, content, buttons, defaultButton, dismissable);
}

inline PLSLoadingAnimation::Style loadingStyleForCurrentTheme()
{
	auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	return (theme && theme->isLight()) ? PLSLoadingAnimation::Style::Black : PLSLoadingAnimation::Style::White;
}

// Shared by every widget in this plugin that loads a data/resources/images/*.svg|png resource by
// relative path; kept inline/header-only instead of each .cpp defining its own static copy.
inline QPixmap loadModulePixmap(const char *relPath)
{
	char *raw = obs_module_file(relPath);
	QPixmap pix(QString::fromUtf8(raw));
	bfree(raw);
	return pix;
}

// ─── SceneTemplateContentView ─────────────────────────────────────────────────
// Abstract base for SceneTemplateImageView and MediaRender.
// No Q_OBJECT: no new signals/slots here; derived classes carry their own Q_OBJECT.
class SceneTemplateContentView : public QWidget {
protected:
	explicit SceneTemplateContentView(QWidget *parent = nullptr) : QWidget(parent) {}

public:
	~SceneTemplateContentView() override = default;

	virtual void setHasBorder(bool hasBorder) = 0;
	virtual void showAIBadge(const QPixmap &pixmap, bool bLongAIBadge) = 0;
};
