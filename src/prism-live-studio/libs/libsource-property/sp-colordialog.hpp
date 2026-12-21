/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QScrollArea>
#include <QWidget>

namespace sp_detail {

// QColorDialog inherits the style sheet of its parent widget. Source-property
// dialogs install component QSS that changes QColorDialog's native metrics and
// fonts, so use a neutral owner outside that style tree for the modal dialog.
class NativeColorDialogOwner final {
public:
	explicit NativeColorDialogOwner(QWidget *source) : m_owner(dialogHost(source)) {}

	QWidget *widget() { return &m_owner; }

private:
	static QWidget *dialogHost(QWidget *source)
	{
		QWidget *dialog = source ? source->window() : nullptr;
		return dialog ? dialog->parentWidget() : nullptr;
	}

	QScrollArea m_owner;
};

} // namespace sp_detail
