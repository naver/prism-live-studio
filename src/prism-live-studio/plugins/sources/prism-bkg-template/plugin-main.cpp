/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "bkg-source.hpp"
#include "bkg-shell.hpp"
#include "properties/bkg-picker.hpp"
#include "properties/bkg-properties-dialog.hpp"

#include <obs-module.h>

#include "PluginAPI.h"
#include "PluginCSS.h"

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-bkg-template", "en-US")

const char *obs_module_name(void)
{
	return "prism-bkg-template";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM background template source";
}

bool obs_module_load(void)
{
	pls_init_css();
	register_background_template_source();
	register_background_template_properties_factory();
	bkg_shell::registerShellEntries();
	return true;
}

void obs_module_unload(void)
{
	// Import decode threads run this DLL's own code (decodeImportBatch/media-info); wait
	// for any still in flight before the DLL is unmapped, or they crash on unloaded code.
	bkg_picker_join_import_threads();
	bkg_source_stop_metadata_tasks();
	bkg_shell::unregisterShellEntries();
}
