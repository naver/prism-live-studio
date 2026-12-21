/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "liblog.h"
#include <libutils-api-log.h>
#include <util/base.h>
#include <QDateTime>
#include <QFile>
#include <QRegularExpression>
#include <QStringList>
#include <algorithm>
#include <mutex>

namespace {
struct LocalLog {
	std::mutex mutex;
	QFile file;
	pls_log_handler_t handler = nullptr;
	void *param = nullptr;
};

LocalLog &localLog()
{
	static LocalLog log;
	return log;
}

int obsLevel(pls_log_level_t level)
{
	switch (level) {
	case PLS_LOG_ERROR: return LOG_ERROR;
	case PLS_LOG_WARN: return LOG_WARNING;
	case PLS_LOG_DEBUG: return LOG_DEBUG;
	default: return LOG_INFO;
	}
}

} // namespace

QString pls_redact_local_log(QString message)
{
	if (message.contains(QLatin1String("://"))) {
		static const QRegularExpression streamUrl(QStringLiteral(R"rx(\b((?:rtmp[a-z]*|srt|rist)://)[^\s"<>]+)rx"), QRegularExpression::CaseInsensitiveOption);
		message.replace(streamUrl, QStringLiteral("\\1<redacted>"));
	}
	static const QRegularExpression userInfo(QStringLiteral(R"(([A-Za-z][A-Za-z0-9+.-]*://)[^/?#\s]*@)"));
	if (message.contains(QLatin1String("://")) && message.contains(QLatin1Char('@')))
		message.replace(userInfo, QStringLiteral("\\1<redacted>@"));

	static const QRegularExpression field(QStringLiteral(R"rx((?<![A-Za-z0-9_-])([A-Za-z0-9_-]++)[ \t"']*[:=][ \t]*)rx"));
	static const QRegularExpression value(QStringLiteral(R"rx((")(?:\\[^\r\n]?|[^"\\\r\n]++)*+(")?|(')(?:\\[^\r\n]?|[^'\\\r\n]++)*+(')?|[^&\r\n]*)rx"));
	static const QStringList suffixes{QStringLiteral("passphrase"), QStringLiteral("streamid"), QStringLiteral("streamkey"), QStringLiteral("token"),
					  QStringLiteral("password"), QStringLiteral("passwd"), QStringLiteral("secret"), QStringLiteral("credential"),
					  QStringLiteral("signature"), QStringLiteral("apikey"), QStringLiteral("accesskey"), QStringLiteral("clientkey"),
					  QStringLiteral("cookie"), QStringLiteral("auth"), QStringLiteral("authorization")};

	QString output;
	qsizetype copied = 0;
	qsizetype pos = 0;
	while (pos < message.size()) {
		const auto keyMatch = field.match(message, pos);
		if (!keyMatch.hasMatch())
			break;
		pos = keyMatch.capturedEnd();
		const auto key = keyMatch.captured(1).remove(QLatin1Char('_')).remove(QLatin1Char('-')).toLower();
		if (std::none_of(suffixes.cbegin(), suffixes.cend(), [&](const QString &suffix) { return key.endsWith(suffix); }))
			continue;

		// Preserve quoted JSON values and mask an entire unquoted header or query value.
		const auto part = value.match(message, pos, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
		output += QStringView(message).sliced(copied, pos - copied);
		if (!part.hasMatch())
			return output + QStringLiteral("<redacted>");
		output += part.capturedView(1);
		output += part.capturedView(3);
		output += QStringLiteral("<redacted>");
		output += part.capturedView(2);
		output += part.capturedView(4);
		pos = copied = part.capturedEnd();
	}
	if (output.isEmpty())
		return message;
	output += QStringView(message).sliced(copied);
	return output;
}

namespace {
static void generic_logva(bool kr, pls_log_level_t level, const char *module, const pls_datetime_t &time, uint32_t tid, const char *file, int line,
			  const std::vector<std::pair<const char *, const char *>> &, const char *format, va_list args)
{
	const std::string message = pls_redact_local_log(QString::vasprintf(format, args)).toStdString();
	auto &log = localLog();
	pls_log_handler_t handler;
	void *param;
	bool written = false;
	{
		std::lock_guard lock(log.mutex);
		handler = log.handler;
		param = log.param;
		if (log.file.isOpen()) {
			const QByteArray record = QDateTime::currentDateTime().toString(Qt::ISODateWithMs).toUtf8() + " [" + (module ? module : "") + "] " + QByteArray::fromStdString(message) + '\n';
			written = log.file.write(record) == record.size() && log.file.flush();
		}
	}
	if (!written)
		blog(obsLevel(level), "[%s] %s", module ? module : "", message.c_str());
	if (handler)
		handler(kr, level, module, time, tid, file, line, message.c_str(), param);
}

static void logex(bool kr, int log_level, const char *module_name, const char *file_name, int file_line, const std::vector<std::pair<const char *, const char *>> &fields, int arg_count,
		  const char *format, ...)
{
	va_list args;
	va_start(args, format);
	pls_logvaex(kr, static_cast<pls_log_level_t>(log_level), module_name, file_name, file_line, fields, arg_count, format, args);
	va_end(args);
}

class Initializer {
public:
	Initializer()
	{
		pls::set_log_levels(PLS_LOG_ERROR, PLS_LOG_WARN, PLS_LOG_INFO, PLS_LOG_DEBUG, PLS_LOG_PERF);
		pls::set_log_cbs(pls_error, pls_warn, pls_info, pls_debug, pls_perf, &logex);
	}
	~Initializer() { pls::set_log_cbs(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr); }
} initializer;
} // namespace

bool pls_open_local_log_file(const QString &path)
{
	auto &log = localLog();
	std::lock_guard lock(log.mutex);
	log.file.close();
	log.file.setFileName(path);
	return log.file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
}

void pls_log_cleanup()
{
	auto &log = localLog();
	std::lock_guard lock(log.mutex);
	log.file.close();
}

LIBLOG_API std::vector<std::pair<QByteArray, QByteArray>> pls_to_fields(const std::vector<std::pair<QString, QString>> &fields)
{
	std::vector<std::pair<QByteArray, QByteArray>> result;
	for (const auto &field : fields)
		result.push_back({field.first.toUtf8(), field.second.toUtf8()});
	return result;
}
LIBLOG_API std::vector<std::pair<const char *, const char *>> pls_to_fields(const std::vector<std::pair<QByteArray, QByteArray>> &fields)
{
	std::vector<std::pair<const char *, const char *>> result;
	return pls_to_fields(result, fields);
}
LIBLOG_API std::vector<std::pair<const char *, const char *>> pls_to_fields(const std::vector<std::pair<std::string, std::string>> &fields)
{
	std::vector<std::pair<const char *, const char *>> result;
	return pls_to_fields(result, fields);
}
LIBLOG_API const std::vector<std::pair<const char *, const char *>> &pls_to_fields(const std::vector<std::pair<const char *, const char *>> &fields)
{
	return fields;
}
LIBLOG_API std::vector<std::pair<const char *, const char *>> &pls_to_fields(std::vector<std::pair<const char *, const char *>> &result, const std::vector<std::pair<QByteArray, QByteArray>> &fields)
{
	for (const auto &field : fields)
		result.push_back({field.first.constData(), field.second.constData()});
	return result;
}
LIBLOG_API std::vector<std::pair<const char *, const char *>> &pls_to_fields(std::vector<std::pair<const char *, const char *>> &result, const std::vector<std::pair<std::string, std::string>> &fields)
{
	for (const auto &field : fields)
		result.push_back({field.first.data(), field.second.data()});
	return result;
}
LIBLOG_API std::vector<std::pair<const char *, const char *>> pls_join_fields(std::vector<std::pair<const char *, const char *>> &&fields, const std::vector<std::pair<QByteArray, QByteArray>> &extra)
{
	std::vector<std::pair<const char *, const char *>> result = std::move(fields);
	return pls_to_fields(result, extra);
}

void pls_set_log_handler(pls_log_handler_t handler, void *param)
{
	auto &log = localLog();
	std::lock_guard lock(log.mutex);
	log.handler = handler;
	log.param = param;
}

void pls_get_log_handler(pls_log_handler_t *handler, void **param)
{
	auto &log = localLog();
	std::lock_guard lock(log.mutex);
	if (handler)
		*handler = log.handler;
	if (param)
		*param = log.param;
}

void pls_reset_log_handler()
{
	pls_set_log_handler(nullptr, nullptr);
}

static int get_format_param_count(const char *format)
{
	if (!format || !format[0]) {
		return 0;
	}

	int count = 0;
	while (format[0]) {
		if (format[0] == '%') {
			if (format[1] == '%') {
				++format;
			} else {
				++count;
			}
		}
		++format;
	}
	return count;
}

LIBLOG_API void pls_logva(bool kr, pls_log_level_t log_level, const char *module_name, const char *file_name, int file_line, int arg_count, const char *format, va_list args)
{
	pls_logvaex(kr, log_level, module_name, file_name, file_line, {}, arg_count, format, args);
}
LIBLOG_API void pls_logvaex(bool kr, pls_log_level_t log_level, const char *module_name, const char *file_name, int file_line, const std::vector<std::pair<const char *, const char *>> &fields,
			    int arg_count, const char *format, va_list args)
{
	if ((!format || !format[0]) || ((arg_count >= 0) && (get_format_param_count(format) != arg_count))) {
		PLS_WARN("liblog", "log format param error, format: %s, argcount: %d, file: %s + %d", format ? format : "nullptr", arg_count, file_name ? file_name : "null", file_line);
		assert(false && "You are passing wrong params!");
		return;
	}

	pls_datetime_t time;
	pls_get_current_datetime(time);

	uint32_t tid = pls_current_thread_id();

	file_name = file_name ? pls_get_path_file_name(file_name) : file_name;
	generic_logva(kr, log_level, module_name, time, tid, file_name, file_line, fields, format, args);
}
LIBLOG_API void pls_log(bool kr, pls_log_level_t log_level, const char *module_name, const char *file_name, int file_line, int arg_count, const char *format, ...)
{
	va_list args;
	va_start(args, format);
	pls_logva(kr, log_level, module_name, file_name, file_line, arg_count, format, args);
	va_end(args);
}
LIBLOG_API void pls_logex(bool kr, pls_log_level_t log_level, const char *module_name, const char *file_name, int file_line, const std::vector<std::pair<const char *, const char *>> &fields,
			  int arg_count, const char *format, ...)
{
	va_list args;
	va_start(args, format);
	pls_logvaex(kr, log_level, module_name, file_name, file_line, fields, arg_count, format, args);
	va_end(args);
}
LIBLOG_API void pls_error(bool kr, const char *module_name, const char *file_name, int file_line, int arg_count, const char *format, ...)
{
	va_list args;
	va_start(args, format);
	pls_logva(kr, PLS_LOG_ERROR, module_name, file_name, file_line, arg_count, format, args);
	va_end(args);
}
LIBLOG_API void pls_warn(bool kr, const char *module_name, const char *file_name, int file_line, int arg_count, const char *format, ...)
{
	va_list args;
	va_start(args, format);
	pls_logva(kr, PLS_LOG_WARN, module_name, file_name, file_line, arg_count, format, args);
	va_end(args);
}
LIBLOG_API void pls_info(bool kr, const char *module_name, const char *file_name, int file_line, int arg_count, const char *format, ...)
{
	va_list args;
	va_start(args, format);
	pls_logva(kr, PLS_LOG_INFO, module_name, file_name, file_line, arg_count, format, args);
	va_end(args);
}
LIBLOG_API void pls_debug(bool kr, const char *module_name, const char *file_name, int file_line, int arg_count, const char *format, ...)
{
	va_list args;
	va_start(args, format);
	pls_logva(kr, PLS_LOG_DEBUG, module_name, file_name, file_line, arg_count, format, args);
	va_end(args);
}
LIBLOG_API void pls_ui_step(bool kr, const char *module_name, const char *controls, const char *action, const char *file_name, int file_line)
{
	pls_ui_stepex(kr, module_name, controls, action, file_name, file_line, {});
}
LIBLOG_API void pls_ui_stepex(bool kr, const char *module_name, const char *controls, const char *action, const char *file_name, int file_line,
			      const std::vector<std::pair<const char *, const char *>> &fields)
{
	pls_log(kr, PLS_LOG_UI_STEP, module_name, file_name, file_line, "UI: [UI STEP] %s %s", controls, action);
}
LIBLOG_API void pls_perf(bool kr, const char *module_name, const char *file_name, int file_line, int arg_count, const char *format, ...)
{
	va_list args;
	va_start(args, format);
	pls_logva(kr, PLS_LOG_PERF, module_name, file_name, file_line, arg_count, format, args);
	va_end(args);
}
