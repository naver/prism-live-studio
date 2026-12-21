/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*************************************************************************
 * prism-spectralizer — SideBar entry registration.
 * The audio visualizer source itself is upstream GPL (see av-source.*); this
 * file is PRISM-new glue wiring the source into the PRISM SideBar, mirroring
 * prism-text-template-source's tt-shell.
 *************************************************************************/

#include "av-shell.hpp"

#include <obs-module.h>

#include <memory>

#include <QString>

#include "pls-source.h"
#include <libprism.h>
#include "ISideBar.h"
#include "InstanceManager.h"
#include "source-property-dialog.hpp"

namespace {

const char *const kSourceId = "prism_audio_visualizer_source";

// Mirrors text-template's TextTemplateSideBarButton: designer-provided per-state SVGs wired
// through a QSS styleSheet using the module search prefix registered by pls_init_css().
class AudioVisualizerSideBarButton : public pls::ISideBarToolButton {
public:
	pls::SideBarButtonPosition position() const override { return pls::SideBarButtonPosition::Top; }
	pls::SideBarButtonIndex index() const override { return pls::SideBarButtonIndex::AudioVisualizer; }
	QString name() const override { return QStringLiteral("Audio Visualizer"); }
	QString objectName() const override { return QStringLiteral("audioVisualizerSideBarBtn"); }

	QString styleSheet() const override
	{
		return pls_side_bar_button_style_sheet(QStringLiteral("prism-spectralizer"), QStringLiteral("audio-visualizer/ic_spectralizer_off_normal.svg"),
								      QStringLiteral("audio-visualizer/ic_spectralizer_off_over.svg"), QStringLiteral("audio-visualizer/ic_spectralizer_off_click.svg"), QStringLiteral("audio-visualizer/ic_spectralizer_off_disable.svg"),
								      QStringLiteral("audio-visualizer/ic_spectralizer_on_normal.svg"), QStringLiteral("audio-visualizer/ic_spectralizer_on_over.svg"), QStringLiteral("audio-visualizer/ic_spectralizer_on_click.svg"),
								      QStringLiteral("audio-visualizer/ic_spectralizer_on_disable.svg"));
	}
	bool isCheckable() const override { return true; }
	QString tooltip() const override { return QString::fromUtf8(obs_module_text("Spectralizer.Source")); }
	void onClicked(bool checked) const override { PLSSourcePropertyDialog::openSidebarProperty(kSourceId, checked); }
};

std::shared_ptr<AudioVisualizerSideBarButton> g_sidebarButton;

}

void av_shell::registerShellEntries()
{
	if (!g_sidebarButton) {
		g_sidebarButton = std::make_shared<AudioVisualizerSideBarButton>();
		pls_register_instance(g_sidebarButton);
	}
}

void av_shell::unregisterShellEntries()
{
	if (g_sidebarButton) {
		pls_unregister_instance(g_sidebarButton);
		g_sidebarButton.reset();
	}
}
