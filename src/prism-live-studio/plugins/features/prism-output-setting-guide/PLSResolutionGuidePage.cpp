/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSResolutionGuidePage.h"
#include <EventBus.h>
#include "PLSOutputSettingGuideUtils.h"
#include "PLSResolutionConst.h"
#include "PLSResolutionGuideItem.h"
#include "ui_PLSResolutionGuidePage.h"
#include <IOBSBasicAPI.h>
#include <InstanceManager.h>
#include <PLSTextLoadingView.h>
#include <liblog.h>
#include <libutils-api.h>
#include <obs-frontend-api.h>
#include <obs.h>
#include <util/bmem.h>
#include <util/config-file.h>
#include <libprism.h>
#include <QDialogButtonBox>
#include <QDir>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QShowEvent>
#include <QVariant>
#include <QHeaderView>
#include <QTableWidget>
#include <QTabWidget>
#include <QTabBar>
#include <QStyle>

namespace {
constexpr int kResolutionItemsPerChunk = 4;
constexpr int kRecommendedOutputMaximumWidth = 210;
constexpr const char *kLogModule = "PLSResolutionGuidePage";
constexpr const char *kResolutionGuideDataPath = "resolution-guide.json";

Resolution invalidResolution()
{
	Resolution resolution;
	resolution.width = 0;
	resolution.height = 0;
	resolution.fps = 0;
	return resolution;
}

QString activeOutputName()
{
	QString name;
	obs_enum_outputs(
		[](void *data, obs_output_t *output) {
			if (!obs_output_active(output))
				return true;

			const char *outputName = obs_output_get_name(output);
			if (!outputName || !*outputName)
				return true;

			*static_cast<QString *>(data) = QString::fromUtf8(outputName);
			return false;
		},
		&name);
	return name;
}

bool setResolutionConfig(int width, int height, int fps, bool toChangeCanvas, bool updateFPS)
{
	if (obs_video_active())
		return false;

	config_t *config = obs_frontend_get_profile_config();
	if (!config)
		return false;

	if (width <= 0)
		width = 1280;
	if (height <= 0)
		height = 720;

	const char *outputCx = "OutputCX";
	const char *outputCy = "OutputCY";
	const char *baseCx = "BaseCX";
	const char *baseCy = "BaseCY";

	config_set_uint(config, "Video", outputCx, static_cast<uint64_t>(width));
	config_set_uint(config, "Video", outputCy, static_cast<uint64_t>(height));
	if (updateFPS) {
		if (fps <= 0)
			fps = 30;
		config_set_uint(config, "Video", "FPSType", 1);
		config_set_uint(config, "Video", "FPSInt", static_cast<uint64_t>(fps));
	}

	if (toChangeCanvas) {
		config_set_uint(config, "Video", baseCx, static_cast<uint64_t>(width));
		config_set_uint(config, "Video", baseCy, static_cast<uint64_t>(height));
	}

	if (config_save_safe(config, "tmp", nullptr) != CONFIG_SUCCESS)
		return false;

	obs_frontend_reset_video();
	if (const auto obsBasicApi = pls_query_instance<pls::IOBSBasicAPI>(pls::IID::OBSBasicAPI); obsBasicApi)
		obsBasicApi->resetOutputs();
	else
		PLS_ERROR(kLogModule, "Failed to reset outputs after updating the resolution.");
	return true;
}

}

using pls_output_setting_guide::text;

PLSResolutionGuidePage::PLSResolutionGuidePage(QWidget *parent) : QDialog(parent)
{
	setObjectName(QStringLiteral("PLSResolutionGuidePage"));
	setModal(true);
	setWindowModality(Qt::ApplicationModal);
	setWindowFlag(Qt::MSWindowsFixedSizeDialogHint, true);
	setFixedSize(720, 488);
	setSizeGripEnabled(false);
	setAttribute(Qt::WA_DeleteOnClose, true);

	buildUi();

	initialize();
}

PLSResolutionGuidePage::~PLSResolutionGuidePage() = default;

const QVariantList &PLSResolutionGuidePage::getResolutionsList()
{
	static const QVariantList data = []() {
		const QString filePath = pls_output_setting_guide::moduleFilePath(kResolutionGuideDataPath);
		QString error;
		QVariantList list;
		if (!pls_read_json(list, filePath, &error)) {
			PLS_WARN(kLogModule, "Failed to read local resolution guide data. path=%s, error=%s", filePath.toUtf8().constData(), error.toUtf8().constData());
			return list;
		}

		PLS_INFO(kLogModule, "Loaded local resolution guide data. count=%d", list.size());
		return list;
	}();
	return data;
}

Resolution PLSResolutionGuidePage::getPreferResolutionOfPlatform(const QString &platform)
{
	for (const QVariant &item : getResolutionsList()) {
		const QVariantMap data = item.toMap();
		const QString channelName = data.value(resolution_const_space::g_channelName).toString();
		if (channelName.compare(platform, Qt::CaseInsensitive) == 0)
			return parserStringOfResolution(data.value(resolution_const_space::g_PreferResolution).toString());
	}
	return Resolution{};
}

Resolution PLSResolutionGuidePage::parserStringOfResolution(const QString &resolution)
{
	Resolution result;
	const QRegularExpression pattern(QStringLiteral("(\\d+)\\s*x\\s*(\\d+)\\s*•\\s*(\\d+(?:\\.\\d+)?)\\s*fps"));
	const QRegularExpressionMatch match = pattern.match(resolution);
	if (!match.hasMatch())
		return invalidResolution();

	result.width = match.captured(1).toInt();
	result.height = match.captured(2).toInt();
	result.fps = qRound(match.captured(3).toDouble());
	return result;
}

bool PLSResolutionGuidePage::setResolution(int width, int height, int fps, bool toChangeCanvas)
{
	return setResolutionConfig(width, height, fps, toChangeCanvas, true);
}

bool PLSResolutionGuidePage::setResolutionKeepFPS(int width, int height, bool toChangeCanvas)
{
	return setResolutionConfig(width, height, 0, toChangeCanvas, false);
}

bool PLSResolutionGuidePage::setResolution(const Resolution &resolution, bool toChangeCanvas)
{
	if (!setResolution(resolution.width, resolution.height, resolution.fps, toChangeCanvas))
		return false;

	if (resolution.bitrate > 0 || resolution.keyframeInterval > -1)
		return setVideoBitrateAndKeyFrameInterval(resolution.bitrate, resolution.keyframeInterval);

	return true;
}

bool PLSResolutionGuidePage::setVideoBitrateAndKeyFrameInterval(int bitrate, int keyframeInterval)
{
	if (obs_video_active())
		return false;

	config_t *config = obs_frontend_get_profile_config();
	if (!config)
		return false;

	if (bitrate > 0)
		config_set_uint(config, "SimpleOutput", "VBitrate", static_cast<uint64_t>(bitrate));

	char *profilePath = obs_frontend_get_current_profile_path();
	if (!profilePath)
		return false;

	const QString encoderSettingsPath = QDir(QString::fromUtf8(profilePath)).filePath(QStringLiteral("streamEncoder.json"));
	bfree(profilePath);

	obs_data_t *streamEncoderSettings = obs_data_create_from_json_file_safe(encoderSettingsPath.toUtf8().constData(), "bak");
	if (!streamEncoderSettings)
		streamEncoderSettings = obs_data_create();

	if (bitrate > 0)
		obs_data_set_int(streamEncoderSettings, "bitrate", bitrate);
	if (keyframeInterval > -1)
		obs_data_set_int(streamEncoderSettings, "keyint_sec", keyframeInterval);

	const bool encoderSettingsSaved = obs_data_save_json_safe(streamEncoderSettings, encoderSettingsPath.toUtf8().constData(), "tmp", "bak");
	obs_data_release(streamEncoderSettings);
	if (!encoderSettingsSaved)
		return false;

	return config_save_safe(config, "tmp", nullptr) == CONFIG_SUCCESS;
}

void PLSResolutionGuidePage::showAlertOnSetResolutionFailed(QWidget *parent)
{
	const QString message = cannotChangeTipText();
	if (message.isEmpty())
		return;

	pls_alert_view(parent ? parent : static_cast<QWidget *>(obs_frontend_get_main_window()), text(QStringLiteral("ResolutionGuide.MainTitle")), message,
		       {{QDialogButtonBox::Ok, text(QStringLiteral("ResolutionGuide.Close"))}}, QDialogButtonBox::Ok);
}

void PLSResolutionGuidePage::setVisibleOfGuide(QWidget *parent)
{
	auto *page = new PLSResolutionGuidePage(parent);
	page->exec();
}

bool PLSResolutionGuidePage::setUsingPlatformPreferResolution(const QString &platform)
{
	const Resolution resolution = getPreferResolutionOfPlatform(platform);
	if (resolution.width <= 0 || resolution.height <= 0 || resolution.fps <= 0)
		return false;
	return setResolution(resolution);
}

PLSResolutionGuidePage::OutputStates PLSResolutionGuidePage::getCurrentOutputState()
{
	OutputStates states = NoState;

	if (obs_frontend_streaming_active())
		states |= OutputStates(StreamIsOn);
	if (obs_frontend_recording_active())
		states |= OutputStates(RecordIsOn);
	if (obs_frontend_replay_buffer_active())
		states |= OutputStates(ReplayBufferIsOn);
	if (obs_frontend_virtualcam_active())
		states |= OutputStates(VirtualCamIsOn);

	if (states == NoState) {
		if (obs_video_active())
			states |= OutputStates(OtherPluginOutputIsOn);
		else
			states |= OutputStates(OutputIsOff);
	}

	return states;
}

QString PLSResolutionGuidePage::cannotChangeTipText()
{
	const OutputStates state = getCurrentOutputState();
	if (state == OutputStates(OutputIsOff))
		return QString();

	if (state.testFlag(StreamIsOn) || state.testFlag(ReplayBufferIsOn) || state.testFlag(RecordIsOn))
		return text(QStringLiteral("ResolutionGuide.InputIsActive"));
	if (state.testFlag(VirtualCamIsOn))
		return text(QStringLiteral("ResolutionGuide.VirtualCamIsActive"));
	if (state.testFlag(OtherPluginOutputIsOn)) {
		const QString outputName = activeOutputName();
		if (!outputName.isEmpty())
			return text(QStringLiteral("ResolutionGuide.OtherPluginOutputActive")).arg(outputName);
		return text(QStringLiteral("ResolutionGuide.InputIsActive"));
	}
	return QString();
}

void PLSResolutionGuidePage::showEvent(QShowEvent *event)
{
	QDialog::showEvent(event);
	if (!m_resolutionItemsCreated) {
		m_resolutionItemsCreated = true;
		showPageTextLoading();
		pls_async_call(this, [this]() {
			ui->ContentScrollArea->hide();
			pls_async_call(this, [this]() { createResolutionItems(); });
		});
	}
}

bool PLSResolutionGuidePage::eventFilter(QObject *watched, QEvent *event)
{
	if (ui && watched == ui->ContentFrame && event->type() == QEvent::Resize && m_pageTextLoading) {
		const auto *resizeEvent = static_cast<QResizeEvent *>(event);
		m_pageTextLoading->setGeometry(QRect(QPoint(0, 0), resizeEvent->size()));
		m_pageTextLoading->raise();
	}

	return QDialog::eventFilter(watched, event);
}

void PLSResolutionGuidePage::initialize()
{
	getResolutionsList();
}

void PLSResolutionGuidePage::buildUi()
{
	ui = std::make_unique<Ui::PLSResolutionGuidePage>();
	ui->setupUi(this);
	ui->MultistreamingNoticeIcon->setPixmap(
		QIcon(QStringLiteral("prism-output-setting-guide:images/%1/output-setting-guide/ic-multistreaming-notice.svg").arg(pls_theme_resource_dir())).pixmap(16, 16));
	pls_use_css(this, QStringLiteral("ResolutionGuidePage"));

	connect(ui->CloseBtn, &QPushButton::clicked, this, &PLSResolutionGuidePage::close);

	updateUiText();
}

void PLSResolutionGuidePage::updateUiText()
{
	setWindowTitle(text(QStringLiteral("ResolutionGuide.MainTitle")));
	ui->MainTitleLabel->setText(text(QStringLiteral("ResolutionGuide.MainTitle")));
	ui->SubtitleLabel->setText(text(QStringLiteral("ResolutionGuide.NewSubTitle")));
	ui->CloseBtn->setText(text(QStringLiteral("ResolutionGuide.Close")));
	ui->PlatformHeaderLabel->setText(text(QStringLiteral("ResolutionGuide.Icon")));
	ui->RecommendedOutputHeaderLabel->setText(text(QStringLiteral("ResolutionGuide.ApplyCol")));
	ui->TransmissionGuideHeaderLabel->setText(text(QStringLiteral("ResolutionGuide.DescriptionCol")));
	ui->MultistreamingNoticeLabel->setText(text(QStringLiteral("ResolutionGuide.Tip")));
}

void PLSResolutionGuidePage::createResolutionItems()
{
	m_commonItems.clear();
	m_createResolutionItemIndex = 0;
	createResolutionItemsChunk();
}

void PLSResolutionGuidePage::createResolutionItemsChunk()
{
	const QVariantList &resolutions = getResolutionsList();
	int count = 0;
	while (m_createResolutionItemIndex < resolutions.size() && count < kResolutionItemsPerChunk) {
		const QVariantMap data = resolutions.at(m_createResolutionItemIndex).toMap();
		auto *item = new PLSResolutionGuideItem(this);
		item->initialize(data);
		m_commonItems.append(item);
		ui->ScrollWidgetLayOut->addWidget(item);
		++m_createResolutionItemIndex;
		++count;
	}

	if (m_createResolutionItemIndex < resolutions.size()) {
		pls_async_call(this, [this]() { createResolutionItemsChunk(); });
	} else {
		onCreateResolutionItemsFinished();
	}
}

void PLSResolutionGuidePage::onCreateResolutionItemsFinished()
{
	updateRecommendedOutputColumnWidth();
	ui->HeaderFrame->show();
	ui->ContentScrollArea->show();

	hidePageTextLoading();
}

void PLSResolutionGuidePage::updateRecommendedOutputColumnWidth()
{
	int width = ui->RecommendedOutputHeaderLabel->fontMetrics().horizontalAdvance(ui->RecommendedOutputHeaderLabel->text());
	for (const PLSResolutionGuideItem *item : m_commonItems) {
		const int itemWidth = item->recommendedOutputWidth();
		if (itemWidth > width)
			width = itemWidth;
	}

	if (width > kRecommendedOutputMaximumWidth)
		width = kRecommendedOutputMaximumWidth;

	ui->RecommendedOutputHeaderLabel->setFixedWidth(width);
	for (PLSResolutionGuideItem *item : m_commonItems)
		item->setRecommendedOutputWidth(width);
}

void PLSResolutionGuidePage::showPageTextLoading()
{
	if (!ui || !ui->ContentFrame)
		return;

	ui->HeaderFrame->hide();

	hidePageTextLoading();
	m_pageTextLoading = new PLSTextLoadingView(text(QStringLiteral("ResolutionGuide.LoadingMessage")), ui->ContentFrame);
	m_pageTextLoading->setGeometry(ui->ContentFrame->rect());
	m_pageTextLoading->show();
	m_pageTextLoading->raise();
	ui->ContentFrame->installEventFilter(this);
}

void PLSResolutionGuidePage::hidePageTextLoading()
{
	if (m_pageTextLoading && ui && ui->ContentFrame)
		ui->ContentFrame->removeEventFilter(this);

	if (m_pageTextLoading) {
		delete m_pageTextLoading.data();
		m_pageTextLoading = nullptr;
	}
}
