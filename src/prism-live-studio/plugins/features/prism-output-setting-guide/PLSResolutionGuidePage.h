/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSRESOLUTIONGUIDEPAGE_H
#define PLSRESOLUTIONGUIDEPAGE_H

#include <QDialog>
#include <QFlags>
#include <QList>
#include <QPointer>
#include <QString>
#include <QVariantList>

#include <memory>

#include <IOutputSettingGuide.h>

class QEvent;
class QShowEvent;
class QTabWidget;
class QTableWidget;
class QLabel;
class QPushButton;
class PLSTextLoadingView;
class PLSResolutionGuideItem;

namespace Ui {
class PLSResolutionGuidePage;
}

using Resolution = pls::OutputSettingResolution;

class PLSResolutionGuidePage : public QDialog {
	Q_OBJECT

public:
	explicit PLSResolutionGuidePage(QWidget *parent = nullptr);
	~PLSResolutionGuidePage() override;

	static bool setResolution(int width, int height, int fps, bool toChangeCanvas = true);
	static bool setResolutionKeepFPS(int width, int height, bool toChangeCanvas = true);
	static void showAlertOnSetResolutionFailed(QWidget *parent = nullptr);

	static void setVisibleOfGuide(QWidget *parent);
	static bool setUsingPlatformPreferResolution(const QString &platform);
	static Resolution getPreferResolutionOfPlatform(const QString &platform);

protected:
	void showEvent(QShowEvent *event) override;
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	void initialize();
	void buildUi();
	void updateUiText();
	void createResolutionItems();
	void createResolutionItemsChunk();
	void onCreateResolutionItemsFinished();
	void updateRecommendedOutputColumnWidth();
	static const QVariantList &getResolutionsList();
	void showPageTextLoading();
	void hidePageTextLoading();
	static QString cannotChangeTipText();
	enum OutputState { NoState = 0x0, OutputIsOff = 0x1, StreamIsOn = 0x2, RecordIsOn = 0x4, ReplayBufferIsOn = 0x8, VirtualCamIsOn = 0x10, OutputError = 0x20, OtherPluginOutputIsOn = 0x40 };
	Q_DECLARE_FLAGS(OutputStates, OutputState)
	static OutputStates getCurrentOutputState();
	static Resolution parserStringOfResolution(const QString &resolution);
	static bool setResolution(const Resolution &resolution, bool toChangeCanvas = true);
	static bool setVideoBitrateAndKeyFrameInterval(int bitrate, int keyframeInterval);
	std::unique_ptr<Ui::PLSResolutionGuidePage> ui;
	QList<PLSResolutionGuideItem *> m_commonItems;
	QPointer<PLSTextLoadingView> m_pageTextLoading;
	bool m_resolutionItemsCreated = false;
	int m_createResolutionItemIndex = 0;
};

#endif // PLSRESOLUTIONGUIDEPAGE_H
