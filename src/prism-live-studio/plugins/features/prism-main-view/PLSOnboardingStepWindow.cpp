/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSOnboardingStepWindow.h"

#include <libprism.h>
#include <obs-module.h>
#include <prism-version.h>

#include <QColor>
#include <QCloseEvent>
#include <QGraphicsDropShadowEffect>
#include <QPainter>
#include <QPalette>
#include <QPaintEvent>
#include <QPen>
#include <QPolygon>
#include <QPushButton>

#include <algorithm>
#include <utility>

#if defined(Q_OS_WIN)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "ui_PLSOnboardingStepWindow.h"

namespace {

constexpr int kArrowHeight = 11;
constexpr int kArrowTop = PLSOnboardingStepWindow::kOuterShadowMargin + 38;
constexpr int kArrowLeftInCard = 460;

class PLSOnboardingArrowWidget final : public QWidget {
public:
	explicit PLSOnboardingArrowWidget(QWidget *parent, bool drawBorder) : QWidget(parent), m_drawBorder(drawBorder)
	{
		setAttribute(Qt::WA_TransparentForMouseEvents);
		setAttribute(Qt::WA_TranslucentBackground);
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter painter(this);
		painter.setRenderHint(QPainter::Antialiasing);
		painter.setPen(Qt::NoPen);
		painter.setBrush(palette().color(QPalette::Window));
		QPolygon arrow;
		arrow << QPoint(0, 0) << QPoint(kArrowWidth, kArrowHeight / 2) << QPoint(0, kArrowHeight);
		painter.drawPolygon(arrow);
		if (m_drawBorder) {
			painter.setBrush(Qt::NoBrush);
			painter.setPen(QPen(palette().color(QPalette::WindowText)));
			QPolygonF border;
			border << QPointF(0, 0.5) << QPointF(kArrowWidth - 0.5, kArrowHeight / 2.0) << QPointF(0, kArrowHeight - 0.5);
			painter.drawPolyline(border);
		}
	}

private:
	static constexpr int kArrowWidth = 9;
	bool m_drawBorder = false;
};

} // namespace

PLSOnboardingStepWindow::PLSOnboardingStepWindow(QWidget *parent, std::function<void()> backCallback, std::function<void()> nextCallback)
	: QFrame(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint),
	  m_ui(std::make_unique<Ui::PLSOnboardingStepWindow>()),
	  m_backCallback(std::move(backCallback)),
	  m_nextCallback(std::move(nextCallback))
{
	setFocusPolicy(Qt::StrongFocus);
	setAttribute(Qt::WA_DeleteOnClose, false);
	setAttribute(Qt::WA_TranslucentBackground);
	setAttribute(Qt::WA_NoSystemBackground);
	setAutoFillBackground(false);
	m_ui->setupUi(this);
	const bool isSystemTheme = pls_is_system_theme();
	if (isSystemTheme) {
		const bool darkTheme = qGray(m_ui->cardFrame->palette().color(QPalette::Window).rgb()) < 128;
		m_ui->brandLogoLabel->setProperty("darkTheme", darkTheme);
	}
	pls_use_css(this, {QStringLiteral("PLSOnboardingStepWindow"), QStringLiteral("PLSOnboardingBrand")});
	m_ui->cardFrame->setAttribute(Qt::WA_StyledBackground, true);
	auto *shadow = new QGraphicsDropShadowEffect(m_ui->cardFrame);
	shadow->setOffset(0, 12);
	shadow->setBlurRadius(20);
	shadow->setColor(QColor(QStringLiteral("#464646")));
	m_ui->cardFrame->setGraphicsEffect(shadow);
	auto *arrow = new PLSOnboardingArrowWidget(this, isSystemTheme);
	arrow->setGeometry(kOuterShadowMargin + kArrowLeftInCard, kArrowTop, 9, kArrowHeight);
	arrow->raise();
	m_ui->versionLabel->setText(QStringLiteral("v%1").arg(QStringLiteral(PLS_VERSION).section(QLatin1Char('.'), 0, 1)));

	connect(m_ui->backButton, &QPushButton::clicked, this, [this] {
		if (m_backCallback)
			m_backCallback();
	});
	connect(m_ui->nextButton, &QPushButton::clicked, this, [this] {
		if (m_nextCallback)
			m_nextCallback();
	});
	connect(m_ui->getStartedButton, &QPushButton::clicked, this, [this] {
		if (m_nextCallback)
			m_nextCallback();
	});

	setStep(1);
}

PLSOnboardingStepWindow::~PLSOnboardingStepWindow() = default;

void PLSOnboardingStepWindow::closeEvent(QCloseEvent *event)
{
#if defined(Q_OS_WIN)
	if ((GetAsyncKeyState(VK_MENU) < 0) && (GetAsyncKeyState(VK_F4) < 0)) {
		event->ignore();
		return;
	}
#endif
	QFrame::closeEvent(event);
}

void PLSOnboardingStepWindow::setStep(int step)
{
	struct StepText {
		const char *titleKey;
		const char *descriptionKey;
	};
	static const StepText steps[] = {
		{"Onboarding.Step1.Title", "Onboarding.Step1.Description"},
		{"Onboarding.Step2.Title", "Onboarding.Step2.Description"},
		{"Onboarding.Step3.Title", "Onboarding.Step3.Description"},
	};

	const int boundedStep = std::clamp(step, 1, 3);
	m_ui->titleLabel->setText(QString::fromUtf8(obs_module_text(steps[boundedStep - 1].titleKey)));
	m_ui->descriptionLabel->setText(QString::fromUtf8(obs_module_text(steps[boundedStep - 1].descriptionKey)));
	m_ui->backButton->setVisible(boundedStep > 1);
	m_ui->backButton->setText(QString::fromUtf8(obs_module_text("Back")));
	m_ui->nextButton->setText(QString::fromUtf8(obs_module_text("Next")));
	m_ui->nextButton->setVisible(boundedStep < 3);
	m_ui->nextButton->setDefault(boundedStep < 3);
	m_ui->getStartedButton->setText(QString::fromUtf8(obs_module_text("Onboarding.GetStarted")));
	m_ui->getStartedButton->setVisible(boundedStep == 3);
	m_ui->getStartedButton->setDefault(boundedStep == 3);
	for (int i = 0; i < 3; ++i) {
		auto *segment = i == 0 ? m_ui->progressSegment1 : (i == 1 ? m_ui->progressSegment2 : m_ui->progressSegment3);
		segment->setProperty("active", i == boundedStep - 1);
		pls_flush_style(segment);
	}
	adjustSize();
}
