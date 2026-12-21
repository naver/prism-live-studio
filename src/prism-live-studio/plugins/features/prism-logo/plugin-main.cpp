/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <FrontendStreamingState.h>
#include <optional>

#include <qglobal.h>
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <libprism.h>
#include <libutils-api.h>
#include <EventBus.h>
#include <InstanceManager.h>
#include "PLSBlockDump.h"

#include <qapplication.h>
#include <qabstractnativeeventfilter.h>
#include <qevent.h>
#include <qmainwindow.h>
#include <qtimer.h>
#include <qpointer.h>
#include <qsystemtrayicon.h>
#include <qwidget.h>
#include <qobject.h>

#if defined(Q_OS_WIN)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "PLSAppBehavior.h"

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM logo";
}

static QIcon s_trayLogo;
static AppEvent *s_appEvent = nullptr;

#if defined(Q_OS_WIN)
static bool readSettingName(LPARAM value, QString &settingName)
{
	constexpr size_t kMaxSettingNameLength = 64;
	wchar_t buffer[kMaxSettingNameLength + 1] = {};
	const auto source = static_cast<ULONG_PTR>(value);

	for (size_t index = 0; index < kMaxSettingNameLength; ++index) {
		SIZE_T bytesRead = 0;
		const auto *character = reinterpret_cast<const void *>(source + index * sizeof(buffer[index]));
		if (!ReadProcessMemory(GetCurrentProcess(), character, buffer + index, sizeof(buffer[index]), &bytesRead) || bytesRead != sizeof(buffer[index]))
			return false;
		if (buffer[index] == L'\0') {
			settingName = QString::fromWCharArray(buffer, static_cast<int>(index));
			return true;
		}
	}

	return false;
}

static bool isThemeSettingChange(const MSG &message)
{
	if (message.wParam == SPI_SETHIGHCONTRAST)
		return true;
	if (message.wParam != 0 || !message.lParam)
		return false;

	QString settingName;
	if (!readSettingName(message.lParam, settingName))
		return false;

	return settingName.compare(QStringLiteral("ImmersiveColorSet"), Qt::CaseInsensitive) == 0 ||
	       settingName.compare(QStringLiteral("WindowsThemeElement"), Qt::CaseInsensitive) == 0 ||
	       settingName.compare(QStringLiteral("HighContrast"), Qt::CaseInsensitive) == 0;
}

class SystemThemeChangeFilter final : public QObject, public QAbstractNativeEventFilter {
public:
	explicit SystemThemeChangeFilter(QObject *parent) : QObject(parent)
	{
		if (const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme && pls_is_system_theme())
			m_lastSystemThemeDark = theme->isDark();

		connect(pls_event_bus(), &pls::EventBus::themeChanged, this, [this](const QString &, bool dark) {
			if (pls_is_system_theme())
				m_lastSystemThemeDark = dark;
			else
				m_lastSystemThemeDark.reset();
		});

		m_refreshTimer.setSingleShot(true);
		m_refreshTimer.setInterval(200);
		connect(&m_refreshTimer, &QTimer::timeout, this, [this]() {
			const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
			if (!theme || !pls_is_system_theme())
				return;

			const bool dark = theme->isDark();
			if (!m_lastSystemThemeDark.has_value() || m_lastSystemThemeDark.value() == dark) {
				m_lastSystemThemeDark = dark;
				return;
			}

			m_lastSystemThemeDark = dark;
			pls_event_bus()->themeChanging();
			pls_event_bus()->themeChanged(theme->name(), dark);
		});
	}

	bool nativeEventFilter(const QByteArray &, void *message, qintptr *) override
	{
		if (!message)
			return false;

		const auto *nativeMessage = static_cast<const MSG *>(message);
		switch (nativeMessage->message) {
		case WM_SETTINGCHANGE:
			if (isThemeSettingChange(*nativeMessage))
				m_refreshTimer.start();
			break;
		case WM_SYSCOLORCHANGE:
		case WM_THEMECHANGED:
			m_refreshTimer.start();
			break;
		default:
			break;
		}
		return false;
	}

private:
	std::optional<bool> m_lastSystemThemeDark;
	QTimer m_refreshTimer;
};

static SystemThemeChangeFilter *s_systemThemeChangeFilter = nullptr;
#endif

static void on_frontend_event(enum obs_frontend_event event, void *)
{
	pls::observeStreamingEvent(event);
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING: {
		if (auto trayIcon = (QSystemTrayIcon *)obs_frontend_get_system_tray(); trayIcon) {
			trayIcon->setIcon(s_trayLogo);
			trayIcon->setToolTip(QStringLiteral("PRISM Live Studio"));
		}
		pls_async_call_mt([]() { pls_call_startup_executors(); });
	} break;
	case OBS_FRONTEND_EVENT_THEME_CHANGED:
		if (auto obsTheme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); obsTheme)
			pls_event_bus()->themeChanged(obsTheme->name(), obsTheme->isDark());
		break;
	default:
		break;
	}
}

const char *obs_module_name()
{
	return "prism-logo";
}

bool obs_module_load(void)
{
	pls_init_css();
	s_trayLogo = QIcon(":/resources/images/PRISMLiveStudio.ico");
	auto mainWindow = (QMainWindow *)obs_frontend_get_main_window();
	mainWindow->setWindowIcon(QIcon(":/res/images/PRISMLiveStudioIcon.svg"));
	mainWindow->setAttribute(Qt::WA_AlwaysShowToolTips);
	obs_frontend_add_event_callback(on_frontend_event, nullptr);

	s_appEvent = new AppEvent();
	qApp->installEventFilter(s_appEvent);

#if defined(Q_OS_WIN)
	s_systemThemeChangeFilter = new SystemThemeChangeFilter(qApp);
	qApp->installNativeEventFilter(s_systemThemeChangeFilter);
#endif

	PLSBlockDump::Instance()->StartMonitor();
	return true;
}
void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(on_frontend_event, nullptr);
	PLSBlockDump::Instance()->StopMonitor();
	qApp->removeEventFilter(s_appEvent);
	delete s_appEvent;
	s_appEvent = nullptr;
#if defined(Q_OS_WIN)
	qApp->removeNativeEventFilter(s_systemThemeChangeFilter);
	delete s_systemThemeChangeFilter;
	s_systemThemeChangeFilter = nullptr;
#endif
}
