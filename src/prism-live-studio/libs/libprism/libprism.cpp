/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "libprism.h"

#include <atomic>
#include <mutex>
#include <private/qmetaobject_p.h>
#include <private/qobject_p.h>
#include <qabstractbutton.h>
#include <qaction.h>
#include <qcheckbox.h>
#include <qapplication.h>
#include <qcoreapplication.h>
#include <qreadwritelock.h>
#include <qprocess.h>
#include <qset.h>
#include <qsettings.h>
#include <qstyle.h>
#include <qthread.h>
#include <qwidget.h>

#if defined(Q_OS_WIN)
#include <Windows.h>
#include <objbase.h>
#include <shellapi.h>
#endif

#include <prism-version.h>
#include <liblog.h>
#include <libutils-api.h>
#include <libresource.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>

#include <action.h>

#include "Enums.h"
#include "InstanceManager.h"
#include "IStartupExecutor.h"
#include "EventBus.h"
#include "PLSAlertView.h"

#include "pls-net-url.inl"

extern void common_css_add_watched_dir();

namespace {
bool isWindowsHighContrastEnabled();
bool isWindowsHighContrastDarkTheme();

bool isSystemThemeId(const QString &themeId)
{
	return themeId == QStringLiteral("com.obsproject.System");
}

class SignalSpyCallback {
	enum class CallerType { AbstractButton, Action };
	static const QByteArray s_clickedMethod;
	static const QByteArray s_triggeredMethod;
	static QSignalSpyCallbackSet s_callbacks;
	static std::atomic_bool s_callbacksEnabled;

	// The callback is unregistered before the registry objects are destroyed.
	static QReadWriteLock &customObjectsLock()
	{
		static QReadWriteLock lock;
		return lock;
	}
	static QSet<QObject *> &customObjects()
	{
		static QSet<QObject *> objects;
		return objects;
	}

	static QString getString(const QObject *object, const char *name, const QString &defaultValue = {})
	{
		const auto value = object->property(name);
		return value.typeId() == QMetaType::QString ? value.toString() : defaultValue;
	}
	static QString getString(const QVariantHash &object, const QString &name)
	{
		const auto value = object.value(name);
		return value.typeId() == QMetaType::QString ? value.toString() : QString();
	}
	static bool isToplevel(const QObject *object)
	{
		return object->isWidgetType() && static_cast<const QWidget *>(object)->isWindow();
	}
	static QString moduleName(QObject *caller)
	{
		for (auto object = caller; object; object = object->parent()) {
			if (const auto name = getString(object, "ui-step.moduleName"); !name.isEmpty())
				return name;
			if (const auto name = getString(object, "log.moduleName"); !name.isEmpty())
				return name;
			if (isToplevel(object))
				break;
		}
		return QStringLiteral("libprism");
	}
	static QString controlName(QObject *object)
	{
		if (const auto name = object->objectName(); !name.isEmpty())
			return name;
		return getString(object, "text");
	}
	static QString controls(QObject *caller, const QString &controlFullname, const QString &configuredControls, const QString &additional)
	{
		if (!controlFullname.isEmpty())
			return controlFullname;
		QString result;
		for (auto object = caller; object; object = object->parent()) {
			QString name = QString::fromUtf8(object->metaObject()->className()) + '[' + controlName(object) + ']';
			result = result.isEmpty() ? name : name + QStringLiteral("->") + result;
			if (isToplevel(object))
				break;
		}
		if (!configuredControls.isEmpty())
			result += ' ' + configuredControls;
		if (!additional.isEmpty())
			result += ' ' + additional;
		return result;
	}
	static QString controls(QObject *caller)
	{
		return controls(caller, getString(caller, "ui-step.controlFullname"), getString(caller, "ui-step.controls"), getString(caller, "ui-step.additional"));
	}
	static QString actionData(CallerType type, QObject *caller)
	{
		if (type == CallerType::AbstractButton && caller->metaObject()->inherits(&QCheckBox::staticMetaObject))
			return static_cast<QCheckBox *>(caller)->isChecked() ? QStringLiteral("checked") : QStringLiteral("unchecked");
		if (type == CallerType::Action)
			return static_cast<QAction *>(caller)->text();
		return {};
	}
	static bool isButton(CallerType type, QMetaMethod &method, QString &action, QObject *caller, int index, const QByteArray &name)
	{
		method = QMetaObjectPrivate::signal(caller->metaObject(), index);
		if (method.name() != name)
			return false;
		action = getString(caller, "ui-step.action", QStringLiteral("Click"));
		if (const auto value = actionData(type, caller); !value.isEmpty())
			action += QStringLiteral(" <") + value + '>';
		return true;
	}
	static bool customUiStep(QObject *caller, int index, const QVariantHash &steps)
	{
		const auto method = QMetaObjectPrivate::signal(caller->metaObject(), index);
		const auto step = steps.value(QString::fromUtf8(method.name())).toHash();
		if (!step.value(QStringLiteral("customControl")).toBool())
			return false;
		const auto configuredModule = getString(step, QStringLiteral("moduleName"));
		const auto module = configuredModule.isEmpty() ? moduleName(caller) : configuredModule;
		const auto fullName = getString(step, QStringLiteral("controlFullname"));
		const auto configuredControls = getString(step, QStringLiteral("controls"));
		const auto additional = getString(step, QStringLiteral("additional"));
		const auto control = controls(caller, fullName, configuredControls, additional);
		auto action = getString(step, QStringLiteral("action"));
		const auto actionData = step.value(QStringLiteral("actionData")).value<pls_ui_step_action_data_t>();
		if (actionData) {
			const auto data = actionData().toString();
			if (!data.isEmpty())
				action += QStringLiteral(" <") + data + '>';
		}
		PLS_UI_STEP(module.toUtf8().constData(), control.toUtf8().constData(), action.toUtf8().constData());
		return true;
	}
	static bool isCustomObject(QObject *caller)
	{
		QReadLocker locker(&customObjectsLock());
		return customObjects().contains(caller);
	}
	static bool tryCustomUiStep(QObject *caller, int index)
	{
		const auto uiSteps = caller->property("ui-steps");
		if (uiSteps.typeId() != QMetaType::QVariantHash)
			return false;
		customUiStep(caller, index, uiSteps.toHash());
		return true;
	}
	static void signalBegin(QObject *caller, int index, void **)
	{
		if (!s_callbacksEnabled.load(std::memory_order_acquire))
			return;
		const auto app = QCoreApplication::instance();
		const auto appThread = app ? app->thread() : nullptr;
		if (pls_is_app_exiting() || !caller || !appThread ||
			QThread::currentThread() != appThread || caller->thread() != appThread)
			return;
		const auto meta = caller->metaObject();
		CallerType type;
		QByteArray signal;
		if (meta->inherits(&QAbstractButton::staticMetaObject)) {
			type = CallerType::AbstractButton;
			signal = s_clickedMethod;
		} else if (meta->inherits(&QAction::staticMetaObject)) {
			type = CallerType::Action;
			signal = s_triggeredMethod;
		} else {
			if (isCustomObject(caller))
				tryCustomUiStep(caller, index);
			return;
		}
		if (isCustomObject(caller) && tryCustomUiStep(caller, index))
			return;
		QMetaMethod method;
		QString action;
		if (isButton(type, method, action, caller, index, signal))
			PLS_UI_STEP(moduleName(caller).toUtf8().constData(), controls(caller).toUtf8().constData(), action.toUtf8().constData());
	}
public:
	~SignalSpyCallback() { unregisterCallbacks(); }
	static void unregisterCallbacks()
	{
		s_callbacksEnabled.store(false, std::memory_order_release);
	}
	static void registerCustomObject(QObject *object)
	{
		if (!object)
			return;

		bool inserted = false;
		{
			QWriteLocker locker(&customObjectsLock());
			inserted = !customObjects().contains(object);
			customObjects().insert(object);
		}

		if (inserted) {
			QObject::connect(object, &QObject::destroyed, object, [](QObject *destroyed) {
				QWriteLocker locker(&customObjectsLock());
				customObjects().remove(destroyed);
			});
		}
	}
	SignalSpyCallback() { qt_register_signal_spy_callbacks(&s_callbacks); }
};
const QByteArray SignalSpyCallback::s_clickedMethod("clicked");
const QByteArray SignalSpyCallback::s_triggeredMethod("triggered");
// Qt may have loaded this pointer before unregistering; keep the callback table alive beyond Initializer teardown.
QSignalSpyCallbackSet SignalSpyCallback::s_callbacks{SignalSpyCallback::signalBegin, nullptr, nullptr, nullptr};
std::atomic_bool SignalSpyCallback::s_callbacksEnabled{true};

void setUiStep(QObject *object, const QString &signalName, const QString &action, const pls_ui_step_action_data_t &actionData)
{
	auto steps = object->property("ui-steps").toHash();
	auto step = steps[signalName].toHash();
	step[QStringLiteral("customControl")] = true;
	step[QStringLiteral("action")] = action;
	if (actionData)
		step[QStringLiteral("actionData")] = QVariant::fromValue(actionData);
	else
		step.remove(QStringLiteral("actionData"));
	steps[signalName] = step;
	object->setProperty("ui-steps", steps);
	SignalSpyCallback::registerCustomObject(object);
}

QString restartTypeArgument(RestartAppType type)
{
	return shared_values::k_launcher_command_type + QString::number(static_cast<int>(type));
}

QStringList makeRestartArguments(RestartAppType type, const QStringList &arguments)
{
	QStringList restartArguments;
	if (type == RestartAppType::Logout || type == RestartAppType::Update) {
		restartArguments << restartTypeArgument(type);
	}
	restartArguments << shared_values::k_launcher_command_prism_pid + QString::number(QCoreApplication::applicationPid());

	const QString prismSubSession = pls_get_prism_subsession();
	if (!prismSubSession.isEmpty()) {
		restartArguments << shared_values::k_launcher_command_restarted_session + prismSubSession;
	}

	restartArguments << arguments;
	const QString disableUpdaterArgument = QStringLiteral("--disable-updater");
	if (!restartArguments.contains(disableUpdaterArgument))
		restartArguments.append(disableUpdaterArgument);
	return restartArguments;
}

#if defined(Q_OS_WIN)
bool startPrismAfterCurrentProcessDestroyed(RestartAppType type, const QStringList &arguments)
{
	const QString filePath = QCoreApplication::applicationDirPath() + QStringLiteral("/PRISMLiveStudio.exe");
	const QString params = arguments.join(' ');
	QObject::connect(qApp, &QApplication::destroyed, [filePath, params, type]() {
		PLS_INFO("RestartApp", "restart app requested. type=%d, param=%s", static_cast<int>(type), params.toUtf8().constData());

		SHELLEXECUTEINFO sei = {};
		sei.cbSize = sizeof(sei);
		sei.lpFile = reinterpret_cast<LPCWSTR>(filePath.utf16());
		sei.lpParameters = reinterpret_cast<LPCWSTR>(params.utf16());
		sei.nShow = SW_SHOWNORMAL;

		if (ShellExecuteEx(&sei)) {
			PLS_INFO("RestartApp", "successfully to call ShellExecuteEx() for restart PRISMLiveStudio.exe");
		} else {
			PLS_ERROR("RestartApp", "failed to call ShellExecuteEx() for restart PRISMLiveStudio.exe. error=%lu", GetLastError());
		}
	});
	return true;
}
#endif

void closeMainWindowForRestart(QWidget *mainView)
{
	if (mainView) {
		mainView->close();
		return;
	}

	PLS_INFO("RestartApp", "main window is nullptr, quit application for restart.");
	QCoreApplication::quit();
}


class OBSBasicAPI : public pls::IOBSBasicAPI {
	std::atomic<bool> m_isReady = false;
	pls::details::IOBSBasicPtr m_obsBasic = nullptr;

public:
	OBSBasicAPI() = default;
	~OBSBasicAPI() override = default;

	void resetOutputs() override
	{
		if (m_isReady)
			m_obsBasic->resetOutputs();
	}
	void reloadCurrentSceneCollection() override
	{
		if (m_isReady)
			m_obsBasic->reloadCurrentSceneCollection();
	}
	QString getCurrentSceneCollectionPath() const override { return m_isReady ? m_obsBasic->getCurrentSceneCollectionPath() : QString(); }
	void onExitApp() override
	{
		QList<QWidget *> dlgs;
		for (auto widget : QApplication::topLevelWidgets()) {
			if (widget->isModal()) {
				widget->setParent(nullptr);
				dlgs.append(widget);
			}
		}
		for (auto dlg : dlgs) {
			dlg->close();
		}
	}
	void setOBSBasic(pls::details::IOBSBasicPtr obsBasic) override
	{
		m_obsBasic = obsBasic;
		m_isReady = true;
		pls_set_app_is_exiting([obsBasic]() { return obsBasic->isClosing(); });
	}
};

class OBSAppAPI : public pls::IOBSAppAPI {
	std::atomic<bool> m_isReady = false;
	pls::details::IOBSAppPtr m_obsApp = nullptr;

public:
	OBSAppAPI() { init(); }
	~OBSAppAPI() override = default;

	QString getSystemLocale() const override { return m_isReady ? m_obsApp->getSystemLocale() : QString(); }

	void styleChanging() const override { pls_event_bus()->themeChanging(); }

	void init()
	{
		m_obsApp = pls_object_factory_create<pls::details::IOBSApp>(PLS_OBS_APP_OBJECT_ID);
		m_isReady = m_obsApp ? true : false;
	}
};

class OBSThemeAPI : public pls::IOBSThemeAPI {
	std::atomic<bool> m_isReady = false;
	pls::details::IOBSThemePtr m_obsTheme = nullptr;

public:
	OBSThemeAPI() { init(); }
	~OBSThemeAPI() override = default;

	QString id() const override { return m_isReady ? m_obsTheme->id() : QString(); }
	QString name() const override { return m_isReady ? m_obsTheme->name() : QString(); }
	bool isDark() const override
	{
		if (!m_isReady)
			return false;
#if defined(Q_OS_WIN)
		if (isSystemThemeId(m_obsTheme->id()))
			return isWindowsHighContrastEnabled() && isWindowsHighContrastDarkTheme();
#endif
		return m_obsTheme->isDark();
	}
	bool isLight() const override { return !isDark(); }
	bool isPrism() const override { return pls_is_equal(name(), QStringLiteral("PRISM"), Qt::CaseInsensitive); }
	QColor color(const QString &var, const QColor &defval) const override { return m_isReady ? m_obsTheme->color(var.startsWith(QStringLiteral("--")) ? var.mid(2) : var, defval) : defval; }
	int integer(const QString &var, int defval) const override { return qRound(number(var, defval)); }
	double number(const QString &var, double defval) const override
	{
		auto svalue = string(var, QString::number(defval, 'f', -1));
		if (svalue.isEmpty())
			return defval;

		auto bytes = svalue.toUtf8();
		char *endPos = nullptr;
		auto dvalue = strtod(bytes.constData(), &endPos);
		if (endPos == bytes.constData() || !std::isfinite(dvalue))
			return defval;
		return dvalue;
	}
	QString string(const QString &var, const QString &defval) const override
	{
		auto format = var.startsWith(QStringLiteral("--")) ? QStringLiteral("var(%1)") : QStringLiteral("var(--%1)");
		auto value = prepareCSS(QStringList{format.arg(var)}, defval).trimmed();
		return (!value.isEmpty()) ? value : defval;
	}
	QString prepareCSS(const QStringList &css, const QString &defval) const override { return m_isReady ? m_obsTheme->prepareCSS(css) : defval; }

	void init()
	{
		m_obsTheme = pls_object_factory_create<pls::details::IOBSTheme>(PLS_OBS_THEME_OBJECT_ID);
		m_isReady = m_obsTheme ? true : false;
	}
};

static std::atomic<bool> s_isRestartRequested{false};
static std::atomic<RestartAppType> s_restartAppType{RestartAppType::Direct};

static void onFrontendEvent(enum obs_frontend_event event, void *)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
	case OBS_FRONTEND_EVENT_PROFILE_CHANGED: {
		// Persist user.ini to disk after scene collection or profile change
		config_t *userConfig = obs_frontend_get_user_config();
		if (userConfig)
			config_save_safe(userConfig, "tmp", nullptr);
		break;
	}
	case OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN: {
		obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
		break;
	}
	default:
		break;
	}
}

class Initializer {
	SignalSpyCallback m_signalSpyCallback;
public:
	Initializer()
	{
		pls_qapp_construct();
		QObject::connect(qApp, &QApplication::aboutToQuit, []() {
			SignalSpyCallback::unregisterCallbacks();
			pls_qapp_deconstruct();
		});

		obs_frontend_add_event_callback(onFrontendEvent, nullptr);

		pls_register_instance(std::make_shared<OBSAppAPI>());
		pls_register_instance(std::make_shared<OBSThemeAPI>());
		pls_register_instance(std::make_shared<OBSBasicAPI>());
		pls_set_get_system_locale_cb([]() {
			if (auto obsAppAPI = pls_query_instance<pls::IOBSAppAPI>(pls::IID::OBSAppAPI); obsAppAPI)
				return obsAppAPI->getSystemLocale();
			return QString();
		});
		common_css_add_watched_dir();

		// Needed for EventBus enum payloads to work over queued connections.
		qRegisterMetaType<pls::PlatformId>();
	}

	static Initializer *initializer() { return &pls::Initializer<Initializer>::s_initializer; }
};
}

LIBPRISM_API void pls_start_resource_download()
{
	if (pls_get_qsetting_value(QStringLiteral("SkipResourceDownload"), false).toBool()) {
		PLS_INFO("libprism", "SkipResourceDownload flag is set, skipping resource download for debugging.");
		return;
	}

	pls::rsm::downloadJson();
}

LIBPRISM_API void pls_call_startup_executors()
{
	auto startupExecutors = pls_query_instances<pls::IStartupExecutor>(pls::IID::StartupExecutor);
	std::sort(startupExecutors.begin(), startupExecutors.end(), [](pls::IStartupExecutorPtr a, pls::IStartupExecutorPtr b) { return a->index() < b->index(); });
	for (auto startupExecutor : startupExecutors) {
		startupExecutor->execute().value();
	}
}

LIBPRISM_API bool pls_restart_app(QWidget *mainView, RestartAppType type, const QStringList &arguments)
{
#if defined(Q_OS_MACOS)
	Q_UNUSED(mainView)
	Q_UNUSED(type)
	Q_UNUSED(arguments)
	return false;
#else
	s_restartAppType.store(type);
	s_isRestartRequested.store(true);

	const QStringList restartArguments = makeRestartArguments(type, arguments);
#if defined(Q_OS_WIN)
	const bool started = startPrismAfterCurrentProcessDestroyed(type, restartArguments);
#else
	const bool started = QProcess::startDetached(QCoreApplication::applicationFilePath(), restartArguments, QCoreApplication::applicationDirPath());
#endif
	PLS_INFO("libprism", "restart app requested. type=%d, started=%s", static_cast<int>(type), started ? "true" : "false");
	if (started) {
		QPointer<QWidget> mainViewGuard = mainView;
		pls_async_call_mt([mainViewGuard]() { closeMainWindowForRestart(mainViewGuard.data()); });
	} else {
		s_isRestartRequested.store(false);
	}
	return started;
#endif
}

LIBPRISM_API QDialogButtonBox::StandardButton pls_alert_view(QWidget *parent, const QString &title, const QString &content, const QMap<QDialogButtonBox::StandardButton, QString> &buttons,
							     QDialogButtonBox::StandardButton defaultButton, bool dismissable)
{
	if (buttons.isEmpty())
		return QDialogButtonBox::NoButton;

	if (!qApp || qApp->thread() != QThread::currentThread()) {
		PLS_ERROR("libprism", "pls_alert_view must be called on the Qt GUI thread");
		Q_ASSERT_X(false, "pls_alert_view", "must be called on the Qt GUI thread");
		return QDialogButtonBox::NoButton;
	}

	PLSAlertView alertView(title, content, buttons, parent, defaultButton, dismissable);
	return alertView.execAlert();
}

LIBPRISM_API QDialogButtonBox::StandardButton pls_alert_view_with_parent_destroy_guard(QWidget *parent, const QString &title, const QString &content,
									const QMap<QDialogButtonBox::StandardButton, QString> &buttons,
									QDialogButtonBox::StandardButton defaultButton, bool dismissable)
{
	if (buttons.isEmpty())
		return QDialogButtonBox::NoButton;

	if (!qApp || qApp->thread() != QThread::currentThread()) {
		PLS_ERROR("libprism", "pls_alert_view_with_parent_destroy_guard must be called on the Qt GUI thread");
		Q_ASSERT_X(false, "pls_alert_view_with_parent_destroy_guard", "must be called on the Qt GUI thread");
		return QDialogButtonBox::NoButton;
	}

	QPointer<PLSAlertView> alert = new PLSAlertView(title, content, buttons, parent, defaultButton, dismissable);
	const auto result = alert->execAlert();
	if (alert)
		delete alert.data();
	return result;
}

LIBPRISM_API void pls_flush_style(QWidget *widget)
{
	if (auto style = widget->style(); style) {
		style->unpolish(widget);
		style->polish(widget);
	}
}
static void flush_children_style_recursively(const QObjectList &children, int deep = -1)
{
	for (QObject *child : children) {
		if (!child->isWidgetType())
			continue;

		pls_flush_style(static_cast<QWidget *>(child));
		if (deep != 0)
			flush_children_style_recursively(child->children(), deep - 1);
	}
}
LIBPRISM_API void pls_flush_style_recursively(QWidget *widget, int deep)
{
	pls_flush_style(widget);
	if (deep != 0)
		flush_children_style_recursively(widget->children(), deep - 1);
}
LIBPRISM_API void pls_flush_style(QWidget *widget, const char *propertyName, const QVariant &propertyValue)
{
	if (!pls_is_equal(widget->property(propertyName), propertyValue)) {
		widget->setProperty(propertyName, propertyValue);
		pls_flush_style(widget);
	}
}
LIBPRISM_API void pls_flush_style_if_visible(QWidget *widget, const char *propertyName, const QVariant &propertyValue)
{
	if (widget->isVisible() && !pls_is_equal(widget->property(propertyName), propertyValue))
		pls_flush_style(widget, propertyName, propertyValue);
}
LIBPRISM_API void pls_flush_style_recursively(QWidget *widget, const char *propertyName, const QVariant &propertyValue, int deep)
{
	if (!pls_is_equal(widget->property(propertyName), propertyValue)) {
		widget->setProperty(propertyName, propertyValue);
		pls_flush_style_recursively(widget, deep);
	}
}

LIBPRISM_API bool pls_is_dual_output_on()
{
	return pls::isDualOutputON();
}

LIBPRISM_API void pls_uistep_custom(QObject *object, const QString &signalName, const QString &action, const pls_ui_step_action_data_t &actionData)
{
	setUiStep(object, signalName, action, actionData);
}


namespace {
bool isWindowsHighContrastEnabled()
{
#if defined(Q_OS_WIN)
	HIGHCONTRAST highContrast = {};
	highContrast.cbSize = sizeof(highContrast);
	return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(highContrast), &highContrast, 0) && (highContrast.dwFlags & HCF_HIGHCONTRASTON);
#else
	return false;
#endif
}

bool isWindowsHighContrastDarkTheme()
{
#if defined(Q_OS_WIN)
	const COLORREF windowColor = GetSysColor(COLOR_WINDOW);
	// BT.601 luma weights classify customized contrast backgrounds without relying on a built-in theme color.
	constexpr int kLuminanceScale = 1000;
	constexpr int kDarkThemeLuminanceThreshold = 128 * kLuminanceScale;
	const int luminance = 299 * GetRValue(windowColor) + 587 * GetGValue(windowColor) + 114 * GetBValue(windowColor);
	return luminance < kDarkThemeLuminanceThreshold;
#else
	return false;
#endif
}
}

LIBPRISM_API bool pls_is_system_theme()
{
	if (const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme)
		return isSystemThemeId(theme->id());
	return false;
}

LIBPRISM_API QString pls_theme_resource_dir()
{
	if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme && theme->isLight())
		return QStringLiteral("Light");
	return QStringLiteral("Dark");
}

LIBPRISM_API QString pls_side_bar_icon_url(const QString &module, const QString &path)
{
	return QStringLiteral("%1:images/sidebar/%2/%3").arg(module, pls_theme_resource_dir(), path);
}

LIBPRISM_API QString pls_theme_button_style_sheet(const QString &module, const QString &offNormal, const QString &offHover, const QString &offClick, const QString &offDisable,
							  const QString &onNormal, const QString &onHover, const QString &onClick, const QString &onDisable)
{
	return QStringLiteral("QToolButton[checked=\"false\"] { image: url(%1); }"
			      "QToolButton[checked=\"false\"]:hover { image: url(%2); }"
			      "QToolButton[checked=\"false\"]:pressed { image: url(%3); }"
			      "QToolButton[checked=\"false\"]:disabled { image: url(%4); }"
			      "QToolButton[checked=\"true\"] { image: url(%5); }"
			      "QToolButton[checked=\"true\"]:hover { image: url(%6); }"
			      "QToolButton[checked=\"true\"]:pressed { image: url(%7); }"
			      "QToolButton[checked=\"true\"]:disabled { image: url(%8); }")
		.arg(QStringLiteral("%1:images/%2/%3").arg(module, pls_theme_resource_dir(), offNormal), QStringLiteral("%1:images/%2/%3").arg(module, pls_theme_resource_dir(), offHover),
		     QStringLiteral("%1:images/%2/%3").arg(module, pls_theme_resource_dir(), offClick), QStringLiteral("%1:images/%2/%3").arg(module, pls_theme_resource_dir(), offDisable),
		     QStringLiteral("%1:images/%2/%3").arg(module, pls_theme_resource_dir(), onNormal), QStringLiteral("%1:images/%2/%3").arg(module, pls_theme_resource_dir(), onHover),
		     QStringLiteral("%1:images/%2/%3").arg(module, pls_theme_resource_dir(), onClick), QStringLiteral("%1:images/%2/%3").arg(module, pls_theme_resource_dir(), onDisable));
}

LIBPRISM_API QString pls_side_bar_button_style_sheet(const QString &module, const QString &offNormal, const QString &offHover, const QString &offClick, const QString &offDisable,
						     const QString &onNormal, const QString &onHover, const QString &onClick, const QString &onDisable)
{
	return QStringLiteral("QToolButton[checked=\"false\"] { image: url(%1); }"
			      "QToolButton[checked=\"false\"]:hover { image: url(%2); }"
			      "QToolButton[checked=\"false\"]:pressed { image: url(%3); }"
			      "QToolButton[checked=\"false\"]:disabled { image: url(%4); }"
			      "QToolButton[checked=\"true\"] { image: url(%5); }"
			      "QToolButton[checked=\"true\"]:hover { image: url(%6); }"
			      "QToolButton[checked=\"true\"]:pressed { image: url(%7); }"
			      "QToolButton[checked=\"true\"]:disabled { image: url(%8); }")
		.arg(pls_side_bar_icon_url(module, offNormal), pls_side_bar_icon_url(module, offHover), pls_side_bar_icon_url(module, offClick), pls_side_bar_icon_url(module, offDisable),
		     pls_side_bar_icon_url(module, onNormal), pls_side_bar_icon_url(module, onHover), pls_side_bar_icon_url(module, onClick), pls_side_bar_icon_url(module, onDisable));
}
