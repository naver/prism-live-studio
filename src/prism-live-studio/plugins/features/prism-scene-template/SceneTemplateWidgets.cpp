/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

// Consolidated implementation of small custom widgets for prism-scene-template.
// Headers and .ui files are kept separate; only the .cpp implementations are merged here.

#include "SceneTemplateWidgets.h"
#include "SceneTemplateImageRequestState.h"
#include "ui_SceneTemplateBorderLabel.h"
#include "ui_SceneTemplateReturnButton.h"
#include "ui_SceneInstallButton.h"
#include "ui_SceneTemplateImageView.h"

#include <obs-module.h>
#include <QCoreApplication>
#include <QEvent>
#include <QImage>
#include <QImageReader>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPalette>
#include <QThread>
#include <QThreadPool>
#include <utility>

#include <EventBus.h>
#include <IOBSThemeAPI.h>
#include <InstanceManager.h>
#include "liblog.h"
#include "libprism.h"
#include "libutils-api.h"

static const char *MODULE_NAME = "prism-scene-template";

namespace {
SceneTemplateImageRequestState g_imageRequests;
QObject *g_imageDecodeCompletionContext = nullptr;
bool g_imageDecodePoolShuttingDown = false;

const QPixmap &sceneTemplatePlaceholder()
{
	static const QPixmap pixmap = loadModulePixmap("resources/images/Dark/scene-template/BG.png");
	return pixmap;
}

// Plugin-owned context lets module shutdown discard queued completions before the DLL is unloaded.
QObject *imageDecodeCompletionContext()
{
	if (!g_imageDecodeCompletionContext)
		g_imageDecodeCompletionContext = new QObject(qApp);
	return g_imageDecodeCompletionContext;
}

QThreadPool &imageDecodePool()
{
	// Keep thumbnail decoding off the UI thread without allowing a burst of work to spawn unbounded threads.
	static QThreadPool *pool = []() {
		auto *decodePool = new QThreadPool();
		decodePool->setMaxThreadCount(2);
		decodePool->setThreadPriority(QThread::LowPriority);
		return decodePool;
	}();
	return *pool;
}

QColor themeColor(const QString &variable, const QColor &fallback, const pls::IOBSThemeAPI *theme)
{
	if (theme) {
		const QColor color = theme->color(variable);
		if (color.isValid())
			return color;
	}
	return fallback;
}

QColor themeColor(const QString &variable, const QColor &fallback)
{
	const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	return themeColor(variable, fallback, theme.get());
}
}

// ===========================
// SceneTemplateBorderLabel
// ===========================

SceneTemplateBorderLabel::SceneTemplateBorderLabel(QWidget *parent) : QLabel(parent), ui(new Ui::SceneTemplateBorderLabel)
{
	ui->setupUi(this);
	ui->labelAIBadge->hide();
}

SceneTemplateBorderLabel::~SceneTemplateBorderLabel()
{
	delete ui;
}

void SceneTemplateBorderLabel::setHasBorder(bool hasBorder)
{
	if (m_hasBorder == hasBorder)
		return;
	m_hasBorder = hasBorder;
	update();
}

void SceneTemplateBorderLabel::setVideoBadgeVisible(bool visible)
{
	if (m_videoBadgeVisible == visible)
		return;
	m_videoBadgeVisible = visible;
	update();
}

void SceneTemplateBorderLabel::paintEvent(QPaintEvent *event)
{
	QLabel::paintEvent(event);
	if (!m_hasBorder && !m_videoBadgeVisible)
		return;

	// Drawn after the base class's own painting (including any setScaledContents() pixmap), so
	// the border always ends up on top regardless of what the label is displaying underneath.
	QPainter painter(this);
	if (m_videoBadgeVisible) {
		constexpr int badgeSize = 22;
		constexpr int badgeInset = 5;
		const QRect area = rect().adjusted(1, 1, -1, -1);
		const QRect badge(area.left() + badgeInset, area.bottom() - badgeInset - badgeSize, badgeSize, badgeSize);
		static const QPixmap videoBadge = loadModulePixmap("resources/images/Dark/scene-template/img_vbg_motion.svg");
		if (!videoBadge.isNull())
			painter.drawPixmap(badge, videoBadge);
	}

	if (m_hasBorder) {
		constexpr int borderWidth = 2;
		const QRect bounds = rect();
		const QColor borderColor = themeColor(QStringLiteral("--primary_lighter"), QColor(0xEF, 0xFC, 0x35));
		painter.fillRect(QRect(bounds.left(), bounds.top(), bounds.width(), borderWidth), borderColor);
		painter.fillRect(QRect(bounds.left(), bounds.bottom() - borderWidth + 1, bounds.width(), borderWidth), borderColor);
		painter.fillRect(QRect(bounds.left(), bounds.top(), borderWidth, bounds.height()), borderColor);
		painter.fillRect(QRect(bounds.right() - borderWidth + 1, bounds.top(), borderWidth, bounds.height()), borderColor);
	}
}

static QPixmap toHiDpiPixmap(const QPixmap &src)
{
	// Images are pre-rendered at 4× logical resolution for HiDPI.
	// Setting DPR=4 tells Qt the logical size is width/4 × height/4,
	// so the label renders sharply instead of blurry.
	QPixmap p = src;
	p.setDevicePixelRatio(4.0);
	return p;
}

void SceneTemplateBorderLabel::showAIBadge(const QPixmap &pixmap, bool bLongAIBadge)
{
	if (pixmap.isNull()) {
		ui->labelAIBadge->clear();
		ui->labelAIBadge->hide();
	} else {
		QPixmap p = toHiDpiPixmap(pixmap);
		ui->labelAIBadge->setPixmap(p);
		ui->labelAIBadge->setFixedSize(pixmap.width() / 4, pixmap.height() / 4);
		ui->labelAIBadge->show();
	}
	if (bLongAIBadge) {
		ui->horizontalLayout->setContentsMargins(20, 23, 20, 20);
	} else {
		ui->horizontalLayout->setContentsMargins(6, 6, 20, 20);
	}
}

// ===========================
// SceneTemplateReturnButton
// ===========================

SceneTemplateReturnButton::SceneTemplateReturnButton(QWidget *parent) : QFrame(parent), ui(new Ui::SceneTemplateReturnButton)
{
	ui->setupUi(this);
	setCursor(Qt::PointingHandCursor);
	ui->returnLabel->setText(obs_module_text("SceneTemplate.Scene.Return.Button"));

	ui->arrowLabel->setFixedSize(13, 12);
	ui->arrowLabel->setScaledContents(true);
	connect(pls_event_bus(), &pls::EventBus::themeChanged, this, [this](const QString &, bool darkTheme) { refreshTheme(darkTheme); });
	const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	refreshTheme(!theme || !theme->isLight());

	setStatus("normal");
}

SceneTemplateReturnButton::~SceneTemplateReturnButton()
{
	delete ui;
}

void SceneTemplateReturnButton::setStatus(const char *status)
{
	pls_flush_style_recursively(this, "status", QString::fromLatin1(status));
	updateAppearance();
}

void SceneTemplateReturnButton::refreshTheme(bool darkTheme)
{
	const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	m_isLightTheme = !darkTheme;
	const QString textColorVariable = m_isLightTheme ? QStringLiteral("--black1") : QStringLiteral("--text");
	m_textColor = themeColor(textColorVariable, m_textColor, theme.get());
	updateAppearance();
}

void SceneTemplateReturnButton::updateAppearance()
{
	QString iconName = QStringLiteral("btn_arrow_normal");
	if (property("status").toString() == QStringLiteral("hover"))
		iconName = QStringLiteral("ic_arrow_scenetemplate_hover");
	else if (property("status").toString() == QStringLiteral("clicked"))
		iconName = QStringLiteral("ic_arrow_scenetemplate_click");
	const QString iconPath = QStringLiteral("resources/images/%1/scene-template/%2.svg").arg(m_isLightTheme ? QStringLiteral("Light") : QStringLiteral("Dark"), iconName);
	const QByteArray iconPathUtf8 = iconPath.toUtf8();
	const QPixmap arrow = loadModulePixmap(iconPathUtf8.constData());
	if (arrow.isNull())
		PLS_WARN(MODULE_NAME, "Failed to load return button arrow: %s", iconPathUtf8.constData());
	ui->arrowLabel->setPixmap(arrow);

	QPalette palette = ui->returnLabel->palette();
	palette.setColor(QPalette::Active, QPalette::WindowText, m_textColor);
	palette.setColor(QPalette::Inactive, QPalette::WindowText, m_textColor);
	ui->returnLabel->setPalette(palette);
}

void SceneTemplateReturnButton::enterEvent(QEnterEvent *event)
{
	setStatus("hover");
	QFrame::enterEvent(event);
}

void SceneTemplateReturnButton::leaveEvent(QEvent *event)
{
	setStatus("normal");
	QFrame::leaveEvent(event);
}

void SceneTemplateReturnButton::mousePressEvent(QMouseEvent *event)
{
	setStatus("clicked");
	QFrame::mousePressEvent(event);
}

void SceneTemplateReturnButton::mouseReleaseEvent(QMouseEvent *event)
{
	setStatus(rect().contains(event->pos()) ? "hover" : "normal");
	emit clicked();
	QFrame::mouseReleaseEvent(event);
}

// ===========================
// SceneInstallButton
// ===========================

static constexpr int LOADING_ICON_SIZE = 18;

SceneInstallButton::SceneInstallButton(QWidget *parent) : QPushButton(parent), ui(new Ui::SceneInstallButton)
{
	ui->setupUi(this);
	ui->installLabel->setText(obs_module_text("SceneTemplate.Install.Button"));
	ui->loadingLabel->setVisible(false);

	// Matches the original PLSSceneInstallButton, which painted the black spinner on top of a
	// solid yellow-green backdrop (see PLSSceneInstallButton.cpp's newLoadingView(..., QColor(239,
	// 252, 53)) call) instead of tinting the svg itself. Reproduced here with a palette fill.
	QPalette pal = ui->loadingLabel->palette();
	pal.setColor(QPalette::Window, QColor(239, 252, 53));
	ui->loadingLabel->setPalette(pal);
	ui->loadingLabel->setAutoFillBackground(true);

	m_loadingHelper = std::make_unique<PLSLoadingAnimation>(loadingStyleForCurrentTheme(), [this](const QPixmap &pix) {
		ui->loadingLabel->setPixmap(pix.scaled(LOADING_ICON_SIZE, LOADING_ICON_SIZE, Qt::KeepAspectRatio, Qt::SmoothTransformation));
	});
}

SceneInstallButton::~SceneInstallButton()
{
	delete ui;
}

void SceneInstallButton::showLoading()
{
	m_installing = true;
	ui->loadingLabel->setVisible(true);
	m_loadingHelper->start();
}

void SceneInstallButton::hideLoading()
{
	m_installing = false;
	m_loadingHelper->stop();
	ui->loadingLabel->setVisible(false);
}

bool SceneInstallButton::startInstall()
{
	if (m_installing)
		return false;
	showLoading();
	ui->installLabel->setText(obs_module_text("SceneTemplate.Installing.Button"));
	return true;
}

void SceneInstallButton::endInstall()
{
	hideLoading();
	ui->installLabel->setText(obs_module_text("SceneTemplate.Install.Button"));
}

void SceneInstallButton::setEnableState(bool enable)
{
	setEnabled(enable);
	// installLabel's disabled text color is driven by the CSS attribute selector
	// #installLabel[enable="false"] (SceneTemplateContainer.css), not the :disabled pseudo-class,
	// so a plain setEnabled() here never triggers it -- set the property and force a re-polish.
	pls_flush_style(ui->installLabel, "enable", enable);
}

// ===========================
// SceneTemplateImageView
// ===========================

SceneTemplateImageView::SceneTemplateImageView(QWidget *parent) : SceneTemplateContentView(parent), ui(new Ui::SceneTemplateImageView)
{
	ui->setupUi(this);
	setAttribute(Qt::WA_StyledBackground);
	ui->imageLabel->installEventFilter(this);
}

SceneTemplateImageView::~SceneTemplateImageView()
{
	delete ui;
}

void SceneTemplateImageView::updateImagePath(const QString &path)
{
	if (g_imageDecodePoolShuttingDown)
		return;

	if (path == m_path && !m_imagePix.isNull()) {
		// The detail page may have shown its loading overlay while switching back to this cached image.
		emit imageLoadCompleted(path, true);
		return;
	}
	if (path == m_path && m_imageLoading)
		return;

	m_path = path;
	m_sourceImage = QImage();
	m_imagePix = QPixmap();
	++m_imageScaleGeneration;
	m_imageLoading = !path.isEmpty();
	loadImagePixel();
	if (path.isEmpty())
		return;

	if (!g_imageRequests.addView(path, this))
		return;

	QObject *completionContext = imageDecodeCompletionContext();
	imageDecodePool().start([path, completionContext]() {
		QImage image = QImageReader(path).read();
		QMetaObject::invokeMethod(
			completionContext,
			[path, image = std::move(image)]() mutable {
				if (g_imageDecodePoolShuttingDown)
					return;

				auto views = g_imageRequests.takeViews(path);
				const bool imageDecoded = !image.isNull();
				QPixmap pixmap;
				bool pixmapCreated = false;
				for (const auto &view : views) {
					auto *imageView = qobject_cast<SceneTemplateImageView *>(view.data());
					const auto completion = sceneTemplateImageLoadCompletion(path, imageView ? imageView->m_path : QString(), imageView != nullptr, imageDecoded);
					if (!completion.shouldApply)
						continue;
					if (completion.hasImage) {
						if (imageView->property("scaleImageInBackground").toBool()) {
							imageView->m_sourceImage = image;
							imageView->scaleImageInBackground(path);
						} else {
							if (!pixmapCreated) {
								pixmap = QPixmap::fromImage(image);
								pixmapCreated = true;
							}
							imageView->m_imageLoading = false;
							imageView->m_imagePix = pixmap;
							imageView->loadImagePixel();
							emit imageView->imageLoadCompleted(path, true);
						}
					} else {
						imageView->m_sourceImage = QImage();
						imageView->m_imagePix = QPixmap();
						imageView->m_imageLoading = false;
						imageView->loadImagePixel();
						emit imageView->imageLoadCompleted(path, false);
					}
				}
			},
			Qt::QueuedConnection);
	});
}

void SceneTemplateImageView::shutdownImageDecodePool()
{
	constexpr int kShutdownWaitMs = 2000;
	g_imageDecodePoolShuttingDown = true;

	auto &pool = imageDecodePool();
	pool.clear();
	if (!pool.waitForDone(kShutdownWaitMs)) {
		PLS_WARN(MODULE_NAME, "image decode pool did not finish within %d ms; keeping completion context alive", kShutdownWaitMs);
		if (g_imageDecodeCompletionContext)
			g_imageDecodeCompletionContext->setParent(nullptr);
		g_imageDecodeCompletionContext = nullptr;
		return;
	}

	delete g_imageDecodeCompletionContext;
	g_imageDecodeCompletionContext = nullptr;
}

void SceneTemplateImageView::setHasBorder(bool hasBorder)
{
	ui->imageLabel->setHasBorder(hasBorder);
}

void SceneTemplateImageView::setVideoBadgeVisible(bool visible)
{
	ui->imageLabel->setVideoBadgeVisible(visible);
}

const QString &SceneTemplateImageView::imagePath() const
{
	return m_path;
}

bool SceneTemplateImageView::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == ui->imageLabel && event->type() == QEvent::Resize) {
		loadImagePixel();
	} else if (watched == ui->imageLabel && event->type() == QEvent::MouseButtonRelease) {
		auto *me = static_cast<QMouseEvent *>(event);
		if (me->button() == Qt::LeftButton) {
			PLS_INFO(MODULE_NAME, "SceneTemplateImageView: thumbnail clicked");
			emit clicked(this);
		}
	}
	return QWidget::eventFilter(watched, event);
}

void SceneTemplateImageView::loadImagePixel()
{
	if (property("scaleImageInBackground").toBool() && !m_sourceImage.isNull()) {
		scaleImageInBackground(m_path);
		return;
	}

	if (property("scaleImageInBackground").toBool()) {
		displayImage();
		return;
	}

	auto scaleMode = property("keepAspectRatioByExpanding").toBool() ? Qt::KeepAspectRatioByExpanding : Qt::KeepAspectRatio;
	int pixWidth = ui->imageLabel->width();
	int pixHeight = ui->imageLabel->height();

	if (scaleMode == Qt::KeepAspectRatioByExpanding) {
		ui->imageLabel->setScaledContents(true);
		if (!m_imagePix.isNull())
			ui->imageLabel->setPixmap(m_imagePix);
		else
			ui->imageLabel->setPixmap(sceneTemplatePlaceholder());
	} else {
		ui->imageLabel->setScaledContents(false);
		auto scalePixmap = [&](const QPixmap &sourcePix) -> QPixmap {
			if (sourcePix.isNull() || sourcePix.width() == 0 || sourcePix.height() == 0)
				return QPixmap();

			double ratio = double(sourcePix.height()) / sourcePix.width();
			int finalWidth = pixWidth;
			int finalHeight = pixHeight;
			double necessaryHeight = pixWidth * ratio;
			if (necessaryHeight <= pixHeight) {
				finalHeight = static_cast<int>(necessaryHeight);
			} else {
				finalWidth = static_cast<int>(pixHeight / ratio);
			}

			qreal dpr = ui->imageLabel->devicePixelRatio();
			QSize scaledSize(static_cast<int>(finalWidth * dpr), static_cast<int>(finalHeight * dpr));
			QImage scaledImage = sourcePix.toImage().scaled(scaledSize, scaleMode, Qt::SmoothTransformation);
			QPixmap result = QPixmap::fromImage(std::move(scaledImage));
			result.setDevicePixelRatio(dpr);
			return result;
		};

		if (!m_imagePix.isNull())
			ui->imageLabel->setPixmap(scalePixmap(m_imagePix));
		else
			ui->imageLabel->setPixmap(scalePixmap(sceneTemplatePlaceholder()));
	}
}

void SceneTemplateImageView::scaleImageInBackground(const QString &path)
{
	if (g_imageDecodePoolShuttingDown || m_sourceImage.isNull() || path != m_path)
		return;

	const QSize labelSize = ui->imageLabel->size();
	if (labelSize.width() <= 0 || labelSize.height() <= 0)
		return;

	const qreal dpr = ui->imageLabel->devicePixelRatio();
	const QSize displaySize = m_sourceImage.size().scaled(labelSize, Qt::KeepAspectRatio);
	QSize targetSize(qRound(displaySize.width() * dpr), qRound(displaySize.height() * dpr));
	if (targetSize.width() > m_sourceImage.width() || targetSize.height() > m_sourceImage.height())
		targetSize = m_sourceImage.size().scaled(targetSize, Qt::KeepAspectRatio);
	const qreal outputDpr = qMin(targetSize.width() / static_cast<qreal>(displaySize.width()), targetSize.height() / static_cast<qreal>(displaySize.height()));
	const QImage sourceImage = m_sourceImage;
	const quint64 generation = ++m_imageScaleGeneration;
	const QPointer<SceneTemplateImageView> self(this);
	QObject *completionContext = imageDecodeCompletionContext();

	imageDecodePool().start([self, path, sourceImage, targetSize, outputDpr, generation, completionContext]() {
		QImage scaledImage = sourceImage.scaled(targetSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
		if (!scaledImage.isNull())
			scaledImage.setDevicePixelRatio(outputDpr);

		pls_async_call(completionContext, [self, path, scaledImage = std::move(scaledImage), generation]() mutable {
			if (g_imageDecodePoolShuttingDown || !self || self->m_path != path || self->m_imageScaleGeneration != generation)
				return;

			if (scaledImage.isNull()) {
				if (self->m_imageLoading) {
					self->m_sourceImage = QImage();
					self->m_imageLoading = false;
					self->displayImage();
					emit self->imageLoadCompleted(path, false);
				}
				return;
			}

			self->m_imagePix = QPixmap::fromImage(std::move(scaledImage));
			self->displayImage();
			if (self->m_imageLoading) {
				self->m_imageLoading = false;
				emit self->imageLoadCompleted(path, true);
			}
		});
	});
}

void SceneTemplateImageView::displayImage()
{
	if (!m_imagePix.isNull()) {
		ui->imageLabel->setScaledContents(false);
		ui->imageLabel->setPixmap(m_imagePix);
		return;
	}

	const QPixmap &placeholder = sceneTemplatePlaceholder();
	const int pixWidth = ui->imageLabel->width();
	const int pixHeight = ui->imageLabel->height();
	const qreal dpr = ui->imageLabel->devicePixelRatio();
	const QSize targetSize(qRound(pixWidth * dpr), qRound(pixHeight * dpr));
	const bool expandToFill = property("keepAspectRatioByExpanding").toBool();
	const Qt::AspectRatioMode aspectMode = expandToFill ? Qt::IgnoreAspectRatio : Qt::KeepAspectRatio;
	const QSize scaledSize = placeholder.size().scaled(targetSize, aspectMode);
	QImage scaledImage = placeholder.toImage().scaled(scaledSize, aspectMode, Qt::SmoothTransformation);
	QPixmap scaledPlaceholder = QPixmap::fromImage(std::move(scaledImage));
	scaledPlaceholder.setDevicePixelRatio(dpr);
	ui->imageLabel->setScaledContents(false);
	ui->imageLabel->setPixmap(scaledPlaceholder);
}

void SceneTemplateImageView::showAIBadge(const QPixmap &pixmap, bool bLongAIBadge)
{
	ui->imageLabel->showAIBadge(pixmap, bLongAIBadge);
}
