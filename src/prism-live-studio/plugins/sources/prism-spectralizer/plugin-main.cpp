/*************************************************************************
 * This file is part of spectralizer
 * github.con/univrsal/spectralizer
 * Copyright 2020 univrsal <universailp@web.de>.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 2 of the License.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *************************************************************************/

#include <obs-module.h>

#include "PluginAPI.h"
#include "PluginCSS.h"
#include "av-shell.hpp"

#include <sp-source-model.hpp>

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-spectralizer", "en-US")

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Spectrum visualizer";
}

const char *obs_module_name(void)
{
	return "prism-spectralizer";
}

void register_audio_visualizer_source();
void register_audio_visualizer_properties_factory();

bool obs_module_load()
{
	pls_init_css();
	register_audio_visualizer_source();
	register_audio_visualizer_properties_factory();
	av_shell::registerShellEntries();
	// Center (and shrink-to-fit) the source on the base canvas when it is added through OBS's native
	// Add Source flow — the shared placement behavior used by prism-chat/timer/text-template.
	sp_source_model::registerAddSourceHandler("prism_audio_visualizer_source", sp_source_model::centerAndFit);
	return true;
}

void obs_module_unload()
{
	sp_source_model::unregisterAddSourceHandler("prism_audio_visualizer_source");
	av_shell::unregisterShellEntries();
}
