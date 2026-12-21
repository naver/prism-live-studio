/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSVideoConfig.h"

#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <limits>

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>

#include <liblog.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>

#include "CommonCSS.h"
#include "libprism.h"

namespace {
constexpr char MODULE_NAME[] = "libprism.videoInfo";

config_t *profileConfig()
{
	return obs_frontend_get_profile_config();
}

struct FpsRational {
	uint64_t numerator = 0;
	uint64_t denominator = 1;
};

// Parse common FPS string to an exact rational, matching the OBS Profile
// FPSCommon vocabulary used by pls_get_fps_exact(). Returns false on unknown input.
bool commonFps(const char *value, uint64_t &numerator, uint64_t &denominator)
{
	if (!value)
		return false;

	// Exact matches for all known OBS FPSCommon labels (must stay in sync
	// with the exact rational pairs used by pls_get_fps_exact()).
	if (std::strcmp(value, "10") == 0) {
		numerator = 10;
		denominator = 1;
		return true;
	}
	if (std::strcmp(value, "20") == 0) {
		numerator = 20;
		denominator = 1;
		return true;
	}
	if (std::strcmp(value, "24 NTSC") == 0) {
		numerator = 24000;
		denominator = 1001;
		return true;
	}
	if (std::strcmp(value, "25 PAL") == 0) {
		numerator = 25;
		denominator = 1;
		return true;
	}
	if (std::strcmp(value, "29.97") == 0) {
		numerator = 30000;
		denominator = 1001;
		return true;
	}
	if (std::strcmp(value, "48") == 0) {
		numerator = 48;
		denominator = 1;
		return true;
	}
	if (std::strcmp(value, "50 PAL") == 0) {
		numerator = 50;
		denominator = 1;
		return true;
	}
	if (std::strcmp(value, "59.94") == 0) {
		numerator = 60000;
		denominator = 1001;
		return true;
	}
	if (std::strcmp(value, "60") == 0) {
		numerator = 60;
		denominator = 1;
		return true;
	}

	// Generic fallback: parse as a plain number (e.g. "15", "23.976").
	char *end = nullptr;
	const double parsed = std::strtod(value, &end);
	if (end == value || parsed <= 0.0)
		return false;

	numerator = static_cast<uint64_t>(parsed * 1000.0 + 0.5);
	denominator = 1000;
	return numerator != 0;
}

FpsRational readFpsRational(config_t *config)
{
	FpsRational result;
	if (!config)
		return result;

	const uint64_t fpsType = config_get_uint(config, "Video", "FPSType");
	if (fpsType == 1) {
		result.numerator = config_get_uint(config, "Video", "FPSInt");
		result.denominator = 1;
	} else if (fpsType == 2) {
		result.numerator = config_get_uint(config, "Video", "FPSNum");
		result.denominator = config_get_uint(config, "Video", "FPSDen");
	} else {
		if (!commonFps(config_get_string(config, "Video", "FPSCommon"), result.numerator, result.denominator)) {
			// Fallback to 30 fps when FPSCommon label is unrecognised,
			// matching the original configuredFps() behaviour.
			result.numerator = 30;
			result.denominator = 1;
		}
	}

	if (result.numerator == 0 || result.denominator == 0) {
		result.numerator = 0;
		result.denominator = 1;
	}
	return result;
}
} // namespace

QSize pls_get_output_resolution()
{
	config_t *config = profileConfig();
	if (!config) {
		PLS_WARN(MODULE_NAME, "failed to get OBS Profile configuration for output resolution");
		return {};
	}

	const uint64_t width = config_get_uint(config, "Video", "OutputCX");
	const uint64_t height = config_get_uint(config, "Video", "OutputCY");
	if (width == 0 || height == 0) {
		PLS_WARN(MODULE_NAME, "invalid output resolution in OBS Profile configuration: %llu x %llu", width, height);
		return {};
	}

	return {static_cast<int>(width), static_cast<int>(height)};
}

QSize pls_get_streaming_output_resolution()
{
	const QSize outputResolution = pls_get_output_resolution();
	if (!outputResolution.isValid())
		return outputResolution;

	config_t *config = profileConfig();
	if (!config)
		return outputResolution;
	const char *mode = config_get_string(config, "Output", "Mode");
	if (!mode || QString::fromUtf8(mode).compare(QStringLiteral("Advanced"), Qt::CaseInsensitive) != 0 || config_get_int(config, "AdvOut", "RescaleFilter") == OBS_SCALE_DISABLE)
		return outputResolution;

	const char *rescaleRes = config_get_string(config, "AdvOut", "RescaleRes");
	unsigned int width = 0;
	unsigned int height = 0;
	if (!rescaleRes || std::sscanf(rescaleRes, "%ux%u", &width, &height) != 2 || width > static_cast<unsigned int>(std::numeric_limits<int>::max()) ||
	    height > static_cast<unsigned int>(std::numeric_limits<int>::max())) {
		PLS_WARN(MODULE_NAME, "invalid Advanced Output streaming rescale resolution; using Profile output resolution");
		return outputResolution;
	}

	// OBS uses the unscaled output size for each zero-sized axis.
	return {width ? static_cast<int>(width) : outputResolution.width(), height ? static_cast<int>(height) : outputResolution.height()};
}

double pls_get_fps()
{
	config_t *config = profileConfig();
	if (!config) {
		PLS_WARN(MODULE_NAME, "failed to get OBS Profile configuration for FPS");
		return 0.0;
	}

	const auto rational = readFpsRational(config);
	if (rational.numerator == 0) {
		PLS_WARN(MODULE_NAME, "invalid common FPS in OBS Profile configuration");
		return 0.0;
	}

	return static_cast<double>(rational.numerator) / static_cast<double>(rational.denominator);
}

double pls_get_fps_exact(uint64_t &numerator, uint64_t &denominator)
{
	config_t *config = profileConfig();
	if (!config) {
		PLS_WARN(MODULE_NAME, "failed to get OBS Profile configuration for FPS");
		numerator = 0;
		denominator = 1;
		return 0.0;
	}

	const auto rational = readFpsRational(config);
	if (rational.numerator == 0) {
		PLS_WARN(MODULE_NAME, "invalid common FPS in OBS Profile configuration");
		numerator = 0;
		denominator = 1;
		return 0.0;
	}

	numerator = rational.numerator;
	denominator = rational.denominator;
	return static_cast<double>(rational.numerator) / static_cast<double>(rational.denominator);
}

void pls_show_introduce_tip(QWidget *parent, const QString &platform, const QString &tipText, int y)
{
	if (!parent) {
		PLS_INFO(MODULE_NAME, "show introduce tip skipped because parent is null");
		return;
	}

	const auto existingFrames = parent->findChildren<QFrame *>(QStringLiteral("CheckInvalidTipFrame"), Qt::FindDirectChildrenOnly);
	for (auto *existingFrame : existingFrames)
		delete existingFrame;

	auto *frame = new QFrame(parent, Qt::SubWindow);
	frame->setObjectName(QStringLiteral("CheckInvalidTipFrame"));
	pls_use_common_css(frame, QStringLiteral("ResolutionGuideTip"));
	auto *layout = new QHBoxLayout(frame);
	layout->setContentsMargins(0, 0, 0, 0);

	auto *tip = new QLabel(frame);
	tip->setObjectName(QStringLiteral("CheckInvalidTip"));
	tip->setWordWrap(true);
	tip->setText(tipText.arg(platform));
	layout->addWidget(tip);

	auto *button = new QPushButton(frame);
	button->setObjectName(QStringLiteral("CheckInvalidTipCloseBtn"));
	layout->addWidget(button, 0, Qt::AlignTop);

	auto *timer = new QTimer(frame);
	timer->setSingleShot(true);
	const auto removeFrame = [frame, timer]() {
		timer->stop();
		frame->hide();
		frame->deleteLater();
	};
	QObject::connect(button, &QPushButton::clicked, frame, removeFrame);
	QObject::connect(timer, &QTimer::timeout, frame, removeFrame);
	frame->setGeometry(0, y, parent->width(), 61);
	frame->show();
	timer->start(5000);
}
