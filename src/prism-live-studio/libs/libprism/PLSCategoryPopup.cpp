/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSCategoryPopup.h"
#include "ui_PLSCategoryPopup.h"

#include "CommonCSS.h"
#include <libutils-api.h>

#include <QApplication>
#include <QFontMetrics>
#include <QFocusEvent>
#include <QGuiApplication>
#include <QLineEdit>
#include <QListView>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QPersistentModelIndex>
#include <QPointer>
#include <QScreen>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <algorithm>

namespace {
constexpr int kCategoryItemHeight = PLSCategoryPopup::ItemHeight;
constexpr int kCategoryCoverSize = PLSCategoryPopup::CoverSize;
constexpr int CategoryNameRole = PLSCategoryPopup::CategoryNameRole;
constexpr int CategoryEmptyRole = PLSCategoryPopup::CategoryEmptyRole;

QString themeColor(const QString &variable, QPalette::ColorGroup group, QPalette::ColorRole role)
{
	const QColor color = pls_theme_get_color(variable);
	return color.isValid() ? color.name(QColor::HexRgb) : QApplication::palette().color(group, role).name(QColor::HexRgb);
}

class PopupItemDelegate : public QStyledItemDelegate {
public:
	explicit PopupItemDelegate(QListView *view) : QStyledItemDelegate(view), m_view(view)
	{
		if (m_view && m_view->viewport())
			m_view->viewport()->installEventFilter(this);
	}

protected:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		if (!m_view || watched != m_view->viewport())
			return QStyledItemDelegate::eventFilter(watched, event);

		switch (event->type()) {
		case QEvent::MouseButtonPress: {
			const auto *mouseEvent = static_cast<QMouseEvent *>(event);
			if (mouseEvent->button() == Qt::LeftButton)
				setPressedIndex(m_view->indexAt(mouseEvent->position().toPoint()));
			break;
		}
		case QEvent::MouseMove: {
			const auto *mouseEvent = static_cast<QMouseEvent *>(event);
			if (mouseEvent->buttons().testFlag(Qt::LeftButton))
				setPressedIndex(m_view->indexAt(mouseEvent->position().toPoint()));
			break;
		}
		case QEvent::MouseButtonRelease:
		case QEvent::Leave:
			setPressedIndex({});
			break;
		default:
			break;
		}
		return QStyledItemDelegate::eventFilter(watched, event);
	}

	void paintItemBackground(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
	{
		QStyleOptionViewItem backgroundOption(option);
		if (m_pressedIndex == index)
			backgroundOption.state |= QStyle::State_Selected;

		const QStyle *style = m_view ? m_view->style() : QApplication::style();
		style->drawPrimitive(QStyle::PE_PanelItemViewItem, &backgroundOption, painter, m_view);
	}

private:
	void setPressedIndex(const QModelIndex &index)
	{
		if (m_pressedIndex == index)
			return;
		m_pressedIndex = index;
		if (m_view && m_view->viewport())
			m_view->viewport()->update();
	}

	QPointer<QListView> m_view;
	QPersistentModelIndex m_pressedIndex;
};

class CategoryItemDelegate final : public PopupItemDelegate {
public:
	explicit CategoryItemDelegate(QListView *view) : PopupItemDelegate(view) {}

	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override { return QSize(QStyledItemDelegate::sizeHint(option, index).width(), kCategoryItemHeight); }

	void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		paintItemBackground(painter, option, index);

		painter->save();
		const QColor textColor(themeColor(QStringLiteral("--text"), QPalette::Active, QPalette::Text));
		painter->setPen(textColor);
		if (index.data(CategoryEmptyRole).toBool()) {
			painter->drawText(option.rect.adjusted(12, 0, -12, 0), Qt::AlignVCenter | Qt::AlignLeft, index.data(Qt::DisplayRole).toString());
			painter->restore();
			return;
		}

		const QRect coverRect(option.rect.left() + 8, option.rect.top() + 8, kCategoryCoverSize, kCategoryCoverSize);
		const QPixmap cover = qvariant_cast<QPixmap>(index.data(Qt::DecorationRole));
		QPainterPath coverPath;
		coverPath.addEllipse(coverRect);
		painter->setClipPath(coverPath);
		if (!cover.isNull()) {
			painter->drawPixmap(coverRect, cover);
		} else {
			painter->fillPath(coverPath, QColor(75, 45, 130));
			painter->setPen(textColor);
			painter->drawText(coverRect, Qt::AlignCenter, index.data(CategoryNameRole).toString().left(1).toUpper());
			painter->setPen(textColor);
		}
		painter->setClipping(false);
		QFont nameFont = option.font;
		nameFont.setPixelSize(16);
		nameFont.setWeight(QFont::DemiBold);
		painter->setFont(nameFont);
		const QRect textRect = option.rect.adjusted(70, 0, -12, 0);
		const QFontMetrics fm(nameFont);
		const QString rawName = index.data(CategoryNameRole).toString();
		const QString elidedName = fm.elidedText(rawName, Qt::ElideRight, textRect.width());
		painter->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, elidedName);
		painter->restore();
	}
};

} // namespace

PLSCategoryPopup::PLSCategoryPopup(QWidget *parent, Qt::WindowFlags flags) : QFrame(parent, flags), m_ui(std::make_unique<Ui::PLSCategoryPopup>())
{
	m_ui->setupUi(this);
	pls_set_widget_css(this, {pls::Css{PLS_COMMON_CSS_NAME, {QStringLiteral("PLSCategoryPopup")}}}, {});
	m_ui->categoryResults->setItemDelegate(new CategoryItemDelegate(m_ui->categoryResults));
	m_ui->categoryResults->setMouseTracking(true);
}

PLSCategoryPopup::~PLSCategoryPopup() = default;

QListView *PLSCategoryPopup::resultsView() const
{
	return m_ui->categoryResults;
}

int PLSCategoryPopup::resultsHeight(int rows)
{
	return rows * ItemHeight + std::max(0, rows - 1) * ItemSpacing;
}

void PLSCategoryPopup::showFor(QLineEdit *search)
{
	if (!search)
		return;
	const bool restoreCategorySearchFocus = search->hasFocus();
	if (!search->isVisible() || !restoreCategorySearchFocus || search->text().trimmed().isEmpty())
		return;
	auto *screen = search->screen();
	if (!screen)
		screen = QGuiApplication::primaryScreen();
	if (!screen)
		return;

	constexpr int gap = 6;
	const QRect available = screen->availableGeometry();
	const int width = std::min(search->width() + 2, available.width());
	const int requestedHeight = m_ui->categoryResults->height() + 2 * PopupMargin + 2 * frameWidth();
	const QPoint anchorTop = search->mapToGlobal(QPoint(0, 0));
	const QPoint below = search->mapToGlobal(QPoint(0, search->height() + gap));
	const int spaceBelow = std::max(0, available.bottom() - below.y() + 1);
	const int spaceAbove = std::max(0, anchorTop.y() - gap - available.top());
	const bool placeBelow = spaceBelow >= requestedHeight || spaceBelow >= spaceAbove;
	const int height = std::min(requestedHeight, placeBelow ? spaceBelow : spaceAbove);
	if (width <= 0 || height <= 2 * frameWidth())
		return;
	QPoint position = placeBelow ? QPoint(below.x() - 1, below.y()) : QPoint(anchorTop.x() - 1, anchorTop.y() - gap - height);
	position.setX(std::clamp(position.x(), available.left(), std::max(available.left(), available.right() - width + 1)));
	setFixedSize(width, height);
	move(position);
	show();
	raise();
	QPointer<PLSCategoryPopup> guard(this);
	const QPointer<QLineEdit> searchGuard(search);
	pls_async_call(guard, [guard, searchGuard, restoreCategorySearchFocus]() {
		if (!searchGuard || !restoreCategorySearchFocus || !guard->isVisible() || !searchGuard->isVisible() || !searchGuard->isEnabled())
			return;

		auto *focused = QApplication::focusWidget();
		if (focused == searchGuard) {
			QFocusEvent focusInEvent(QEvent::FocusIn, Qt::PopupFocusReason);
			QApplication::sendEvent(searchGuard, &focusInEvent);
			return;
		}
		if (focused && focused != guard.data() && !guard->isAncestorOf(focused))
			return;

		searchGuard->setFocus(Qt::PopupFocusReason);
	});
}
