/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "media-info-log.h"

#include <liblog.h>

#include <cstddef>
#include <cstdarg>
#include <cstdio>

namespace {
constexpr size_t kMessageBufferSize = 2048;
} // namespace

extern "C" void media_info_log(enum media_info_log_level level, const char *module_name, const char *file_name, int file_line,
				const char *format, ...)
{
	char message[kMessageBufferSize];
	if (!module_name)
		module_name = "background-template";
	if (!file_name)
		file_name = "<unknown>";
	if (!format)
		format = "<empty log message>";

	va_list args;
	va_start(args, format);
	vsnprintf(message, sizeof(message), format, args);
	va_end(args);

	switch (level) {
	case MEDIA_INFO_LOG_INFO:
		pls_info(false, module_name, file_name, file_line, 1, "%s", message);
		break;
	case MEDIA_INFO_LOG_DEBUG:
		pls_debug(false, module_name, file_name, file_line, 1, "%s", message);
		break;
	case MEDIA_INFO_LOG_WARN:
	default:
		pls_warn(false, module_name, file_name, file_line, 1, "%s", message);
		break;
	}
}
