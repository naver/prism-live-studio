/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSTakeCameraSnapshot.h"

#include "PLSObsPreviewController.h"
#include "PLSSourceSnapshot.h"
#include "image-picker-resource.h"
#include "ui_PLSTakeCameraSnapshot.h"

#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QMoveEvent>
#include <QSet>
#include <QSignalBlocker>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <memory>
#include <vector>

#include <PLSTextLoadingView.h>
#include <libprism.h>
#include <obs-properties.h>

#if defined(Q_OS_WIN)
#include <objbase.h>
#endif

namespace {
constexpr int LEGACY_WINDOW_WIDTH = 510;
constexpr int LEGACY_WINDOW_HEIGHT = 521;
}

PLSTakeCameraSnapshotTakeTimerMask::PLSTakeCameraSnapshotTakeTimerMask(QWidget *parent)
	: QWidget(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::NoDropShadowWindowHint)
{
	setObjectName(QStringLiteral("PLSTakeCameraSnapshotTakeTimerMask"));
	setAttribute(Qt::WA_TransparentForMouseEvents);
	setAttribute(Qt::WA_ShowWithoutActivating);
	setAttribute(Qt::WA_TranslucentBackground);
	setStyleSheet(QStringLiteral("background-color: rgba(0, 0, 0, 0.45)"));
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);
	m_maskLabel = new QLabel(this);
	m_maskLabel->setObjectName(QStringLiteral("maskLabel"));
	m_maskLabel->setAlignment(Qt::AlignCenter);
	layout->addWidget(m_maskLabel);
	m_timer = new QTimer(this);
	m_timer->setInterval(1000);
	connect(m_timer, &QTimer::timeout, this, [this]() {
		--m_seconds;
		if (m_seconds <= 0) {
			stop();
			emit timeout();
			return;
		}
		m_maskLabel->setText(QString::number(m_seconds));
	});
	hide();
}

void PLSTakeCameraSnapshotTakeTimerMask::start(int seconds)
{
	m_seconds = qMax(1, seconds);
	m_maskLabel->setText(QString::number(m_seconds));
	show();
	raise();
	m_timer->start();
}

void PLSTakeCameraSnapshotTakeTimerMask::stop()
{
	m_timer->stop();
	m_maskLabel->clear();
	hide();
}

PLSTakeCameraSnapshot::PLSTakeCameraSnapshot(const QString &camera, QWidget *parent) : QDialog(parent), m_camera(camera)
{
	ui = new Ui::PLSTakeCameraSnapshot;
	ui->setupUi(this);
	setWindowTitle(imagePickerText("TakeCameraSnapshot.Title"));
	ui->descriptionLabel->setText(imagePickerText("TakeCameraSnapshot.Description"));
	ui->okButton->setText(imagePickerText("TakeCameraSnapshot.Title"));
	ui->cancelButton->setText(tr("Cancel"));
	setFixedSize(LEGACY_WINDOW_WIDTH, LEGACY_WINDOW_HEIGHT);
	setWindowFlag(Qt::WindowContextHelpButtonHint, false);
	imagePickerUseCss(this, QStringLiteral("PLSTakeCameraSnapshot"));
	ui->cameraList->setFixedHeight(40);
	ui->cameraList->setMaxVisibleItems(5);
	ui->cameraSettingButton->setFixedHeight(40);
	ui->cameraSettingButton->setFocusPolicy(Qt::NoFocus);
	ui->horizontalLayout->setAlignment(ui->cameraList, Qt::AlignVCenter);
	ui->horizontalLayout->setAlignment(ui->cameraSettingButton, Qt::AlignVCenter);
	QTimer::singleShot(0, this, [this]() {
		auto *handle = windowHandle();
		if (!handle)
			return;
		setFixedSize(legacyWindowClientSize(LEGACY_WINDOW_WIDTH, LEGACY_WINDOW_HEIGHT, handle->frameMargins()));
	});

	ui->preview->setMinimumSize(20, 150);
	ui->preview->installEventFilter(this);
	m_previewController = new PLSObsPreviewController(ui->preview);

	m_cameraUninitMask = new QFrame(ui->preview);
	m_cameraUninitMask->setObjectName(QStringLiteral("cameraUninitMask"));
	auto *maskLayout = new QVBoxLayout(m_cameraUninitMask);
	maskLayout->setContentsMargins(0, 0, 0, 0);
	maskLayout->setSpacing(15);
	auto *maskIcon = new QLabel(m_cameraUninitMask);
	maskIcon->setObjectName(QStringLiteral("cameraUninitMaskIcon"));
	m_cameraUninitMaskText = new QLabel(m_cameraUninitMask);
	m_cameraUninitMaskText->setObjectName(QStringLiteral("cameraUninitMaskText"));
	m_cameraUninitMaskText->setAlignment(Qt::AlignCenter);
	m_cameraUninitMaskText->setWordWrap(true);
	maskLayout->addStretch();
	maskLayout->addWidget(maskIcon, 0, Qt::AlignHCenter);
	maskLayout->addWidget(m_cameraUninitMaskText);
	maskLayout->addStretch();

	auto *settingLayout = new QHBoxLayout(ui->cameraSettingButton);
	settingLayout->setContentsMargins(0, 0, 0, 0);
	auto *settingIcon = new QLabel(ui->cameraSettingButton);
	settingIcon->setObjectName(QStringLiteral("cameraSettingButtonIcon"));
	settingLayout->addWidget(settingIcon, 0, Qt::AlignCenter);

	m_loadingBackground = new QWidget(ui->preview);
	m_loadingBackground->setObjectName(QStringLiteral("loadingBG"));
	auto *loadingLayout = new QVBoxLayout(m_loadingBackground);
	loadingLayout->setContentsMargins(0, 0, 0, 0);
	m_loadingView = new PLSTextLoadingView(QString(), m_loadingBackground);
	loadingLayout->addWidget(m_loadingView);
	m_loadingBackground->hide();

	m_timerMask = new PLSTakeCameraSnapshotTakeTimerMask(this);
	connect(m_timerMask, &PLSTakeCameraSnapshotTakeTimerMask::timeout, this, &PLSTakeCameraSnapshot::takeSnapshot);

	m_sourceReadyTimer = new QTimer(this);
	m_sourceReadyTimer->setInterval(100);
	connect(m_sourceReadyTimer, &QTimer::timeout, this, &PLSTakeCameraSnapshot::checkSourceReady);

	ui->cameraList->addItem(imagePickerText("TakeCameraSnapshot.NoDevice"));
	ui->cameraList->setEnabled(false);
	ui->cameraSettingButton->setEnabled(false);
	ui->okButton->setEnabled(false);
	showUnavailable(imagePickerText("TakeCameraSnapshot.Wait"));
	updateOverlayGeometry();
	startDeviceEnumeration();
}

PLSTakeCameraSnapshot::~PLSTakeCameraSnapshot()
{
	m_closing = true;
	++m_enumerationGeneration;
	if (m_enumerationThread)
		m_enumerationThread->requestInterruption();
	m_enumerationThread = nullptr;
	m_timerMask->stop();
	m_sourceReadyTimer->stop();
	cancelSnapshotTask();
	m_previewController->destroyDisplay();
	releaseSource();
	delete ui;
}

const char *PLSTakeCameraSnapshot::sourceId()
{
#if defined(Q_OS_WIN)
	return "dshow_input";
#elif defined(Q_OS_MACOS)
	return "av_capture_input";
#else
	return "";
#endif
}

const char *PLSTakeCameraSnapshot::devicePropertyName()
{
#if defined(Q_OS_WIN)
	return "video_device_id";
#elif defined(Q_OS_MACOS)
	return "device";
#else
	return "";
#endif
}

QVector<PLSTakeCameraSnapshot::DeviceInfo> PLSTakeCameraSnapshot::enumerateDevices()
{
	QVector<DeviceInfo> devices;
	if (!*sourceId() || !*devicePropertyName())
		return devices;

	obs_properties_t *properties = obs_get_source_properties(sourceId());
	if (!properties)
		return devices;
	obs_property_t *deviceProperty = obs_properties_get(properties, devicePropertyName());
	if (deviceProperty) {
		QSet<QString> seenIds;
		const size_t count = obs_property_list_item_count(deviceProperty);
		for (size_t index = 0; index < count; ++index) {
			if (obs_property_list_item_disabled(deviceProperty, index))
				continue;
			const QString id = QString::fromUtf8(obs_property_list_item_string(deviceProperty, index));
			const QString name = QString::fromUtf8(obs_property_list_item_name(deviceProperty, index));
			if (name.compare(QStringLiteral("PRISM Live Studio"), Qt::CaseInsensitive) == 0) {
				continue;
			}
			if (!id.isEmpty() && !name.isEmpty() && !seenIds.contains(id)) {
				seenIds.insert(id);
				devices.push_back({name, id});
			}
		}
	}
	obs_properties_destroy(properties);
	return devices;
}

void PLSTakeCameraSnapshot::startDeviceEnumeration()
{
	const int generation = ++m_enumerationGeneration;
	showLoading(imagePickerText("TakeCameraSnapshot.Wait"));
	auto devices = std::make_shared<QVector<DeviceInfo>>();
	auto *thread = QThread::create([devices]() {
#if defined(Q_OS_WIN)
		const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE)
			return;
#endif

		*devices = enumerateDevices();

#if defined(Q_OS_WIN)
		if (SUCCEEDED(comResult))
			CoUninitialize();
#endif
	});
	m_enumerationThread = thread;
	connect(thread, &QThread::finished, this, [this, generation, devices]() { applyDevices(generation, *devices); }, Qt::QueuedConnection);
	connect(thread, &QThread::finished, thread, &QObject::deleteLater);
	thread->start();
}

void PLSTakeCameraSnapshot::applyDevices(int generation, const QVector<DeviceInfo> &devices)
{
	if (m_closing || generation != m_enumerationGeneration)
		return;

	const QSignalBlocker blocker(ui->cameraList);
	ui->cameraList->clear();
	if (devices.isEmpty()) {
		ui->cameraList->addItem(imagePickerText("TakeCameraSnapshot.NoDevice"));
		ui->cameraList->setEnabled(false);
		ui->cameraSettingButton->setEnabled(false);
		ui->okButton->setEnabled(false);
		showUnavailable(imagePickerText("TakeCameraSnapshot.NoDevice"));
		return;
	}

	int selectedIndex = 0;
	for (int index = 0; index < devices.size(); ++index) {
		ui->cameraList->addItem(devices[index].name, devices[index].id);
		if (!m_camera.isEmpty() && m_camera == devices[index].id)
			selectedIndex = index;
	}
	ui->cameraList->setCurrentIndex(selectedIndex);
	ui->cameraList->setEnabled(true);
	ui->cameraSettingButton->setEnabled(true);
	activateCamera(ui->cameraList->currentData().toString());
}

OBSSource PLSTakeCameraSnapshot::findReusableSource(const QString &deviceId)
{
	std::vector<OBSSource> sources;
	obs_enum_sources(
		[](void *data, obs_source_t *source) {
			auto *items = static_cast<std::vector<OBSSource> *>(data);
			items->emplace_back(source);
			return true;
		},
		&sources);

	OBSSource fallback;
	for (const auto &source : sources) {
		if (qstrcmp(obs_source_get_id(source), sourceId()) != 0)
			continue;
		OBSDataAutoRelease settings = obs_source_get_settings(source);
		if (deviceId != QString::fromUtf8(obs_data_get_string(settings, devicePropertyName())))
			continue;
		if (obs_source_active(source) || obs_source_showing(source))
			return source;
		if (!fallback)
			fallback = source;
	}
	return fallback;
}

void PLSTakeCameraSnapshot::activateCamera(const QString &deviceId)
{
	if (deviceId.isEmpty())
		return;

	releaseSource();
	m_camera = deviceId;
	m_sourceValid = false;
	showLoading(imagePickerText("TakeCameraSnapshot.Wait"));
	m_source = findReusableSource(deviceId);
	if (!m_source) {
		OBSDataAutoRelease settings = obs_data_create();
		obs_data_set_string(settings, devicePropertyName(), deviceId.toUtf8().constData());
		OBSSourceAutoRelease privateSource = obs_source_create_private(sourceId(), "prism-image-picker-camera-preview", settings);
		m_source = privateSource.Get();
	}

	if (!m_source) {
		showUnavailable(imagePickerText("TakeCameraSnapshot.DeviceUnavailable"));
		return;
	}

	obs_source_inc_showing(m_source);
	m_sourceShowing = true;
	m_previewController->setSource(m_source);
	m_sourceReadyChecks = 0;
	m_sourceReadyTimer->start();
}

void PLSTakeCameraSnapshot::releaseSource()
{
	m_sourceReadyTimer->stop();
	cancelSnapshotTask();
	m_previewController->clearSource();
	if (m_source && m_sourceShowing)
		obs_source_dec_showing(m_source);
	m_sourceShowing = false;
	m_source = nullptr;
	m_sourceValid = false;
}

void PLSTakeCameraSnapshot::checkSourceReady()
{
	if (!m_source) {
		m_sourceReadyTimer->stop();
		showUnavailable(imagePickerText("TakeCameraSnapshot.DeviceUnavailable"));
		return;
	}

	if (obs_source_get_width(m_source) > 0 && obs_source_get_height(m_source) > 0) {
		m_sourceReadyTimer->stop();
		m_sourceValid = true;
		hideLoading();
		m_cameraUninitMask->hide();
		ui->okButton->setEnabled(true);
		return;
	}

	if (++m_sourceReadyChecks >= 50) {
		m_sourceReadyTimer->stop();
		showUnavailable(imagePickerText("TakeCameraSnapshot.DeviceUnavailable"));
	}
}

void PLSTakeCameraSnapshot::on_cameraList_currentIndexChanged(int index)
{
	if (index >= 0 && ui->cameraList->isEnabled())
		activateCamera(ui->cameraList->itemData(index).toString());
}

void PLSTakeCameraSnapshot::on_cameraSettingButton_clicked()
{
	if (!m_source)
		return;
	obs_properties_t *properties = obs_source_properties(m_source);
	if (!properties)
		return;
	if (obs_property_t *configuration = obs_properties_get(properties, "video_config"))
		obs_property_button_clicked(configuration, m_source.Get());
	obs_properties_destroy(properties);
	m_sourceValid = false;
	m_sourceReadyChecks = 0;
	showLoading(imagePickerText("TakeCameraSnapshot.Wait"));
	m_sourceReadyTimer->start();
}

void PLSTakeCameraSnapshot::on_okButton_clicked()
{
	if (!m_sourceValid || m_snapshotTask)
		return;
	ui->okButton->setEnabled(false);
	ui->cancelButton->setEnabled(false);
	ui->cameraList->setEnabled(false);
	ui->cameraSettingButton->setEnabled(false);
	updateOverlayGeometry();
	m_timerMask->start(3);
}

void PLSTakeCameraSnapshot::takeSnapshot()
{
	if (!m_source || m_closing)
		return;
	m_snapshotTask = new PLSSourceSnapshot(m_source, this);
	connect(m_snapshotTask, &PLSSourceSnapshot::completed, this, [this](bool ok, const QImage &image) {
		auto *task = m_snapshotTask.data();
		m_snapshotTask = nullptr;
		if (task)
			task->deleteLater();
		if (m_closing)
			return;
		if (!ok) {
			showUnavailable(imagePickerText("TakeCameraSnapshot.DeviceError"));
			ui->cameraList->setEnabled(true);
			ui->cameraSettingButton->setEnabled(true);
			return;
		}

		m_snapshotImage = QPixmap::fromImage(image);
		if (m_snapshotImage.isNull()) {
			showUnavailable(imagePickerText("LiveInfo.live.error.set_photo_error"));
			ui->cameraList->setEnabled(true);
			ui->cameraSettingButton->setEnabled(true);
			return;
		}
		done(QDialog::Accepted);
	});
	m_snapshotTask->start();
}

void PLSTakeCameraSnapshot::on_cancelButton_clicked()
{
	emit cancelled();
	done(QDialog::Rejected);
}

QPixmap PLSTakeCameraSnapshot::getSnapshot(CloseMode closeMode)
{
	m_closeMode = closeMode;
	m_snapshotImage = {};
	resetWindowState();
	return exec() == QDialog::Accepted ? m_snapshotImage : QPixmap{};
}

void PLSTakeCameraSnapshot::resetWindowState()
{
	m_timerMask->stop();
	cancelSnapshotTask();
	m_previewController->setSource(m_source);
	ui->cameraList->setEnabled(ui->cameraList->count() > 0 && !ui->cameraList->currentData().toString().isEmpty());
	ui->cameraSettingButton->setEnabled(m_source != nullptr);
	ui->okButton->setEnabled(m_sourceValid);
	ui->cancelButton->setEnabled(true);
	if (m_sourceValid) {
		hideLoading();
		m_cameraUninitMask->hide();
	}
}

void PLSTakeCameraSnapshot::done(int result)
{
	m_timerMask->stop();
	cancelSnapshotTask();
	m_previewController->destroyDisplay();
	if (m_closeMode == Destroy) {
		releaseSource();
	}
	QDialog::done(result);
}

void PLSTakeCameraSnapshot::cancelSnapshotTask()
{
	if (!m_snapshotTask)
		return;
	m_snapshotTask->cancel();
	m_snapshotTask->deleteLater();
	m_snapshotTask = nullptr;
}

void PLSTakeCameraSnapshot::showLoading(const QString &text)
{
	m_cameraUninitMask->hide();
	m_loadingView->setLoadingText(text);
	m_loadingBackground->show();
	m_loadingBackground->raise();
}

void PLSTakeCameraSnapshot::hideLoading()
{
	m_loadingBackground->hide();
}

void PLSTakeCameraSnapshot::showUnavailable(const QString &text)
{
	hideLoading();
	m_cameraUninitMaskText->setText(text);
	m_cameraUninitMask->show();
	m_cameraUninitMask->raise();
	ui->okButton->setEnabled(false);
	ui->cancelButton->setEnabled(true);
}

bool PLSTakeCameraSnapshot::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == ui->preview && (event->type() == QEvent::Resize || event->type() == QEvent::Show))
		updateOverlayGeometry();
	return QDialog::eventFilter(watched, event);
}

void PLSTakeCameraSnapshot::moveEvent(QMoveEvent *event)
{
	QDialog::moveEvent(event);
	updateOverlayGeometry();
}

void PLSTakeCameraSnapshot::updateOverlayGeometry()
{
	const QRect rect = ui->preview->rect();
	m_cameraUninitMask->setGeometry(rect);
	m_loadingBackground->setGeometry(rect);
	m_timerMask->setGeometry(QRect(ui->preview->mapToGlobal(rect.topLeft()), rect.size()));
}
