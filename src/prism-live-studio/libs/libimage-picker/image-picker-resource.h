/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QMargins>
#include <QSize>
#include <QString>
#include <QStringList>

class QWidget;

QString imagePickerModuleFile(const QString &name);
QString imagePickerText(const char *key);
void imagePickerUseCss(QWidget *widget, const QStringList &cssNames, const QStringList &commonCss = QStringList());
void imagePickerUseCss(QWidget *widget, const QString &cssName, const QStringList &commonCss = QStringList());

inline QSize legacyWindowClientSize(int legacyWidth, int legacyHeight, const QMargins &frameMargins)
{
	const int clientWidth = qMax(1, legacyWidth - frameMargins.left() - frameMargins.right());
	const int clientHeight = qMax(1, legacyHeight - frameMargins.top() - frameMargins.bottom());
	return {clientWidth, clientHeight};
}
