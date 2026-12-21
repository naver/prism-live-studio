/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSOutputSettingGuideInterface.h"

#include "PLSResolutionGuidePage.h"

namespace {
class PLSOutputSettingGuideInterface final : public pls::IOutputSettingGuide {
public:
	bool setResolution(int width, int height, int fps, bool changeCanvas = true) override
	{
		return PLSResolutionGuidePage::setResolution(width, height, fps, changeCanvas);
	}

	bool setResolutionKeepFPS(int width, int height, bool changeCanvas = true) override
	{
		return PLSResolutionGuidePage::setResolutionKeepFPS(width, height, changeCanvas);
	}

	void showAlertOnSetResolutionFailed(QWidget *parent = nullptr) override { PLSResolutionGuidePage::showAlertOnSetResolutionFailed(parent); }

	void setVisibleOfGuide(QWidget *parent) override
	{
		PLSResolutionGuidePage::setVisibleOfGuide(parent);
	}

	bool setUsingPlatformPreferResolution(const QString &platform) override { return PLSResolutionGuidePage::setUsingPlatformPreferResolution(platform); }

	pls::OutputSettingResolution getPreferResolutionOfPlatform(const QString &platform) override
	{
		const auto resolution = PLSResolutionGuidePage::getPreferResolutionOfPlatform(platform);
		if (resolution.width <= 0 || resolution.height <= 0 || resolution.fps <= 0)
			return {};
		return resolution;
	}
};
}

std::shared_ptr<pls::IOutputSettingGuide> createOutputSettingGuideInterface()
{
	return std::make_shared<PLSOutputSettingGuideInterface>();
}
