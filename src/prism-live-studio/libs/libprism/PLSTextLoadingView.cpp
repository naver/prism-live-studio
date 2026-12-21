/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSTextLoadingView.h"

#include "EventBus.h"
#include "PLSLoadingAnimation.h"
#include "InstanceManager.h"
#include "IOBSThemeAPI.h"

#include <QHideEvent>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QShowEvent>
#include <QSizePolicy>
#include <QVBoxLayout>

PLSTextLoadingView::PLSTextLoadingView(const QString &text, QWidget *parent, const QString &pathImage) : QWidget(parent)
{
	setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

	m_panel = new QWidget(this);

	m_loadingLabel = new QLabel(m_panel);
	m_loadingLabel->setAlignment(Qt::AlignCenter);
	m_loadingLabel->setFixedSize(SPINNER_SIZE, SPINNER_SIZE);
	m_loadingLabel->setAttribute(Qt::WA_TranslucentBackground);

	m_textLabel = new QLabel(text, m_panel);
	m_textLabel->setAlignment(Qt::AlignHCenter);
	m_textLabel->setWordWrap(true);
	m_textLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
	m_textLabel->setAttribute(Qt::WA_TranslucentBackground);

	auto *inner = new QVBoxLayout(m_panel);
	inner->setContentsMargins(0, 0, 0, 0);
	inner->setSpacing(SPACING);
	inner->addStretch();
	inner->addWidget(m_loadingLabel, 0, Qt::AlignHCenter);
	inner->addWidget(m_textLabel, 0);
	inner->addStretch();

	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(0, 0, 0, 0);
	root->setSpacing(0);
	root->addWidget(m_panel);

	cacheThemeState();
	if (pathImage.isEmpty()) {
		createThemeLoadingAnimation();
	} else {
		m_loadingAnimation = std::make_unique<PLSLoadingAnimation>([this, pathImage](int frame) {
			const QPixmap pixmap(pathImage.arg(frame + 1));
			if (!pixmap.isNull())
				setLoadingPixmap(pixmap);
		});
	}

	connect(pls_event_bus(), &pls::EventBus::themeChanged, this, [this, pathImage]() {
		const bool wasDarkTheme = m_isDarkTheme;
		cacheThemeState();
		if (pathImage.isEmpty() && wasDarkTheme != m_isDarkTheme) {
			createThemeLoadingAnimation();
			if (isVisible())
				m_loadingAnimation->start();
		}
	});
}

PLSTextLoadingView::~PLSTextLoadingView() = default;

void PLSTextLoadingView::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	m_loadingAnimation->start();
	raise();
}

void PLSTextLoadingView::hideEvent(QHideEvent *event)
{
	QWidget::hideEvent(event);
	m_loadingAnimation->stop();
}

void PLSTextLoadingView::paintEvent(QPaintEvent *event)
{
	QWidget::paintEvent(event);
	if (!m_drawBackground)
		return;
	QPainter painter(this);
	auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	QColor backgroundColor = theme ? theme->color(QStringLiteral("--bg_window")) : QColor();
	if (!backgroundColor.isValid())
		backgroundColor = m_isDarkTheme ? QColor(39, 39, 39) : QColor(229, 229, 229);
	backgroundColor.setAlpha(204);
	painter.fillRect(rect(), backgroundColor);
}

void PLSTextLoadingView::cacheThemeState()
{
	auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	m_isDarkTheme = !theme || theme->isDark();
}

void PLSTextLoadingView::createThemeLoadingAnimation()
{
	const auto style = m_isDarkTheme ? PLSLoadingAnimation::Style::White : PLSLoadingAnimation::Style::Black;
	m_loadingAnimation = std::make_unique<PLSLoadingAnimation>(style, [this](const QPixmap &pixmap) { setLoadingPixmap(pixmap); });
}

void PLSTextLoadingView::setLoadingText(const QString &text)
{
	if (m_textLabel)
		m_textLabel->setText(text);
}

QString PLSTextLoadingView::loadingText() const
{
	return m_textLabel ? m_textLabel->text() : QString();
}

void PLSTextLoadingView::setLoadingPixmap(const QPixmap &pixmap)
{
	if (!m_loadingLabel || pixmap.isNull())
		return;

	m_loadingLabel->setPixmap(pixmap.scaled(SPINNER_SIZE, SPINNER_SIZE, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

void PLSTextLoadingView::setDrawBackground(bool draw)
{
	m_drawBackground = draw;
	update();
}
