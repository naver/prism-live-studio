/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <FrontendStreamingState.h>
#include "PLSRtmpChannelView.h"
#include "CustomRtmpLocale.h"
#include "CustomRtmpServerUtils.h"
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QFrame>
#include <QJsonArray>
#include <QJsonObject>
#include <QHBoxLayout>
#include <QListView>
#include <QRegularExpression>
#include <QRegularExpressionMatch>
#include <QUrl>
#include <QValidator>
#include <liblog.h>
#include <libprism.h>
#include <libutils-api.h>
#include "pls-net-url.hpp"
#include "ui_PLSRtmpChannelView.h"
#include <obs-frontend-api.h>
#include <util/config-file.h>
#include <QDesktopServices>
#include <QMenu>
#include <QContextMenuEvent>
#include <obs.h>
#include <IOutputSettingGuide.h>
#include "PLSLiveInfo.h"

namespace {
namespace rt {
constexpr auto YOUTUBE = "YouTube";
constexpr auto TWITCH = "Twitch";
constexpr auto CUSTOM_RTMP = "Custom RTMP";
constexpr auto CUSTOM_SRT = "Custom SRT";
constexpr auto CUSTOM_RIST = "Custom RIST";
} // namespace rt

CustomRtmpChannelData applyPresetToData(CustomRtmpChannelData data, const QString &presetName, const QMap<QString, QString> &rtmps)
{
	if (presetName.isEmpty())
		return data;

	data.nickName = presetName;
	data.platformName = presetName;
	data.dataType = CustomRtmpChannelData::RTMPType;
	data.channelRtmpUrl = rtmps.value(presetName, data.channelRtmpUrl);
	return data;
}
}

PLSRtmpChannelView::PLSRtmpChannelView(CustomRtmpDialogMode mode, ViewOwner owner, const CustomRtmpChannelData &initialData, const QString &presetName, QWidget *parent)
	: QWidget(parent), ui(new Ui::RtmpChannelView), m_mode(mode), m_owner(owner), mOldData(initialData)
{
	pls_use_css(this, {QStringLiteral("PLSRTMPChannelView")}, {QStringLiteral("PLSLiveInfo")});
	initUi();
	mTwitchServer = CustomRtmpServerUtils::initTwitchServer();
	mYoutubeRtmpServer = CustomRtmpServerUtils::obsServiceServers(QStringLiteral("YouTube - RTMPS"));
	mOldData = applyPresetToData(mOldData, presetName, mRtmps);
	loadFromData(mOldData);
	pls_async_call_mt(this, [this] {
			pls_flush_style(ui->UserIDEdit);
			pls_flush_style(ui->UserPasswordEdit);
		});
	const auto platformName = ui->PlatformCombbox->currentData().toString();
	UpdateServerList(platformName);
	setServerUI(platformName);
	if (pls::frontendStreamingBusy()) {
		ui->PlatformCombbox->setEnabled(false);
		ui->ServerComboBox->setEnabled(false);
		ui->RTMPUrlEdit->setEnabled(false);
		ui->StreamKeyEdit->setEnabled(false);
		ui->frame->setEnabled(false);
		ui->NameEdit->setEnabled(false);
		ui->RightFrame->setEnabled(false);
	}
}

PLSRtmpChannelView::~PLSRtmpChannelView()
{
	delete ui;
}

void PLSRtmpChannelView::initUi()
{
	ui->setupUi(this);
	ui->MenuFrame->hide();
	if (m_owner == ViewOwner::Dialog) {
		auto *button = PLSLiveInfo::createOutputSettingGuideButton(ui->CategoryFrame, customRtmpTr("ResolutionGuide.MainTitle"));
		ui->CategoryFrame->layout()->addWidget(button);
	} else {
		ui->CategoryFrame->hide();
	}

	languageChange();
	updateRtmpInfos();
	initCommbox();
	ui->UserPasswordEdit->installEventFilter(this);
	ui->StreamKeyEdit->installEventFilter(this);
	syncOnlyPasteKeySetting();
}

void PLSRtmpChannelView::syncOnlyPasteKeySetting()
{
	bool enabled = true;
	if (config_t *globalConfig = obs_frontend_get_global_config(); globalConfig && config_has_user_value(globalConfig, "RTMPChannel", "OnlyPasteKey"))
		enabled = config_get_bool(globalConfig, "RTMPChannel", "OnlyPasteKey");

	if (ui->onlyPasteKey->isChecked() != enabled) {
		QSignalBlocker blocker(ui->onlyPasteKey);
		ui->onlyPasteKey->setChecked(enabled);
	}
}

CustomRtmpChannelData PLSRtmpChannelView::data() const
{
	if (m_type == SRT || m_type == RIST) {
		auto tmpData = mOldData;
		tmpData.channelRtmpUrl = ui->RTMPUrlEdit->text().trimmed();
		tmpData.streamKey = ui->StreamKeyEdit->text();
		if (m_type == SRT) {
			tmpData.dataType = CustomRtmpChannelData::SRTType;
			tmpData.platformName = rt::CUSTOM_SRT;
		} else {
			tmpData.dataType = CustomRtmpChannelData::RISTType;
			tmpData.platformName = rt::CUSTOM_RIST;
		}
		tmpData.nickName = ui->NameEdit->text();
		tmpData.rtmpUserID = ui->UserIDEdit->text();
		tmpData.password = ui->UserPasswordEdit->text();
		return tmpData;
	}
	auto tmpData = mOldData;
	tmpData.nickName = ui->NameEdit->text();
	tmpData.channelRtmpUrl = ui->RTMPUrlEdit->text().trimmed();
	tmpData.streamKey = ui->StreamKeyEdit->text();
	const auto platformName = ui->PlatformCombbox->currentData().toString();
	tmpData.platformName = platformName.isEmpty() ? QStringLiteral("Custom RTMP") : platformName;

	tmpData.rtmpUserID = ui->UserIDEdit->text();
	tmpData.password = ui->UserPasswordEdit->text();

	if (platformName.compare(QStringLiteral("Twitch"), Qt::CaseInsensitive) == 0) {
		QString text = customRtmpTr("setting.output.server.auto");
		if (ui->ServerComboBox->currentText() == text) {
			tmpData.isTwitchRtmpServerAuto = true;
		} else {
			tmpData.isTwitchRtmpServerAuto = false;
		}
	}

	return tmpData;
}

void PLSRtmpChannelView::setNameValidator(std::function<bool(const QString &name, QString *errorText)> validator)
{
	m_nameValidator = std::move(validator);
}

void PLSRtmpChannelView::updatePlatform(const CustomRtmpChannelData &oldData)
{
	const auto platformName = oldData.platformName;
	auto platformKey = (platformName.isEmpty() && isEdit) ? QStringLiteral("Custom RTMP") : platformName;
	if (platformName.compare(QStringLiteral("afreecatv"), Qt::CaseInsensitive) == 0)
		platformKey = QStringLiteral("SOOP");
	int index = ui->PlatformCombbox->findData(platformKey);
	ui->PlatformCombbox->setEnabled(!isEdit);
	if (index != -1) {
		QSignalBlocker blocker(ui->PlatformCombbox);
		ui->PlatformCombbox->setCurrentIndex(index);
	}

	auto type = oldData.dataType;
	if (type == CustomRtmpChannelData::RTMPType) {
		QSignalBlocker blocker(ui->PlatformCombbox);
		const bool isCustomRtmp = platformKey.compare(rt::CUSTOM_RTMP, Qt::CaseInsensitive) == 0;
		if (index == -1 || isCustomRtmp) {
			if (index == -1)
				ui->PlatformCombbox->setCurrentIndex(ui->PlatformCombbox->findData(rt::CUSTOM_RTMP));
			m_type = RTMP;
		} else {
			m_type = OTHER;
		}
	} else if (type == CustomRtmpChannelData::SRTType) {
		QSignalBlocker blocker(ui->PlatformCombbox);
		int index = ui->PlatformCombbox->findData(QStringLiteral("Custom SRT"));
		ui->PlatformCombbox->setCurrentIndex(index);
		m_type = SRT;
	} else if (type == CustomRtmpChannelData::RISTType) {
		QSignalBlocker blocker(ui->PlatformCombbox);
		int index = ui->PlatformCombbox->findData(QStringLiteral("Custom RIST"));
		ui->PlatformCombbox->setCurrentIndex(index);
		m_type = RIST;
	}
}

void PLSRtmpChannelView::loadFromData(const CustomRtmpChannelData &oldData)
{
	isEdit = m_mode == CustomRtmpDialogMode::Edit;
	updatePlatform(oldData);
	if (m_type == SRT || m_type == RIST) {
		IsHideSomeFrame(true);
	} else {
		IsHideSomeFrame(false);
	}
	const auto platformName = ui->PlatformCombbox->currentData().toString();
	UpdateServerList(platformName);
	ui->TitleLabel->setText(isEdit ? customRtmpTr("Channels.RTMPEdit") : customRtmpTr("Channels.RTMPadd.titlebar"));
	ui->NameEdit->setText(oldData.nickName);
	ui->NameEdit->setModified(isEdit);

	QSignalBlocker block(ui->RTMPUrlEdit);
	ui->RTMPUrlEdit->setEnabled(!isEdit);
	ui->RTMPUrlEdit->setText(oldData.channelRtmpUrl);
	if (platformName.compare(QStringLiteral("Twitch"), Qt::CaseInsensitive) == 0) {
		bool bServerAuto = oldData.isTwitchRtmpServerAuto;
		if (bServerAuto && ui->ServerComboBox->currentText() == customRtmpTr("setting.output.server.auto"))
			ui->RTMPUrlEdit->setText(ui->ServerComboBox->currentData().toString());
	}
	const bool isCustomPlatform = platformName == rt::CUSTOM_RTMP || platformName == rt::CUSTOM_SRT || platformName == rt::CUSTOM_RIST || ui->PlatformCombbox->currentIndex() == 0;
	ui->RTMPUrlEdit->setEnabled(!isEdit && isCustomPlatform);
	ui->RTMPUrlEdit->setModified(false);
	ui->StreamKeyEdit->setText(oldData.streamKey);
	ui->UserIDEdit->setText(oldData.rtmpUserID);
	ui->UserPasswordEdit->setText(oldData.password);

	if (!isEdit && !platformName.isEmpty()) {
		const int index = ui->PlatformCombbox->findData(platformName);
		if (index >= 0)
			ui->PlatformCombbox->setCurrentIndex(index);
	}
}

void PLSRtmpChannelView::setPlatformCombboxIndex(const QString &platformName)
{
	int index = ui->PlatformCombbox->findData(platformName);
	ui->PlatformCombbox->setCurrentIndex(index);
}

bool PLSRtmpChannelView::eventFilter(QObject *watched, QEvent *event)
{
	auto parent = dynamic_cast<QWidget *>(watched)->parentWidget();
	switch (event->type()) {
	case QEvent::FocusIn:
		parent->setProperty("isFocus", true);
		pls_flush_style(parent);
		break;
	case QEvent::FocusOut:
		parent->setProperty("isFocus", false);
		pls_flush_style(parent);
		break;
	case QEvent::KeyPress:
		if (ui->onlyPasteKey->isChecked() && (watched == ui->StreamKeyEdit) && static_cast<QKeyEvent *>(event)->matches(QKeySequence::Paste)) {
			handlePasteOperation();
			return true;
		}
		break;
	case QEvent::ContextMenu:
		if (ui->onlyPasteKey->isChecked() && (watched == ui->StreamKeyEdit)) {
			handleContextMenu(static_cast<QContextMenuEvent *>(event));
			return true;
		}
		break;
	default:
		break;
	}
	return false;
}

void PLSRtmpChannelView::handleContextMenu(QContextMenuEvent *event)
{
	QMenu *menu = ui->StreamKeyEdit->createStandardContextMenu();
	for (QAction *action : menu->actions()) {
		auto text = action->text();
		QString pasteShortcut = QKeySequence(QKeySequence::Paste).toString(QKeySequence::NativeText);
		if (text.contains("Paste") || text.contains(pasteShortcut)) {
			action->disconnect(ui->StreamKeyEdit);
			connect(action, &QAction::triggered, this, [this]() { handlePasteOperation(); });
			break;
		}
	}
	menu->exec(event->globalPos());
	menu->deleteLater();
}

PLSRtmpChannelView::SubmitResult PLSRtmpChannelView::submit(const CustomRtmpCheckResult &validation)
{
	if (m_owner != ViewOwner::Dialog)
		return SubmitResult::KeepOpen;
	if (!validation.success)
		return SubmitResult::KeepOpen;
	if (checkIsModified()) {
		return SubmitResult::Accepted;
	}
	return SubmitResult::Rejected;
}

void PLSRtmpChannelView::on_PasswordVisible_toggled(bool isCheck)
{
	ui->UserPasswordEdit->setEchoMode(isCheck ? QLineEdit::Password : QLineEdit::Normal);
}

void PLSRtmpChannelView::on_RTMPUrlEdit_textChanged(const QString &rtmpUrl)
{
	if (m_type == SRT || m_type == RIST) {
		return;
	}

	if (ui->PlatformCombbox->currentIndex() == 0) {
		QSignalBlocker bloker(ui->PlatformCombbox);
		ui->PlatformCombbox->setCurrentIndex(ui->PlatformCombbox->findData(QStringLiteral("Custom RTMP")));
	}

	const auto platformName = guessPlatformFromRTMP(rtmpUrl.trimmed());
	if (!platformName.isEmpty()) {
		const auto index = ui->PlatformCombbox->findData(platformName);
		if (index >= 0) {
			QSignalBlocker bloker(ui->PlatformCombbox);
			ui->PlatformCombbox->setCurrentIndex(index);
			UpdateServerList(platformName);
			m_type = OTHER;
			IsHideSomeFrame(false);
			setServerUI(platformName);
		}
	} else {
		QSignalBlocker bloker(ui->PlatformCombbox);
		int index = 0;
		if (isUrlRight("^srt?://\\w+", rtmpUrl.trimmed())) {
			index = ui->PlatformCombbox->findData(QStringLiteral("Custom SRT"));
			m_type = SRT;
			IsHideSomeFrame(true);
		} else if (isUrlRight("^rist?://\\w+", rtmpUrl.trimmed())) {
			index = ui->PlatformCombbox->findData(QStringLiteral("Custom RIST"));
			m_type = RIST;
			IsHideSomeFrame(true);
		} else {
			index = ui->PlatformCombbox->findData(QStringLiteral("Custom RTMP"));
			m_type = RTMP;
			IsHideSomeFrame(false);
		}
		ui->PlatformCombbox->setCurrentIndex(index);
	}
	if (ui->NameEdit->text().isEmpty() || !ui->NameEdit->isModified()) {
		QSignalBlocker bloker(ui->NameEdit);
		ui->NameEdit->setText(platformName.isEmpty() ? ui->PlatformCombbox->currentText() : platformName);
		ui->NameEdit->setModified(false);
	}
}

void PLSRtmpChannelView::on_PlatformCombbox_currentTextChanged(const QString &showText)
{
	const auto platformName = ui->PlatformCombbox->currentData().toString();
	UpdateServerList(platformName);
	PLS_INFO("PLSRtmpChannelView", "PlatformCombbox clicked to: %s", showText.toUtf8().constData());
	if (platformName == rt::CUSTOM_RTMP || platformName == rt::CUSTOM_SRT || platformName == rt::CUSTOM_RIST || ui->PlatformCombbox->currentIndex() == 0) {

		ui->RTMPUrlEdit->setEnabled(true);

		QSignalBlocker block(ui->RTMPUrlEdit);
		ui->RTMPUrlEdit->clear();
		ui->StreamKeyEdit->clear();

		bool bmodify = ui->NameEdit->isModified();
		QSignalBlocker blockName(ui->NameEdit);
		if (platformName == rt::CUSTOM_RTMP) {
			if (!bmodify) {
				ui->NameEdit->setText(rt::CUSTOM_RTMP);
			}
			m_type = RTMP;
			IsHideSomeFrame(false);
		} else if (platformName == rt::CUSTOM_SRT) {
			if (!bmodify) {
				ui->NameEdit->setText(rt::CUSTOM_SRT);
			}
			m_type = SRT;
			IsHideSomeFrame(true);
		} else if (platformName == rt::CUSTOM_RIST) {
			if (!bmodify) {
				ui->NameEdit->setText(rt::CUSTOM_RIST);
			}
			m_type = RIST;
			IsHideSomeFrame(true);
		} else {
			m_type = OTHER;
			ui->NameEdit->clear();
			IsHideSomeFrame(false);
		}
		ui->ServerFrame->hide();
		ui->ServerComboBox->hide();
		return;
	}
	m_type = OTHER;
	IsHideSomeFrame(false);
	ui->RTMPUrlEdit->setEnabled(false);
	if (ui->NameEdit->text().isEmpty() || !ui->NameEdit->isModified()) {
		QSignalBlocker block(ui->NameEdit);
		ui->NameEdit->setText(showText);
		ui->NameEdit->setModified(false);
	}

	auto retIte = mRtmps.cend();
	for (auto it = mRtmps.cbegin(); it != mRtmps.cend(); ++it) {
		if (it.key().compare(platformName, Qt::CaseInsensitive) == 0) {
			retIte = it;
			break;
		}
	}
	if (retIte != mRtmps.cend()) {
		QSignalBlocker block(ui->RTMPUrlEdit);
		ui->RTMPUrlEdit->setText(retIte.value());
		ui->RTMPUrlEdit->setModified(false);
	}
	auto bTwitchChannel = platformName.compare(QStringLiteral("Twitch"), Qt::CaseInsensitive) == 0;
	auto bYoutubeChannel = platformName.compare(QStringLiteral("YouTube"), Qt::CaseInsensitive) == 0;
	if (bTwitchChannel || bYoutubeChannel) {
		ui->ServerFrame->show();
		ui->ServerComboBox->show();
		if ((bTwitchChannel && CustomRtmpServerUtils::g_isUsingTwitchIngestServers) || bYoutubeChannel) {
			QSignalBlocker block(ui->RTMPUrlEdit);
			ui->RTMPUrlEdit->setText(ui->ServerComboBox->currentData().toString());
			ui->RTMPUrlEdit->setModified(false);
		}
	} else {
		ui->ServerFrame->hide();
		ui->ServerComboBox->hide();
	}
}

void PLSRtmpChannelView::on_ServerComboBox_currentTextChanged(const QString &text)
{
	const auto platformName = ui->PlatformCombbox->currentData().toString();
	auto bTwitchChannel = platformName.compare(QStringLiteral("Twitch"), Qt::CaseInsensitive) == 0;
	const auto bYoutubeChannel = platformName.compare(QStringLiteral("YouTube"), Qt::CaseInsensitive) == 0;
	if (!bTwitchChannel && !bYoutubeChannel) {
		PLS_INFO("PLSRtmpChannelView", "current platform name is %s", platformName.toUtf8().constData());
		return;
	}
	ui->RTMPUrlEdit->setEnabled(false);
	auto url = ui->ServerComboBox->currentData().toString();
	if (!url.isEmpty()) {
		QSignalBlocker block(ui->RTMPUrlEdit);
		if (bTwitchChannel && url == "auto" && !CustomRtmpServerUtils::g_isUsingTwitchIngestServers) {
			url = mRtmps.value(rt::TWITCH);
		}
		ui->RTMPUrlEdit->setText(url);
		ui->RTMPUrlEdit->setModified(false);
	}
}

void PLSRtmpChannelView::on_OpenLink_clicked() const
{
	const QUrl guide(QStringLiteral("https://guide.prismlive.com/desktop/guides/streaming/rtmp-streaming/how-to-check-the-stream-key-of-an-rtmp-server"));
	if (!QDesktopServices::openUrl(guide)) {
		PLS_ERROR("PLSRtmpChannelView", "Could not open the stream key guide");
	}
}

void PLSRtmpChannelView::on_onlyPasteKey_toggled(bool checked)
{
	if (config_t *globalConfig = obs_frontend_get_global_config()) {
		config_set_bool(globalConfig, "RTMPChannel", "OnlyPasteKey", checked);
		config_save_safe(globalConfig, "tmp", nullptr);
	}
	PLS_INFO("PLSRtmpChannelView", "onlyPasteKey setting saved: %s", checked ? "true" : "false");
}

void PLSRtmpChannelView::handlePasteOperation()
{
	auto key = QApplication::clipboard()->text().trimmed();
	if (key.isEmpty()) {
		PLS_WARN("PLSRtmpChannelView", "user clipboard is empty");
		return;
	}
	if ((isUrlRight("^srt?://\\w+", key) || isUrlRight("^rist?://\\w+", key) || isUrlRight("^rtmp[s]?://\\w+", key))) {
		int pos = key.lastIndexOf('/');
		if (pos >= 0 && pos + 1 < key.size()) {
			key = key.mid(pos + 1);
		}
	}
	ui->StreamKeyEdit->setText(key);
	ui->StreamKeyEdit->setFocus();
}

void PLSRtmpChannelView::languageChange()
{
	PLSLiveInfo::setRequiredLabelText(ui->PlatformLabel, customRtmpTr("setting.channel.rtmp.url"));
	PLSLiveInfo::setRequiredLabelText(ui->ServerLabel, customRtmpTr("Basic.AutoConfig.StreamPage.Server"));
	PLSLiveInfo::setRequiredLabelText(ui->NameLabel, customRtmpTr("setting.channel.rtmp.name"));
	ui->UserIDLabel->setText(customRtmpTr("setting.channel.rtmp.id"));
	ui->UserPasswordLabel->setText(customRtmpTr("password"));
	ui->OpenLink->setText(customRtmpTr("Channels.Open"));
	ui->onlyPasteKey->setText(customRtmpTr("setting.channel.rtmp.only.paste.key"));
	ui->pasteKeyLabel->setText(customRtmpTr("setting.channel.rtmp.paste.key.explain"));
	ui->UserIDEdit->setPlaceholderText(customRtmpTr("Channels.Optional"));
	ui->UserPasswordEdit->setPlaceholderText(customRtmpTr("Channels.Optional"));
}

void PLSRtmpChannelView::initCommbox()
{
	QStringList rtmpNames;
	const auto selectText = customRtmpTr("Channels.select");
	rtmpNames += selectText;
	rtmpNames << mPlatforms << customRtmpTr("Channels.UserInputRTMP") << customRtmpTr("Channels.UserInputSRT") << customRtmpTr("Channels.UserInputRIST");
	for (const auto &name : rtmpNames) {
		QString platformName;
		if (name == customRtmpTr("Channels.UserInputRTMP")) {
			platformName = rt::CUSTOM_RTMP;
		} else if (name == customRtmpTr("Channels.UserInputSRT")) {
			platformName = rt::CUSTOM_SRT;
		} else if (name == customRtmpTr("Channels.UserInputRIST")) {
			platformName = rt::CUSTOM_RIST;
		} else if (name != selectText) {
			platformName = name;
		}
		ui->PlatformCombbox->addItem(name, platformName);
	}

	auto view = dynamic_cast<QListView *>(ui->PlatformCombbox->view());
	view->setRowHidden(0, true);
	ui->PlatformCombbox->setMaxVisibleItems(6);
	ui->PlatformCombbox->update();
}

CustomRtmpCheckResult PLSRtmpChannelView::validateSubmission()
{
	ValidateNameEdit();
	const bool streamKeyOptional = m_type == SRT || m_type == RIST;
	const bool hasMissingRequiredField = ui->NameEdit->text().trimmed().isEmpty() || ui->RTMPUrlEdit->text().trimmed().isEmpty() ||
					     (!streamKeyOptional && ui->StreamKeyEdit->text().trimmed().isEmpty());
	if (hasMissingRequiredField)
		return {false, false, customRtmpTr("setting.channel.rtmp.required.error")};
	const auto regular = m_type == SRT ? "^srt?://\\w+" : m_type == RIST ? "^rist?://\\w+" : "^rtmp[s]?://\\w+";
	if (!isUrlRight(regular, ui->RTMPUrlEdit->text().trimmed()))
		return {false, false, customRtmpTr("setting.channel.rtmp.url.error")};

	return {true, false, {}};
}

CustomRtmpCheckResult PLSRtmpChannelView::validateName()
{
	if (m_nameValidator) {
		QString errorText;
		if (!m_nameValidator(ui->NameEdit->text(), &errorText)) {
			return {false, false, errorText.isEmpty() ? customRtmpTr("setting.channel.rtmp.existname") : errorText};
		}
	}
	return {true, false, {}};
}

CustomRtmpCheckResult PLSRtmpChannelView::validateStreamKey()
{
	if (m_type != SRT && m_type != RIST && isUrlRight("^http[s]?://\\w+", ui->StreamKeyEdit->text()))
		return {false, false, customRtmpTr("setting.channel.rtmp.streamkey.error")};
	return {true, false, {}};
}

void PLSRtmpChannelView::ValidateNameEdit()
{
	static QRegularExpression regx("[\\r\\n]");
	auto txt = ui->NameEdit->text();
	if (txt.contains(regx)) {
		txt.remove(regx);
		QSignalBlocker bloker(ui->NameEdit);
		auto cursor = ui->NameEdit->cursorPosition();
		ui->NameEdit->setText(txt);
		ui->NameEdit->setCursorPosition(cursor);
	}
}

void PLSRtmpChannelView::IsHideSomeFrame(bool bShow)
{
	if ((m_type == SRT || m_type == RIST) && bShow) {
		ui->EditAreaFrame->show();
		ui->StreamKeyLabel->setText(customRtmpTr("setting.channel.rtmp.streamkey"));
		ui->OpenLink->hide();
	} else if (m_type == OTHER && !bShow) {
		ui->EditAreaFrame->hide();
		PLSLiveInfo::setRequiredLabelText(ui->StreamKeyLabel, customRtmpTr("setting.channel.rtmp.streamkey"));
		ui->OpenLink->show();
	} else {
		ui->EditAreaFrame->show();
		PLSLiveInfo::setRequiredLabelText(ui->StreamKeyLabel, customRtmpTr("setting.channel.rtmp.streamkey"));
		ui->OpenLink->show();
	}
}

bool PLSRtmpChannelView::checkIsModified() const
{
	if (!isEdit)
		return true;
	return data() != mOldData;
}

void PLSRtmpChannelView::updateRtmpInfos()
{
	mRtmps.clear();
	mPlatforms.clear();
	for (const auto &preset : CustomRtmpServerUtils::rtmpPresets()) {
		mRtmps.insert(preset.first, preset.second);
		mPlatforms.append(preset.first);
	}
}

QString PLSRtmpChannelView::guessPlatformFromRTMP(const QString &rtmpUrl) const
{
	for (auto it = mRtmps.cbegin(); it != mRtmps.cend(); ++it) {
		if (rtmpUrl.compare(it.value(), Qt::CaseInsensitive) == 0)
			return it.key();
	}

	for (const auto &server : CustomRtmpServerUtils::twitchIngestServers()) {
		if (rtmpUrl.contains(server.second))
			return rt::TWITCH;
	}

	for (const auto &server : CustomRtmpServerUtils::obsServiceServers(QStringLiteral("Twitch"))) {
		if (rtmpUrl.contains(server.second))
			return rt::TWITCH;
	}

	for (const auto &server : CustomRtmpServerUtils::obsServiceServers(QStringLiteral("YouTube - RTMPS"))) {
		if (rtmpUrl.contains(server.second))
			return rt::YOUTUBE;
	}

	return {};
}

bool PLSRtmpChannelView::isUrlRight(const QString &regular, const QString &url) const
{
	QRegularExpression reg(regular);
	reg.setPatternOptions(QRegularExpression::CaseInsensitiveOption);
	auto matchRe = reg.match(url);
	return matchRe.hasMatch();
}

void PLSRtmpChannelView::UpdateServerList(const QString &platformName)
{
	auto bTwitchChannel = platformName.compare(QStringLiteral("Twitch"), Qt::CaseInsensitive) == 0;
	auto bYouTubeChannel = platformName.compare(QStringLiteral("YouTube"), Qt::CaseInsensitive) == 0;
	if (!bTwitchChannel && !bYouTubeChannel) {
		return;
	}
	QList<QPair<QString, QString>> tmpServer;
	QSignalBlocker block(ui->ServerComboBox);
	ui->ServerComboBox->clear();
	if (bTwitchChannel) {
		const auto presetUrl = mRtmps.value(rt::TWITCH);
		if (mTwitchServer.isEmpty() && !presetUrl.isEmpty())
			ui->ServerComboBox->addItem(presetUrl, presetUrl);
		tmpServer = mTwitchServer;
	} else if (bYouTubeChannel) {
		tmpServer = mYoutubeRtmpServer;
	}
	for (auto pair : tmpServer) {
		ui->ServerComboBox->addItem(pair.first, pair.second);
	}
}

void PLSRtmpChannelView::setServerUI(const QString &platformName)
{
	auto bTwitchChannel = platformName.compare(QStringLiteral("Twitch"), Qt::CaseInsensitive) == 0;
	if (bTwitchChannel || platformName.compare(QStringLiteral("YouTube"), Qt::CaseInsensitive) == 0) {
		auto text = ui->RTMPUrlEdit->text();
		int index = ui->ServerComboBox->findData(text);
		if (bTwitchChannel) {
			bool bServerAuto = mOldData.isTwitchRtmpServerAuto;
			const bool hasAuto = ui->ServerComboBox->itemText(0) == customRtmpTr("setting.output.server.auto");
			if (index == 0 && hasAuto && !bServerAuto && ui->ServerComboBox->count() > 1 && ui->ServerComboBox->itemData(1).toString() == text)
				index = 1;
			else if (index < 0 && isEdit && !text.isEmpty() && !(hasAuto && bServerAuto)) {
				QSignalBlocker block(ui->ServerComboBox);
				ui->ServerComboBox->addItem(text, text);
				index = ui->ServerComboBox->count() - 1;
			} else if (index < 0)
				index = 0;
		}
		QSignalBlocker block(ui->ServerComboBox);
		ui->ServerComboBox->setCurrentIndex(index);
		ui->ServerFrame->show();
		ui->ServerComboBox->show();
	} else {
		ui->ServerFrame->hide();
		ui->ServerComboBox->hide();
	}
}
