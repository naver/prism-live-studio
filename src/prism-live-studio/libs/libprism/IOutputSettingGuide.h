/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef IOUTPUTSETTINGGUIDE_H
#define IOUTPUTSETTINGGUIDE_H

#include "IInterface.h"

#include <QList>
#include <QString>

#include <memory>

class QWidget;

namespace pls {
struct OutputSettingResolution {
	int width = 1280;
	int height = 720;
	int fps = 30;
	int bitrate = 0;
	int keyframeInterval = -1;
};

struct IOutputSettingGuide;
using IOutputSettingGuidePtr = std::shared_ptr<IOutputSettingGuide>;
using IOutputSettingGuides = QList<IOutputSettingGuidePtr>;

struct IOutputSettingGuide : public IInterface {
	ENABLE_SHARED_FROM_THIS(IOutputSettingGuide)

	~IOutputSettingGuide() override = default;

	IID iid() const override { return IID::OutputSettingGuide; }

	virtual bool setResolution(int width, int height, int fps, bool changeCanvas = true) = 0;
	virtual bool setResolutionKeepFPS(int width, int height, bool changeCanvas = true) = 0;
	virtual void showAlertOnSetResolutionFailed(QWidget *parent = nullptr) = 0;
	virtual void setVisibleOfGuide(QWidget *parent) = 0;
	virtual bool setUsingPlatformPreferResolution(const QString &platform) = 0;
	virtual OutputSettingResolution getPreferResolutionOfPlatform(const QString &platform) = 0;
};
}

#endif // IOUTPUTSETTINGGUIDE_H
