/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#if !defined(LIBLOG_H)
#define LIBLOG_H

#include <stdarg.h>
#include <stdint.h>
#include <utility>
#include <chrono>
#include <map>
#include <string>
#include <vector>
#include <libutils-api.h>

#include "action.h"

#ifdef Q_OS_WIN
#ifdef LIBLOG_LIB
#define LIBLOG_API __declspec(dllexport)
#else
#define LIBLOG_API __declspec(dllimport)
#endif
#else
#define LIBLOG_API
#endif

enum pls_log_level_t {
	PLS_LOG_ERROR,   // error
	PLS_LOG_WARN,    // warning
	PLS_LOG_INFO,    // information
	PLS_LOG_DEBUG,   // debug
	PLS_LOG_UI_STEP, // ui step
	PLS_LOG_PERF,    // performance stats
};

template<typename K, typename V> using map_t = std::map<K, V>;

/**
  * log handler
  * param:
  *     [in] kr: kr
  *     [in] log_level: log level
  *     [in] module_name: module name
  *     [in] time: log time
  *     [in] tid: thread id
  *     [in] file_name: file name
  *     [in] file_line: file line
  *     [in] message: message string
  *     [in] param:  transfer pls_set_log_handler second param
  */
using pls_log_handler_t = void (*)(bool kr, pls_log_level_t log_level, const char *module_name, const pls_datetime_t &time, uint32_t tid, const char *file_name, int file_line, const char *message,
				   void *param);

/**
  * ui step log handler
  * param:
  *     [in] module_name: module name
  *     [in] time: log time
  *     [in] tid: thread id
  *     [in] controls: trigger controls
  *     [in] action: trigger action
  *     [in] file_name: file name
  *     [in] file_line: file line
  *     [in] param:  transfer pls_set_ui_step_log_handler second param
  */
using pls_ui_step_log_handler_t = void (*)(const char *module_name, const pls_datetime_t &time, uint32_t tid, const char *controls, const char *action, const char *file_name, int file_line,
					   void *param);

// Standalone tools can select their own local log file. Plugins use the OBS log.
LIBLOG_API QString pls_redact_local_log(QString message);
LIBLOG_API bool pls_open_local_log_file(const QString &path);

/**
  * log cleanup
  */
LIBLOG_API void pls_log_cleanup();

/**
  * convert structured log fields
  */
LIBLOG_API std::vector<std::pair<QByteArray, QByteArray>> pls_to_fields(const std::vector<std::pair<QString, QString>> &fields);
LIBLOG_API std::vector<std::pair<const char *, const char *>> pls_to_fields(const std::vector<std::pair<QByteArray, QByteArray>> &fields);
LIBLOG_API std::vector<std::pair<const char *, const char *>> pls_to_fields(const std::vector<std::pair<std::string, std::string>> &fields);
LIBLOG_API const std::vector<std::pair<const char *, const char *>> &pls_to_fields(const std::vector<std::pair<const char *, const char *>> &fields);
LIBLOG_API std::vector<std::pair<const char *, const char *>> &pls_to_fields(std::vector<std::pair<const char *, const char *>> &result, const std::vector<std::pair<QByteArray, QByteArray>> &fields);
LIBLOG_API std::vector<std::pair<const char *, const char *>> &pls_to_fields(std::vector<std::pair<const char *, const char *>> &result,
									     const std::vector<std::pair<std::string, std::string>> &fields);
LIBLOG_API std::vector<std::pair<const char *, const char *>> pls_join_fields(std::vector<std::pair<const char *, const char *>> &&fields, const std::vector<std::pair<QByteArray, QByteArray>> &extra);

/**
  * set custom log handler
  * param:
  *     [in] handler: log handler
  *     [in] param: extern param
  */
LIBLOG_API void pls_set_log_handler(pls_log_handler_t handler, void *param);
/**
  * get log handler
  * param:
  *     [out] handler: log handler
  *     [out] param: extern param
  */
LIBLOG_API void pls_get_log_handler(pls_log_handler_t *handler, void **param);
/**
  * reset log handler
  */
LIBLOG_API void pls_reset_log_handler();

/**
  * print log
  * param:
  *     [in] log_level: log level
  *     [in] module_name: module name
  *     [in] file_name: file name
  *     [in] file_line: file line
  *     [in] format: format string
  *     [in] args: variadic params
  */
LIBLOG_API void pls_logva(bool kr, pls_log_level_t log_level, const char *module_name, const char *file_name, int file_line, int arg_count, const char *format, va_list args);

/**
  * print log
  * param:
  *     [in] log_level: log level
  *     [in] module_name: module name
  *     [in] file_name: file name
  *     [in] file_line: file line
  *     [in] fields: custom log field, example: {{"key1", "value1"}, {"key2", "value2"}}
  *     [in] format: format string
  *     [in] args: variadic params
  */
LIBLOG_API void pls_logvaex(bool kr, pls_log_level_t log_level, const char *module_name, const char *file_name, int file_line, const std::vector<std::pair<const char *, const char *>> &fields,
			    int arg_count, const char *format, va_list args);

/**
  * print log
  * param:
  *     [in] log_level: log level
  *     [in] module_name: module name
  *     [in] file_name: file name
  *     [in] file_line: file line
  *     [in] format: format string
  *     [in] ...: variadic params
  */
LIBLOG_API void pls_log(bool kr, pls_log_level_t log_level, const char *module_name, const char *file_name, int file_line, int arg_count, const char *format, ...);
template<typename... Args> void pls_log(bool kr, pls_log_level_t log_level, const char *module_name, const char *file_name, int file_line, const char *format, Args &&...args)
{
	pls_log(kr, log_level, module_name, file_name, file_line, sizeof...(Args), format, std::forward<Args>(args)...);
}

/**
  * print log
  * param:
  *     [in] log_level: log level
  *     [in] module_name: module name
  *     [in] file_name: file name
  *     [in] file_line: file line
  *     [in] fields: custom log field, example: {{"key1", "value1"}, {"key2", "value2"}}
  *     [in] field_count: custom log field count
  *     [in] format: format string
  *     [in] ...: variadic params
  */
LIBLOG_API void pls_logex(bool kr, pls_log_level_t log_level, const char *module_name, const char *file_name, int file_line, const std::vector<std::pair<const char *, const char *>> &fields,
			  int arg_count, const char *format, ...);
template<typename... Args>
void pls_logex(bool kr, pls_log_level_t log_level, const char *module_name, const char *file_name, int file_line, const std::vector<std::pair<const char *, const char *>> &fields, const char *format,
	       Args &&...args)
{
	pls_logex(kr, log_level, module_name, file_name, file_line, fields, sizeof...(Args), format, std::forward<Args>(args)...);
}

/**
  * print error log
  * param:
  *     [in] module_name: module name
  *     [in] file_name: file name
  *     [in] file_line: file line
  *     [in] format: format string
  *     [in] ...: variadic params
  */
LIBLOG_API void pls_error(bool kr, const char *module_name, const char *file_name, int file_line, int arg_count, const char *format, ...);
template<typename... Args> void pls_error(bool kr, const char *module_name, const char *file_name, int file_line, const char *format, Args &&...args)
{
	pls_error(kr, module_name, file_name, file_line, sizeof...(Args), format, std::forward<Args>(args)...);
}

/**
  * print warn log
  * param:
  *     [in] module_name: module name
  *     [in] file_name: file name
  *     [in] file_line: file line
  *     [in] format: format string
  *     [in] ...: variadic params
  */
LIBLOG_API void pls_warn(bool kr, const char *module_name, const char *file_name, int file_line, int arg_count, const char *format, ...);
template<typename... Args> void pls_warn(bool kr, const char *module_name, const char *file_name, int file_line, const char *format, Args &&...args)
{
	pls_warn(kr, module_name, file_name, file_line, sizeof...(Args), format, std::forward<Args>(args)...);
}

/**
  * print info log
  * param:
  *     [in] module_name: module name
  *     [in] file_name: file name
  *     [in] file_line: file line
  *     [in] format: format string
  *     [in] ...: variadic params
  */
LIBLOG_API void pls_info(bool kr, const char *module_name, const char *file_name, int file_line, int arg_count, const char *format, ...);
template<typename... Args> void pls_info(bool kr, const char *module_name, const char *file_name, int file_line, const char *format, Args &&...args)
{
	pls_info(kr, module_name, file_name, file_line, sizeof...(Args), format, std::forward<Args>(args)...);
}

/**
  * print debug log
  * param:
  *     [in] module_name: module name
  *     [in] file_name: file name
  *     [in] file_line: file line
  *     [in] format: format string
  *     [in] ...: variadic params
  */
LIBLOG_API void pls_debug(bool kr, const char *module_name, const char *file_name, int file_line, int arg_count, const char *format, ...);
template<typename... Args> void pls_debug(bool kr, const char *module_name, const char *file_name, int file_line, const char *format, Args &&...args)
{
	pls_debug(kr, module_name, file_name, file_line, sizeof...(Args), format, std::forward<Args>(args)...);
}

/**
  * print ui step log
  * param:
  *     [in] module_name: module name
  *     [in] controls: trigger controls
  *     [in] action: trigger action
  *     [in] file_name: file name
  *     [in] file_line: file line
  */
LIBLOG_API void pls_ui_step(bool kr, const char *module_name, const char *controls, const char *action, const char *file_name, int file_line);
/**
  * print ui step log
  * param:
  *     [in] module_name: module name
  *     [in] controls: trigger controls
  *     [in] action: trigger action
  *     [in] file_name: file name
  *     [in] file_line: file line
  *     [in] fields: custom log field, example: {{"key1", "value1"}, {"key2", "value2"}}
  *     [in] field_count: custom log field count
  */
LIBLOG_API void pls_ui_stepex(bool kr, const char *module_name, const char *controls, const char *action, const char *file_name, int file_line,
			      const std::vector<std::pair<const char *, const char *>> &fields);

/**
  * print perf log
  * param:
  *     [in] module_name: module name
  *     [in] file_name: file name
  *     [in] file_line: file line
  *     [in] format: format string
  *     [in] ...: variadic params
  */
LIBLOG_API void pls_perf(bool kr, const char *module_name, const char *file_name, int file_line, int arg_count, const char *format, ...);
template<typename... Args> void pls_perf(bool kr, const char *module_name, const char *file_name, int file_line, const char *format, Args &&...args)
{
	pls_perf(kr, module_name, file_name, file_line, sizeof...(Args), format, std::forward<Args>(args)...);
}

/**
  * print log
  * param:
  *     [in] log_level: log level
  *     [in] module_name: module name
  *     [in] format: format string
  *     [in] ...: variadic params
  */
#define PLS_LOG(log_level, module_name, format, ...) pls_log(false, log_level, module_name, __FILE__, __LINE__, format, ##__VA_ARGS__)
#define PLS_LOG_KR(log_level, module_name, format, ...) pls_log(true, log_level, module_name, __FILE__, __LINE__, format, ##__VA_ARGS__)

/**
  * print log
  * param:
  *     [in] log_level: log level
  *     [in] module_name: module name
  *     [in] fields: custom log field, example: {{"key1", "value1"}, {"key2", "value2"}}
  *     [in] field_count: custom log field count
  *     [in] format: format string
  *     [in] ...: variadic params
  */
#define PLS_LOGEX(log_level, module_name, fields, format, ...) pls_logex(false, log_level, module_name, __FILE__, __LINE__, fields, format, ##__VA_ARGS__)
#define PLS_LOGEX_KR(log_level, module_name, fields, format, ...) pls_logex(true, log_level, module_name, __FILE__, __LINE__, fields, format, ##__VA_ARGS__)

/**
  * print error log
  * param:
  *     [in] module_name: module name
  *     [in] format: format string
  *     [in] ...: variadic params
  */
#define PLS_ERROR(module_name, format, ...) pls_error(false, module_name, __FILE__, __LINE__, format, ##__VA_ARGS__)
#define PLS_ERROR_KR(module_name, format, ...) pls_error(true, module_name, __FILE__, __LINE__, format, ##__VA_ARGS__)

/**
  * print warn log
  * param:
  *     [in] module_name: module name
  *     [in] format: format string
  *     [in] ...: variadic params
  */
#define PLS_WARN(module_name, format, ...) pls_warn(false, module_name, __FILE__, __LINE__, format, ##__VA_ARGS__)
#define PLS_WARN_KR(module_name, format, ...) pls_warn(true, module_name, __FILE__, __LINE__, format, ##__VA_ARGS__)

/**
  * print info log
  * param:
  *     [in] module_name: module name
  *     [in] format: format string
  *     [in] ...: variadic params
  */
#define PLS_INFO(module_name, format, ...) pls_info(false, module_name, __FILE__, __LINE__, format, ##__VA_ARGS__)
#define PLS_INFO_KR(module_name, format, ...) pls_info(true, module_name, __FILE__, __LINE__, format, ##__VA_ARGS__)

/**
  * print debug log
  * param:
  *     [in] module_name: module name
  *     [in] format: format string
  *     [in] ...: variadic params
  */
#define PLS_DEBUG(module_name, format, ...) pls_debug(false, module_name, __FILE__, __LINE__, format, ##__VA_ARGS__)
#define PLS_DEBUG_KR(module_name, format, ...) pls_debug(true, module_name, __FILE__, __LINE__, format, ##__VA_ARGS__)

/**
  * print ui step log
  * param:
  *     [in] module_name: module name
  *     [in] controls: trigger controls
  *     [in] action: trigger action
  */
#define PLS_UI_STEP(module_name, controls, action) pls_ui_step(false, module_name, controls, action, __FILE__, __LINE__)
#define PLS_UI_STEP_KR(module_name, controls, action) pls_ui_step(true, module_name, controls, action, __FILE__, __LINE__)

#endif // LIBLOG_H
