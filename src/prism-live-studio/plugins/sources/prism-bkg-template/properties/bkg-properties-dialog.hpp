/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "source-property-dialog.hpp"

#include <QString>

struct BackgroundTemplateItem;
class BackgroundTemplatePicker;

void register_background_template_properties_factory();

class BackgroundTemplatePropertiesDialog : public PLSSourcePropertyDialog {
public:
	explicit BackgroundTemplatePropertiesDialog(obs_source_t *source, QWidget *parent = nullptr);
	~BackgroundTemplatePropertiesDialog() override;

protected:
	void onEditSourceChanged(obs_source_t *source) override;
	void onRestoreDefaults() override;

private:
	void onItemSelected(const BackgroundTemplateItem &item);
	void onMotionOffToggled(bool off);
	void applyToSource();

	BackgroundTemplatePicker *m_picker = nullptr;
};
