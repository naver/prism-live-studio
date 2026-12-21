/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — SPTabButton / SPTabBar
 *
 * Underline-style text tabs ("Select Template" / "Detailed Settings") shared by
 * source property dialogs. SPTabButton is a flat, checkable button styled by
 * tabbutton.css to match the selected-state treatment of PLSLiveInfoDlg.
 * SPTabBar is the composite frame holding the buttons; a dedicated line child
 * draws the gray baseline behind the active underline. Sizing/frame styling
 * lives in tabbutton.css, applied in the constructors.
 */

#pragma once

#include "source-property-export.h"

#include <QFrame>
#include <QPushButton>

class QButtonGroup;
class QHBoxLayout;
class QWidget;

class LIBSOURCE_PROPERTY_API SPTabButton : public QPushButton {
	Q_OBJECT
public:
	explicit SPTabButton(const QString &text, QWidget *parent = nullptr);
};

class LIBSOURCE_PROPERTY_API SPTabBar : public QFrame {
	Q_OBJECT
public:
	explicit SPTabBar(QWidget *parent = nullptr);

	// Appends a tab and returns its index. The first added tab starts checked.
	int addTab(const QString &text);

	int currentIndex() const;
	// Programmatic switch; does NOT emit currentChanged (mirrors user-click-only
	// notification of QButtonGroup::idClicked, so settings loads stay silent).
	void setCurrentIndex(int index);

signals:
	// User clicked a tab.
	void currentChanged(int index);

private:
	QButtonGroup *m_group = nullptr;
	QWidget *m_tabRow = nullptr;
	QHBoxLayout *m_layout = nullptr;
};
