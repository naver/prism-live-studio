/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSSearchLineEdit.h"

#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QStyle>
#include <QToolButton>

#include <libprism.h>

namespace {
constexpr int kSearchButtonSize = 22;
constexpr int kClearButtonSize = 16;
constexpr int kLeftMargin = 10;
constexpr int kRightMargin = 9;
constexpr int kButtonSpacing = 7;

const QString kClearNormalIcon = QStringLiteral("libprism:images/Dark/search/ic-search-delete-normal.svg");
const QString kClearHoverIcon = QStringLiteral("libprism:images/Dark/search/ic-search-delete-over.svg");
const QString kClearPressedIcon = QStringLiteral("libprism:images/Dark/search/ic-search-delete-click.svg");
const QString kClearDisabledIcon = QStringLiteral("libprism:images/Dark/search/ic-search-delete-disable.svg");

bool isReturnKey(const QKeyEvent *event)
{
	return event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
}

QIcon clearButtonIcon()
{
	QIcon icon;
	icon.addFile(kClearNormalIcon, {}, QIcon::Normal, QIcon::Off);
	icon.addFile(kClearHoverIcon, {}, QIcon::Active, QIcon::Off);
	icon.addFile(kClearPressedIcon, {}, QIcon::Selected, QIcon::Off);
	icon.addFile(kClearDisabledIcon, {}, QIcon::Disabled, QIcon::Off);
	return icon;
}

QIcon searchButtonIcon()
{
	const QString theme = pls_theme_resource_dir();
	QIcon icon;
	icon.addFile(QStringLiteral("libprism:images/%1/search/btn-search-normal.svg").arg(theme), {}, QIcon::Normal, QIcon::Off);
	icon.addFile(QStringLiteral("libprism:images/%1/search/btn-search-over.svg").arg(theme), {}, QIcon::Active, QIcon::Off);
	icon.addFile(QStringLiteral("libprism:images/%1/search/btn-search-click.svg").arg(theme), {}, QIcon::Selected, QIcon::Off);
	return icon;
}
} // namespace

PLSSearchLineEdit::PLSSearchLineEdit(QWidget *parent) : QLineEdit(parent)
{
	m_buttonLayout = new QHBoxLayout(this);
	m_buttonLayout->setContentsMargins(kLeftMargin, 0, kRightMargin, 0);
	m_buttonLayout->setSpacing(0);

	m_searchButton = new QToolButton(this);
	m_searchButton->setObjectName(QStringLiteral("searchButton"));
	m_searchButton->setFixedSize(kSearchButtonSize, kSearchButtonSize);
	m_searchButton->setIconSize(QSize(kSearchButtonSize, kSearchButtonSize));
	m_searchButton->setAutoRaise(true);
	m_searchButton->setFocusPolicy(Qt::NoFocus);
	m_searchButton->setIcon(searchButtonIcon());

	m_clearButton = new QToolButton(this);
	m_clearButton->setObjectName(QStringLiteral("clearButton"));
	m_clearButton->setFixedSize(kClearButtonSize, kClearButtonSize);
	m_clearButton->setIconSize(QSize(kClearButtonSize, kClearButtonSize));
	m_clearButton->setAutoRaise(true);
	m_clearButton->setFocusPolicy(Qt::NoFocus);
	m_clearButton->setIcon(clearButtonIcon());
	m_clearButton->hide();

	rebuildButtonLayout();

	connect(this, &QLineEdit::textChanged, this, &PLSSearchLineEdit::updateClearButton);
	connect(m_clearButton, &QToolButton::clicked, this, [this]() {
		clear();
		setFocus(Qt::MouseFocusReason);
	});
	connect(m_searchButton, &QToolButton::clicked, this, [this]() {
		setFocus(Qt::MouseFocusReason);
		emit searchTriggered(text());
	});
}

void PLSSearchLineEdit::setSearchButtonPosition(SearchButtonPosition position)
{
	if (m_searchButtonPosition == position)
		return;

	m_searchButtonPosition = position;
	rebuildButtonLayout();
}

PLSSearchLineEdit::SearchButtonPosition PLSSearchLineEdit::searchButtonPosition() const noexcept
{
	return m_searchButtonPosition;
}

void PLSSearchLineEdit::keyPressEvent(QKeyEvent *event)
{
	if (isReturnKey(event)) {
		event->accept();
		if (!event->isAutoRepeat())
			emit searchTriggered(text());
		return;
	}

	QLineEdit::keyPressEvent(event);
}

void PLSSearchLineEdit::keyReleaseEvent(QKeyEvent *event)
{
	if (isReturnKey(event)) {
		event->accept();
		return;
	}

	QLineEdit::keyReleaseEvent(event);
}

void PLSSearchLineEdit::rebuildButtonLayout()
{
	while (auto *item = m_buttonLayout->takeAt(0))
		delete item;

	if (m_searchButtonPosition == SearchButtonPosition::Left) {
		m_buttonLayout->addWidget(m_searchButton);
		m_buttonLayout->addSpacing(kButtonSpacing);
		m_buttonLayout->addStretch();
		m_buttonLayout->addWidget(m_clearButton);
		setProperty("searchButtonPosition", QStringLiteral("left"));
	} else {
		m_buttonLayout->addStretch();
		m_buttonLayout->addWidget(m_clearButton);
		m_buttonLayout->addSpacing(kButtonSpacing);
		m_buttonLayout->addWidget(m_searchButton);
		setProperty("searchButtonPosition", QStringLiteral("right"));
	}

	updateTextMargins();
	style()->unpolish(this);
	style()->polish(this);
	update();
}

void PLSSearchLineEdit::updateClearButton()
{
	m_clearButton->setVisible(!text().isEmpty());
	updateTextMargins();
}

void PLSSearchLineEdit::updateTextMargins()
{
	const bool clearVisible = !text().isEmpty();
	if (m_searchButtonPosition == SearchButtonPosition::Left) {
		const int right = clearVisible ? kRightMargin + kClearButtonSize : kRightMargin;
		setTextMargins(kLeftMargin + kSearchButtonSize + kButtonSpacing, 0, right, 0);
	} else {
		const int right = kRightMargin + kSearchButtonSize + kButtonSpacing + (clearVisible ? kClearButtonSize : 0);
		setTextMargins(kLeftMargin, 0, right, 0);
	}
}
