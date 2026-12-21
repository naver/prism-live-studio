/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef LIBPRISM_H
#define LIBPRISM_H

#include <functional>
#include <qdialogbuttonbox.h>
#include <qmap.h>
#include <qpointer.h>
#include <qstringlist.h>
#include <qtoolbar.h>
#include <qvariant.h>

#include "EventBus.h"
#include "PluginAPI.h"
#include "PluginCSS.h"
#include "libprism-globals.h"
#include "pls-shared-values.h"

class QWidget;
class QObject;

using pls_ui_step_action_data_t = std::function<QVariant()>;
Q_DECLARE_METATYPE(pls_ui_step_action_data_t)

constexpr int PLS_SIDEBAR_WIDTH = 52;

LIBPRISM_API void pls_call_startup_executors();
LIBPRISM_API bool pls_restart_app(QWidget *mainView, RestartAppType type = RestartAppType::Direct, const QStringList &arguments = {});

// dismissable=false hides the title-bar close button and makes Esc / Alt+F4 no-ops, so the
// alert can only be answered with one of its buttons.
LIBPRISM_API QDialogButtonBox::StandardButton pls_alert_view(QWidget *parent, const QString &title, const QString &content, const QMap<QDialogButtonBox::StandardButton, QString> &buttons,
							     QDialogButtonBox::StandardButton defaultButton = QDialogButtonBox::NoButton, bool dismissable = true);
// Heap-backed variant for callers whose parent may be destroyed while the modal event loop is active.
LIBPRISM_API QDialogButtonBox::StandardButton pls_alert_view_with_parent_destroy_guard(
	QWidget *parent, const QString &title, const QString &content, const QMap<QDialogButtonBox::StandardButton, QString> &buttons,
	QDialogButtonBox::StandardButton defaultButton = QDialogButtonBox::NoButton, bool dismissable = true);

LIBPRISM_API void pls_flush_style(QWidget *widget);
LIBPRISM_API void pls_flush_style_recursively(QWidget *widget, int deep = -1);
LIBPRISM_API void pls_flush_style(QWidget *widget, const char *propertyName, const QVariant &propertyValue);
LIBPRISM_API void pls_flush_style_if_visible(QWidget *widget, const char *propertyName, const QVariant &propertyValue);
LIBPRISM_API void pls_flush_style_recursively(QWidget *widget, const char *propertyName, const QVariant &propertyValue, int deep = -1);

LIBPRISM_API bool pls_is_dual_output_on();

LIBPRISM_API void pls_start_resource_download();

// Returns whether the current OBS theme is System.
LIBPRISM_API bool pls_is_system_theme();
// Returns the resource directory used by the current OBS theme.
LIBPRISM_API QString pls_theme_resource_dir();
LIBPRISM_API QString pls_theme_button_style_sheet(const QString &module, const QString &offNormal, const QString &offHover, const QString &offClick, const QString &offDisable,
							 const QString &onNormal, const QString &onHover, const QString &onClick, const QString &onDisable);
LIBPRISM_API QString pls_side_bar_icon_url(const QString &module, const QString &path);
LIBPRISM_API QString pls_side_bar_button_style_sheet(const QString &module, const QString &offNormal, const QString &offHover, const QString &offClick, const QString &offDisable,
							     const QString &onNormal, const QString &onHover, const QString &onClick, const QString &onDisable);

LIBPRISM_API void pls_uistep_custom(QObject *object, const QString &signalName, const QString &action,
							const pls_ui_step_action_data_t &actionData = {});


#endif // LIBPRISM_H
