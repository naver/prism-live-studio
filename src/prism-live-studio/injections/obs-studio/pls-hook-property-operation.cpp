/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "widgets/OBSBasic.hpp"
#include "dialogs/OBSBasicProperties.hpp"
#include "pls-hook-property-operation.h"
#include "pls-property-dialog.h"
#include <obs-frontend-api.h>
#include <assert.h>

QPointer<OBSBasic> mainDialog = nullptr;               // for checking lifetime
QPointer<OBSBasicProperties> *propertiesPtr = nullptr; // for accessing OBSBasic's member variable

void handle_close_obs_property_dialog(bool *all_closed)
{
	if (all_closed)
		*all_closed = true;

	if (!mainDialog) // firstly checking lifetime of OBSBasic
		return;

	if (!propertiesPtr)
		return;

	QPointer<OBSBasicProperties> &obsProperty = *propertiesPtr;
	if (!obsProperty)
		return;

	if (!obsProperty->close()) {
		if (all_closed)
			*all_closed = false;

		blog(LOG_INFO, "obs property dialog still show, ignore prism property from sidebar");
	}
};

bool TryOpenPrismProperties(OBSBasic *self, obs_source_t *source, QPointer<OBSBasicProperties> *properties_pp)
{
	blog(LOG_INFO, "[TryOpenPrismProperties] called for source: %s (id: %s)",
	     source ? obs_source_get_name(source) : "null",
	     source ? obs_source_get_id(source) : "null");

	// --------------register callback for prism ask to close obs property ----------------------
	static bool inited = false;
	if (!inited) {
		assert(self && properties_pp);
		inited = true;
		mainDialog = self;
		propertiesPtr = properties_pp;
		pls_handle_close_obs_property_request(&handle_close_obs_property_dialog);
	}

	// ------------------------- notify any prism property to abort editing ---------------------
	bool all_closed = true;
	pls_close_prism_property_dialog(&all_closed);
	if (!all_closed) {
		blog(LOG_INFO, "[TryOpenPrismProperties] prism property dialog still show, ignore new property");
		return true;
	}

	// ------------------------- try to open prism property dialog -------------------------------
	if (!source)
		return false;

	proc_handler_t *ph = obs_source_get_proc_handler(source);
	if (!ph) {
		blog(LOG_WARNING, "[TryOpenPrismProperties] proc_handler is null for source %s", obs_source_get_name(source));
		return false;
	}

	calldata_t cd = {0};
	auto succeeded = proc_handler_call(ph, "open_prism_properties", &cd);
	calldata_free(&cd);

	if (succeeded) {
		blog(LOG_INFO, "[TryOpenPrismProperties] succeeded to show prism property dialog for source %s", obs_source_get_name(source));
	} else {
		blog(LOG_WARNING, "[TryOpenPrismProperties] open_prism_properties proc_handler_call returned false for source %s", obs_source_get_name(source));
	}

	return succeeded;
}

bool TryControlPrismInteraction(obs_source_t *source, bool open)
{
	proc_handler_t *procHandler = obs_source_get_proc_handler(source);
	if (!procHandler) {
		return false;
	}
	calldata_t params = {};
	calldata_set_bool(&params, "open", open);
	calldata_set_ptr(&params, "parent_window",
				open ? obs_frontend_get_main_window_handle() : nullptr);
	if (open) {
		const auto titleName = QObject::tr("Basic.InteractionWindow");
		const auto titleUtf8 = titleName.toUtf8();
		calldata_set_string(&params, "title", titleUtf8.constData());
	}
	bool isOK = proc_handler_call(procHandler, "open_prism_interaction", &params);
	calldata_free(&params);
	return isOK;
}

void OnPrismSceneItemRemoved(void *data, calldata_t *params)
{
	obs_sceneitem_t *item = (obs_sceneitem_t *)calldata_ptr(params, "item");
	if (!item)
		return;

	obs_source_t *source = obs_sceneitem_get_source(item);
	if (source) {
		TryControlPrismInteraction(source, false);
	}
}
