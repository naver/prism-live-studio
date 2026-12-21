/*************************************************************************
 * This file is part of spectralizer
 * https://github.com/univrsal/spectralizer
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

#pragma once

#include <QByteArray>
#include <QString>

#include <string>
#include <vector>

#include "source-property-dialog.hpp"

typedef struct obs_data obs_data_t;

class QAbstractButton;
class QButtonGroup;
class QLabel;
class QScrollArea;
class QVBoxLayout;
class QWidget;
class SPCheckBox;
class SPComboBox;
class SPSpinBox;
class SPTabBar;
class SliderSpin;
class ColorSelectRow;

/* Custom property window for the audio visualizer source. Mirrors the prism-text-template-source
 * final form: subclass PLSSourcePropertyDialog, build a hand-made body, live-apply every edit via
 * obs_source_update(); the base owns OK/Cancel/preview/snapshot/restore-defaults and the top
 * "Source" dropdown. Reproduces the original visible UI: audio-source combo, a Template/Settings
 * tab bar, a 4-template chooser, and per-template color + bar/gravity/stereo settings. */
class AudioVisualizerPropertiesDialog : public PLSSourcePropertyDialog {
	Q_OBJECT
public:
	explicit AudioVisualizerPropertiesDialog(obs_source_t *source, QWidget *parent = nullptr);
	~AudioVisualizerPropertiesDialog() override;

protected:
	void onAccept() override;
	void onRestoreDefaults() override;
	void onEditSourceChanged(obs_source_t *source) override;
	bool hasUnsavedChanges() const override;
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	void buildBody();
	void buildAudioRow(QVBoxLayout *layout);
	void buildTabBar(QVBoxLayout *layout);
	void buildTemplatePage(QVBoxLayout *layout);
	void buildSettingsPage(QVBoxLayout *layout);

	void loadState();
	void applySettings();
	void captureNormalizedBaseline();
	// Rebases only the audio-source field of the unsaved-changes baseline after the core rewrote it
	// behind the dialog, so an external destroy / rename does not read as a user edit.
	void rebaseBaselineAudioSource();

	void fillAudioSources(const std::vector<std::string> &pickerNames);
	// Re-subscribes to the edited source's "update_properties" signal, which the plugin core raises on
	// every audio source create / destroy / rename.
	void hookAudioSourceListSignal();
	static void onAudioSourceListChanged(void *data, calldata_t *cd);
	// Rebuilds the audio-source combo from a fresh enumeration and re-selects the persisted audio source,
	// dropping it to "No Source" when that source no longer exists. Never persists.
	void syncAudioSourceCombo();
	void setActiveTab(int index, bool persist = true);
	void onTemplateChanged(int templateIndex);
	void updateTemplateVisibility();
	void updateStereoSpaceEnabled();
	// Size the scroll body to (viewport width, max(viewport height, content sizeHint)) so the
	// non-resizable QScrollArea's scrollbar spans the full content. See the definitions for why.
	void resizeBodyToViewport();
	void syncBodyHeight();

	QByteArray m_baselineJson;
	bool m_loading = false;
	int m_activeTab = 0;
	OBSSignal m_audioSourceListSignal;
	// True once the user picked an audio source after the last baseline capture; blocks the baseline
	// rebase, whose premise is that the divergence came from the core rather than from a pick.
	bool m_audioSourcePickedByUser = false;

	// Body sections
	QScrollArea *m_bodyScroll = nullptr;
	QWidget *m_body = nullptr;
	SPComboBox *m_audioSource = nullptr;
	SPTabBar *m_tabBar = nullptr;
	QWidget *m_templatePage = nullptr;
	QButtonGroup *m_templateGroup = nullptr;
	QWidget *m_settingsPage = nullptr;

	// Color controls (one visible per template)
	QWidget *m_colorSwatchRow = nullptr; // basic / fillet
	ColorSelectRow *m_colorSwatch = nullptr;
	QWidget *m_solidColorRow = nullptr; // linear
	QButtonGroup *m_solidColorGroup = nullptr;
	QWidget *m_gradientColorRow = nullptr; // gradient
	QButtonGroup *m_gradientColorGroup = nullptr;

	// Bar / gravity / stereo controls. Label + spin sit in separate grid columns (timer-dialog
	// pattern) so the label column width matches the original custom-group layout.
	SPSpinBox *m_barWidth = nullptr;
	SPSpinBox *m_barHeight = nullptr;
	SPSpinBox *m_barSpace = nullptr;
	SPSpinBox *m_detail = nullptr;
	SliderSpin *m_gravity = nullptr;
	SPCheckBox *m_stereo = nullptr;
	QWidget *m_stereoSpaceRow = nullptr; // container so the label greys out with the spin
	SPSpinBox *m_stereoSpace = nullptr;
};
