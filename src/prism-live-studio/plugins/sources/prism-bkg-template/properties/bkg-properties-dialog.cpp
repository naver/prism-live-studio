/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "bkg-properties-dialog.hpp"

#include "bkg-picker.hpp"
#include "../bkg-catalog.hpp"

#include <Enums.h>

#include <obs-module.h>
#include <obs-frontend-api.h>

BackgroundTemplatePropertiesDialog::BackgroundTemplatePropertiesDialog(obs_source_t *source, QWidget *parent) : PLSSourcePropertyDialog(source, parent)
{
	// PLSSourcePropertyDialog's ui->setupUi(this) sets objectName from the shared base .ui
	// ("SourcePropertyDialog"), which every source-property dialog inherits alike; override it
	// so automation can target this specific dialog (mirrors prism-spectralizer's
	// AudioVisualizerPropertiesDialog convention).
	setObjectName(QStringLiteral("BackgroundTemplatePropertiesDialog"));
	loadCommonCss({pls::Css{QStringLiteral("prism-bkg-template"), QStringList{QStringLiteral("bkg-template"), QStringLiteral("bkg-template-common")}}});

	setTitle(QString::fromUtf8(obs_module_text("VirtualBackground.SourceName")));

	m_picker = new BackgroundTemplatePicker(this);
	setContentWidget(m_picker);

	connect(m_picker, &BackgroundTemplatePicker::itemSelected, this, &BackgroundTemplatePropertiesDialog::onItemSelected);
	connect(m_picker, &BackgroundTemplatePicker::motionOffToggled, this, &BackgroundTemplatePropertiesDialog::onMotionOffToggled);

	connect(BKG_TEMPLATE_CATEGORY, &BackgroundTemplateCategory::onResourcesReady, this, [this](bool) {
		if (!m_picker) {
			return;
		}
		const bool selectHomeTab = m_picker->isSelectedItemHomeTab();
		m_picker->reloadAll();

		obs_source_t *src = this->source();
		if (src) {
			obs_data_t *s = obs_source_get_settings(src);
			const QString itemId = QString::fromUtf8(obs_data_get_string(s, "item_id"));
			obs_data_release(s);

			if (!itemId.isEmpty() && !BKG_TEMPLATE_CATEGORY->findById(itemId).isValid()) {
				onRestoreDefaults();
				return;
			}
		}
		// Keep the original home-tab re-resolution when the user has not moved away from it, but
		// preserve an explicit Tab choice made while the asynchronous download was completing.
		m_picker->setSelectedItem(m_picker->selectedItemId(), selectHomeTab);
	});
}

BackgroundTemplatePropertiesDialog::~BackgroundTemplatePropertiesDialog() = default;

void BackgroundTemplatePropertiesDialog::onItemSelected(const BackgroundTemplateItem &item)
{
	if (!item.isValid()) {
		return;
	}

	BKG_TEMPLATE_CATEGORY->recordRecent(item.itemId);
	applyToSource();
}

void BackgroundTemplatePropertiesDialog::onMotionOffToggled(bool)
{
	applyToSource();
}

void BackgroundTemplatePropertiesDialog::applyToSource()
{
	obs_source_t *src = source();
	if (!src || !m_picker) {
		return;
	}
	const BackgroundTemplateItem item = BKG_TEMPLATE_CATEGORY->findById(m_picker->selectedItemId());
	if (!item.isValid()) {
		return;
	}

	// "prism_resource" is a persisted source setting (read by effective_motion_enabled in
	// bkg-source.cpp), so the key keeps its name for old scene collections. What it means is
	// "a served resource, whose motion the Motion Off checkbox may turn off" -- which used to be
	// spelled "belongs to the PRISM group" and is now the item's own remote flag, so a group the
	// server adds later behaves like PRISM without another id being hardcoded here.
	const bool prismResource = item.isRemote();
	const bool motionEnabled = !m_picker->motionOff();

	obs_data_t *s = obs_source_get_settings(src);
	obs_data_set_bool(s, "prism_resource", prismResource);
	obs_data_set_string(s, "item_id", item.itemId.toUtf8().constData());
	obs_data_set_int(s, "item_type", item.itemType);
	obs_data_set_bool(s, "motion_enabled", motionEnabled);
	obs_data_set_string(s, "file_path", item.filePath.toUtf8().constData());
	obs_data_set_string(s, "image_file_path", item.imageFilePath.toUtf8().constData());
	obs_data_set_string(s, "thumbnail_file_path", item.thumbnailPath.toUtf8().constData());
	obs_source_update(src, s);
	obs_data_release(s);
}

void BackgroundTemplatePropertiesDialog::onEditSourceChanged(obs_source_t *src)
{
	if (!m_picker) {
		return;
	}

	if (!src) {
		m_picker->resetToDefaultTab();
		m_picker->setSelectedItem(QString());
		return;
	}

	obs_data_t *s = obs_source_get_settings(src);
	const QString itemId = QString::fromUtf8(obs_data_get_string(s, "item_id"));
	const bool motionEnabled = obs_data_get_bool(s, "motion_enabled");
	obs_data_release(s);

	if (itemId.isEmpty()) {
		m_picker->resetToDefaultTab();
		m_picker->setSelectedItem(QString());
	} else if (BKG_TEMPLATE_CATEGORY->downloadState() == BackgroundTemplateCategory::DownloadState::Ready &&
		   !BKG_TEMPLATE_CATEGORY->findById(itemId).isValid()) {
		onRestoreDefaults();
		return;
	} else {
		m_picker->setSelectedItem(itemId, true);
		if (BKG_TEMPLATE_CATEGORY->findById(itemId).isValid()) {
			BKG_TEMPLATE_CATEGORY->recordRecent(itemId);
			m_picker->refreshRecent();
		}
	}

	m_picker->setMotionOff(!motionEnabled);
}

void BackgroundTemplatePropertiesDialog::onRestoreDefaults()
{
	if (m_picker) {
		m_picker->resetToDefaultTab();
		m_picker->setSelectedItem(QString());
		m_picker->setMotionOff(false);
	}

	// setSelectedItem/setMotionOff above only reset the picker widgets (the latter via
	// QSignalBlocker) and never emit itemSelected/motionOffToggled, so applyToSource() is
	// never reached from here. Clear the OBS source settings directly, matching the field
	// defaults in background_template_source_defaults(), so restore-defaults actually takes
	// effect on the rendered background instead of only on the dialog's own widgets.
	obs_source_t *src = source();
	if (!src) {
		return;
	}

	obs_data_t *s = obs_source_get_settings(src);
	obs_data_set_string(s, "item_id", "");
	obs_data_set_int(s, "item_type", 0);
	obs_data_set_bool(s, "prism_resource", false);
	obs_data_set_bool(s, "motion_enabled", true);
	obs_data_set_string(s, "file_path", "");
	obs_data_set_string(s, "image_file_path", "");
	obs_data_set_string(s, "thumbnail_file_path", "");
	obs_source_update(src, s);
	obs_data_release(s);
}

void register_background_template_properties_factory()
{
	PLSSourcePropertyDialog::registerFactory(
		QStringLiteral("prism_background_template_source"),
		[](obs_source_t *s) -> PLSSourcePropertyDialog * { return new BackgroundTemplatePropertiesDialog(s, static_cast<QWidget *>(obs_frontend_get_main_window())); },
		pls::SideBarButtonIndex::BackgroundTemplate);
}
