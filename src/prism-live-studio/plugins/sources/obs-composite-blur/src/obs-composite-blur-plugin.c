// Derived from https://github.com/FiniteSingularity/obs-composite-blur, Copyright (C) FiniteSingularity, GPL-2.0

#include <obs-module.h>

#include "version.h"
#include "mask-image-loader.h"

extern struct obs_source_info obs_composite_blur;
void composite_blur_install_properties_event_filter(void);
void composite_blur_remove_properties_event_filter(void);

OBS_DECLARE_MODULE();

OBS_MODULE_USE_DEFAULT_LOCALE("obs-composite-blur", "en-US");

OBS_MODULE_AUTHOR("FiniteSingularity");

bool obs_module_load(void)
{
	blog(LOG_INFO, "[Composite Blur] loaded version %s", PROJECT_VERSION);
	obs_register_source(&obs_composite_blur);
	composite_blur_install_properties_event_filter();

	return true;
}

void obs_module_unload(void)
{
	blur_mask_loader_shutdown();
	composite_blur_remove_properties_event_filter();
}
