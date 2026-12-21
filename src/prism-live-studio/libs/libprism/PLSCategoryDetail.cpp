/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSCategoryDetail.h"
#include "ui_PLSCategoryDetail.h"

#include "CommonCSS.h"
#include "libprism.h"
#include <libutils-api.h>

#include <QEvent>
#include <QFontMetrics>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

namespace {
QIcon removablePillIcon()
{
	const auto normal = QStringLiteral("libprism:images/Dark/search/ic-search-delete-normal.svg");
	QIcon icon;
	icon.addFile(normal, {}, QIcon::Normal, QIcon::Off);
	icon.addFile(normal, {}, QIcon::Active, QIcon::Off);
	icon.addFile(QStringLiteral("libprism:images/Dark/search/ic-search-delete-disable.svg"), {}, QIcon::Disabled, QIcon::Off);
	return icon;
}

QIcon pressedPillIcon()
{
	return QIcon(QStringLiteral("libprism:images/Dark/search/ic-search-delete-click.svg"));
}
} // namespace

PLSCategoryDetail::PLSCategoryDetail(QWidget *parent) : QFrame(parent), m_ui(std::make_unique<Ui::PLSCategoryDetail>())
{
	m_ui->setupUi(this);
	pls_set_widget_css(this, {pls::Css{PLS_COMMON_CSS_NAME, {QStringLiteral("PLSCategoryDetail")}}}, {});
	m_ui->categoryRemoveButton->setIcon(removablePillIcon());
	m_ui->categoryRemoveButton->setIconSize(QSize(16, 16));
	setAttribute(Qt::WA_StyledBackground, true);
	setAttribute(Qt::WA_Hover, true);
	setProperty("pressed", false);
	m_ui->categoryRemoveButton->installEventFilter(this);
}

PLSCategoryDetail::~PLSCategoryDetail() = default;

QLabel *PLSCategoryDetail::coverLabel() const
{
	return m_ui->categoryCover;
}

QLabel *PLSCategoryDetail::nameLabel() const
{
	return m_ui->categoryName;
}

QToolButton *PLSCategoryDetail::removeButton() const
{
	return m_ui->categoryRemoveButton;
}

void PLSCategoryDetail::setCategoryName(const QString &categoryName)
{
	m_ui->categoryName->setToolTip(categoryName);
	const QFontMetrics fm(m_ui->categoryName->font());
	const int availableWidth = m_ui->categoryName->width();
	if (availableWidth > 0) {
		m_ui->categoryName->setText(fm.elidedText(categoryName, Qt::ElideRight, availableWidth));
	} else {
		m_ui->categoryName->setText(categoryName);
	}
}

QPixmap PLSCategoryDetail::circularPixmap(const QPixmap &source, const QSize &size)
{
	if (source.isNull() || size.isEmpty())
		return {};

	QPixmap result(size);
	result.fill(Qt::transparent);
	QPainter painter(&result);
	painter.setRenderHint(QPainter::Antialiasing, true);
	painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
	QPainterPath clipPath;
	clipPath.addEllipse(QRect(QPoint(0, 0), size));
	painter.setClipPath(clipPath);
	painter.drawPixmap(result.rect(), source);
	return result;
}

bool PLSCategoryDetail::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == m_ui->categoryRemoveButton) {
		if (event->type() == QEvent::MouseButtonPress) {
			setProperty("pressed", true);
			m_ui->categoryRemoveButton->setIcon(pressedPillIcon());
			pls_flush_style(this);
		} else if (event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::Leave) {
			setProperty("pressed", false);
			m_ui->categoryRemoveButton->setIcon(removablePillIcon());
			pls_flush_style(this);
		}
	}
	return QFrame::eventFilter(watched, event);
}
