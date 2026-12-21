/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "sp-tab-bar.hpp"

#include <QButtonGroup>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QFrame>
#include <QWidget>

SPTabButton::SPTabButton(const QString &text, QWidget *parent) : QPushButton(text, parent)
{
	setCheckable(true);
	setAutoExclusive(true);
	setFlat(true);

	setCursor(Qt::PointingHandCursor);
}

SPTabBar::SPTabBar(QWidget *parent) : QFrame(parent)
{
	auto *layout = new QGridLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);

	auto *line = new QFrame(this);
	line->setObjectName(QStringLiteral("SPTabBarLine"));
	line->setAttribute(Qt::WA_StyledBackground, true);
	line->setFixedHeight(1);
	layout->addWidget(line, 0, 0, Qt::AlignBottom);

	m_tabRow = new QWidget(this);
	m_tabRow->setObjectName(QStringLiteral("SPTabBarRow"));
	m_layout = new QHBoxLayout(m_tabRow);
	m_layout->setContentsMargins(0, 0, 0, 0);
	m_layout->setSpacing(0);
	m_layout->setAlignment(Qt::AlignLeft);
	layout->addWidget(m_tabRow, 0, 0);

	m_group = new QButtonGroup(this);
	m_group->setExclusive(true);

	connect(m_group, &QButtonGroup::idClicked, this, &SPTabBar::currentChanged);
}

int SPTabBar::addTab(const QString &text)
{
	const int index = m_group->buttons().size();
	auto *button = new SPTabButton(text, m_tabRow);
	m_group->addButton(button, index);
	m_layout->addWidget(button);
	if (index == 0)
		button->setChecked(true);
	return index;
}

int SPTabBar::currentIndex() const
{
	return m_group->checkedId();
}

void SPTabBar::setCurrentIndex(int index)
{
	if (auto *button = m_group->button(index))
		button->setChecked(true);
}
