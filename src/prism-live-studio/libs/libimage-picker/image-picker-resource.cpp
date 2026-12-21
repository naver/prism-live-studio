/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "image-picker-resource.h"

#include <CommonCSS.h>
#include <libutils-api.h>

#include <QDir>
#include <QHash>
#include <QWidget>

namespace {
void initImagePickerResources()
{
	QString pluginName = QStringLiteral("libimage-picker");
	if (auto impl = pls_common_css(); !impl->hasName(pluginName)) {
		impl->addName(pluginName, [](const char *name) { return imagePickerModuleFile(name); });
	}
}

const QHash<QByteArray, QString> &imagePickerTexts()
{
	static const auto texts = pls_load_language_values(imagePickerModuleFile(QStringLiteral("locale")), pls_get_current_language());
	return texts;
}
}

QString imagePickerModuleFile(const QString &name)
{
	return pls_get_app_data_path_pn(QStringLiteral("/libimage-picker/") + name);
}
QString imagePickerText(const char *key)
{
	return pls_translate_language(imagePickerTexts(), QByteArray(key));
}

void imagePickerUseCss(QWidget *widget, const QStringList &cssNames, const QStringList &commonCss)
{
	initImagePickerResources();
	pls_set_widget_css(widget, {pls::Css{QStringLiteral("libimage-picker"), cssNames}}, commonCss);
}

void imagePickerUseCss(QWidget *widget, const QString &cssName, const QStringList &commonCss)
{
	imagePickerUseCss(widget, QStringList{cssName}, commonCss);
}
