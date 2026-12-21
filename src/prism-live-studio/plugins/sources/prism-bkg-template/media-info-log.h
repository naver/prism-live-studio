/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef MEDIA_INFO_LOG_H
#define MEDIA_INFO_LOG_H

enum media_info_log_level {
	MEDIA_INFO_LOG_INFO,
	MEDIA_INFO_LOG_WARN,
	MEDIA_INFO_LOG_DEBUG,
};

#ifdef __cplusplus
extern "C" {
#endif

void media_info_log(enum media_info_log_level level, const char *module_name, const char *file_name, int file_line,
		    const char *format, ...);

#ifdef __cplusplus
}
#endif

#endif
