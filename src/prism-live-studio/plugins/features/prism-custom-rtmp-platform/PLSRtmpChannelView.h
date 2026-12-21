/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef RTMPCHANNELVIEW_HPP
#define RTMPCHANNELVIEW_HPP

#include "CustomRtmpPlatform.h"
#include "CustomRtmpData.h"

#include <functional>
#include <QWidget>
namespace Ui {
class RtmpChannelView;
}

class PLSLoginInfo;

class PLSRtmpChannelView : public QWidget {
	Q_OBJECT

public:
	enum class SubmitResult { Accepted, Rejected, KeepOpen };
	enum class ViewOwner { Dialog, LiveInfo };

	explicit PLSRtmpChannelView(CustomRtmpDialogMode mode, ViewOwner owner, const CustomRtmpChannelData &initialData = {}, const QString &presetName = {}, QWidget *parent = nullptr);
	~PLSRtmpChannelView() override;
	void initUi();
	CustomRtmpChannelData data() const;
	void syncOnlyPasteKeySetting();
	CustomRtmpCheckResult validateSubmission();
	CustomRtmpCheckResult validateName();
	CustomRtmpCheckResult validateStreamKey();
	SubmitResult submit(const CustomRtmpCheckResult &validation);
	void loadFromData(const CustomRtmpChannelData &oldData);
	void setNameValidator(std::function<bool(const QString &name, QString *errorText)> validator);

	void setPlatformCombboxIndex(const QString &platformName);

	enum CustomChannelType { RTMP = 0, SRT = 1, RIST = 2, OTHER = 3 };

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
	void on_PasswordVisible_toggled(bool);

	void on_RTMPUrlEdit_textChanged(const QString &);

	void on_PlatformCombbox_currentTextChanged(const QString &showText);

	void on_ServerComboBox_currentTextChanged(const QString &text);

	void on_OpenLink_clicked() const;

	void on_onlyPasteKey_toggled(bool checked);

private:
	void languageChange();
	void initCommbox();
	bool checkIsModified() const;
	void updateRtmpInfos();
	bool isUrlRight(const QString &regular, const QString &url) const;
	QString guessPlatformFromRTMP(const QString &rtmpUrl) const;

	void updatePlatform(const CustomRtmpChannelData &oldData);

	void ValidateNameEdit();
	void IsHideSomeFrame(bool bShow);

	void UpdateServerList(const QString &platformName);

	void setServerUI(const QString &platformName);

	void handleContextMenu(QContextMenuEvent *event);
	void handlePasteOperation();
	//private:
	Ui::RtmpChannelView *ui;
	CustomRtmpDialogMode m_mode = CustomRtmpDialogMode::Add;
	ViewOwner m_owner = ViewOwner::Dialog;
	CustomRtmpChannelData mOldData;
	std::function<bool(const QString &name, QString *errorText)> m_nameValidator;
	bool isEdit = false;
	QMap<QString, QString> mRtmps;
	QStringList mPlatforms;
	CustomChannelType m_type = RTMP;
	QList<QPair<QString, QString>> mYoutubeRtmpServer;
	QList<QPair<QString, QString>> mTwitchServer;
};

#endif // RTMPCHANNELVIEW_HPP
