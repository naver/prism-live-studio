/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <obs-module.h>
#include "sticker-sidebar.h"
#include <PluginCSS.h>
#include <graphics/image-file.h>
#include <graphics/vec4.h>
#include <util/platform.h>

#include <QCache>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QThreadPool>
#include <QUrl>
#include <QStringList>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
}

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <sys/stat.h>
#include <utility>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-sticker", "en-US")

const char *obs_module_name(void)
{
	return "prism-sticker";
}

namespace {
#include "sticker-rules.h"

bool isLandscapeCanvas()
{
	obs_video_info ovi = {};
	return !obs_get_video_info(&ovi) || !ovi.base_width || !ovi.base_height || ovi.base_width >= ovi.base_height;
}

#include "prism-sticker-data.cpp"
#include "prism-sticker-source.cpp"
} // namespace

bool obs_module_load(void)
{
	pls_init_css();
	prismMediaScanPool.setMaxThreadCount(2);

	obs_source_info info = {};
	info.id = kPrismStickerSourceId;
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO;
	if (!registerStickerTools(kPrismStickerSourceId, kLegacyPrismStickerSourceId))
		info.output_flags |= OBS_SOURCE_CAP_DISABLED;
	info.get_name = sourceName;
	info.create = sourceCreate;
	info.destroy = sourceDestroy;
	info.update = sourceUpdate;
	info.load = sourceLoad;
	info.save = sourceSave;
	info.get_defaults = sourceDefaults;
	info.get_properties = sourceProperties;
	info.show = sourceShow;
	info.hide = sourceHide;
	info.get_width = sourceWidth;
	info.get_height = sourceHeight;
	info.video_render = sourceRender;
	info.video_tick = sourceTick;
	info.activate = sourceActivate;
	info.deactivate = sourceDeactivate;
	info.get_dark_icon = [](void *) -> const char * { return obs_module_file("resources/images/Dark/sticker/ic_sticker_off_over.svg"); };
	info.get_light_icon = [](void *) -> const char * { return obs_module_file("resources/images/Dark/sticker/ic_sticker_off_click.svg"); };
	info.icon_type = OBS_ICON_TYPE_CUSTOM;
	obs_register_source(&info);

	obs_source_info legacy = info;
	legacy.id = kLegacyPrismStickerSourceId;
	legacy.output_flags |= OBS_SOURCE_CAP_DISABLED;
	obs_register_source(&legacy);

	return true;
}

void obs_module_unload(void)
{
	unregisterStickerTools();
	imageReloadPool.waitForDone();
	prismMediaScanPool.waitForDone();
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return obs_module_text("Sticker.SourceName");
}
