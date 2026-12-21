/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLUGINAPI_H
#define PLUGINAPI_H

#include <atomic>
#include <cstring>
#include <stdexcept>

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <obs.hpp>
#include <util/config-file.h>
#include <util/platform.h>

#include <qfilesystemwatcher.h>
#include <qdialog.h>
#include <qevent.h>
#include <qpushbutton.h>
#include <qwidget.h>

#include "PluginAPI_c.h"
#include "IChannelDashboard.h"
#include "InstanceManager.h"
#include "IOBSBasicAPI.h"
#include "IOBSThemeAPI.h"
#include "IOBSAppAPI.h"
#include "liblog.h"

// clang-format off
#define PLS_DECLARE_MODULE() \
MODULE_EXPORT pls::InstanceManager *pls_module_get_instance_manager(void) \
	{ return pls_instance_manager(); } \
MODULE_EXPORT void *pls_module_query_instance_by_iid(PLSIID iid) \
	{ return pls_query_instance_by_iid(iid); }

#define pls_module_instance_manager() _get_module_instance_manager()
#define PLS_OBS_APP_OBJECT_ID "PLS.OID.OBSApp"
#define PLS_OBS_THEME_OBJECT_ID "PLS.OID.OBSTheme"
// clang-format on

inline pls::InstanceManager *_get_module_instance_manager()
{
	using get_instance_manager_t = pls::InstanceManager *(*)(void);

	if (void *lib = _get_any_module_lib(); !lib)
		return nullptr;
	else if (auto get_instance_manager = (get_instance_manager_t)os_dlsym(lib, "pls_module_get_instance_manager"); get_instance_manager)
		return get_instance_manager();
	else
		return nullptr;
}
template<typename IIF, typename... Keys> std::shared_ptr<IIF> pls_module_query_instance(Keys &&...keys)
{
	if (auto instance_manager = pls_module_instance_manager(); instance_manager)
		return pls_dynamic_cast<IIF>(instance_manager->queryInstance(std::forward<Keys>(keys)...));
	else
		return nullptr;
}
template<typename IIF, typename... Keys> QList<std::shared_ptr<IIF>> pls_module_query_instances(Keys &&...keys)
{
	if (auto instance_manager = pls_module_instance_manager(); instance_manager)
		return pls_dynamic_cast<IIF>(instance_manager->queryInstances(std::forward<Keys>(keys)...));
	else
		return nullptr;
}
inline bool pls_is_prism_module(obs_module_t *mod)
{
	if (!mod)
		return false;

	void *lib = obs_get_module_lib(mod);
	if (!lib)
		return false;

	void *pls_module_get_instance_manager = os_dlsym(lib, "pls_module_get_instance_manager");
	if (!pls_module_get_instance_manager)
		return false;
	return true;
}
inline bool pls_is_prism_module(const char *name)
{
	return pls_is_prism_module(obs_get_module(name));
}

namespace pls {
inline bool isDualOutputON()
{
	calldata_t data;
	calldata_init(&data);
	const bool called = proc_handler_call(obs_get_proc_handler(), "prism_dual_output_get_enabled", &data);
	const bool enabled = called && calldata_bool(&data, "enabled");
	calldata_free(&data);
	return enabled;
}

}
template<typename TOAuth, typename TOBSBasicControls, typename TOBSBasic> class OBSBasicPtr : public pls::details::IOBSBasic {
	std::atomic<bool> m_isClosing;
	QPointer<TOBSBasic> m_obsBasic;

public:
	OBSBasicPtr(TOBSBasic *obsBasic) : m_isClosing{false}, m_obsBasic{obsBasic} {}
	~OBSBasicPtr() override = default;

	void mainWindowClosed()
	{
		m_isClosing = true;
		m_obsBasic.clear();
	}
	bool isClosing() const override
	{
		if (m_isClosing || !m_obsBasic)
			return true;
		return m_obsBasic->isClosing();
	}
	void resetOutputs() override
	{
		if (m_isClosing || !m_obsBasic)
			return;
		m_obsBasic->ResetOutputs();
	}
	void reloadCurrentSceneCollection() override
	{
		if (m_isClosing || !m_obsBasic)
			return;
		// A template install replaces the current collection's file and reloads it in
		// place.  Treat that as a collection transition so feature modules release
		// references to the outgoing scene data before OBS clears it.
		m_obsBasic->OnEvent(OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING);
		m_obsBasic->ActivateSceneCollection(m_obsBasic->GetCurrentSceneCollection());
	}
	QString getCurrentSceneCollectionPath() const override
	{
		if (m_isClosing || !m_obsBasic)
			return {};
		try {
			const auto path = m_obsBasic->GetCurrentSceneCollection().getFilePathString();
			return QString::fromUtf8(path.c_str());
		} catch (const std::exception &error) {
			blog(LOG_WARNING, "Could not get current scene collection path: %s", error.what());
			return {};
		}
	}
};
template<typename TOAuth, typename TOBSBasicControls, typename TOBSBasic> bool pls_check_core_modules(TOBSBasic *obsBasic)
{
	if (!_check_core_modules())
		return false;
	else if (auto obsBasicAPI = pls_module_query_instance<pls::IOBSBasicAPI>(pls::IID::OBSBasicAPI); obsBasicAPI) {
		auto obsBasicPtr = std::make_shared<OBSBasicPtr<TOAuth, TOBSBasicControls, TOBSBasic>>(obsBasic);
		QObject::connect(obsBasic, &TOBSBasic::mainWindowClosed, obsBasic, [obsBasicPtr]() { obsBasicPtr->mainWindowClosed(); }, Qt::DirectConnection);
		obsBasicAPI->setOBSBasic(obsBasicPtr);
		return true;
	}
	blog(LOG_ERROR, "Required PRISM OBSBasic API is unavailable after core module loading");
	return false;
}
template<typename TOBSApp, typename TGetPreferredLocales> class OBSAppPtr : public pls::details::IOBSApp {
	QPointer<TOBSApp> m_obsApp;
	TGetPreferredLocales m_getPreferredLocales;

public:
	OBSAppPtr(TOBSApp *obsApp, TGetPreferredLocales getPreferredLocales) : m_obsApp(obsApp), m_getPreferredLocales(getPreferredLocales)
	{
		QObject::connect(obsApp, &TOBSApp::StyleChanging, obsApp, onStyleChanging, Qt::DirectConnection);
	}
	~OBSAppPtr() override = default;

	static void onStyleChanging()
	{
		if (auto obsAppAPI = pls_module_query_instance<pls::IOBSAppAPI>(pls::IID::OBSAppAPI); obsAppAPI)
			obsAppAPI->styleChanging();
	}

	QString getSystemLocale() const override
	{
		if (!m_getPreferredLocales)
			return QString();
		else if (auto locales = m_getPreferredLocales(); !locales.empty())
			return QString::fromStdString(locales[0]);
		return QString();
	}
};
template<typename TOBSApp> class OBSThemePtr : public pls::details::IOBSTheme {
	QPointer<TOBSApp> m_obsApp;

public:
	OBSThemePtr(TOBSApp *obsApp) : m_obsApp(obsApp) {}
	~OBSThemePtr() override = default;

	QString id() const override
	{
		if (auto theme = m_obsApp->GetTheme(); theme)
			return theme->id;
		return QString();
	}
	QString name() const override
	{
		if (auto theme = m_obsApp->GetTheme(); theme)
			return theme->name;
		return QString();
	}
	bool isDark() const override { return m_obsApp->IsThemeDark(); }
	QColor color(const QString &var, const QColor &defval) const override { return m_obsApp->GetThemeColor(var, defval); }
	QString prepareCSS(const QStringList &css) const override { return m_obsApp->PrepareCSS(css); }
};
template<typename TOBSApp, typename TGetPreferredLocales> void pls_obs_app(TOBSApp *obsApp, TGetPreferredLocales getPreferredLocales)
{
	pls_object_factory_add(PLS_OBS_APP_OBJECT_ID,
			       [obsApp, getPreferredLocales]() -> pls::IObjectPtr { return std::make_shared<OBSAppPtr<TOBSApp, TGetPreferredLocales>>(obsApp, getPreferredLocales); });
	pls_object_factory_add(PLS_OBS_THEME_OBJECT_ID, [obsApp, getPreferredLocales]() -> pls::IObjectPtr { return std::make_shared<OBSThemePtr<TOBSApp>>(obsApp); });
}

#endif // PLUGINAPI_H
