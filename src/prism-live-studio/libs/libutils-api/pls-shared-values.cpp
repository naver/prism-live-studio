/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "pls-shared-values.h"
#include "QVariant"

LIBUTILSAPI_API bool pls_is_init_exit_code(PLSCode::init_exception_code code)
{
	if (PLSCode::init_exception_code::init_code_min < code && code < PLSCode::init_exception_code::init_code_max)
		return true;
	else
		return false;
}

LIBUTILSAPI_API QString pls_get_init_exit_code_str(init_exception_code code)
{
	return QVariant::fromValue(code).toString();
}

namespace shared_values {

LIBUTILSAPI_API const QString errorContent = "context";
LIBUTILSAPI_API const QString errorTitle = "location";
LIBUTILSAPI_API const QString errorTime = "timestamp";

LIBUTILSAPI_API const QString k_launcher_command_type = "--from-type=";
LIBUTILSAPI_API const QString k_launcher_command_normal = "normal-start";
LIBUTILSAPI_API const QString k_launcher_command_restart = "restart";
LIBUTILSAPI_API const QString k_launcher_command_update = "update";
LIBUTILSAPI_API const QString k_launcher_command_launcher = "launcher";

LIBUTILSAPI_API const QString k_launcher_command_log_prism_session = "--log-prism-session=";
LIBUTILSAPI_API const QString k_launcher_command_running_path = "--running-path=";
LIBUTILSAPI_API const QString k_launcher_command_log_sub_prism_session = "--log-prism-sub-session=";
LIBUTILSAPI_API const int k_task_crash_return_code = 2;
LIBUTILSAPI_API const QString k_launcher_command_restarted_session = "--log-restarted-prism-session=";
LIBUTILSAPI_API const QString k_launcher_command_log_process_ids = "--log-process-ids=";
LIBUTILSAPI_API const QString k_launcher_command_prism_pid = "--prism-pid=";
LIBUTILSAPI_API const QString k_launcher_command_loading_app_pid = "--loading-app-pid=";
LIBUTILSAPI_API const QString k_launcher_command_locale = "--locale=";
LIBUTILSAPI_API const QString k_launcher_command_parent_geometry = "--geometry=";
}
