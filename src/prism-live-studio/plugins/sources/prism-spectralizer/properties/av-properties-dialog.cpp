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

#include "av-properties-dialog.hpp"

#include <QButtonGroup>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSlider>
#include <QTimer>

#include <string>
#include <QVBoxLayout>

#include <obs.hpp>
#include <obs-module.h>
#include <libutils-api.h>
#include <liblog.h>

#include "PluginCSS.h"
#include "../av-util.hpp"
#include "../av-source.hpp"
#include "av-audio-source-selection.hpp"
#include "OBSQTDisplay.hpp"
#include "av-settings-normalizer.hpp"
#include "bg-color-dot.hpp"
#include "color-select-row.hpp"
#include "slider-spin.hpp"
#include "sp-checkbox.hpp"
#include "sp-combobox.hpp"
#include "sp-image-cell.hpp"
#include "sp-scrollbar.hpp"
#include "sp-slider.hpp"
#include "sp-spinbox.hpp"
#include "sp-tab-bar.hpp"

namespace {

inline QString trText(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

// Styling (1px, #12ffffff, theme-border pinning) comes from audio-visualizer.css #horiLine —
// same objectName + rule as text-template's addSectionSeparator.
QFrame *makeSeparator()
{
	auto *line = new QFrame;
	line->setObjectName(QStringLiteral("horiLine"));
	line->setFrameShape(QFrame::HLine);
	line->setFrameShadow(QFrame::Plain);
	return line;
}

} // namespace

AudioVisualizerPropertiesDialog::AudioVisualizerPropertiesDialog(obs_source_t *source, QWidget *parent) : PLSSourcePropertyDialog(source, parent)
{
	setTitle(trText("Spectralizer.Source"));
	setObjectName(QStringLiteral("AudioVisualizerPropertiesDialog"));
	resize(480, 760);
	previewDisplay()->setMinimumHeight(180);

	buildBody();
	// Initial load runs via the base showEvent() -> switchEditSource() -> onEditSourceChanged().
}

AudioVisualizerPropertiesDialog::~AudioVisualizerPropertiesDialog() = default;

void AudioVisualizerPropertiesDialog::buildBody()
{
	auto *scroll = new QScrollArea(this);
	scroll->setObjectName(QStringLiteral("audioVisualizerBodyScroll"));
	m_bodyScroll = scroll;
	// Deliberately NOT widgetResizable: in that mode QScrollArea only re-derives its scroll range on
	// its own resize event, which never fires on a tab switch (viewport size is unchanged), so the
	// range went stale and the last Settings row could not be scrolled into view. Non-resizable mode
	// derives the range directly from the body's actual size and updates it whenever the body resizes
	// (QScrollArea filters the widget's resize event) — deterministic. We drive the body's size
	// ourselves: width = viewport width minus a constant scroll-bar gutter (no horizontal scroll),
	// height = max(viewport, required content height).
	scroll->setWidgetResizable(false);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	// AsNeeded, not AlwaysOn: resizeBodyToViewport() clamps the body to max(viewport, content), so a
	// short page — the Template tab is ~230px — lands at exactly the viewport height and the scroll
	// range is 0; AlwaysOn then painted a full-track, undraggable bar on a page that cannot scroll.
	// Toggling the bar changes the viewport width, which resizeBodyToViewport() reacts to, but no row
	// here wraps text or overrides heightForWidth, so the content height never depends on that width —
	// visibility cannot oscillate.
	// Themed scroll bar from libsource-property (its own css), same as text-template's body scroll.
	scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
	auto *bodyScrollBar = new SPScrollBar(Qt::Vertical, scroll);
	bodyScrollBar->setObjectName(QStringLiteral("audioVisualizerBodyScrollBar"));
	scroll->setVerticalScrollBar(bodyScrollBar);
	// Plugin CSS: labels and separators only. Image cells (template thumbnails / colour swatches)
	// are SPImageCell instances that size and paint themselves — no CSS art.
	pls_use_css(scroll, QStringLiteral("audio-visualizer"));

	m_body = new QWidget(scroll);
	m_body->setObjectName(QStringLiteral("audioVisualizerBody"));
	auto *layout = new QVBoxLayout(m_body);
	// Top margin 0 so the audio-source combo sits right under the preview divider, as in the
	// original dialog (and tt's body layout).
	layout->setContentsMargins(20, 0, 20, 15);
	layout->setSpacing(12);

	buildAudioRow(layout);
	// Extra gap between the audio-source combo and the tab row (original spacing ~24px).
	layout->addSpacing(12);
	buildTabBar(layout);
	// Extra gap between the tab row and the page content (original spacing ~24px).
	layout->addSpacing(12);
	buildTemplatePage(layout);
	buildSettingsPage(layout);
	layout->addStretch(1);

	scroll->setWidget(m_body);
	// Keep the body's width locked to the viewport and its height at max(viewport, content) as the
	// viewport grows/shrinks (window resize, preview splitter drag). resizeBodyToViewport() reads the
	// viewport size, so it must run on every viewport resize, not just on content changes.
	scroll->viewport()->installEventFilter(this);
	setContentWidget(scroll);
}

bool AudioVisualizerPropertiesDialog::eventFilter(QObject *watched, QEvent *event)
{
	if (m_bodyScroll && watched == m_bodyScroll->viewport() && event->type() == QEvent::Resize)
		resizeBodyToViewport();
	return PLSSourcePropertyDialog::eventFilter(watched, event);
}

void AudioVisualizerPropertiesDialog::resizeBodyToViewport()
{
	if (!m_body || !m_bodyScroll)
		return;
	const QSize vp = m_bodyScroll->viewport()->size();
	// Read the content height only after QSS polish and a layout pass: the themed rows (section
	// labels, checkbox, spin boxes) get their final, taller geometry from the style sheet during
	// polishing, and sizeHint() read before that under-reports — the body was then locked short and
	// the last row's bottom became unreachable by the scrollbar. ensurePolished() applies the QSS to
	// this subtree; activate() forces the layout to recompute against the polished sizes.
	m_body->ensurePolished();
	int contentH = 0;
	if (auto *bodyLayout = m_body->layout()) {
		bodyLayout->activate();
		// Take the larger of sizeHint and the layout's minimum: QSS-driven geometry (min-height on
		// themed rows) surfaces through minimumSize() but not always through sizeHint(), and a body
		// sized from the smaller value is over-constrained by a few px — the column then overflows
		// and the LAST row's bottom edge (spin border + arrows) gets clipped by the page boundary.
		contentH = qMax(bodyLayout->sizeHint().height(), bodyLayout->minimumSize().height());
	} else {
		contentH = m_body->sizeHint().height();
	}
	// Height is the taller of the viewport (so a short page still fills it, top-aligned via the
	// trailing stretch) and the content's required height (so a tall page is fully scrollable).
	// QScrollArea, non-resizable, updates its vertical scrollbar range from this resize.
	const int contentHeight = qMax(vp.height(), contentH);
	// Reserve the scroll bar's width even on a page that will not scroll: with AsNeeded the viewport
	// widens as soon as the bar hides, so a body tracking the raw viewport width made every row —
	// starting with the audio-source combo — grow wider on the Template tab and shrink again on the
	// Settings tab. The gutter comes from the bar's CURRENT visibility, not from a prediction based on
	// the content height: the viewport width already excludes the bar exactly when the bar is visible,
	// so reading both in the same pass always yields the same body width (full width minus one bar),
	// on the page that scrolls and on the page that does not. Predicting from the content height
	// instead disagrees with the viewport width for one pass right after a tab switch, which showed up
	// as a one-frame width jump. Width cannot feed back into the content height (no row here wraps text
	// or overrides heightForWidth), so this cannot oscillate.
	// First open landing directly on a persisted Detailed Settings tab (S_TAB) is the one case where
	// the bar's visibility can still be stale on this first pass — it reflects the body's construction
	// -time layout, not yet the just-selected page's real height. Covered, not exempt: same content
	// height (width-independent, see above) means it cannot get stuck, and onEditSourceChanged()'s
	// pls_async_call_mt(x2) + 500ms re-fit chain corrects it within a frame or two, same as it already
	// does for the QSS polish timing this gutter also depends on (case-011).
	auto *bodyScrollBar = m_bodyScroll->verticalScrollBar();
	const int gutter = (bodyScrollBar && !bodyScrollBar->isVisible()) ? bodyScrollBar->sizeHint().width() : 0;
	m_body->resize(qMax(0, vp.width() - gutter), contentHeight);
}

void AudioVisualizerPropertiesDialog::buildAudioRow(QVBoxLayout *layout)
{
	m_audioSource = new SPComboBox(m_body);
	m_audioSource->setObjectName(QStringLiteral("audioVisualizerAudioSourceCombo"));
	// Signals stay blocked through every programmatic rebuild, so reaching this slot means the user
	// picked an entry — which is what tells rebaseBaselineAudioSource() to keep its hands off.
	connect(m_audioSource, QOverload<int>::of(&SPComboBox::currentIndexChanged), this, [this](int) {
		m_audioSourcePickedByUser = true;
		applySettings();
	});
	// Re-enumerate on every popup: the device list changes behind
	// this dialog's back (Settings -> Audio disabling a global device destroys its source), and nothing
	// else re-runs the enumeration while the dialog stays open. Must not persist: the unsaved-changes
	// baseline is already captured, so writing here would make merely opening the popup look like an edit.
	connect(m_audioSource, &SPComboBox::aboutToShowPopup, this, [this]() { syncAudioSourceCombo(); });
	layout->addWidget(m_audioSource);
}

void AudioVisualizerPropertiesDialog::buildTabBar(QVBoxLayout *layout)
{
	// Shared underline-tab control from libsource-property (same look as text-template's tabs;
	// styling comes from the library's tabbutton.css, self-applied by the control).
	m_tabBar = new SPTabBar(m_body);
	m_tabBar->setObjectName(QStringLiteral("audioVisualizerTabBar"));
	m_tabBar->addTab(trText("Spectralizer.Tab.Template"));
	m_tabBar->addTab(trText("Spectralizer.Tab.Settings"));

	connect(m_tabBar, &SPTabBar::currentChanged, this, [this](int id) { setActiveTab(id); });
	layout->addWidget(m_tabBar);
}

void AudioVisualizerPropertiesDialog::buildTemplatePage(QVBoxLayout *layout)
{
	m_templatePage = new QWidget(m_body);
	m_templatePage->setObjectName(QStringLiteral("audioVisualizerTemplatePage"));
	auto *row = new QHBoxLayout(m_templatePage);
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(10);

	m_templateGroup = new QButtonGroup(this);
	m_templateGroup->setExclusive(true);

	// 157x88 cells (471x264 @3x art), 1x4 like the original template image-group.
	// No tooltip / hover art per product decision.
	//
	// Shared SPImageCell (libsource-property), same control as the gradient swatches below: it paints
	// the art with drawPixmap(rect(), pixmap), so QPainter samples the 471x264 source at the cell's
	// *device* resolution. A QSS `image:` rule cannot guarantee that, and pre-scaling to the logical
	// 157x88 leaves the art to be stretched back up on HiDPI screens — the blur reported in
	// . 471x264 is exactly 3x(157x88), so filling the cell introduces no distortion.
	for (int i = 0; i < 4; ++i) {
		auto *cell = new SPImageCell(QSize(157, 88), m_templatePage);
		// objectName kept as-is: it is the UI-automation locator for these cells.
		cell->setObjectName(QStringLiteral("AVTemplateBtn") + QString::number(i));
		const QString fileName = QStringLiteral("resources/images/img-audiov-template-%1@3x.png").arg(i + 1);
		if (char *path = obs_module_file(fileName.toUtf8().constData()); path) {
			cell->setImage(QString::fromUtf8(path));
			bfree(path);
		} else {
			// Missing art still leaves a clickable cell; log so it is not a silent blank.
			PLS_WARN("prism-spectralizer", "Template thumbnail not found: %s", fileName.toUtf8().constData());
		}
		m_templateGroup->addButton(cell, i);
		row->addWidget(cell);
	}
	row->addStretch(1);

	connect(m_templateGroup, &QButtonGroup::idClicked, this, [this](int id) { onTemplateChanged(id); });
	layout->addWidget(m_templatePage);
}

void AudioVisualizerPropertiesDialog::buildSettingsPage(QVBoxLayout *layout)
{
	m_settingsPage = new QWidget(m_body);
	m_settingsPage->setObjectName(QStringLiteral("audioVisualizerSettingsPage"));
	auto *page = new QVBoxLayout(m_settingsPage);
	// Bottom margin so the last row (Stereo Space) never sits flush against the scroll
	// viewport's edge — e.g. when Qt auto-scrolls a focused child into view, it can land
	// exactly at the bottom edge and read as visually "cut off" without this.
	page->setContentsMargins(0, 0, 0, 12);
	page->setSpacing(12);

	// --- Colour controls (one shown per template) ---
	// Basic / Fillet: single colour swatch.
	m_colorSwatchRow = new QWidget(m_settingsPage);
	m_colorSwatchRow->setObjectName(QStringLiteral("audioVisualizerColorSwatchRow"));
	{
		auto *r = new QHBoxLayout(m_colorSwatchRow);
		r->setContentsMargins(0, 0, 0, 0);
		// Same 20px label-to-field gap as the Bar Settings grid and the other two colour rows below
		// (solidColorRow/gradientColorRow both set this); without it the default layout spacing is
		// smaller and the field starts a few px left of the "8 Pixel" field it should line up with.
		r->setSpacing(20);
		auto *colorLabel = new QLabel(trText("Spectralizer.Color"), m_colorSwatchRow);
		colorLabel->setObjectName(QStringLiteral("tmLabel")); // section-header style, same weight/colour as "Bar Settings"
		r->addWidget(colorLabel);
		// Shared "hex field + Select color" row from libsource-property (extracted from the
		// timer/Clock dialog), stretched to fill the row like the original.
		m_colorSwatch = new ColorSelectRow(m_colorSwatchRow);
		// Composite: automation scopes to this name, then to ColorSelectRow's own
		// colorValue / colorSelectButton children (role-named inside the shared control).
		m_colorSwatch->setObjectName(QStringLiteral("audioVisualizerColorSelectRow"));
		r->addWidget(m_colorSwatch, 1);
		connect(m_colorSwatch, &ColorSelectRow::colorChanged, this, [this](const QColor &) { applySettings(); });
	}
	page->addWidget(m_colorSwatchRow);

	// Linear: "Color Settings" label column + 13 solid-colour dots, single row like the
	// original 1x13 image-group (inner spacing 6, per the original SOLID/BORDER style).
	m_solidColorRow = new QWidget(m_settingsPage);
	m_solidColorRow->setObjectName(QStringLiteral("audioVisualizerSolidColorRow"));
	{
		auto *r = new QHBoxLayout(m_solidColorRow);
		r->setContentsMargins(0, 0, 0, 0);
		r->setSpacing(20);
		auto *label = new QLabel(trText("Spectralizer.Color"), m_solidColorRow);
		label->setObjectName(QStringLiteral("tmLabel"));
		r->addWidget(label);
		auto *strip = new QHBoxLayout;
		strip->setContentsMargins(0, 0, 0, 0);
		strip->setSpacing(6); // same as text-template's palette row
		m_solidColorGroup = new QButtonGroup(this);
		m_solidColorGroup->setExclusive(true);
		// Painted BgColorDot (libsource-property), 32px — the same control text-template uses for its
		// colour palette. Dot i is painted in C_SOLID_COLOR_i, which is exactly the colour the
		// renderer applies for solid_mode i (so no image files / index remap needed).
		static const char *const kSolidHex[13] = {"#ffffff", "#06f7d8", "#01a5f7", "#3c5fff", "#6940fc", "#5dff5d", "#effc35",
							  "#fe9a19", "#ff5800", "#f61365", "#fc40ac", "#db06f6", "#000000"};
		for (int i = 0; i < 13; ++i) {
			auto *dot = new BgColorDot(m_solidColorRow);
			dot->setObjectName(QStringLiteral("audioVisualizerSolidColorBtn") + QString::number(i));
			dot->setDotSize(32);
			dot->setUncheckedOutlineEnabled(true); // spectralizer palette keeps the swatch stroke; other consumers stay outline-free
			dot->setColors({QString::fromUtf8(kSolidHex[i])});
			m_solidColorGroup->addButton(dot, i);
			strip->addWidget(dot);
		}
		r->addLayout(strip);
		r->addStretch(1);
		connect(m_solidColorGroup, &QButtonGroup::idClicked, this, [this](int) { applySettings(); });
	}
	page->addWidget(m_solidColorRow);

	// Gradient: "Color Settings" label column + 5 gradient swatches (1x5, inner spacing 9,
	// per the original GRADIENT_COLOR style).
	m_gradientColorRow = new QWidget(m_settingsPage);
	m_gradientColorRow->setObjectName(QStringLiteral("audioVisualizerGradientColorRow"));
	{
		auto *r = new QHBoxLayout(m_gradientColorRow);
		r->setContentsMargins(0, 0, 0, 0);
		r->setSpacing(20);
		auto *label = new QLabel(trText("Spectralizer.Color"), m_gradientColorRow);
		label->setObjectName(QStringLiteral("tmLabel"));
		r->addWidget(label);
		auto *strip = new QHBoxLayout;
		strip->setContentsMargins(0, 0, 0, 0);
		strip->setSpacing(6);
		m_gradientColorGroup = new QButtonGroup(this);
		m_gradientColorGroup->setExclusive(true);
		for (int i = 0; i < 5; ++i) {
			// Shared SPImageCell (libsource-property), 95x40 — exactly 1/4 of the 380x160 thumbnail,
			// so the art (with its baked-in white edge and rounded corners) scales without distortion
			// and the selection frame sits flush on the image edges.
			auto *cell = new SPImageCell(QSize(95, 40), m_gradientColorRow);
			cell->setObjectName(QStringLiteral("audioVisualizerGradientBtn") + QString::number(i));
			char *path = obs_module_file(QStringLiteral("resources/images/img_audiov_gradation_%1.png").arg(i + 1).toUtf8().constData());
			if (path) {
				cell->setImage(QString::fromUtf8(path));
				bfree(path);
			}
			m_gradientColorGroup->addButton(cell, i);
			strip->addWidget(cell);
		}
		r->addLayout(strip);
		r->addStretch(1);
		connect(m_gradientColorGroup, &QButtonGroup::idClicked, this, [this](int) { applySettings(); });
	}
	page->addWidget(m_gradientColorRow);

	// Extra spacing around the section separators (global 12 + 8 = ~20px each side, as in the
	// original dialog; same idea as tt's addSectionSeparator addSpacing).
	page->addSpacing(8);
	page->addWidget(makeSeparator());
	page->addSpacing(8);

	// --- Bar settings (2x2) ---
	auto *barSettingsLabel = new QLabel(trText("Spectralizer.Bar.Settings"), m_settingsPage);
	barSettingsLabel->setObjectName(QStringLiteral("tmLabel")); // section header, styled by audio-visualizer.css (tt's #tmLabel)
	page->addWidget(barSettingsLabel);
	{
		// Mirrors the original AddvirtualCustomGroup layout exactly: 20px spacing between the
		// #subLabel (css min-width 135) and its spin, and between the two column pairs; spins are
		// Expanding so the fields stretch to the right edge, as in the original dialog.
		auto *grid = new QGridLayout;
		grid->setContentsMargins(0, 0, 0, 0);
		grid->setHorizontalSpacing(20);
		grid->setVerticalSpacing(10);

		auto makeFieldLabel = [this](const char *key) {
			auto *label = new QLabel(trText(key), m_settingsPage);
			label->setObjectName(QStringLiteral("subLabel"));
			return label;
		};
		// UI automation locates controls by stable object names across languages.
		auto makeSpin = [this](const QString &objectName, int min, int max, bool pixelSuffix) {
			auto *spin = new SPSpinBox(m_settingsPage);
			spin->setObjectName(objectName);
			spin->setRange(min, max);
			spin->setSingleStep(1);
			if (pixelSuffix)
				spin->setSuffix(QStringLiteral(" Pixel")); // original custom-group int suffix (Count has none)
			spin->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
			// Height fixed in code, lib convention (see SliderSpin): QSS min/max mis-computes on
			// the themed spin box.
			spin->setFixedHeight(40);
			return spin;
		};

		m_barWidth = makeSpin(QStringLiteral("audioVisualizerBarWidthSpin"), BAR_MIN_WIDTH, BAR_MAX_WIDTH, true);
		m_barHeight = makeSpin(QStringLiteral("audioVisualizerBarHeightSpin"), BAR_MIN_HEIGHT, BAR_MAX_HEIGHT, true);
		m_barSpace = makeSpin(QStringLiteral("audioVisualizerBarSpacingSpin"), BAR_MIN_SPACE, BAR_BASIC_MAX_SPACE, true);
		m_detail = makeSpin(QStringLiteral("audioVisualizerBarCountSpin"), BAR_MIN_GRAPH_NUM, BAR_MAX_GRAPH_NUM, false);

		grid->addWidget(makeFieldLabel("Spectralizer.Bar.Width"), 0, 0);
		grid->addWidget(m_barWidth, 0, 1);
		grid->addWidget(makeFieldLabel("Spectralizer.Bar.Height"), 0, 2);
		grid->addWidget(m_barHeight, 0, 3);
		grid->addWidget(makeFieldLabel("Spectralizer.Bar.Space"), 1, 0);
		grid->addWidget(m_barSpace, 1, 1);
		grid->addWidget(makeFieldLabel("Spectralizer.Detail"), 1, 2);
		grid->addWidget(m_detail, 1, 3);
		// Same treatment as the Mirror Graph row below (see the note there for what is and is not
		// established about the Qt path): these themed spins rendered a few px below their labels'
		// centre line until aligned explicitly. Vertical flag only, so the columns keep their
		// horizontal stretch (setColumnStretch(1,1)/(3,1) above).
		grid->setAlignment(m_barWidth, Qt::AlignVCenter);
		grid->setAlignment(m_barHeight, Qt::AlignVCenter);
		grid->setAlignment(m_barSpace, Qt::AlignVCenter);
		grid->setAlignment(m_detail, Qt::AlignVCenter);
		// The two field columns share the stretch equally; labels stay at their css width.
		grid->setColumnStretch(1, 1);
		grid->setColumnStretch(3, 1);
		page->addLayout(grid);

		connect(m_barWidth, QOverload<int>::of(&SPSpinBox::valueChanged), this, [this](int) { applySettings(); });
		connect(m_barHeight, QOverload<int>::of(&SPSpinBox::valueChanged), this, [this](int) { applySettings(); });
		connect(m_barSpace, QOverload<int>::of(&SPSpinBox::valueChanged), this, [this](int) { applySettings(); });
		connect(m_detail, QOverload<int>::of(&SPSpinBox::valueChanged), this, [this](int) { applySettings(); });
	}

	// --- Gravity ---
	m_gravity = new SliderSpin(0, 100, false, trText("Spectralizer.Gravity"), m_settingsPage);
	// Composite: automation scopes to this name, then to SliderSpin's own slider()/spinBox() children.
	m_gravity->setObjectName(QStringLiteral("audioVisualizerBounceSpeedSliderSpin"));
	page->addWidget(m_gravity);
	// SliderSpin does not auto-sync its slider and spin-box; wire both directions (setValue only
	// re-emits on an actual change, so this does not loop), and persist on spin-box change.
	connect(m_gravity->slider(), &QSlider::valueChanged, m_gravity->spinBox(), &SPSpinBox::setValue);
	connect(m_gravity->spinBox(), QOverload<int>::of(&SPSpinBox::valueChanged), m_gravity->slider(), &QSlider::setValue);
	connect(m_gravity->spinBox(), QOverload<int>::of(&SPSpinBox::valueChanged), this, [this](int) { applySettings(); });

	page->addSpacing(8);
	page->addWidget(makeSeparator());
	page->addSpacing(8);

	// --- Stereo --- Same pattern as text-template's Background/Outline checkboxes: an SPCheckBox
	// with RightToLeft layout puts the text left and the indicator right; text colour comes from
	// the theme (white), matching the original dialog.
	m_stereo = new SPCheckBox(trText("Spectralizer.Stereo"), m_settingsPage);
	// Components.css styles the QCheckBox class independently of its object name.
	m_stereo->setObjectName(QStringLiteral("audioVisualizerMirrorGraphCheckBox"));
	m_stereo->setLayoutDirection(Qt::RightToLeft);
	{
		// Keep the RTL checkbox hugging the left edge of the row.
		auto *row = new QWidget(m_settingsPage);
		row->setObjectName(QStringLiteral("audioVisualizerMirrorGraphRow"));
		auto *r = new QHBoxLayout(row);
		r->setContentsMargins(0, 0, 0, 0);
		r->addWidget(m_stereo);
		r->addStretch(1);
		page->addWidget(row);
	}
	connect(m_stereo, &SPCheckBox::toggled, this, [this](bool) {
		updateStereoSpaceEnabled();
		applySettings();
	});

	// Container row so disabling greys out label + spin together (child control of Mirror Graph).
	m_stereoSpaceRow = new QWidget(m_settingsPage);
	m_stereoSpaceRow->setObjectName(QStringLiteral("audioVisualizerMirrorGraphSpacingRow"));
	{
		auto *r = new QHBoxLayout(m_stereoSpaceRow);
		r->setContentsMargins(0, 0, 0, 0);
		r->setSpacing(20);
		auto *label = new QLabel(trText("Spectralizer.Stereo.Space"), m_stereoSpaceRow);
		label->setObjectName(QStringLiteral("subLabel"));
		m_stereoSpace = new SPSpinBox(m_stereoSpaceRow);
		m_stereoSpace->setObjectName(QStringLiteral("audioVisualizerMirrorGraphSpacingSpin"));
		m_stereoSpace->setRange(0, 50);
		m_stereoSpace->setSingleStep(1);
		m_stereoSpace->setSuffix(QStringLiteral(" Pixel")); // original obs_property_int_set_suffix
		m_stereoSpace->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		m_stereoSpace->setFixedHeight(40);
		r->addWidget(label);
		r->addWidget(m_stereoSpace, 1);
		// Explicit alignment, lib convention (see SliderSpin): the themed QSpinBox's QSS padding +
		// up/down sub-controls are not counted in its style-reported height. Empirically required:
		// with the body-height fix in resizeBodyToViewport() already in place, this row still rendered
		// with the spin pushed ~9px down and its bottom edge (field border + down arrow) clipped
		// (measured: row height 40, spin height 40, spin geometry().bottom() 48); adding this line is
		// what made it render fully. The exact Qt path is not pinned down — a plain reading of
		// QWidgetItem::setGeometry says align==0 already centres, so the effect likely comes from
		// AlignVCenter clearing the item's vertical expandingDirections bit and thereby changing how
		// the parent layout distributes height to this row. Do not drop it without re-testing the
		// last row's bottom edge at several window heights.
		r->setAlignment(m_stereoSpace, Qt::AlignVCenter);
	}
	page->addWidget(m_stereoSpaceRow);
	connect(m_stereoSpace, QOverload<int>::of(&SPSpinBox::valueChanged), this, [this](int) { applySettings(); });

	// Fixed trailing spacer (counts toward sizeHint, unlike a stretch): the themed rows above render
	// a few px taller than they report via sizeHint (QSS inflation not reflected in the hint), so the
	// scroll range computed from sizeHint fell a hair short and clipped the last row's bottom edge.
	// This absorbs that cumulative shortfall regardless of which row under-reports.
	page->addSpacing(24);

	layout->addWidget(m_settingsPage);
}

void AudioVisualizerPropertiesDialog::fillAudioSources(const std::vector<std::string> &pickerNames)
{
	if (!m_audioSource) {
		return;
	}
	// Blocked here too, not only in the caller: clear() moves the current index, and
	// currentIndexChanged is wired to applySettings(), which would persist the transient state.
	QSignalBlocker blocker(m_audioSource);
	m_audioSource->clear();
	m_audioSource->addItem(trText("Spectralizer.AudioSource.None"), QString());

	// The candidate set and its order come from the plugin core, so
	// the picker and the seeded/restored default are always computed from one enumeration — the
	// mismatch this defect reports ("the list offers a Media Source but a new source still says No
	// Source") is structurally impossible now. Global devices need no special case: they are ordinary
	// non-private INPUT sources, so obs_enum_sources yields them like everything else, and they are
	// filtered by the same audio-active predicate v5.1.3 applied to every entry.
	for (const std::string &name : pickerNames) {
		const QString text = QString::fromStdString(name);
		m_audioSource->addItem(text, text);
	}
}

void AudioVisualizerPropertiesDialog::hookAudioSourceListSignal()
{
	// The plugin core already raises update_properties on every audio
	// visualizer source whenever an audio source is created, destroyed or renamed (av-source.cpp). Without
	// listening, the collapsed combo keeps showing a device that Settings just disabled until the user
	// opens the popup again. Connect() drops the previous subscription, so switching the edited source
	// re-hooks without leaving a stale one behind.
	if (obs_source_t *self = source())
		m_audioSourceListSignal.Connect(obs_source_get_signal_handler(self), "update_properties", onAudioSourceListChanged, this);
	else
		m_audioSourceListSignal.Disconnect();
}

void AudioVisualizerPropertiesDialog::onAudioSourceListChanged(void *data, calldata_t *)
{
	auto *self = static_cast<AudioVisualizerPropertiesDialog *>(data);
	if (!self)
		return;
	// The signal can arrive on any thread, and the core rewrites S_AUDIO_SOURCE inside it; deferring to
	// the UI thread also guarantees the rebuild reads the already-updated settings.
	// pls_async_call_mt carries the liveness check for the dialog.
	// Rebuilt even while the popup is on screen, the way SPSourceDropdown refills in place on a rename:
	// the open list predates the event, so leaving it alone would keep offering a destroyed source, and
	// picking it persists a dead name through currentIndexChanged -> applySettings().
	pls_async_call_mt(self, [self]() {
		self->syncAudioSourceCombo();
		self->rebaseBaselineAudioSource();
	});
}

void AudioVisualizerPropertiesDialog::syncAudioSourceCombo()
{
	obs_source_t *self = source();
	if (!m_audioSource || !self)
		return;

	// Blocked throughout: currentIndexChanged is wired to applySettings(), and the rebuild moves the
	// index around before the intended item exists.
	QSignalBlocker blocker(m_audioSource);

	// Seed from the persisted setting, never from the combo's own
	// display text: update_properties() rewrites S_AUDIO_SOURCE when the picked source is renamed or
	// destroyed behind an open dialog, and no path reloads the widget, so the visible name can be stale.
	// Every user pick reaches the settings through applySettings(), so the stored value is authoritative.
	OBSDataAutoRelease settings = obs_source_get_settings(self);
	const QString selectedName = QString::fromUtf8(obs_data_get_string(settings, S_AUDIO_SOURCE));

	// One enumeration feeds both the item list and the selection decision. audio_active flips from the
	// audio pipeline, so two passes could disagree about a source that never stopped existing — and a
	// decision taken against a list the combo does not hold ends in findData() == -1, i.e. a silent reset
	// to "No Source" that the next applySettings() would persist.
	const std::vector<std::string> pickerNames = audioSourcePickerNames(self);
	fillAudioSources(pickerNames);

	const AudioSourceSelection selection = resolveAudioSourceSelection(selectedName.toStdString(), pickerNames, [self](const std::string &name) {
		// Existence, not audio-activity: a paused media file or a momentarily silent source drops out of
		// the picker while staying a valid choice, whereas a device disabled in Settings is destroyed and
		// must not be kept.
		return audioSourceExistsByName(name, self);
	});

	if (selection.appendStoredName)
		m_audioSource->addItem(selectedName, selectedName);

	int idx = 0;
	if (!selection.selected.empty()) {
		idx = m_audioSource->findData(QString::fromStdString(selection.selected));
		if (idx < 0) {
			// Unreachable while one enumeration feeds both steps; log rather than silently reselect
			// "No Source", because that fallback is what applySettings() would persist.
			PLS_WARN("prism-spectralizer", "audio source resolved but missing from the rebuilt combo");
			idx = 0;
		}
	}
	m_audioSource->setCurrentIndex(idx);
}

void AudioVisualizerPropertiesDialog::setActiveTab(int index, bool persist)
{
	m_activeTab = index;
	if (m_templatePage)
		m_templatePage->setVisible(index == 0);
	if (m_settingsPage)
		m_settingsPage->setVisible(index == 1);
	syncBodyHeight();

	if (persist && source() && !m_loading) {
		OBSDataAutoRelease s = obs_source_get_settings(source());
		obs_data_set_int(s, S_TAB, index);
	}
}

void AudioVisualizerPropertiesDialog::updateTemplateVisibility()
{
	const int vm = m_templateGroup ? m_templateGroup->checkedId() : (int)visual_mode::VM_BASIC_BARS;
	if (m_colorSwatchRow)
		m_colorSwatchRow->setVisible(vm == (int)visual_mode::VM_BASIC_BARS || vm == (int)visual_mode::VM_FILLET_BARS);
	if (m_solidColorRow)
		m_solidColorRow->setVisible(vm == (int)visual_mode::VM_LINEAR_BARS);
	if (m_gradientColorRow)
		m_gradientColorRow->setVisible(vm == (int)visual_mode::VM_GRADIENT_BARS);

	// Bar spacing max is mode-dependent (Basic: 50, others: 30) — mirrors the original tab_changed.
	if (m_barSpace) {
		const int maxSpace = (vm == (int)visual_mode::VM_BASIC_BARS) ? BAR_BASIC_MAX_SPACE : BAR_OTHER_MAX_SPACE;
		m_barSpace->setMaximum(maxSpace);
	}

	// The three colour rows differ in height (swatch/gradient 40px vs solid dots 32px); refresh the
	// scroll range so the body still spans the row that is now shown.
	syncBodyHeight();
}

void AudioVisualizerPropertiesDialog::updateStereoSpaceEnabled()
{
	if (m_stereoSpaceRow && m_stereo)
		m_stereoSpaceRow->setEnabled(m_stereo->isChecked());
}

void AudioVisualizerPropertiesDialog::syncBodyHeight()
{
	// Re-fit the body after a visible-row change (tab/template switch); the new visible set is
	// already applied, so sizeHint reflects it.
	resizeBodyToViewport();
}

void AudioVisualizerPropertiesDialog::loadState()
{
	if (!source())
		return;

	m_loading = true;

	OBSDataAutoRelease s = obs_source_get_settings(source());

	// Same rebuild the popup uses, so open and re-open agree on which stored name survives. Keeping a
	// still-existing but currently silent source (muted / paused media / browser with no sound) is what
	// stops applySettings() from persisting a wipe, and keeps this load path idempotent for the baseline.
	syncAudioSourceCombo();

	const int vm = (int)obs_data_get_int(s, S_TEMPLATE_LIST);
	if (auto *b = m_templateGroup->button(vm))
		b->setChecked(true);

	if (auto *b = m_solidColorGroup->button((int)obs_data_get_int(s, S_SOLID_COLOR)))
		b->setChecked(true);
	if (auto *b = m_gradientColorGroup->button((int)obs_data_get_int(s, S_GRADIENT_COLOR)))
		b->setChecked(true);

	const uint32_t colorInt = (uint32_t)obs_data_get_int(s, S_COLOR);
	m_colorSwatch->setColor(QColor((colorInt >> 0) & 0xFF, (colorInt >> 8) & 0xFF, (colorInt >> 16) & 0xFF, (colorInt >> 24) & 0xFF));

	m_barWidth->setValue((int)obs_data_get_int(s, S_BAR_WIDTH));
	m_barHeight->setValue((int)obs_data_get_int(s, S_BAR_HEIGHT));
	m_barSpace->setValue((int)obs_data_get_int(s, S_BAR_SPACE));
	m_detail->setValue((int)obs_data_get_int(s, S_DETAIL));
	m_gravity->spinBox()->setValue((int)obs_data_get_double(s, S_GRAVITY));
	m_stereo->setChecked(obs_data_get_bool(s, S_STEREO));
	m_stereoSpace->setValue((int)obs_data_get_int(s, S_STEREO_SPACE));

	updateTemplateVisibility();
	updateStereoSpaceEnabled();
	setActiveTab((int)obs_data_get_int(s, S_TAB), false);
	m_tabBar->setCurrentIndex(m_activeTab);

	m_loading = false;
}

static bool isValidTemplateIndex(int templateIndex)
{
	return templateIndex >= (int)visual_mode::VM_BASIC_BARS && templateIndex <= (int)visual_mode::VM_GRADIENT_BARS;
}

void AudioVisualizerPropertiesDialog::applySettings()
{
	if (m_loading || !source())
		return;

	OBSDataAutoRelease s = obs_source_get_settings(source());

	const int templateIndex = m_templateGroup->checkedId();
	if (!isValidTemplateIndex(templateIndex))
		return;
	obs_data_set_string(s, S_AUDIO_SOURCE, m_audioSource->currentData().toString().toUtf8().constData());
	obs_data_set_int(s, S_TEMPLATE_LIST, templateIndex);

	// Write only the key the active template uses and leave the other two alone: the inactive keys are
	// already excluded from the unsaved-changes comparison by normalizedSettingsJson(), which normalizes
	// a copy, so clearing them here bought nothing and cost their registered defaults (see
	// normalizeTemplateColorSettings in av-settings-normalizer.cpp).
	const QColor c = m_colorSwatch->color();
	switch ((visual_mode)templateIndex) {
	case visual_mode::VM_BASIC_BARS:
	case visual_mode::VM_FILLET_BARS:
		obs_data_set_int(s, S_COLOR, color_to_int(c.red(), c.green(), c.blue(), c.alpha()));
		break;
	case visual_mode::VM_LINEAR_BARS:
		if (m_solidColorGroup->checkedId() >= 0)
			obs_data_set_int(s, S_SOLID_COLOR, m_solidColorGroup->checkedId());
		break;
	case visual_mode::VM_GRADIENT_BARS:
		if (m_gradientColorGroup->checkedId() >= 0)
			obs_data_set_int(s, S_GRADIENT_COLOR, m_gradientColorGroup->checkedId());
		break;
	}

	obs_data_set_int(s, S_BAR_WIDTH, m_barWidth->value());
	obs_data_set_int(s, S_BAR_HEIGHT, m_barHeight->value());
	obs_data_set_int(s, S_BAR_SPACE, m_barSpace->value());
	obs_data_set_int(s, S_DETAIL, m_detail->value());
	obs_data_set_double(s, S_GRAVITY, m_gravity->spinBox()->value());
	obs_data_set_bool(s, S_STEREO, m_stereo->isChecked());
	obs_data_set_int(s, S_STEREO_SPACE, m_stereoSpace->value());

	obs_source_update(source(), s);
}

void AudioVisualizerPropertiesDialog::onTemplateChanged(int templateIndex)
{
	if (m_loading || !source())
		return;

	OBSDataAutoRelease s = obs_source_get_settings(source());
	const int oldVm = (int)obs_data_get_int(s, S_TEMPLATE_LIST);
	if (!isValidTemplateIndex(templateIndex))
		return;
	obs_data_set_int(s, S_TEMPLATE_LIST, templateIndex);

	// Switching template re-seeds the per-template defaults (mirrors the original template_changed).
	if (oldVm != templateIndex) {
		const visual_params p = default_params_for((visual_mode)templateIndex);
		switch ((visual_mode)templateIndex) {
		case visual_mode::VM_BASIC_BARS:
		case visual_mode::VM_FILLET_BARS:
			obs_data_set_int(s, S_COLOR, p.color);
			break;
		case visual_mode::VM_LINEAR_BARS:
			obs_data_set_int(s, S_SOLID_COLOR, (int)p.solid_mode);
			break;
		case visual_mode::VM_GRADIENT_BARS:
			obs_data_set_int(s, S_GRADIENT_COLOR, (int)p.gradient_mode);
			break;
		default:
			break;
		}
		obs_data_set_int(s, S_DETAIL, p.detail);
		obs_data_set_bool(s, S_STEREO, p.stereo);
		obs_data_set_int(s, S_STEREO_SPACE, p.stereo_space);
		obs_data_set_double(s, S_FILTER_STRENGTH, p.mcat_smoothing_factor);
		obs_data_set_double(s, S_GRAVITY, p.gravity);
		obs_data_set_double(s, S_FALLOFF, p.falloff_weight);
		obs_data_set_int(s, S_SGS_PASSES, p.sgs_passes);
		obs_data_set_int(s, S_SGS_POINTS, p.sgs_points);
		obs_data_set_int(s, S_BAR_WIDTH, p.bar_width);
		obs_data_set_int(s, S_BAR_HEIGHT, p.bar_height);
		obs_data_set_int(s, S_BAR_SPACE, p.bar_space);
	}

	obs_source_update(source(), s);
	loadState();
}

// Settings JSON with UI-only state stripped: S_TAB records which tab is open (persisted so
// reopening restores the page) but is not a user edit — leaving it in made the unsaved-changes
// prompt fire after merely switching tabs, even when every real setting was back to baseline.
// Normalized on a copy so the live settings are untouched.
static QByteArray normalizedSettingsJson(obs_source_t *source)
{
	OBSDataAutoRelease s = obs_source_get_settings(source);
	return normalizedAudioVisualizerSettings(s);
}

void AudioVisualizerPropertiesDialog::rebaseBaselineAudioSource()
{
	obs_source_t *self = source();
	if (m_baselineJson.isEmpty() || !self || obs_source_removed(self))
		return;

	// The core rewrites S_AUDIO_SOURCE when the picked source is
	// destroyed or renamed, which is not a user edit — left in place it makes hasUnsavedChanges() report a
	// phantom change and prompt on close. Only the audio-source field is rebased, and only while the user
	// has not picked an entry since the baseline was captured: after a real pick the divergence is the
	// user's, and rebasing would silently make that pick undiscardable.
	if (m_audioSourcePickedByUser)
		return;

	OBSDataAutoRelease baseline = obs_data_create_from_json(m_baselineJson.constData());
	const std::string baselineName = obs_data_get_string(baseline, S_AUDIO_SOURCE);
	if (baselineName.empty() || audioSourceExistsByName(baselineName, self))
		return;

	OBSDataAutoRelease current = obs_source_get_settings(self);
	const char *currentName = obs_data_get_string(current, S_AUDIO_SOURCE);
	if (baselineName == currentName)
		return;

	obs_data_set_string(baseline, S_AUDIO_SOURCE, currentName);
	const char *json = obs_data_get_json(baseline);
	if (json)
		m_baselineJson = QByteArray(json);
}

void AudioVisualizerPropertiesDialog::captureNormalizedBaseline()
{
	m_baselineJson.clear();
	// The fresh baseline records whatever is selected now, so no earlier pick can still be pending.
	m_audioSourcePickedByUser = false;
	if (!source())
		return;
	applySettings();
	m_baselineJson = normalizedSettingsJson(source());
}

void AudioVisualizerPropertiesDialog::onAccept()
{
	applySettings();
}

void AudioVisualizerPropertiesDialog::onRestoreDefaults()
{
	// The base dialog has just done obs_data_clear() +
	// obs_source_update(), so S_AUDIO_SOURCE fell back to the registered default (empty = "No Source").
	// v5.1.3 restored the audio source through the now-retired set_private_data("default_properties")
	// path, which did NOT re-pick a device: it restored the name remembered when the source was added,
	// and fell through to "No Source" once that source was gone. Reproduce exactly that — re-picking
	// (what  did) makes Defaults hand back a global device the user never chose, and hands
	// back nothing at all when the globals are disabled, which is .
	if (obs_source_t *src = source(); src && !obs_source_removed(src)) {
		const std::string remembered = rememberedDefaultAudioSourceName(src);
		// Existence, not picker membership: a paused media file or a momentarily silent source drops out
		// of the picker (audio-active filter) while still being a perfectly restorable choice — the same
		// reason loadState() re-adds a stored-but-inactive name to the combo. Only a source that is
		// really gone falls through to "No Source".
		const bool stillAvailable = audioSourceExistsByName(remembered, src);

		OBSDataAutoRelease s = obs_source_get_settings(src);
		if (stillAvailable) {
			obs_data_set_string(s, S_AUDIO_SOURCE, remembered.c_str());
		} else {
			// Gone (or never recorded, e.g. an instance seeded before this key existed): "No Source",
			// and drop the stale name so later Defaults clicks stay consistent instead of resurrecting
			// it if a source with the same name reappears.
			obs_data_set_string(s, S_AUDIO_SOURCE, defaults::audio_source);
			rememberDefaultAudioSourceName(src, {});
		}
		obs_source_update(src, s);
	}

	loadState();
}

void AudioVisualizerPropertiesDialog::onEditSourceChanged(obs_source_t *)
{
	hookAudioSourceListSignal();
	loadState();
	captureNormalizedBaseline();
	// loadState() already sized the body, but the first open runs inside the base showEvent, where
	// the QSS-driven row heights may not be fully polished yet — a too-early sizeHint reads short.
	// Re-sync on the next event-loop tick, then once more (a second tick guards against polish that
	// settles a frame later). pls_async_call_mt carries a built-in liveness check for each deferral.
	pls_async_call_mt(this, [this]() {
		syncBodyHeight();
		pls_async_call_mt(this, [this]() { syncBodyHeight(); });
	});
	// Safety net for polish that settles a frame or two after show: the next-tick re-fits above can
	// still run before the style sheet finishes inflating the row heights, and no resize event fires
	// afterward to trigger another fit. Re-fit once more after the dialog has visibly settled. Timer
	// bound to `this`, so it is dropped automatically if the dialog closes first (Qt6).
	QTimer::singleShot(500, this, [this]() { syncBodyHeight(); });
}

bool AudioVisualizerPropertiesDialog::hasUnsavedChanges() const
{
	if (!source() || obs_source_removed(source()) || m_baselineJson.isEmpty())
		return false;
	const QByteArray current = normalizedSettingsJson(source());
	return !current.isEmpty() && m_baselineJson != current;
}
