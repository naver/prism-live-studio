/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "libutils-api.h"

#if defined(Q_OS_WIN)
#include <Windows.h>
#include <Shlwapi.h>
#include <Psapi.h>
#include <TlHelp32.h>
#include <shlobj.h>
#elif defined(Q_OS_MACOS)
#include <malloc/malloc.h>
#include <assert.h>
#include <stdbool.h>
#include <sys/types.h>
#include <unistd.h>
#include <sys/sysctl.h>
#include <pthread.h>
#endif

#include <array>
#include <chrono>
#include <iostream>
#include <mutex>
#include <shared_mutex>
#include <set>
#include <thread>

#include <qcoreapplication.h>
#include <qdatetime.h>
#include <qfileinfo.h>
#include <qsavefile.h>
#include <qdir.h>
#include <quuid.h>
#include <qstandardpaths.h>
#include <qsettings.h>
#include <qlocale.h>
#include <qprocess.h>
#include <qnetworkinterface.h>
#include <qmetaobject.h>
#include <qsharedmemory.h>
#include <qsystemsemaphore.h>
#include <qsemaphore.h>
#include <qdebug.h>
#include <qhostinfo.h>
#include <qhostaddress.h>
#include <regex>
#include <qcryptographichash.h>
#include <qlocalserver.h>
#include <qlocalsocket.h>
#include <qbuffer.h>
#include <qstack.h>
#include <qtranslator.h>

#include "network-state.h"
#include "libutils-api-log.h"
#include "prism-version.h"

#if defined(Q_OS_WIN)
#elif defined(Q_OS_MACOS)
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#else
#include <semaphore.h>
#endif

#if defined(Q_OS_WIN)
#pragma comment(lib, "Shlwapi.lib")
#endif
#include "pls-shared-values.h"

namespace pls {
bool network_state_start();
void network_state_stop();

const char *KIdentifier_PRISM = "com.prismlive.prismlivestudio";
}

#if defined(Q_OS_WIN)
HICON pls_set_window_icon(HWND window_handle, const QIcon &icon)
{
	if (!window_handle || !IsWindow(window_handle))
		return nullptr;

	const auto hicon = icon.pixmap(GetSystemMetrics(SM_CXICON)).toImage().toHICON();
	if (hicon)
		SendMessage(window_handle, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hicon));

	return hicon;
}

void pls_destroy_window_icon(HWND window_handle, HICON &icon)
{
	if (!icon)
		return;

	if (window_handle && IsWindow(window_handle))
		SendMessage(window_handle, WM_SETICON, ICON_BIG, 0);

	DestroyIcon(icon);
	icon = nullptr;
}
#endif

namespace {
constexpr auto UTILS_API_MODULE = "libutils-api";
constexpr auto QSETTING_KEY_GCC = "GCC";

#define g_qapp_cbs qapp_cbs_t::s_qapp_cbs

struct LocalGlobalVars {
	static std::optional<bool> g_is_dev;
	static std::optional<bool> g_is_local_log;
	static std::atomic<bool> g_app_exiting;
	static std::atomic<bool> g_app_is_exiting_ready;
	static std::function<bool()> g_app_is_exiting;
	static std::optional<pls_process_type_t> g_process_type;
	static thread_local uint32_t g_last_error;
	static std::optional<QString> g_gcc;
	static QString g_prism_session;
	static QString g_prism_subsession;
	static QList<QPointer<QThread>> g_async_invoke_threads;
	static std::set<pls_config_t *> g_configs;
	static pls_config_t *g_app_config;
	static pls_config_t *g_user_config;
	static std::function<QString()> g_getSystemLocaleCb;
	static std::optional<QString> g_locale;
};
std::optional<bool> LocalGlobalVars::g_is_dev = std::nullopt;
std::optional<bool> LocalGlobalVars::g_is_local_log = std::nullopt;
std::atomic<bool> LocalGlobalVars::g_app_exiting = false;
std::atomic<bool> LocalGlobalVars::g_app_is_exiting_ready = false;
std::function<bool()> LocalGlobalVars::g_app_is_exiting = nullptr;
std::optional<pls_process_type_t> LocalGlobalVars::g_process_type = std::nullopt;
thread_local uint32_t LocalGlobalVars::g_last_error = 0;
std::optional<QString> LocalGlobalVars::g_gcc = std::nullopt;
QString LocalGlobalVars::g_prism_session;
QString LocalGlobalVars::g_prism_subsession;
QList<QPointer<QThread>> LocalGlobalVars::g_async_invoke_threads;
std::set<pls_config_t *> LocalGlobalVars::g_configs;
pls_config_t *LocalGlobalVars::g_app_config = nullptr;
pls_config_t *LocalGlobalVars::g_user_config = nullptr;
std::function<QString()> LocalGlobalVars::g_getSystemLocaleCb = nullptr;
std::optional<QString> LocalGlobalVars::g_locale = std::nullopt;

struct qapp_cbs_t {
	void call_qapp_cbs(const std::list<pls_qapp_cb_t> &qapp_cbs) const
	{
		std::shared_lock locker(m_qapp_cbs_mutex);
		std::for_each(qapp_cbs.begin(), qapp_cbs.end(), [](const auto &qapp_cb) { pls_invoke_safe(qapp_cb); });
	}
	void call_qapp_cbs_r(const std::list<pls_qapp_cb_t> &qapp_cbs) const
	{
		std::shared_lock locker(m_qapp_cbs_mutex);
		std::for_each(qapp_cbs.rbegin(), qapp_cbs.rend(), [](const auto &qapp_cb) { pls_invoke_safe(qapp_cb); });
	}
	void add_qapp_cbs(std::list<pls_qapp_cb_t> &qapp_cbs, const pls_qapp_cb_t &qapp_cb) const
	{
		std::unique_lock locker(m_qapp_cbs_mutex);
		qapp_cbs.push_back(qapp_cb);
	}

	mutable std::shared_mutex m_qapp_cbs_mutex;
	mutable std::list<pls_qapp_cb_t> m_qapp_construct_cbs;
	mutable std::list<pls_qapp_cb_t> m_qapp_deconstruct_cbs;

	static const qapp_cbs_t s_qapp_cbs;
};

const qapp_cbs_t qapp_cbs_t::s_qapp_cbs;

enum class async_invoke_shutdown_policy_t {
	WaitForCompletion,
	ShutdownTolerant,
};

struct async_invoke_t : public QThread {
	std::function<void(QThread *thread)> m_fn;
	async_invoke_shutdown_policy_t m_shutdownPolicy;
	explicit async_invoke_t(const std::function<void(QThread *thread)> &fn, async_invoke_shutdown_policy_t shutdownPolicy) : m_fn(fn), m_shutdownPolicy(shutdownPolicy)
	{
		LocalGlobalVars::g_async_invoke_threads.append(this);
	}
	~async_invoke_t() final { LocalGlobalVars::g_async_invoke_threads.removeOne(this); }
	void run() override { pls_invoke_safe(m_fn, this); }
};

void destroy_async_invoke_threads()
{
	constexpr auto shutdownGrace = std::chrono::seconds(3);
	const auto shutdownTolerantDeadline = std::chrono::steady_clock::now() + shutdownGrace;
	while (!LocalGlobalVars::g_async_invoke_threads.isEmpty()) {
		QPointer<QThread> thread = LocalGlobalVars::g_async_invoke_threads.takeLast();
		if (!thread)
			continue;

		auto *asyncThread = static_cast<async_invoke_t *>(thread.data());
		if (asyncThread->m_shutdownPolicy == async_invoke_shutdown_policy_t::WaitForCompletion) {
			pls_delete_thread(thread);
			continue;
		}

		const auto now = std::chrono::steady_clock::now();
		const auto remainingMs = now < shutdownTolerantDeadline ? std::chrono::duration_cast<std::chrono::milliseconds>(shutdownTolerantDeadline - now).count() : 0;
		pls_delete_thread(thread, static_cast<unsigned long>(remainingMs));
		// A timed-out QThread must stay alive until it exits. Its queued finished
		// handler can reclaim it while qApp is alive; process exit reclaims it otherwise.
	}
}
std::shared_mutex &global_shared_mutex()
{
	static std::shared_mutex global_shared_mutex;
	return global_shared_mutex;
}
QString get_product_name()
{
	return QStringLiteral("PRISM Live Studio");
}
QString get_user_data_product_name()
{
	return QStringLiteral("PRISMLiveStudio");
}
QString get_qsetting_product_name()
{
#if defined(Q_OS_WIN)
	return QStringLiteral("Prism Live Studio");
#elif defined(Q_OS_MACOS)
	return QStringLiteral("prismlivestudio");
#endif
}
}

LIBUTILSAPI_API std::recursive_mutex &pls_global_mutex()
{
	static std::recursive_mutex global_mutex;
	return global_mutex;
}

LIBUTILSAPI_API pls_process_type_t pls_process_type()
{
	if (!LocalGlobalVars::g_process_type) {
		std::lock_guard guard(pls_global_mutex());
		if (!LocalGlobalVars::g_process_type) {
#if defined(Q_OS_WIN)
			if (auto pn = pls_get_app_pn(); pn == QStringLiteral("obs64.exe"))
				LocalGlobalVars::g_process_type = pls_process_type_t::Prism;
			else
				LocalGlobalVars::g_process_type = pls_process_type_t::Unknown;
#elif defined(Q_OS_MACOS)
			if (auto pn = pls_get_app_pn(); pn == QStringLiteral("PRISMLiveStudio"))
				LocalGlobalVars::g_process_type = pls_process_type_t::Prism;
			else
				LocalGlobalVars::g_process_type = pls_process_type_t::Unknown;
#endif
		}
	}
	return LocalGlobalVars::g_process_type.value();
}

LIBUTILSAPI_API uint32_t pls_last_error()
{
	return LocalGlobalVars::g_last_error;
}
LIBUTILSAPI_API void pls_set_last_error(uint32_t last_error)
{
	LocalGlobalVars::g_last_error = last_error;
}

LIBUTILSAPI_API QString pls_get_gcc()
{
	{
		std::shared_lock guard(global_shared_mutex());
		if (LocalGlobalVars::g_gcc.has_value()) {
			const auto &gcc = LocalGlobalVars::g_gcc.value();
			return gcc.isEmpty() ? QStringLiteral("KR") : gcc;
		}
	}

	std::unique_lock guard(global_shared_mutex());
	if (!LocalGlobalVars::g_gcc.has_value())
		LocalGlobalVars::g_gcc = pls_get_qsetting_value(QLatin1String(QSETTING_KEY_GCC)).toString();
	const auto &gcc = LocalGlobalVars::g_gcc.value();
	return gcc.isEmpty() ? QStringLiteral("KR") : gcc;
}
LIBUTILSAPI_API void pls_set_gcc(const QString &gcc)
{
	std::unique_lock guard(global_shared_mutex());
	LocalGlobalVars::g_gcc = gcc;
	pls_set_qsetting_value(QLatin1String(QSETTING_KEY_GCC), gcc);
}

LIBUTILSAPI_API QString pls_masking_person_info(const QString &str)
{
	const auto fill_mask = [](const int &size) { return QString().fill('*', size); };
	auto personInfo(str);
	if (!personInfo.isEmpty()) {
		int length = static_cast<int>(str.length());
		auto needmaskIndex = static_cast<int>(static_cast<float>(length) * 0.4f);
		personInfo = QString("%1%2").arg(personInfo.left(needmaskIndex)).arg(fill_mask(length - needmaskIndex));
	}
	return personInfo;
}

LIBUTILSAPI_API QString pls_get_prism_session()
{
	std::shared_lock guard(global_shared_mutex());
	return LocalGlobalVars::g_prism_session;
}
LIBUTILSAPI_API void pls_set_prism_session(const QString &prism_session)
{
	std::unique_lock guard(global_shared_mutex());
	LocalGlobalVars::g_prism_session = prism_session;
}
LIBUTILSAPI_API QString pls_get_prism_subsession()
{
	std::shared_lock guard(global_shared_mutex());
	return LocalGlobalVars::g_prism_subsession;
}
LIBUTILSAPI_API void pls_set_prism_subsession(const QString &prism_subsession)
{
	std::unique_lock guard(global_shared_mutex());
	LocalGlobalVars::g_prism_subsession = prism_subsession;
}

bool pls_mkdir(const QDir &dir)
{
	if (!dir.exists()) {
		return dir.mkpath(dir.absolutePath());
	}
	return true;
}
LIBUTILSAPI_API bool pls_open_file(std::optional<QFile> &file, const QString &file_path, QFile::OpenMode mode)
{
	QString error;
	return pls_open_file(file, file_path, mode, error);
}
LIBUTILSAPI_API bool pls_open_file(std::optional<QFile> &file, const QString &file_path, QFile::OpenMode mode, QString &error)
{
	file.reset();

	if (file_path.isEmpty()) {
		error = "file path is empty";
		return false;
	}

	if (QDir dir = QFileInfo(file_path).dir(); !pls_mkdir(dir)) {
		error = QString("failed to create folder, directory name: %1").arg(dir.dirName());
		return false;
	}

	file.emplace(file_path);
	if (!file.value().open(mode)) {
		error = QString("fail to open the file, file name: %1, reason: %2").arg(QFileInfo(file_path).fileName(), file.value().errorString());
		file.reset();
		return false;
	}
	return true;
}
LIBUTILSAPI_API bool pls_mkdir(const QString &dir_path)
{
	return pls_mkdir(QDir(dir_path));
}

LIBUTILSAPI_API bool pls_mkfiledir(const QString &file_path)
{
	return pls_mkdir(QFileInfo(file_path).dir());
}

LIBUTILSAPI_API QVariantHash pls_map_to_hash(const QMap<QString, QString> &map)
{
	QVariantHash hash;
	pls_for_each(map, [&hash](const auto &key, const auto &value) { hash.insert(key, value); });
	return hash;
}

LIBUTILSAPI_API QMap<QString, QString> pls_hash_to_map(const QVariantHash &hash)
{
	QMap<QString, QString> map;
	pls_for_each(hash, [&map](const auto &key, const auto &value) { map.insert(key, value.toString()); });
	return map;
}

LIBUTILSAPI_API QByteArray pls_read_data(const QString &file_path, QString *error)
{
	if (QByteArray data; pls_read_data(data, file_path, error)) {
		return data;
	}
	return {};
}
LIBUTILSAPI_API bool pls_read_data(QByteArray &data, const QString &file_path, QString *error)
{
	if (QFile file(file_path); file.open(QFile::ReadOnly)) {
		data = file.readAll();
		return true;
	} else {
		pls_set_value(error, file.errorString());
		return false;
	}
}
LIBUTILSAPI_API bool pls_write_data(const QString &file_path, const QByteArray &data, QString *error)
{
	if (!pls_mkfiledir(file_path)) {
		pls_set_value(error, QStringLiteral("create file directory failed"));
		return false;
	} else if (QSaveFile file(file_path); !file.open(QIODevice::WriteOnly)) {
		pls_set_value(error, file.errorString());
		return false;
	} else if (file.write(data) != data.length()) {
		pls_set_value(error, QStringLiteral("incomplete data write"));
		return false;
	} else if (!file.commit()) {
		pls_set_value(error, file.errorString());
		return false;
	} else {
		return true;
	}
}
LIBUTILSAPI_API bool pls_read_cbor(QCborValue &cbor, const QString &file_path, QString *error)
{
	QByteArray bytes;
	if (!pls_read_data(bytes, file_path, error)) {
		return false;
	}

	QCborParserError cborError;
	cbor = QCborValue::fromCbor(bytes, &cborError);
	if (cborError.error == QCborError::NoError) {
		return true;
	} else {
		pls_set_value(error, cborError.errorString());
		return false;
	}
}
LIBUTILSAPI_API bool pls_write_cbor(const QString &file_path, QCborValue &cbor, QString *error)
{
	return pls_write_data(file_path, cbor.toCbor(), error);
}
LIBUTILSAPI_API QByteArray pls_remove_utf8_bom(const QByteArray &utf8)
{
	if (utf8.length() < 3) {
		return utf8;
	} else if (auto data = (const quint8 *)utf8.data(); data[0] == quint8(0xEF) && data[1] == quint8(0xBB) && data[2] == quint8(0xBF)) {
		return utf8.mid(3);
	}
	return utf8;
}

LIBUTILSAPI_API QStringList pls_cmdline_args()
{
	return QCoreApplication::arguments();
}

//xxx=?
LIBUTILSAPI_API std::optional<const char *> pls_cmdline_get_arg(int argc, char **argv, const char *name)
{
	auto nameLength = strlen(name);
	for (int i = 1; i < argc; ++i) {
		if (!strncmp(argv[i], name, nameLength)) {
			return argv[i] + nameLength;
		}
	}
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<QString> pls_cmdline_get_arg(const QStringList &args, const QString &name)
{
	for (const QString &arg : args) {
		if (arg.startsWith(name)) {
			return arg.mid(name.length());
		}
	}
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<qint16> pls_cmdline_get_int16_arg(const QStringList &args, const QString &name)
{
	if (auto arg = pls_cmdline_get_arg(args, name); arg.has_value()) {
		return arg.value().toShort();
	}
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<quint16> pls_cmdline_get_uint16_arg(const QStringList &args, const QString &name)
{
	if (auto arg = pls_cmdline_get_arg(args, name); arg.has_value()) {
		return arg.value().toUShort();
	}
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<qint32> pls_cmdline_get_int32_arg(const QStringList &args, const QString &name)
{
	if (auto arg = pls_cmdline_get_arg(args, name); arg.has_value()) {
		return arg.value().toInt();
	}
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<quint32> pls_cmdline_get_uint32_arg(const QStringList &args, const QString &name)
{
	if (auto arg = pls_cmdline_get_arg(args, name); arg.has_value()) {
		return arg.value().toUInt();
	}
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<qint64> pls_cmdline_get_int64_arg(const QStringList &args, const QString &name)
{
	if (auto arg = pls_cmdline_get_arg(args, name); arg.has_value()) {
		return arg.value().toLongLong();
	}
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<quint64> pls_cmdline_get_uint64_arg(const QStringList &args, const QString &name)
{
	if (auto arg = pls_cmdline_get_arg(args, name); arg.has_value()) {
		return arg.value().toULongLong();
	}
	return std::nullopt;
}

LIBUTILSAPI_API bool pls_read_json(QJsonDocument &doc, const QString &file_path, QString *error)
{
	if (QByteArray bytes; !pls_read_data(bytes, file_path, error))
		return false;
	else if (!pls_parse_json(doc, bytes = pls_remove_utf8_bom(bytes), error))
		return false;
	return true;
}
LIBUTILSAPI_API bool pls_read_json(QJsonArray &array, const QString &file_path, QString *error)
{
	if (QJsonDocument doc; !pls_read_json(doc, file_path, error)) {
		return false;
	} else if (doc.isArray()) {
		array = doc.array();
		return true;
	} else {
		pls_set_value(error, QStringLiteral("error format"));
		return false;
	}
}
LIBUTILSAPI_API bool pls_read_json(QVariantList &list, const QString &file_path, QString *error)
{
	if (QJsonArray array; pls_read_json(array, file_path, error)) {
		list = array.toVariantList();
		return true;
	}
	return false;
}
LIBUTILSAPI_API bool pls_read_json(QJsonObject &object, const QString &file_path, QString *error)
{
	if (QJsonDocument doc; !pls_read_json(doc, file_path, error)) {
		return false;
	} else if (doc.isObject()) {
		object = doc.object();
		return true;
	} else {
		pls_set_value(error, QStringLiteral("error format"));
		return false;
	}
}
LIBUTILSAPI_API bool pls_read_json(QVariantMap &map, const QString &file_path, QString *error)
{
	if (QJsonObject object; pls_read_json(object, file_path, error)) {
		map = object.toVariantMap();
		return true;
	}
	return false;
}
LIBUTILSAPI_API bool pls_read_json(QVariantHash &hash, const QString &file_path, QString *error)
{
	if (QJsonObject object; pls_read_json(object, file_path, error)) {
		hash = object.toVariantHash();
		return true;
	}
	return false;
}

LIBUTILSAPI_API bool pls_write_json(const QString &file_path, const QJsonDocument &doc, QString *error)
{
	return pls_write_data(file_path, doc.toJson(), error);
}
LIBUTILSAPI_API bool pls_write_json(const QString &file_path, const QJsonArray &array, QString *error)
{
	return pls_write_json(file_path, QJsonDocument(array), error);
}

LIBUTILSAPI_API bool pls_write_json(const QString &file_path, const QVariantList &list, QString *error)
{
	return pls_write_json(file_path, QJsonArray::fromVariantList(list), error);
}
LIBUTILSAPI_API bool pls_write_json(const QString &file_path, const QJsonObject &object, QString *error)
{
	return pls_write_json(file_path, QJsonDocument(object), error);
}
LIBUTILSAPI_API bool pls_write_json(const QString &file_path, const QVariantMap &map, QString *error)
{
	return pls_write_json(file_path, QJsonObject::fromVariantMap(map), error);
}
LIBUTILSAPI_API bool pls_write_json(const QString &file_path, const QVariantHash &hash, QString *error)
{
	return pls_write_json(file_path, QJsonObject::fromVariantHash(hash), error);
}
LIBUTILSAPI_API bool pls_read_json_cbor(QJsonDocument &doc, const QString &file_path, QString *error)
{
	if (QCborValue cbor; !pls_read_cbor(cbor, file_path, error)) {
		return false;
	} else if (QJsonValue value = cbor.toJsonValue(); value.isObject()) {
		doc.setObject(value.toObject());
		return true;
	} else if (value.isArray()) {
		doc.setArray(value.toArray());
		return true;
	} else {
		pls_set_value(error, QStringLiteral("error format"));
		return false;
	}
}
LIBUTILSAPI_API bool pls_read_json_cbor(QJsonArray &array, const QString &file_path, QString *error)
{
	if (QCborValue cbor; !pls_read_cbor(cbor, file_path, error)) {
		return false;
	} else if (QJsonValue value = cbor.toJsonValue(); value.isArray()) {
		array = value.toArray();
		return true;
	} else {
		pls_set_value(error, QStringLiteral("error format"));
		return false;
	}
}
LIBUTILSAPI_API bool pls_read_json_cbor(QVariantList &list, const QString &file_path, QString *error)
{
	if (QJsonArray array; pls_read_json_cbor(array, file_path, error)) {
		list = array.toVariantList();
		return true;
	}
	return false;
}
LIBUTILSAPI_API bool pls_read_json_cbor(QJsonObject &object, const QString &file_path, QString *error)
{
	if (QCborValue cbor; !pls_read_cbor(cbor, file_path, error)) {
		return false;
	} else if (QJsonValue value = cbor.toJsonValue(); value.isObject()) {
		object = value.toObject();
		return true;
	} else {
		pls_set_value(error, QStringLiteral("error format"));
		return false;
	}
}
LIBUTILSAPI_API bool pls_read_json_cbor(QVariantMap &map, const QString &file_path, QString *error)
{
	if (QJsonObject object; pls_read_json_cbor(object, file_path, error)) {
		map = object.toVariantMap();
		return true;
	}
	return false;
}
LIBUTILSAPI_API bool pls_read_json_cbor(QVariantHash &hash, const QString &file_path, QString *error)
{
	if (QJsonObject object; pls_read_json_cbor(object, file_path, error)) {
		hash = object.toVariantHash();
		return true;
	}
	return false;
}
LIBUTILSAPI_API bool pls_write_json_cbor(const QString &file_path, const QJsonDocument &doc, QString *error)
{
	if (doc.isObject()) {
		return pls_write_json_cbor(file_path, doc.object(), error);
	} else if (doc.isArray()) {
		return pls_write_json_cbor(file_path, doc.array(), error);
	} else {
		pls_set_value(error, QStringLiteral("error format"));
		return false;
	}
}
LIBUTILSAPI_API bool pls_write_json_cbor(const QString &file_path, const QJsonArray &array, QString *error)
{
	QCborValue cbor = QCborValue::fromJsonValue(array);
	return pls_write_cbor(file_path, cbor, error);
}
LIBUTILSAPI_API bool pls_write_json_cbor(const QString &file_path, const QVariantList &list, QString *error)
{
	return pls_write_json_cbor(file_path, QJsonArray::fromVariantList(list), error);
}
LIBUTILSAPI_API bool pls_write_json_cbor(const QString &file_path, const QJsonObject &object, QString *error)
{
	QCborValue cbor = QCborValue::fromJsonValue(object);
	return pls_write_cbor(file_path, cbor, error);
}
LIBUTILSAPI_API bool pls_write_json_cbor(const QString &file_path, const QVariantMap &map, QString *error)
{
	return pls_write_json_cbor(file_path, QJsonObject::fromVariantMap(map), error);
}
LIBUTILSAPI_API bool pls_write_json_cbor(const QString &file_path, const QVariantHash &hash, QString *error)
{
	return pls_write_json_cbor(file_path, QJsonObject::fromVariantHash(hash), error);
}

LIBUTILSAPI_API bool pls_parse_json(QJsonDocument &doc, const QByteArray &json, QString *error)
{
	QJsonParseError jsonError;
	doc = QJsonDocument::fromJson(json, &jsonError);
	if (jsonError.error == QJsonParseError::NoError) {
		return true;
	} else {
		pls_set_value(error, jsonError.errorString());
		return false;
	}
}
LIBUTILSAPI_API bool pls_parse_json(QJsonArray &array, const QByteArray &json, QString *error)
{
	if (QJsonDocument doc; !pls_parse_json(doc, json, error)) {
		return false;
	} else if (doc.isArray()) {
		array = doc.array();
		return true;
	} else {
		pls_set_value(error, QStringLiteral("error format"));
		return false;
	}
}
LIBUTILSAPI_API bool pls_parse_json(QVariantList &list, const QByteArray &json, QString *error)
{
	if (QJsonArray array; pls_parse_json(array, json, error)) {
		list = array.toVariantList();
		return true;
	} else {
		pls_set_value(error, QStringLiteral("error format"));
		return false;
	}
}
LIBUTILSAPI_API bool pls_parse_json(QJsonObject &object, const QByteArray &json, QString *error)
{
	if (QJsonDocument doc; !pls_parse_json(doc, json, error)) {
		return false;
	} else if (doc.isObject()) {
		object = doc.object();
		return true;
	} else {
		pls_set_value(error, QStringLiteral("error format"));
		return false;
	}
}
LIBUTILSAPI_API bool pls_parse_json(QVariantMap &map, const QByteArray &json, QString *error)
{
	if (QJsonObject object; pls_parse_json(object, json, error)) {
		map = object.toVariantMap();
		return true;
	} else {
		pls_set_value(error, QStringLiteral("error format"));
		return false;
	}
}
LIBUTILSAPI_API bool pls_parse_json(QVariantHash &hash, const QByteArray &json, QString *error)
{
	if (QJsonObject object; pls_parse_json(object, json, error)) {
		hash = object.toVariantHash();
		return true;
	} else {
		pls_set_value(error, QStringLiteral("error format"));
		return false;
	}
}

LIBUTILSAPI_API bool pls_encrypt_json(const QString &encrypt_file_path, const QJsonDocument &decrypt_doc, QString *error)
{
	return pls_write_json(encrypt_file_path, decrypt_doc, error);
}
LIBUTILSAPI_API bool pls_encrypt_json(const QString &encrypt_file_path, const QJsonArray &array, QString *error)
{
	return pls_encrypt_json(encrypt_file_path, QJsonDocument(array), error);
}
LIBUTILSAPI_API bool pls_encrypt_json(const QString &encrypt_file_path, const QVariantList &list, QString *error)
{
	return pls_encrypt_json(encrypt_file_path, QJsonArray::fromVariantList(list), error);
}
LIBUTILSAPI_API bool pls_encrypt_json(const QString &encrypt_file_path, const QJsonObject &object, QString *error)
{
	return pls_encrypt_json(encrypt_file_path, QJsonDocument(object), error);
}
LIBUTILSAPI_API bool pls_encrypt_json(const QString &encrypt_file_path, const QVariantMap &map, QString *error)
{
	return pls_encrypt_json(encrypt_file_path, QJsonObject::fromVariantMap(map), error);
}
LIBUTILSAPI_API bool pls_encrypt_json(const QString &encrypt_file_path, const QVariantHash &hash, QString *error)
{
	return pls_encrypt_json(encrypt_file_path, QJsonObject::fromVariantHash(hash), error);
}
LIBUTILSAPI_API bool pls_decrypt_json(QJsonDocument &doc, const QString &encrypt_file_path, QString *error)
{
	return pls_read_json(doc, encrypt_file_path, error);
}
LIBUTILSAPI_API bool pls_decrypt_json(QJsonArray &array, const QString &encrypt_file_path, QString *error)
{
	if (QJsonDocument doc; !pls_decrypt_json(doc, encrypt_file_path, error)) {
		return false;
	} else if (doc.isArray()) {
		array = doc.array();
		return true;
	} else {
		pls_set_value(error, QStringLiteral("error format"));
		return false;
	}
}
LIBUTILSAPI_API bool pls_decrypt_json(QVariantList &list, const QString &encrypt_file_path, QString *error)
{
	if (QJsonArray array; pls_decrypt_json(array, encrypt_file_path, error)) {
		list = array.toVariantList();
		return true;
	}
	return false;
}
LIBUTILSAPI_API bool pls_decrypt_json(QJsonObject &object, const QString &encrypt_file_path, QString *error)
{
	if (QJsonDocument doc; !pls_decrypt_json(doc, encrypt_file_path, error)) {
		return false;
	} else if (doc.isObject()) {
		object = doc.object();
		return true;
	} else {
		pls_set_value(error, QStringLiteral("error format"));
		return false;
	}
}
LIBUTILSAPI_API bool pls_decrypt_json(QVariantMap &map, const QString &encrypt_file_path, QString *error)
{
	if (QJsonObject object; pls_decrypt_json(object, encrypt_file_path, error)) {
		map = object.toVariantMap();
		return true;
	}
	return false;
}
LIBUTILSAPI_API bool pls_decrypt_json(QVariantHash &hash, const QString &encrypt_file_path, QString *error)
{
	if (QJsonObject object; pls_decrypt_json(object, encrypt_file_path, error)) {
		hash = object.toVariantHash();
		return true;
	}
	return false;
}

LIBUTILSAPI_API bool pls_secure_encrypt(QByteArray &enc, const QByteArray &dec, const QByteArray &, const QByteArray &)
{
	enc = dec;
	return true;
}

LIBUTILSAPI_API bool pls_secure_decrypt(QByteArray &dec, const QByteArray &enc, const QByteArray &, const QByteArray &)
{
	dec = enc;
	return true;
}

LIBUTILSAPI_API void pls_secure_clear(QByteArray &) noexcept
{
}

LIBUTILSAPI_API QList<bool> pls_to_bool_list(const QJsonArray &array)
{
	QList<bool> bool_list;
	for (const QJsonValue v : array) {
		bool_list.append(v.toBool());
	}
	return bool_list;
}
LIBUTILSAPI_API QList<qint64> pls_to_int_list(const QJsonArray &array)
{
	QList<qint64> int_list;
	for (const QJsonValue v : array) {
		int_list.append(v.toInteger());
	}
	return int_list;
}
LIBUTILSAPI_API QList<double> pls_to_double_list(const QJsonArray &array)
{
	QList<double> double_list;
	for (const QJsonValue v : array) {
		double_list.append(v.toDouble());
	}
	return double_list;
}
LIBUTILSAPI_API QStringList pls_to_string_list(const QJsonArray &array)
{
	QStringList string_list;
	for (const QJsonValue v : array) {
		string_list.append(v.toString());
	}
	return string_list;
}
LIBUTILSAPI_API QVariantList pls_to_variant_list(const QJsonArray &array)
{
	return array.toVariantList();
}
LIBUTILSAPI_API QJsonArray pls_to_json_array(const QList<bool> &bool_list)
{
	QJsonArray array;
	for (const auto &s : bool_list) {
		array.append(s);
	}
	return array;
}
LIBUTILSAPI_API QJsonArray pls_to_json_array(const QList<qint64> &int_list)
{
	QJsonArray array;
	for (const auto &s : int_list) {
		array.append(s);
	}
	return array;
}
LIBUTILSAPI_API QJsonArray pls_to_json_array(const QList<double> &double_list)
{
	QJsonArray array;
	for (const auto &s : double_list) {
		array.append(s);
	}
	return array;
}
LIBUTILSAPI_API QJsonArray pls_to_json_array(const QStringList &string_list)
{
	QJsonArray array;
	for (const auto &s : string_list) {
		array.append(s);
	}
	return array;
}
LIBUTILSAPI_API QJsonArray pls_to_json_array(const QVariantList &variant_list)
{
	return QJsonArray::fromVariantList(variant_list);
}
LIBUTILSAPI_API QString pls_to_string(const QJsonArray &array)
{
	return QString::fromUtf8(QJsonDocument(array).toJson());
}
LIBUTILSAPI_API QString pls_to_string(const QJsonObject &object)
{
	return QString::fromUtf8(QJsonDocument(object).toJson());
}
LIBUTILSAPI_API QJsonArray pls_to_json_array(const QString &jsonArray)
{
	return QJsonDocument::fromJson(jsonArray.toUtf8()).array();
}
LIBUTILSAPI_API QJsonObject pls_to_json_object(const QString &jsonObject)
{
	return QJsonDocument::fromJson(jsonObject.toUtf8()).object();
}
LIBUTILSAPI_API QJsonObject pls_to_json_object(const QMap<QString, QString> &map)
{
	QJsonObject object;
	pls_for_each(map, [&object](const auto &key, const auto &value) { object.insert(key, value); });
	return object;
}
LIBUTILSAPI_API QJsonObject pls_to_json_object(const QHash<QString, QString> &hash)
{
	QJsonObject object;
	pls_for_each(hash, [&object](const auto &key, const auto &value) { object.insert(key, value); });
	return object;
}

struct pls_config_t {
	QString m_config_path;
	QJsonObject m_object;

	pls_config_t(const QString &config_path) : m_config_path(config_path) {}

	bool open(bool existing)
	{
		if (QString error; pls_read_json(m_object, m_config_path, &error)) {
			return true;
		} else {
			PLS_ERROR(UTILS_API_MODULE, "Failed to open config file: %s, error: %s", pls_get_path_file_name(m_config_path).toUtf8().constData(), error.toUtf8().constData());
			return (!existing) ? true : false;
		}
	}
	bool save()
	{
		if (QString error; pls_write_json(m_config_path, m_object, &error)) {
			return true;
		} else {
			PLS_ERROR(UTILS_API_MODULE, "Failed to save config file: %s, error: %s", pls_get_path_file_name(m_config_path).toUtf8().constData(), error.toUtf8().constData());
			return false;
		}
	}
	void clear() { m_object = QJsonObject(); }

	bool has_key(const QStringList &keys) const { return has_key(m_object, keys); }
	template<typename Result> Result get_value(const QStringList &keys, Result (*get)(const QJsonObject &object, const QStringList &keys)) { return get(m_object, keys); }
	template<typename T, typename V> bool set_value(const QStringList &keys, T &&value, bool (*set)(QJsonObject &object, const QStringList &keys, V value))
	{
		return set(m_object, keys, std::forward<T>(value));
	}
	void remove_key(const QStringList &keys) { remove_key(m_object, keys); }

	static bool has_key(const QJsonObject &object, const QStringList &keys)
	{
		if (!object.isEmpty() && !keys.isEmpty())
			return has_key(object, keys, 0, keys.length());
		return false;
	}
	static std::optional<QJsonValue> get_value(const QJsonObject &object, const QStringList &keys) { return pls_get_attr(object, keys); }
	static bool set_value(QJsonObject &object, const QStringList &keys, const QJsonValue &value)
	{
		if (!keys.isEmpty())
			return set_value(object, keys, value, 0, keys.length());
		return false;
	}
	static void remove_key(QJsonObject &object, const QStringList &keys)
	{
		if (!object.isEmpty() && !keys.isEmpty())
			remove_key(object, keys, 0, keys.length());
	}

private:
	static bool has_key(const QJsonObject &object, const QStringList &keys, qsizetype from, qsizetype to)
	{
		if (auto next = from + 1; next > to)
			return false;
		else if (const QString &key = keys[from]; next == to)
			return object.contains(key);
		else if (auto jv = object[key]; jv.isObject())
			return has_key(jv.toObject(), keys, next, to);
		return false;
	}
	static bool set_value(QJsonObject &object, const QString &key, const QJsonValue &value)
	{
		object[key] = value;
		return true;
	}
	static bool set_value(QJsonObject &object, const QStringList &keys, const QJsonValue &value, qsizetype from, qsizetype to)
	{
		if (auto next = from + 1; next > to) {
			return false;
		} else if (const QString &key = keys[from]; next == to) {
			return set_value(object, key, value);
		} else if (!object.contains(key)) {
			if (QJsonObject obj; set_value(obj, keys, value, next, to))
				return set_value(object, key, obj);
			return false;
		} else if (auto jv = object.value(key); jv.isObject()) {
			if (QJsonObject obj = jv.toObject(); set_value(obj, keys, value, next, to))
				return set_value(object, key, obj);
			return false;
		}
		return false;
	}
	static void remove_key(QJsonObject &object, const QStringList &keys, qsizetype from, qsizetype to)
	{
		if (auto next = from + 1; next > to) {
			return;
		} else if (const QString &key = keys[from]; next == to) {
			object.remove(key);
		} else if (auto jv = object.value(key); jv.isObject()) {
			auto obj = jv.toObject();
			remove_key(obj, keys, next, to);
			set_value(object, key, obj);
		}
	}
};

LIBUTILSAPI_API pls_config_t *pls_config_open(const QString &config_path, bool existing)
{
	if (auto config = pls_new<pls_config_t>(config_path); config->open(existing)) {
		LocalGlobalVars::g_configs.insert(config);
		return config;
	} else {
		pls_delete(config);
		return nullptr;
	}
}
LIBUTILSAPI_API void pls_config_save(pls_config_t *config)
{
	config->save();
}
LIBUTILSAPI_API bool pls_config_close(pls_config_t *config)
{
	LocalGlobalVars::g_configs.erase(config);
	pls_delete(config);
	return true;
}
LIBUTILSAPI_API bool pls_config_is_valid(pls_config_t *config)
{
	return config && LocalGlobalVars::g_configs.find(config) != LocalGlobalVars::g_configs.end();
}
LIBUTILSAPI_API void pls_config_close_all(bool save)
{
	for (auto config : LocalGlobalVars::g_configs) {
		if (save)
			pls_config_save(config);
		pls_delete(config, nullptr);
	}
	LocalGlobalVars::g_configs.clear();
}

LIBUTILSAPI_API bool pls_app_config_open(const QString &config_path, bool existing)
{
	pls_app_config_close();
	LocalGlobalVars::g_app_config = pls_config_open(config_path, existing);
	return LocalGlobalVars::g_app_config;
}
LIBUTILSAPI_API void pls_app_config_save()
{
	if (pls_config_is_valid(LocalGlobalVars::g_app_config))
		pls_config_save(LocalGlobalVars::g_app_config);
}
LIBUTILSAPI_API void pls_app_config_close()
{
	pls_delete(LocalGlobalVars::g_app_config, pls_config_close, nullptr);
}
LIBUTILSAPI_API pls_config_t *pls_app_config()
{
	return LocalGlobalVars::g_app_config;
}

LIBUTILSAPI_API bool pls_user_config_open(const QString &config_path, bool existing)
{
	pls_user_config_close();
	LocalGlobalVars::g_user_config = pls_config_open(config_path, existing);
	return LocalGlobalVars::g_user_config;
}
LIBUTILSAPI_API void pls_user_config_save()
{
	if (pls_config_is_valid(LocalGlobalVars::g_user_config))
		pls_config_save(LocalGlobalVars::g_user_config);
}
LIBUTILSAPI_API void pls_user_config_close()
{
	pls_delete(LocalGlobalVars::g_user_config, pls_config_close, nullptr);
}
LIBUTILSAPI_API pls_config_t *pls_user_config()
{
	return LocalGlobalVars::g_user_config;
}

LIBUTILSAPI_API QStringList pls_config_keys(pls_config_t *config)
{
	return config->m_object.keys();
}
LIBUTILSAPI_API void pls_config_clear(pls_config_t *config)
{
	config->clear();
}
LIBUTILSAPI_API bool pls_config_has_key(pls_config_t *config, const QStringList &keys)
{
	return config->has_key(keys);
}
LIBUTILSAPI_API void pls_config_remove_key(pls_config_t *config, const QStringList &keys)
{
	config->remove_key(keys);
}

LIBUTILSAPI_API std::optional<QJsonArray> pls_config_get_array(pls_config_t *config, const QStringList &keys)
{
	return config->get_value(keys, pls_config_get_array);
}
LIBUTILSAPI_API std::optional<QJsonObject> pls_config_get_object(pls_config_t *config, const QStringList &keys)
{
	return config->get_value(keys, pls_config_get_object);
}
LIBUTILSAPI_API std::optional<bool> pls_config_get_bool(pls_config_t *config, const QStringList &keys)
{
	return config->get_value(keys, pls_config_get_bool);
}
LIBUTILSAPI_API std::optional<qint64> pls_config_get_int(pls_config_t *config, const QStringList &keys)
{
	return config->get_value(keys, pls_config_get_int);
}
LIBUTILSAPI_API std::optional<double> pls_config_get_double(pls_config_t *config, const QStringList &keys)
{
	return config->get_value(keys, pls_config_get_double);
}
LIBUTILSAPI_API std::optional<QString> pls_config_get_string(pls_config_t *config, const QStringList &keys)
{
	return config->get_value(keys, pls_config_get_string);
}
LIBUTILSAPI_API std::optional<QList<bool>> pls_config_get_bool_list(pls_config_t *config, const QStringList &keys)
{
	return config->get_value(keys, pls_config_get_bool_list);
}
LIBUTILSAPI_API std::optional<QList<qint64>> pls_config_get_int_list(pls_config_t *config, const QStringList &keys)
{
	return config->get_value(keys, pls_config_get_int_list);
}
LIBUTILSAPI_API std::optional<QList<double>> pls_config_get_double_list(pls_config_t *config, const QStringList &keys)
{
	return config->get_value(keys, pls_config_get_double_list);
}
LIBUTILSAPI_API std::optional<QStringList> pls_config_get_string_list(pls_config_t *config, const QStringList &keys)
{
	return config->get_value(keys, pls_config_get_string_list);
}

LIBUTILSAPI_API bool pls_config_set_array(pls_config_t *config, const QStringList &keys, const QJsonArray &value)
{
	return config->set_value(keys, value, pls_config_set_array);
}
LIBUTILSAPI_API bool pls_config_set_object(pls_config_t *config, const QStringList &keys, const QJsonObject &value)
{
	return config->set_value(keys, value, pls_config_set_object);
}
LIBUTILSAPI_API bool pls_config_set_bool(pls_config_t *config, const QStringList &keys, bool value)
{
	return config->set_value(keys, value, pls_config_set_bool);
}
LIBUTILSAPI_API bool pls_config_set_int(pls_config_t *config, const QStringList &keys, qint64 value)
{
	return config->set_value(keys, value, pls_config_set_int);
}
LIBUTILSAPI_API bool pls_config_set_double(pls_config_t *config, const QStringList &keys, double value)
{
	return config->set_value(keys, value, pls_config_set_double);
}
LIBUTILSAPI_API bool pls_config_set_string(pls_config_t *config, const QStringList &keys, const QString &value)
{
	return config->set_value(keys, value, pls_config_set_string);
}
LIBUTILSAPI_API bool pls_config_set_bool_list(pls_config_t *config, const QStringList &keys, const QList<bool> &value)
{
	return config->set_value(keys, value, pls_config_set_bool_list);
}
LIBUTILSAPI_API bool pls_config_set_int_list(pls_config_t *config, const QStringList &keys, const QList<qint64> &value)
{
	return config->set_value(keys, value, pls_config_set_int_list);
}
LIBUTILSAPI_API bool pls_config_set_double_list(pls_config_t *config, const QStringList &keys, const QList<double> &value)
{
	return config->set_value(keys, value, pls_config_set_double_list);
}
LIBUTILSAPI_API bool pls_config_set_string_list(pls_config_t *config, const QStringList &keys, const QStringList &value)
{
	return config->set_value(keys, value, pls_config_set_string_list);
}

LIBUTILSAPI_API QStringList pls_config_keys(const QJsonObject &object)
{
	return object.keys();
}
LIBUTILSAPI_API void pls_config_clear(QJsonObject &object)
{
	object = QJsonObject();
}
LIBUTILSAPI_API bool pls_config_has_key(const QJsonObject &object, const QStringList &keys)
{
	return pls_config_t::has_key(object, keys);
}
LIBUTILSAPI_API void pls_config_remove_key(QJsonObject &object, const QStringList &keys)
{
	pls_config_t::remove_key(object, keys);
}

LIBUTILSAPI_API std::optional<QJsonArray> pls_config_get_array(const QJsonObject &object, const QStringList &keys)
{
	if (auto attr = pls_config_t::get_value(object, keys); !attr)
		return std::nullopt;
	else if (const auto &value = attr.value(); value.isArray())
		return value.toArray();
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<QJsonObject> pls_config_get_object(const QJsonObject &object, const QStringList &keys)
{
	if (auto attr = pls_config_t::get_value(object, keys); !attr)
		return std::nullopt;
	else if (const auto &value = attr.value(); value.isObject())
		return value.toObject();
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<bool> pls_config_get_bool(const QJsonObject &object, const QStringList &keys)
{
	if (auto attr = pls_config_t::get_value(object, keys); !attr)
		return std::nullopt;
	else if (const auto &value = attr.value(); value.isBool())
		return value.toBool();
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<qint64> pls_config_get_int(const QJsonObject &object, const QStringList &keys)
{
	if (auto attr = pls_config_t::get_value(object, keys); !attr)
		return std::nullopt;
	else if (const auto &value = attr.value(); value.isDouble())
		return value.toInteger();
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<double> pls_config_get_double(const QJsonObject &object, const QStringList &keys)
{
	if (auto attr = pls_config_t::get_value(object, keys); !attr)
		return std::nullopt;
	else if (const auto &value = attr.value(); value.isDouble())
		return value.toDouble();
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<QString> pls_config_get_string(const QJsonObject &object, const QStringList &keys)
{
	if (auto attr = pls_config_t::get_value(object, keys); !attr)
		return std::nullopt;
	else if (const auto &value = attr.value(); value.isString())
		return value.toString();
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<QList<bool>> pls_config_get_bool_list(const QJsonObject &object, const QStringList &keys)
{
	if (auto value = pls_config_get_array(object, keys); value)
		return pls_to_bool_list(value.value());
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<QList<qint64>> pls_config_get_int_list(const QJsonObject &object, const QStringList &keys)
{
	if (auto value = pls_config_get_array(object, keys); value)
		return pls_to_int_list(value.value());
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<QList<double>> pls_config_get_double_list(const QJsonObject &object, const QStringList &keys)
{
	if (auto value = pls_config_get_array(object, keys); value)
		return pls_to_double_list(value.value());
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<QStringList> pls_config_get_string_list(const QJsonObject &object, const QStringList &keys)
{
	if (auto value = pls_config_get_array(object, keys); value)
		return pls_to_string_list(value.value());
	return std::nullopt;
}

LIBUTILSAPI_API bool pls_config_set_array(QJsonObject &object, const QStringList &keys, const QJsonArray &value)
{
	return pls_config_t::set_value(object, keys, value);
}
LIBUTILSAPI_API bool pls_config_set_object(QJsonObject &object, const QStringList &keys, const QJsonObject &value)
{
	return pls_config_t::set_value(object, keys, value);
}
LIBUTILSAPI_API bool pls_config_set_bool(QJsonObject &object, const QStringList &keys, bool value)
{
	return pls_config_t::set_value(object, keys, value);
}
LIBUTILSAPI_API bool pls_config_set_int(QJsonObject &object, const QStringList &keys, qint64 value)
{
	return pls_config_t::set_value(object, keys, value);
}
LIBUTILSAPI_API bool pls_config_set_double(QJsonObject &object, const QStringList &keys, double value)
{
	return pls_config_t::set_value(object, keys, value);
}
LIBUTILSAPI_API bool pls_config_set_string(QJsonObject &object, const QStringList &keys, const QString &value)
{
	return pls_config_t::set_value(object, keys, value);
}
LIBUTILSAPI_API bool pls_config_set_bool_list(QJsonObject &object, const QStringList &keys, const QList<bool> &value)
{
	return pls_config_t::set_value(object, keys, pls_to_json_array(value));
}
LIBUTILSAPI_API bool pls_config_set_int_list(QJsonObject &object, const QStringList &keys, const QList<qint64> &value)
{
	return pls_config_t::set_value(object, keys, pls_to_json_array(value));
}
LIBUTILSAPI_API bool pls_config_set_double_list(QJsonObject &object, const QStringList &keys, const QList<double> &value)
{
	return pls_config_t::set_value(object, keys, pls_to_json_array(value));
}
LIBUTILSAPI_API bool pls_config_set_string_list(QJsonObject &object, const QStringList &keys, const QStringList &value)
{
	return pls_config_t::set_value(object, keys, pls_to_json_array(value));
}

static bool is_same_type(const std::optional<QJsonValue> &attr, const std::optional<QJsonValue::Type> &type)
{
	if ((!type) || (attr.value().type() == type.value()))
		return true;
	return false;
}

LIBUTILSAPI_API std::optional<QJsonValue> pls_find_attr(const QJsonObject &object, const QString &name, bool recursion, const std::optional<QJsonValue::Type> &type)
{
	if (auto attr = pls_get_attr(object, name); attr && is_same_type(attr, type))
		return attr;
	else if (!recursion)
		return std::nullopt;

	for (auto iter = object.begin(), end = object.end(); iter != end; ++iter) {
		if (auto value = iter.value(); !value.isObject()) {
			continue;
		} else if (auto attr = pls_find_attr(value.toObject(), name, recursion, type); attr) {
			return attr;
		}
	}
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<QJsonValue> pls_get_attr(const QJsonObject &object, const QString &name)
{
	if (object.isEmpty())
		return std::nullopt;
	else if (auto attr = object.value(name); !attr.isUndefined())
		return attr;
	return std::nullopt;
}
static std::optional<QJsonValue> get_attr(const QJsonObject &object, const QStringList &names, qsizetype from, qsizetype to)
{
	if (auto next = from + 1; next == to)
		return pls_get_attr(object, names[from]);
	else if (next > to)
		return std::nullopt;
	else if (auto val = pls_get_attr(object, names[from]); !val)
		return std::nullopt;
	else if (val.value().isObject())
		return get_attr(val.value().toObject(), names, from + 1, to);
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<QJsonValue> pls_get_attr(const QJsonObject &object, const QStringList &names, qsizetype from, qsizetype n)
{
	if (object.isEmpty() || names.isEmpty() || (from < 0) || (n == 0))
		return std::nullopt;
	else if (auto size = names.size(); size > from)
		return get_attr(object, names, from, from + ((n > 0) ? qMin(n, size - from) : (size - from)));
	return std::nullopt;
}

LIBUTILSAPI_API QList<pls_attr_name_t> pls_to_attr_names(const QStringList &names, int index)
{
	QList<pls_attr_name_t> attr_names;
	for (const auto &name : names)
		attr_names.append(pls_attr_name_t(name, index));
	return attr_names;
}

LIBUTILSAPI_API std::optional<QJsonValue> pls_get_attr(const QJsonValue &json, const pls_attr_name_t &name)
{
	if (auto attrs = pls_get_attrs(json, name); !attrs.isEmpty())
		return attrs.first();
	return std::nullopt;
}
static QList<QJsonValue> get_attr(const QJsonObject &object, const pls_attr_name_t &name)
{
	if (object.isEmpty())
		return {};
	else if (auto attr = object.value(name.m_name); !attr.isUndefined())
		return {attr};
	return {};
}
static QList<QJsonValue> get_attr(const QJsonArray &array, const pls_attr_name_t &name)
{
	if (array.isEmpty() || (name.m_name != QStringLiteral("[]"))) {
		return {};
	} else if (name.m_index == pls_attr_name_t::First) {
		return {array.first()};
	} else if (name.m_index == pls_attr_name_t::Last) {
		return {array.last()};
	} else if (name.m_index == pls_attr_name_t::All) {
		QList<QJsonValue> attrs;
		for (auto i : array)
			attrs.append(i);
		return attrs;
	} else if ((name.m_index > 0) && (name.m_index < array.size())) {
		return {array[name.m_index]};
	}
	return {};
}
LIBUTILSAPI_API QList<QJsonValue> pls_get_attrs(const QJsonValue &json, const pls_attr_name_t &name)
{
	if (json.isObject())
		return get_attr(json.toObject(), name);
	else if (json.isArray())
		return get_attr(json.toArray(), name);
	return {};
}
LIBUTILSAPI_API std::optional<QJsonValue> pls_get_attr(const QJsonValue &json, const QList<pls_attr_name_t> &names, qsizetype from, qsizetype n)
{
	if (auto attrs = pls_get_attrs(json, names, from, n); !attrs.isEmpty())
		return attrs.first();
	return std::nullopt;
}
static void get_attrs(QList<QJsonValue> &attrs, const QJsonValue &json, const QList<pls_attr_name_t> &names, qsizetype from, qsizetype to)
{
	if (json.isNull() || json.isUndefined())
		return;
	else if (auto next = from + 1; next == to) {
		attrs.append(pls_get_attrs(json, names[from]));
	} else if (next < to) {
		for (auto attr : pls_get_attrs(json, names[from]))
			get_attrs(attrs, attr, names, from + 1, to);
	}
}
LIBUTILSAPI_API QList<QJsonValue> pls_get_attrs(const QJsonValue &json, const QList<pls_attr_name_t> &names, qsizetype from, qsizetype n)
{
	if (json.isNull() || json.isUndefined() || names.isEmpty() || (from < 0) || (n == 0))
		return {};
	else if (auto size = names.size(); from < size) {
		QList<QJsonValue> attrs;
		get_attrs(attrs, json, names, from, from + ((n > 0) ? qMin(n, size - from) : (size - from)));
		return attrs;
	}
	return {};
}

template<typename Container>
static auto get_attr(const Container &attrs, const QStringList &names, qsizetype from,
		     qsizetype to) -> std::enable_if_t<std::is_same_v<Container, QVariantMap> || std::is_same_v<Container, QVariantHash>, std::optional<QVariant>>
{
	if (auto next = from + 1; next == to)
		return pls_get_attr(attrs, names[from]);
	else if (next > to)
		return std::nullopt;

	auto val = pls_get_attr(attrs, names[from]);
	if (!val)
		return std::nullopt;

	switch (val.value().typeId()) {
	case QMetaType::QVariantMap:
		return get_attr(val.value().toMap(), names, from + 1, to);
	case QMetaType::QVariantHash:
		return get_attr(val.value().toHash(), names, from + 1, to);
	default:
		return std::nullopt;
	}
}
LIBUTILSAPI_API std::optional<QVariant> pls_get_attr(const QVariantHash &attrs, const QString &name)
{
	if (auto iter = attrs.find(name); iter != attrs.end())
		return iter.value();
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<QVariant> pls_get_attr(const QVariantMap &attrs, const QString &name)
{
	if (auto iter = attrs.find(name); iter != attrs.end())
		return iter.value();
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<QVariant> pls_get_attr(const QVariantHash &attrs, const QStringList &names, qsizetype from, qsizetype n)
{
	if (attrs.isEmpty() || names.isEmpty() || (from < 0) || (n == 0))
		return std::nullopt;
	else if (auto size = names.size(); size > from)
		return get_attr(attrs, names, from, from + ((n > 0) ? qMin(n, size - from) : (size - from)));
	return std::nullopt;
}
LIBUTILSAPI_API std::optional<QVariant> pls_get_attr(const QVariantMap &attrs, const QStringList &names, qsizetype from, qsizetype n)
{
	if (attrs.isEmpty() || names.isEmpty() || (from < 0) || (n == 0))
		return std::nullopt;
	else if (auto size = names.size(); size > from)
		return get_attr(attrs, names, from, from + ((n > 0) ? qMin(n, size - from) : (size - from)));
	return std::nullopt;
}

LIBUTILSAPI_API QString pls_get_app_dir()
{
#if defined(Q_OS_WIN)
	std::array<wchar_t, 512> dir;
	GetModuleFileNameW(nullptr, dir.data(), static_cast<DWORD>(dir.size()));
	PathRemoveFileSpecW(dir.data());
	return QString::fromWCharArray(dir.data());
#elif defined(Q_OS_MACOS)
	return pls_libutil_api_mac::pls_get_app_executable_dir();
#endif
}
LIBUTILSAPI_API QString pls_get_app_data_path(const QString &name)
{
#if defined(Q_OS_WIN)
	if (name.isEmpty())
		return pls_normalize_path(pls_get_app_dir() + QStringLiteral("/../../data"));
	else if (name.startsWith('/') || name.startsWith('\\'))
		return pls_normalize_path(pls_get_app_dir() + QStringLiteral("/../../data") + name);
	else
		return pls_normalize_path(pls_get_app_dir() + QStringLiteral("/../../data/") + name);
#elif defined(Q_OS_MACOS)
	if (name.isEmpty())
		return pls_get_app_resource_dir() + QStringLiteral("/data");
	else if (name.startsWith('/'))
		return pls_get_app_resource_dir() + QStringLiteral("/data") + name;
	else
		return pls_get_app_resource_dir() + QStringLiteral("/data/") + name;
#endif
}
LIBUTILSAPI_API QString pls_get_app_data_path_pn(const QString &name)
{
	if (name.isEmpty())
		return pls_get_app_data_path(QStringLiteral("/prism-studio"));
#if defined(Q_OS_WIN)
	else if (name.startsWith('/') || name.startsWith('\\'))
#elif defined(Q_OS_MACOS)
	else if (name.startsWith('/'))
#endif
		return pls_get_app_data_path(QStringLiteral("/prism-studio") + name);
	else
		return pls_get_app_data_path(QStringLiteral("/prism-studio/") + name);
}
LIBUTILSAPI_API QString pls_get_prism_plugins_dir()
{
#if defined(Q_OS_WIN)
	return pls_normalize_path(pls_get_app_dir()) + QStringLiteral("/../../prism-plugins");
#elif defined(Q_OS_MACOS)
	return pls_get_app_plugin_dir();
#endif
}

static QString get_app_user_data_path(const QString &name)
{
#if defined(Q_OS_WIN)
	wchar_t wpath[MAX_PATH];
	memset(wpath, 0, sizeof(wpath));
	SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, wpath);
	QString dirPath = QDir::fromNativeSeparators(QString::fromUtf8(pls_unicode_to_utf8(wpath)));
#elif defined(Q_OS_MACOS)
	QString dirPath = pls_get_mac_app_data_dir();
#endif

	if (name.isEmpty())
		return dirPath;
#if defined(Q_OS_WIN)
	else if (name.startsWith('/') || name.startsWith('\\'))
#elif defined(Q_OS_MACOS)
	else if (name.startsWith('/'))
#endif
		return dirPath + name;
	return dirPath + '/' + name;
}
LIBUTILSAPI_API QString pls_get_app_user_data_dir_path(const QString &name, bool mkdir)
{
	auto dir_path = get_app_user_data_path(name);
	if (mkdir)
		pls_mkdir(dir_path);
	return dir_path;
}
LIBUTILSAPI_API QString pls_get_app_user_data_dir_path_pn(const QString &name, bool mkdir)
{
	if (name.isEmpty())
		return pls_get_app_user_data_dir_path(get_user_data_product_name(), mkdir);
#if defined(Q_OS_WIN)
	else if (name.startsWith('/') || name.startsWith('\\'))
#elif defined(Q_OS_MACOS)
	else if (name.startsWith('/'))
#endif
		return pls_get_app_user_data_dir_path(get_user_data_product_name() + name, mkdir);
	else
		return pls_get_app_user_data_dir_path(get_user_data_product_name() + '/' + name, mkdir);
}
LIBUTILSAPI_API QString pls_get_app_user_data_file_path(const QString &name, bool mkdir)
{
	auto file_path = get_app_user_data_path(name);
	if (mkdir)
		pls_mkfiledir(file_path);
	return file_path;
}
LIBUTILSAPI_API QString pls_get_app_user_data_file_path_pn(const QString &name, bool mkdir)
{
	if (name.isEmpty())
		return pls_get_app_user_data_file_path(get_user_data_product_name(), mkdir);
#if defined(Q_OS_WIN)
	else if (name.startsWith('/') || name.startsWith('\\'))
#elif defined(Q_OS_MACOS)
	else if (name.startsWith('/'))
#endif
		return pls_get_app_user_data_file_path(get_user_data_product_name() + name, mkdir);
	else
		return pls_get_app_user_data_file_path(get_user_data_product_name() + '/' + name, mkdir);
}
LIBUTILSAPI_API QString pls_get_app_pn()
{
#if defined(Q_OS_WIN)
	pls::wchars<512> processName;
	GetModuleFileNameW(nullptr, processName, (DWORD)processName.capacity());
	return QString::fromWCharArray(PathFindFileNameW(processName));
#elif defined(Q_OS_MACOS)
	return pls_libutil_api_mac::pls_get_app_pn();
#endif
}

LIBUTILSAPI_API QString pls_get_dll_dir(const QString &dll_name)
{
#if defined(Q_OS_WIN)
	if (auto hmodule = GetModuleHandleW(dll_name.toStdWString().c_str()); hmodule) {
		std::array<wchar_t, 512> dir;
		GetModuleFileNameW(hmodule, dir.data(), sizeof(dir));
		PathRemoveFileSpecW(dir.data());
		return QString::fromWCharArray(dir.data());
	}
	return QString();
#elif defined(Q_OS_MACOS)
	return pls_libutil_api_mac::pls_get_dll_dir(dll_name);
#endif
}

LIBUTILSAPI_API QString pls_get_temp_dir(const QString &name)
{
	auto dirs = QStandardPaths::standardLocations(QStandardPaths::TempLocation);
	QString dirPath = dirs.first() + '/' + name;
	pls_mkdir(dirPath);
	return dirPath;
}

#ifdef Q_OS_WIN
static bool is_win_abs_path(const QString &path)
{
	if (path.size() < 2)
		return false;
	else if (path[0].isLetter() && (path[1] == ':'))
		return true;
	return false;
}
#else
static bool is_linux_abs_path(const QString &path)
{
	if (!path.isEmpty())
		return path[0] == '/';
	return false;
}
#endif
LIBUTILSAPI_API bool pls_is_abs_path(const QString &path)
{
#ifdef Q_OS_WIN
	if (is_win_abs_path(path))
		return true;
#else
	if (is_linux_abs_path(path))
		return true;
#endif
	return false;
}
LIBUTILSAPI_API QString pls_to_abs_path(const QString &path)
{
	if (!pls_is_abs_path(path))
		return QDir::currentPath() + '/' + path;
	return path;
}
LIBUTILSAPI_API bool pls_is_path_sep(char ch)
{
#ifdef Q_OS_WIN
	return ch == '\\' || ch == '/';
#else
	return ch == '/';
#endif
}
LIBUTILSAPI_API bool pls_is_path_sep(wchar_t ch)
{
#ifdef Q_OS_WIN
	return ch == L'\\' || ch == L'/';
#else
	return ch == '/';
#endif
}
LIBUTILSAPI_API QString pls_normalize_path(const QString &name)
{
	return QDir::cleanPath(QDir::fromNativeSeparators(name));
}
LIBUTILSAPI_API const char *pls_get_path_file_name(const char *path)
{
	auto length = strlen(path);
	for (auto pos = path + length - 1; pos >= path; --pos) {
		if (pls_is_path_sep(*pos)) {
			return pos + 1;
		}
	}
	return path;
}
LIBUTILSAPI_API const wchar_t *pls_get_path_file_name(const wchar_t *path)
{
	auto length = wcslen(path);
	for (auto pos = path + length - 1; pos >= path; --pos) {
		if (pls_is_path_sep(*pos)) {
			return pos + 1;
		}
	}
	return path;
}
LIBUTILSAPI_API QString pls_get_path_file_name(const QString &path)
{
	if (path.isEmpty()) {
		return {};
	} else if (auto off1 = path.lastIndexOf('/'); off1 >= 0) {
		return path.mid(off1 + 1);
	} else if (auto off2 = path.lastIndexOf('\\'); off2 >= 0) {
		return path.mid(off2 + 1);
	}
	return path;
}

LIBUTILSAPI_API QString pls_get_path_file_suffix(const QString &path)
{
	if (auto file_name = pls_get_path_file_name(path); file_name.isEmpty()) {
		return {};
	} else if (auto off = file_name.lastIndexOf('.'); off >= 0) {
		return file_name.mid(off);
	}
	return {};
}
LIBUTILSAPI_API QString pls_remove_path_file_name(const QString &path)
{
	if (path.isEmpty()) {
		return {};
	} else if (path.endsWith('/') || path.endsWith('\\')) {
		return pls_remove_path_file_name(path.left(path.length() - 1));
	} else if (auto off1 = path.lastIndexOf('/'); off1 >= 0) {
		return path.left(off1);
	} else if (auto off2 = path.lastIndexOf('\\'); off2 >= 0) {
		return path.left(off2);
	}
	return {};
}

static bool enum_dir(const QString &dir, const std::function<bool(const QString &reldir, const QFileInfo &fi)> &result, const std::function<bool(const QString &reldir, const QFileInfo &fi)> &filter,
		     bool recursion, QDir::Filters filters, QDir::SortFlags sort, const QString &reldir = QString())
{
	for (const auto &fi : QDir(dir).entryInfoList(filters, sort)) {
		if (pls_invoke_safe(false, filter, reldir, fi))
			continue;
		else if ((!pls_invoke_safe(result, reldir, fi)) ||
			 (recursion && fi.isDir() && !enum_dir(fi.filePath(), result, filter, recursion, filters, sort, reldir.isEmpty() ? fi.fileName() : (reldir + '/' + fi.fileName()))))
			return false;
	}
	return true;
}
LIBUTILSAPI_API bool pls_enum_dir(const QString &dir, const std::function<bool(const QString &reldir, const QFileInfo &fi)> &result,
				  const std::function<bool(const QString &reldir, const QFileInfo &fi)> &filter, bool recursion, QDir::Filters filters, QDir::SortFlags sort)
{
	return enum_dir(dir, result, filter, recursion, filters, sort);
}
LIBUTILSAPI_API QStringList pls_enum_dirs(const QString &dir, const std::function<bool(const QString &reldir, const QString &name)> &filter, bool recursion, bool relative_dir)
{
	QStringList dirs;
	pls_enum_dir(
		dir,
		[&dirs, relative_dir](const QString &reldir, const QFileInfo &fi) {
			if (!fi.isDir())
				return true;
			else if (!relative_dir)
				dirs.append(fi.filePath());
			else if (!reldir.isEmpty())
				dirs.append(reldir + '/' + fi.fileName());
			else
				dirs.append(fi.fileName());
			return true;
		},
		[filter](const QString &reldir, const QFileInfo &fi) {
			if (fi.isFile() && pls_invoke_safe(false, filter, reldir, fi.fileName()))
				return true;
			return false;
		},
		recursion,                         //
		QDir::Dirs | QDir::NoDotAndDotDot, //
		QDir::Name);
	return dirs;
}
LIBUTILSAPI_API QStringList pls_enum_files(const QString &dir, const std::function<bool(const QString &reldir, const QString &name)> &filter, bool recursion, bool relative_dir)
{
	QStringList files;
	pls_enum_dir(
		dir,
		[&files, relative_dir](const QString &reldir, const QFileInfo &fi) {
			if (!fi.isFile())
				return true;
			else if (!relative_dir)
				files.append(fi.filePath());
			else if (!reldir.isEmpty())
				files.append(reldir + '/' + fi.fileName());
			else
				files.append(fi.filePath());
			return true;
		},
		[filter](const QString &reldir, const QFileInfo &fi) {
			if (fi.isFile() && pls_invoke_safe(false, filter, reldir, fi.fileName()))
				return true;
			return false;
		},
		recursion,                                                                     //
		recursion ? (QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot) : (QDir::Files), //
		QDir::Name | QDir::DirsLast);
	return files;
}

static std::optional<QString> find_subdir_contains_spec_file(const QFileInfo &fi, const QString &file_name, Qt::CaseSensitivity cs)
{
	if (fi.isDir()) {
		return pls_find_subdir_contains_spec_file(fi.absoluteFilePath(), file_name, cs);
	} else if (!fi.fileName().compare(file_name, cs)) {
		return fi.absolutePath();
	} else {
		return std::nullopt;
	}
}
LIBUTILSAPI_API std::optional<QString> pls_find_subdir_contains_spec_file(const QString &dir, const QString &file_name, Qt::CaseSensitivity cs)
{
	for (const auto &fi : QDir(dir).entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot, QDir::DirsLast)) {
		if (auto subdir = find_subdir_contains_spec_file(fi, file_name, cs); subdir) {
			return subdir;
		}
	}
	return std::nullopt;
}

static std::optional<QString> find_subdir_contains_spec_filename(const QFileInfo &fi, const QString &file_name, Qt::CaseSensitivity cs)
{
	if (fi.isDir()) {
		return pls_find_subdir_contains_spec_filename(fi.absoluteFilePath(), file_name, cs);
	} else if (fi.fileName().contains(file_name, cs)) {
		return fi.filePath();
	} else {
		return std::nullopt;
	}
}
LIBUTILSAPI_API std::optional<QString> pls_find_subdir_contains_spec_filename(const QString &dir, const QString &file_name, Qt::CaseSensitivity cs)
{
	for (const auto &fi : QDir(dir).entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot, QDir::DirsLast)) {
		if (auto subdir = find_subdir_contains_spec_filename(fi, file_name, cs); subdir) {
			return subdir;
		}
	}
	return std::nullopt;
}

LIBUTILSAPI_API bool pls_remove_file(const QString &path, QString *error)
{
	if (QFile file(path); (!file.exists()) || file.remove()) {
		return true;
	} else {
		pls_set_value(error, file.errorString());
		return false;
	}
}

LIBUTILSAPI_API bool pls_remove_dir(const QString &path, QString *error)
{
	if (QDir dir(path); (!dir.exists()) || dir.removeRecursively()) {
		return true;
	} else {
		return false;
	}
}

LIBUTILSAPI_API bool pls_rename_file(const QString &old_file, const QString &new_file, QString *error)
{
	if (!pls_remove_file(new_file, error)) {
		return false;
	} else if (QFile file(old_file); file.rename(new_file)) {
		return true;
	} else {
		pls_set_value(error, file.errorString());
		return false;
	}
}

LIBUTILSAPI_API bool pls_copy_file(const QString &src_file, const QString &dest_file, QString *error)
{
	if (QFile src(src_file); !src.exists()) {
		pls_set_value(error, "source file does not exist");
		return false;
	} else if (!pls_remove_file(dest_file, error)) {
		return false;
	} else if (!pls_mkfiledir(dest_file)) {
		pls_set_value(error, "create destination file directory failed");
		return false;
	} else if (!src.copy(dest_file)) {
		pls_set_value(error, src.errorString());
		return false;
	}
	return true;
}
static bool copy_dir(const QFileInfo &fi, const QDir &dest, QString *error)
{
	return pls_copy_dir(fi.filePath(), dest.filePath(fi.fileName()), error);
}
static bool copy_file(const QFileInfo &fi, const QDir &dest, QString *error)
{
	return pls_copy_file(fi.filePath(), dest.filePath(fi.fileName()), error);
}
LIBUTILSAPI_API bool pls_copy_dir(const QString &src_dir, const QString &dest_dir, QString *error)
{
	if (QDir src(src_dir); !src.exists()) {
		pls_set_value(error, "source directory does not exist");
		return false;
	} else if (QDir dest(dest_dir); !pls_mkdir(dest)) {
		pls_set_value(error, "create destination directory failed");
		return false;
	} else {
		for (const auto &fi : src.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot, QDir::Name | QDir::DirsLast))
			if (auto dir = fi.isDir(); (dir && !copy_dir(fi, dest, error)) || (!dir && !copy_file(fi, dest, error)))
				return false;
		return true;
	}
}

LIBUTILSAPI_API QString pls_get_installed_obs_version()
{
#ifdef Q_OS_WIN
	return "";
#else
	return pls_libutil_api_mac::pls_get_app_version_by_identifier("com.obsproject.obs-studio");
#endif
}

class pls_process_t {
public:
#if defined(Q_OS_WIN)
	HANDLE m_process;
	pls_process_t(HANDLE process) : m_process(process) {}
	~pls_process_t() { pls_delete(m_process, CloseHandle, nullptr); }
#elif defined(Q_OS_MACOS)
	MacHandle m_process;
	pls_process_t(MacHandle process) : m_process(process) {}
	~pls_process_t() { pls_delete(m_process, nullptr); }
#endif
};
#if defined(Q_OS_WIN)
static pls_process_t *new_process(HANDLE hProcess, bool terminate = true)
{
	if (auto process = pls_new_nothrow<pls_process_t>(hProcess); process) {
		return process;
	}

	if (terminate) {
		TerminateProcess(hProcess, 0xffff);
		WaitForSingleObject(hProcess, INFINITE);
	}

	pls_delete(hProcess, CloseHandle);
	return nullptr;
}
#elif defined(Q_OS_MACOS)
static pls_process_t *new_process(MacHandle hProcess, bool terminate = true)
{
	if (hProcess->pid == 0) {
		return nullptr;
	}
	if (auto process = pls_new_nothrow<pls_process_t>(hProcess); process) {
		return process;
	}

	if (terminate) {
		pls_libutil_api_mac::pls_process_destroy(hProcess);
	}
	return nullptr;
}
#endif
LIBUTILSAPI_API pls_process_t *pls_process_create(const QString &program, const QStringList &arguments, bool run_as)
{
	return pls_process_create(program, arguments, QString(), run_as);
}
LIBUTILSAPI_API pls_process_t *pls_process_create(const QString &program, const QStringList &arguments, const QString &work_dir, bool run_as)
{
	QFileInfo appFi(program);
	auto name = appFi.completeBaseName();

#if defined(Q_OS_WIN)
	std::wstring workdir;
	if (!work_dir.isEmpty()) {
		workdir = work_dir.toStdWString();
	} else {
		workdir = appFi.dir().absolutePath().toStdWString();
	}

	auto app = pls_add_quotes(program).toStdWString();
	// Preserve argument order, duplicate values, and empty arguments.
	auto args = pls_map<QList>(arguments, pls_add_quotes).join(' ').toStdWString();
	auto command = app + L' ' + args;

	PROCESS_INFORMATION pi;
	ZeroMemory(&pi, sizeof(pi));

	STARTUPINFOW si;
	ZeroMemory(&si, sizeof(si));
	si.cb = sizeof(si);

	if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, workdir.c_str(), &si, &pi)) {
		pls_delete(pi.hThread, CloseHandle, nullptr);
		return new_process(pi.hProcess);
	}

	auto errorCode = GetLastError();
	PLS_WARN_LOGEX(UTILS_API_MODULE, {{"createprocessName", name.toUtf8().constData()}, {"createprocessErrorCode", std::to_string(errorCode).c_str()}}, "CreateProcess failed for %s: %d",
		       name.toUtf8().constData(), errorCode);
	if (!run_as || errorCode != ERROR_ELEVATION_REQUIRED) {
		pls_set_last_error(errorCode);
		return nullptr;
	}

	SHELLEXECUTEINFOW sei;
	ZeroMemory(&sei, sizeof(sei));
	sei.cbSize = sizeof(sei);
	sei.fMask = SEE_MASK_NOCLOSEPROCESS;
	sei.lpVerb = L"runas";
	sei.lpFile = app.data();
	sei.lpParameters = args.data();
	sei.lpDirectory = workdir.data();
	sei.nShow = SW_SHOWNORMAL;
	if (ShellExecuteExW(&sei)) {
		return new_process(sei.hProcess);
	}

	errorCode = (DWORD)(uintptr_t)sei.hInstApp;
	PLS_WARN_LOGEX(UTILS_API_MODULE, {{"createprocessName", name.toUtf8().constData()}, {"createprocessErrorCode", std::to_string(errorCode).c_str()}}, "ShellExecuteEx failed for %s: %d",
		       name.toUtf8().constData(), errorCode);
	pls_set_last_error(errorCode);
	return nullptr;
#else
	QString workdir = work_dir;
	if (work_dir.isEmpty()) {
		workdir = appFi.dir().absolutePath();
	}
	MacHandle handle = pls_libutil_api_mac::pls_process_create(program, arguments, workdir);
	pls_process_t *process = new_process(handle);
	pls_add_monitor_process_exit_event(process);
	return process;
#endif
}
LIBUTILSAPI_API pls_process_t *pls_process_create(uint32_t process_id)
{
#if defined(Q_OS_WIN)
	if (auto hProcess = OpenProcess(PROCESS_ALL_ACCESS, FALSE, process_id); hProcess) {
		return new_process(hProcess, false);
	} else if (auto hLimitedProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE, FALSE, process_id); hLimitedProcess) {
		return new_process(hLimitedProcess, false);
	}
	return nullptr;
#elif defined(Q_OS_MACOS)
	MacHandle handle = pls_libutil_api_mac::pls_process_create(process_id);
	pls_process_t *process = new_process(handle);
	pls_add_monitor_process_exit_event(process);
	return process;
#endif
}
LIBUTILSAPI_API void pls_process_destroy(pls_process_t *process)
{
#if defined(Q_OS_MACOS)
	pls_remove_monitor_process_exit_event(process);
#endif
	pls_delete(process);
}

LIBUTILSAPI_API int pls_process_wait(pls_process_t *process, int timeout)
{
#if defined(Q_OS_WIN)
	if (process && process->m_process) {
		return WaitForSingleObject(process->m_process, (timeout >= 0) ? timeout : INFINITE) == WAIT_OBJECT_0 ? 1 : 0;
	}
	return -1;
#elif defined(Q_OS_MACOS)
	if (process && process->m_process) {
		return pls_libutil_api_mac::pls_process_wait(process->m_process, timeout);
	}
	return -1;
#endif
}
LIBUTILSAPI_API uint32_t pls_process_id(pls_process_t *process)
{
#if defined(Q_OS_WIN)
	if (process && process->m_process) {
		return GetProcessId(process->m_process);
	}
	return 0;
#elif defined(Q_OS_MACOS)
	if (process && process->m_process) {
		return pls_libutil_api_mac::pls_process_id(process->m_process);
	}
	return 0;
#endif
}
LIBUTILSAPI_API uint32_t pls_process_exit_code(pls_process_t *process, uint32_t default_exit_code)
{
	if (uint32_t exit_code = 0; pls_process_exit_code(&exit_code, process)) {
		return exit_code;
	}
	return default_exit_code;
}
LIBUTILSAPI_API bool pls_process_exit_code(uint32_t *exit_code, pls_process_t *process)
{
#if defined(Q_OS_WIN)
	if (process && process->m_process) {
		DWORD exitCode = 0;
		if (GetExitCodeProcess(process->m_process, &exitCode)) {
			*exit_code = exitCode;
			return true;
		}

		pls_set_last_error(GetLastError());
		return false;
	}
	return false;
#elif defined(Q_OS_MACOS)
	return pls_libutil_api_mac::pls_process_exit_code(process->m_process, exit_code);
#endif
}

LIBUTILSAPI_API bool pls_process_terminate(pls_process_t *process, int exit_code)
{
#if defined(Q_OS_WIN)
	if (process && process->m_process) {
		if (TerminateProcess(process->m_process, exit_code)) {
			return true;
		}

		pls_set_last_error(GetLastError());
		return false;
	}
	return false;
#elif defined(Q_OS_MACOS)
	if (process && process->m_process) {
		return pls_libutil_api_mac::pls_process_destroy(process->m_process);
	}
	return false;
#endif
}

LIBUTILSAPI_API uint32_t pls_current_process_id()
{
#if defined(Q_OS_WIN)
	return GetCurrentProcessId();
#elif defined(Q_OS_MACOS)
	return pls_libutil_api_mac::pls_current_process_id();
#endif
}

LIBUTILSAPI_API bool pls_is_valid_process_id(uint32_t process_id)
{
#if defined(Q_OS_WIN)
	bool is_valid = false;
	if (auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, process_id); snapshot != INVALID_HANDLE_VALUE) {
		PROCESSENTRY32 entry;
		ZeroMemory(&entry, sizeof(entry));
		entry.dwSize = sizeof(PROCESSENTRY32);
		for (auto i = Process32First(snapshot, &entry); i; i = Process32Next(snapshot, &entry)) {
			if (entry.th32ProcessID == process_id) {
				is_valid = true;
				break;
			}
		}
		CloseHandle(snapshot);
	}
	return is_valid;
#elif defined(Q_OS_MACOS)
	return pls_libutil_api_mac::pls_is_process_running(process_id);
#endif
}
LIBUTILSAPI_API bool pls_process_terminate(uint32_t process_id, int exit_code)
{
#if defined(Q_OS_WIN)
	if (auto hProcess = OpenProcess(PROCESS_TERMINATE, FALSE, process_id); hProcess) {
		return TerminateProcess(hProcess, exit_code) ? true : false;
	}
	return false;
#elif defined(Q_OS_MACOS)
	return pls_libutil_api_mac::pls_process_force_terminte(process_id, exit_code);
#endif
}
LIBUTILSAPI_API bool pls_process_terminate(int exit_code)
{
#if defined(Q_OS_WIN)
	return TerminateProcess(GetCurrentProcess(), exit_code) ? true : false;
#elif defined(Q_OS_MACOS)
	return pls_libutil_api_mac::pls_process_force_terminte(exit_code);
#endif
}

LIBUTILSAPI_API uint32_t pls_current_thread_id()
{
#if defined(Q_OS_WIN)
	return GetCurrentThreadId();
#elif defined(Q_OS_MACOS)
	return pthread_mach_thread_np(pthread_self());
#endif
}

LIBUTILSAPI_API void pls_sleep(uint32_t seconds)
{
	pls_sleep_ms(seconds * 1000);
}
LIBUTILSAPI_API void pls_sleep_ms(uint32_t milliseconds)
{
	QThread::msleep(milliseconds);
}

class pls_sem_t : public QSemaphore {
public:
	using QSemaphore::QSemaphore;
};
LIBUTILSAPI_API pls_sem_t *pls_sem_create(int initial_count)
{
	return pls_new_nothrow<pls_sem_t>(initial_count);
}
LIBUTILSAPI_API void pls_sem_destroy(pls_sem_t *sem)
{
	pls_delete(sem);
}
LIBUTILSAPI_API bool pls_sem_release(pls_sem_t *sem, int count)
{
	if (sem) {
		sem->release(count);
		return true;
	}
	return false;
}
LIBUTILSAPI_API bool pls_sem_try_acquire(pls_sem_t *sem)
{
	return sem ? sem->try_acquire() : false;
}
LIBUTILSAPI_API bool pls_sem_acquire(pls_sem_t *sem)
{
	if (sem) {
		sem->acquire(1);
		return true;
	}
	return false;
}

LIBUTILSAPI_API QString pls_shm_generate_unique_name()
{
	return QStringLiteral("pls_shm_name_%1_%2").arg(pls_current_process_id()).arg(pls_gen_uuid());
}
LIBUTILSAPI_API QString pls_shm_generate_cache_file_path(const QString &name)
{
	const QString cacheDirectoryPath = QDir::tempPath() + QStringLiteral("/pls_shm_cache");
	if (!QDir().mkpath(cacheDirectoryPath))
		PLS_WARN(UTILS_API_MODULE, "Failed to create shared-memory cache directory: path=%s", cacheDirectoryPath.toUtf8().constData());
	return QDir(cacheDirectoryPath).filePath(name + QStringLiteral(".dat"));
}

LIBUTILSAPI_API void pls_shm_cleanup_cache_directory()
{
	const QString cacheDirectoryPath = QDir::tempPath() + QStringLiteral("/pls_shm_cache");
	QDir cacheDirectory(cacheDirectoryPath);
	if (cacheDirectory.exists() && !cacheDirectory.removeRecursively()) {
		PLS_WARN(UTILS_API_MODULE, "Failed to remove shared-memory cache directory: path=%s", cacheDirectoryPath.toUtf8().constData());
	}
}

class pls_shm_base_t {
	struct shm_header_t {
		int max_data_size;
		int data_length;
		/* data */
	};

	QString m_name;
	QSharedMemory m_sm;
	int m_max_data_size;

public:
	pls_shm_base_t(const QString &name, int max_data_size) //
		: m_name(name),                                //
		  m_sm(QStringLiteral("pls_shm_sm_") + name),
		  m_max_data_size(max_data_size)
	{
	}
	~pls_shm_base_t() { m_sm.detach(); }

	int max_data_size() const { return m_max_data_size; }

	qsizetype shm_size() const { return sizeof(shm_header_t) + m_max_data_size; }

	char *shm_memory() const { return (char *)m_sm.data(); }
	shm_header_t *shm_header() const { return (shm_header_t *)shm_memory(); }
	char *shm_data(shm_header_t *sh) const { return ((char *)sh) + sizeof(shm_header_t); }

	bool create()
	{
		if (m_sm.attach()) {
			std::lock_guard guard(m_sm);
			auto sh = shm_header();
			m_max_data_size = sh->max_data_size;
			return true;
		} else if (m_sm.create(shm_size())) {
			std::lock_guard guard(m_sm);
			auto sh = shm_header();
			sh->max_data_size = m_max_data_size;
			sh->data_length = 0;
			return true;
		}
		return false;
	}

	int read(char *data, int length)
	{
		if (!m_sm.isAttached())
			return -1;

		std::lock_guard lock(m_sm);
		auto sh = shm_header();
		if (sh->data_length <= 0)
			return 0;

		int read_length = qMin(sh->data_length, length);
		memcpy(data, shm_data(sh), read_length);
		return read_length;
	}
	int write(const char *data, int length)
	{
		if (!m_sm.isAttached())
			return -1;

		std::lock_guard lock(m_sm);
		auto sh = shm_header();
		auto write_length = qMin(m_max_data_size, length);
		sh->data_length = write_length;
		memcpy(shm_data(sh), data, write_length);
		return write_length;
	}
	bool clear()
	{
		if (!m_sm.isAttached())
			return false;

		std::lock_guard lock(m_sm);
		auto sh = shm_header();
		sh->data_length = 0;
		return true;
	}
};
LIBUTILSAPI_API pls_shm_base_t *pls_shm_base_create(const QString &name, int max_data_size)
{
	pls_shm_base_t *shm = pls_new_nothrow<pls_shm_base_t>(name, max_data_size);
	if (!shm) {
		return nullptr;
	} else if (shm->create()) {
		return shm;
	}
	pls_shm_base_destroy(shm);
	return nullptr;
}
LIBUTILSAPI_API int pls_shm_base_read(pls_shm_base_t *shm, char *buf, int length)
{
	if (shm && buf && (length > 0)) {
		return shm->read(buf, length);
	}
	return -1;
}
LIBUTILSAPI_API int pls_shm_base_write(pls_shm_base_t *shm, const char *buf, int length)
{
	if (shm && buf && (length > 0)) {
		return shm->write(buf, length);
	}
	return -1;
}
LIBUTILSAPI_API bool pls_shm_base_clear(pls_shm_base_t *shm)
{
	return shm ? shm->clear() : false;
}
LIBUTILSAPI_API void pls_shm_base_destroy(pls_shm_base_t *shm)
{
	pls_delete(shm);
}

LIBUTILSAPI_API int pls_shm_base_get_max_data_size(pls_shm_base_t *shm)
{
	return shm ? shm->max_data_size() : 0;
}

class pls_shm_t {
	enum class state_t : char { //
		Offline = 0,
		Online
	};
	struct shm_header_t {
		int max_data_size;
		int data_length;
		state_t sender_state;
		state_t receiver_state;
		/* data */
	};
	struct data_header_t {
		int data_length;
		/* data */
	};
	struct cache_t {
		QFile m_file;
		uchar *m_map_memory = nullptr;
		explicit cache_t(const QString &cache_file_path) : m_file(cache_file_path) {}

		bool exists() const
		{
			if (m_file.fileName().isEmpty())
				return false;
			else if (!m_file.exists())
				return false;
			return true;
		}
		bool init(bool &exists, bool for_send, qsizetype shm_size)
		{
			if (m_file.fileName().isEmpty())
				return false;

			exists = m_file.exists();
			if (!for_send && !exists)
				return false;
			else if (!m_file.open(QFile::ReadWrite))
				return false;

			if (exists)
				shm_size = m_file.size();
			else
				m_file.resize(shm_size);

			m_map_memory = m_file.map(0, shm_size);
			if (m_map_memory)
				return true;

			m_file.close();
			m_file.remove();
			return false;
		}
		void cleanup(bool remove)
		{
			if (m_map_memory) {
				m_file.unmap(m_map_memory);
				m_map_memory = nullptr;
				m_file.close();
				if (remove)
					m_file.remove();
			}
		}
	};

	QString m_name;
	QSharedMemory m_sm;
	cache_t m_cache;
	int m_max_data_size;
	bool m_for_send;
	bool m_is_first_receive = true;
	bool m_wait_msg_failed = false;
	state_t m_state = state_t::Offline;
	HANDLE m_lock = nullptr;
	HANDLE m_msg_event = nullptr;

public:
	pls_shm_t(const QString &name, int max_data_size, bool for_send, const QString &cache_file_path) //
		: m_name(name),                                                                          //
		  m_sm(QStringLiteral("pls_shm_sm_") + name),
		  m_cache(cache_file_path),
		  m_max_data_size(max_data_size),
		  m_for_send(for_send)
	{
	}
	~pls_shm_t() { destroy(); }

	qsizetype shm_size() const { return sizeof(shm_header_t) + sizeof(data_header_t) + m_max_data_size; }

	bool is_for_send() const { return m_for_send; }
	bool is_for_receive() const { return !m_for_send; }

	bool is_online() const { return m_state == state_t::Online; }
	bool is_sender_online() const { return is_online() && shm_header()->sender_state == state_t::Online; }
	bool is_receiver_online() const { return is_online() && shm_header()->receiver_state == state_t::Online; }

	char *shm_memory() const { return (char *)m_sm.data(); }
	shm_header_t *shm_header() const { return (shm_header_t *)shm_memory(); }
	char *shm_data(shm_header_t *sh, int data_offset = 0) const { return ((char *)sh) + sizeof(shm_header_t) + data_offset; }
	template<typename T> T shm_data(shm_header_t *sh, int data_offset = 0) const { return (T)shm_data(sh, data_offset); }
	char *get_cache_file_path(shm_header_t *sh) const { return ((char *)sh) + sizeof(shm_header_t); }

	int max_data_size() const { return m_max_data_size; }
	int remaining(const shm_header_t *sh) const { return m_max_data_size - sh->data_length - sizeof(data_header_t); }

	void write_msg(shm_header_t *sh, const pls_shm_msg_t *msg) const
	{
		data_header_t dh{msg->length}; // header for split package
		memcpy(shm_data(sh, sh->data_length), &dh, sizeof(data_header_t));
		sh->data_length += sizeof(data_header_t);

		memcpy(shm_data(sh, sh->data_length), msg->data, msg->length);
		sh->data_length += msg->length;
	}
	bool read_msg(shm_header_t *sh, pls_shm_msg_t *msg, int &data_offset) const
	{
		if (data_offset < sh->data_length) {
			auto dh = shm_data<const data_header_t *>(sh, data_offset);
			msg->length = dh->data_length;
			data_offset += sizeof(data_header_t);

			msg->data = shm_data(sh, data_offset);
			data_offset += dh->data_length;
			return true;
		}
		return false;
	}

	bool init_shm()
	{
		if (m_sm.attach()) {
			if (bool abandoned = false; lock(&abandoned)) {
				auto sh = shm_header();
				m_max_data_size = sh->max_data_size;
				auto &state = is_for_send() ? sh->sender_state : sh->receiver_state;
				if (state == state_t::Online) {
					unlock();
					return false;
				}
				if (abandoned)
					reset(sh);
				m_state = state = state_t::Online;
				unlock();
				return true;
			}
			return false;
		} else if (m_sm.create(shm_size())) {
			if (bool abandoned = false; lock(&abandoned)) {
				auto sh = shm_header();
				sh->max_data_size = m_max_data_size;
				sh->data_length = 0;
				sh->sender_state = state_t::Offline;
				sh->receiver_state = state_t::Offline;
				if (abandoned)
					reset(sh);
				auto &state = is_for_send() ? sh->sender_state : sh->receiver_state;
				m_state = state = state_t::Online;
				unlock();
				return true;
			}
			return false;
		}
		return false;
	}
	bool create()
	{
		if (!create_lock())
			return false;
		create_msg_event();
		if (!init_shm())
			return false;
		return true;
	}
	void destroy()
	{
		close();
		m_sm.detach();
		m_cache.cleanup(false);
		destroy_lock();
		if (m_msg_event) {
			CloseHandle(m_msg_event);
			m_msg_event = nullptr;
		}
	}
	void close()
	{
		m_state = state_t::Offline;
		signal_msg_event();
		if (lock()) {
			if (auto sh = shm_header(); sh) {
				auto &state = is_for_send() ? sh->sender_state : sh->receiver_state;
				state = state_t::Offline;
			}
			unlock();
		}
	}
	bool wait_msg(int timeout_ms)
	{
		if (!m_msg_event || m_wait_msg_failed)
			return false;

		const DWORD timeout = timeout_ms < 0 ? INFINITE : static_cast<DWORD>(timeout_ms);
		const DWORD result = WaitForSingleObject(m_msg_event, timeout);
		if (result == WAIT_OBJECT_0)
			return true;
		if (result != WAIT_TIMEOUT) {
			PLS_ERROR(UTILS_API_MODULE, "wait for shared memory message event failed, error: %lu", GetLastError());
			m_wait_msg_failed = true;
		}
		return false;
	}
	void reset(shm_header_t *sh)
	{
		sh->data_length = 0;
		if (is_for_send()) {
			sh->receiver_state = state_t::Offline;
		} else {
			sh->sender_state = state_t::Offline;
			m_is_first_receive = true;
		}

		reset_cache();
	}
	void reset_cache()
	{
		shm_header_t *sh = nullptr;
		if (m_cache.exists())
			get_cache(sh);
		if (sh)
			sh->data_length = 0;
	}
	bool create_lock()
	{
		m_lock = CreateMutexW(nullptr, false, ((QStringLiteral("pls_shm_sm_lock_") + m_name)).toStdWString().c_str());
		if (!m_lock) {
			PLS_ERROR(UTILS_API_MODULE, "create shared memory lock failed.");
			return false;
		}
		return true;
	}
	void create_msg_event()
	{
		const QString event_name = QStringLiteral("pls_shm_msg_event_") + m_name;
		m_msg_event = CreateEventW(nullptr, FALSE, FALSE, event_name.toStdWString().c_str());
		if (!m_msg_event)
			PLS_ERROR(UTILS_API_MODULE, "create shared memory message event failed, error: %lu", GetLastError());
	}
	void signal_msg_event()
	{
		if (m_msg_event && !SetEvent(m_msg_event))
			PLS_ERROR(UTILS_API_MODULE, "signal shared memory message event failed, error: %lu", GetLastError());
	}
	void destroy_lock()
	{
		if (m_lock) {
			CloseHandle(m_lock);
			m_lock = nullptr;
		}
	}
	bool lock(bool *abandoned = nullptr)
	{
		if (!m_lock) {
			return false;
		} else if (auto result = WaitForSingleObject(m_lock, 5000); result == WAIT_OBJECT_0 || result == WAIT_ABANDONED) {
			pls_set_value(abandoned, result == WAIT_ABANDONED);
			return true;
		}
		return false;
	}
	void unlock()
	{
		if (m_lock) {
			ReleaseMutex(m_lock);
		}
	}

	void get_cache(shm_header_t *&sh)
	{
		if (m_cache.m_map_memory) {
			sh = (shm_header_t *)m_cache.m_map_memory;
			return;
		}

		bool exists = false;
		if (!m_cache.init(exists, is_for_send(), shm_size()))
			return;

		sh = (shm_header_t *)m_cache.m_map_memory;
		if (!exists) {
			sh->max_data_size = m_max_data_size;
			sh->data_length = 0;
			sh->sender_state = state_t::Offline;
			sh->receiver_state = state_t::Offline;
		}
	}

	void send_msg(const pls_shm_msg_destroy_cb_t &msg_destroy_cb, const pls_shm_get_msg_cb_t &get_msg_cb, const pls_shm_result_cb_t &result_cb)
	{
		if (!is_for_send() || !is_online() || !m_sm.isAttached()) {
			pls_invoke_safe(result_cb, -1);
			return;
		}

		auto count = 0;

		if (bool abandoned = false; lock(&abandoned)) {
			auto sh = shm_header();
			if (abandoned)
				reset(sh);
			if (sh->receiver_state != state_t::Online)
				get_cache(sh);

			pls_shm_msg_t msg;
			while (get_msg_cb(&msg, remaining(sh), m_max_data_size)) {
				write_msg(sh, &msg);
				msg_destroy_cb(&msg);
				++count;
			}

			m_cache.cleanup(false);
			unlock();
		}
		if (count > 0)
			signal_msg_event();

		pls_invoke_safe(result_cb, count);
	}
	void receive_msg(const std::function<void(pls_shm_msg_t *msg)> &proc_msg_cb, const pls_shm_result_cb_t &result_cb)
	{
		if (!is_for_receive() || !is_online() || !m_sm.isAttached()) {
			pls_invoke_safe(result_cb, -1);
			return;
		}

		auto count = 0;

		if (bool abandoned = false; lock(&abandoned)) {
			auto sh = shm_header();
			if (abandoned)
				reset(sh);
			if (m_is_first_receive) {
				m_is_first_receive = false;
				if (m_cache.exists())
					get_cache(sh);
			}

			pls_shm_msg_t msg;
			for (int data_offset = 0; read_msg(sh, &msg, data_offset);) {
				proc_msg_cb(&msg);
				++count;
			}

			sh->data_length = 0;
			m_cache.cleanup(true);
			unlock();
		}

		pls_invoke_safe(result_cb, count);
	}
};
LIBUTILSAPI_API pls_shm_t *pls_shm_create(const QString &name, int max_data_size, bool for_send, const QString &cache_file_path)
{
	auto shm = pls_new_nothrow<pls_shm_t>(name, max_data_size, for_send, cache_file_path);
	if (!shm) {
		return nullptr;
	} else if (shm->create()) {
		return shm;
	}
	pls_shm_destroy(shm);
	return nullptr;
}
LIBUTILSAPI_API void pls_shm_destroy(pls_shm_t *shm)
{
	pls_delete(shm);
}
LIBUTILSAPI_API void pls_shm_close(pls_shm_t *shm)
{
	if (shm) {
		shm->close();
	}
}
LIBUTILSAPI_API void pls_shm_send_msg(pls_shm_t *shm, const pls_shm_msg_destroy_cb_t &msg_destroy_cb, const pls_shm_get_msg_cb_t &get_msg_cb, const pls_shm_result_cb_t &result_cb)
{
	if (shm && msg_destroy_cb && get_msg_cb) {
		shm->send_msg(msg_destroy_cb, get_msg_cb, result_cb);
	}
}
LIBUTILSAPI_API void pls_shm_receive_msg(pls_shm_t *shm, const std::function<void(pls_shm_msg_t *msg)> &proc_msg_cb, const pls_shm_result_cb_t &result_cb)
{
	if (shm && proc_msg_cb) {
		shm->receive_msg(proc_msg_cb, result_cb);
	}
}
LIBUTILSAPI_API bool pls_shm_wait_msg(pls_shm_t *shm, int timeout_ms)
{
	return shm && shm->wait_msg(timeout_ms);
}
LIBUTILSAPI_API bool pls_shm_is_for_send(pls_shm_t *shm)
{
	return shm ? shm->is_for_send() : false;
}
LIBUTILSAPI_API bool pls_shm_is_for_receive(pls_shm_t *shm)
{
	return shm ? shm->is_for_receive() : false;
}
LIBUTILSAPI_API int pls_shm_get_max_data_size(pls_shm_t *shm)
{
	return shm ? shm->max_data_size() : 0;
}
LIBUTILSAPI_API bool pls_shm_is_online(pls_shm_t *shm)
{
	return shm && shm->is_online();
}
LIBUTILSAPI_API bool pls_shm_is_sender_online(pls_shm_t *shm)
{
	return shm && shm->is_sender_online();
}
LIBUTILSAPI_API bool pls_shm_is_receiver_online(pls_shm_t *shm)
{
	return shm && shm->is_receiver_online();
}

LIBUTILSAPI_API void pls_get_current_datetime(pls_datetime_t &datetime)
{
#if defined(Q_OS_WIN)
	SYSTEMTIME st = {0};
	GetLocalTime(&st);
	datetime.year = st.wYear;
	datetime.month = st.wMonth;
	datetime.day = st.wDay;
	datetime.hour = st.wHour;
	datetime.minute = st.wMinute;
	datetime.second = st.wSecond;
	datetime.milliseconds = st.wMilliseconds;

	TIME_ZONE_INFORMATION tzi = {0};
	switch (GetTimeZoneInformation(&tzi)) {
	case TIME_ZONE_ID_STANDARD:
		datetime.timezone = tzi.Bias + tzi.StandardBias;
		break;
	case TIME_ZONE_ID_DAYLIGHT:
		datetime.timezone = tzi.Bias + tzi.DaylightBias;
		break;
	default:
		datetime.timezone = tzi.Bias;
		break;
	}
#else
	pls_mac_datetime_t mac_date_time;
	pls_libutil_api_mac::pls_get_current_datetime(mac_date_time);
	datetime.year = mac_date_time.year;
	datetime.month = mac_date_time.month;
	datetime.day = mac_date_time.day;
	datetime.hour = mac_date_time.hour;
	datetime.minute = mac_date_time.minute;
	datetime.second = mac_date_time.second;
	datetime.milliseconds = mac_date_time.milliseconds;
	datetime.timezone = mac_date_time.timezone;
#endif
}
LIBUTILSAPI_API QString pls_datetime_to_string(const pls_datetime_t &datetime) // yyyy-mm-dd hh:mm:ss.zzz+00:00
{
	pls::chars<40> buf;
#if defined(Q_OS_WIN)
	std::snprintf(buf.data(), buf.size(), "%04u-%02u-%02u %02u:%02u:%02u.%03u%+03d:%02d", datetime.year, datetime.month, datetime.day, datetime.hour, datetime.minute, datetime.second,
		      datetime.milliseconds, (0 - datetime.timezone / 60), (abs(datetime.timezone) % 60));
#else
	qsnprintf(buf.data(), buf.size(), "%04u-%02u-%02u %02u:%02u:%02u.%03u%+03d:%02d", datetime.year, datetime.month, datetime.day, datetime.hour, datetime.minute, datetime.second,
		  datetime.milliseconds, (datetime.timezone / 3600), (abs(datetime.timezone) % 3600));
#endif
	return QString::fromUtf8(buf.data());
}

LIBUTILSAPI_API time_t pls_datetime_to_time_t(const pls_datetime_t &datetime)
{
	struct tm tm = {0};
	tm.tm_year = datetime.year - 1900;
	tm.tm_mon = datetime.month - 1;
	tm.tm_mday = datetime.day;
	tm.tm_hour = datetime.hour;
	tm.tm_min = datetime.minute;
	tm.tm_sec = datetime.second;
	tm.tm_isdst = -1;
	return mktime(&tm);
}

LIBUTILSAPI_API uint64_t pls_datetime_to_ms(const pls_datetime_t &datetime)
{
	return static_cast<uint64_t>(pls_datetime_to_time_t(datetime)) * 1000 + datetime.milliseconds;
}

LIBUTILSAPI_API QMap<QString, QString> pls_parse(const QString &str, const QRegularExpression &delimiter)
{
	QMap<QString, QString> map;
	for (const QString &it : str.trimmed().split(delimiter, Qt::SkipEmptyParts)) {
		if (QString kv = it.trimmed(); !kv.isEmpty()) {
			if (auto pos = kv.indexOf('='); pos > 0) {
				map.insert(kv.left(pos), kv.mid(pos + 1));
			}
		}
	}
	return map;
}

LIBUTILSAPI_API void pls_qapp_construct_add_cb(const pls_qapp_cb_t &qapp_cb)
{
	g_qapp_cbs.add_qapp_cbs(g_qapp_cbs.m_qapp_construct_cbs, qapp_cb);
}
LIBUTILSAPI_API void pls_qapp_deconstruct_add_cb(const pls_qapp_cb_t &qapp_cb)
{
	g_qapp_cbs.add_qapp_cbs(g_qapp_cbs.m_qapp_deconstruct_cbs, qapp_cb);
}
LIBUTILSAPI_API void pls_qapp_construct()
{
	g_qapp_cbs.call_qapp_cbs(g_qapp_cbs.m_qapp_construct_cbs);
	pls::network_state_start();
}
LIBUTILSAPI_API void pls_qapp_deconstruct()
{
	pls::network_state_stop();
	g_qapp_cbs.call_qapp_cbs_r(g_qapp_cbs.m_qapp_deconstruct_cbs);
	destroy_async_invoke_threads();
}

LIBUTILSAPI_API bool pls_is_main_thread(const QThread *thread)
{
	if (auto app = qApp; app) {
		return thread == app->thread();
	}
	return false;
}
LIBUTILSAPI_API bool pls_current_is_main_thread()
{
	return pls_is_main_thread(QThread::currentThread());
}

LIBUTILSAPI_API QString pls_gen_uuid()
{
	return QUuid::createUuid().toString(QUuid::Id128);
}
#if defined(Q_OS_MACOS)
static bool projectIsDebugged(int pid)
{
	static std::unordered_map<int, bool> isGotMap;
	auto it = isGotMap.find(pid);
	if (it != isGotMap.end()) {
		return it->second;
	}

	int junk;
	int mib[4];
	struct kinfo_proc info;
	size_t size;

	info.kp_proc.p_flag = 0;

	mib[0] = CTL_KERN;
	mib[1] = KERN_PROC;
	mib[2] = KERN_PROC_PID;
	mib[3] = (pid == -1) ? getpid() : pid;

	size = sizeof(info);
	junk = sysctl(mib, sizeof(mib) / sizeof(*mib), &info, &size, NULL, 0);
	assert(junk == 0);

	isGotMap[pid] = ((info.kp_proc.p_flag & P_TRACED) != 0);
	return isGotMap[pid];
}
#endif

LIBUTILSAPI_API bool pls_is_debugger_present(int pid)
{
#if defined(Q_OS_WIN)
	return IsDebuggerPresent();
#elif defined(Q_OS_MACOS)
	return projectIsDebugged(pid);
#endif
}

LIBUTILSAPI_API void pls_printf(const wchar_t *text)
{
#if defined(Q_OS_WIN)
	if (IsDebuggerPresent()) {
		OutputDebugStringW(text);
	} else {
		std::wcout << text;
	}
#elif defined(Q_OS_MACOS)
	Q_ASSERT(false); //use pls_mac_printf instead
	std::wcout << text;
#endif
}

LIBUTILSAPI_API void pls_printf(const std::wstring &text)
{
	pls_printf(text.c_str());
}
LIBUTILSAPI_API void pls_printf(const QString &text)
{
	pls_printf(text.toStdWString().c_str());
}
LIBUTILSAPI_API void pls_printf(const QByteArray &utf8)
{
	pls_printf(QString::fromUtf8(utf8));
}
LIBUTILSAPI_API void pls_printf(const std::string &utf8)
{
	pls_printf(QString::fromStdString(utf8));
}

LIBUTILSAPI_API void pls_mac_printf(const char *format, ...)
{

#if defined(Q_OS_WIN)
	Q_ASSERT(false); //use pls_printf instead
#elif defined(Q_OS_MACOS)
	va_list args;
	va_start(args, format);
	vprintf(format, args);
	va_end(args);
#endif
}

LIBUTILSAPI_API void pls_sync_invoke(QObject *object, const std::function<void()> &fn)
{
	if (QThread::currentThread() != object->thread()) {
		QMetaObject::invokeMethod(object, fn, Qt::BlockingQueuedConnection);
	} else {
		QMetaObject::invokeMethod(object, fn, Qt::DirectConnection);
	}
}
LIBUTILSAPI_API void pls_async_invoke(QObject *object, const std::function<void()> &fn)
{
	QMetaObject::invokeMethod(object, fn, Qt::QueuedConnection);
}
LIBUTILSAPI_API void pls_async_invoke(QObject *object, const char *fn)
{
	QMetaObject::invokeMethod(object, fn, Qt::QueuedConnection);
}
namespace {
void async_invoke_impl(const std::function<void(QThread *thread)> &fn, async_invoke_shutdown_policy_t shutdownPolicy)
{
	if (pls_current_is_main_thread()) {
		QPointer<QThread> thread = pls_new<async_invoke_t>(fn, shutdownPolicy);
		QObject::connect(
			thread.get(), &QThread::finished, qApp,
			[thread]() {
				if (!thread)
					return;

				auto *asyncThread = static_cast<async_invoke_t *>(thread.data());
				if (asyncThread->m_shutdownPolicy == async_invoke_shutdown_policy_t::ShutdownTolerant) {
					thread->deleteLater();
					return;
				}

				pls_delete_thread(thread);
			},
			Qt::QueuedConnection);
		thread->start();
	} else {
		pls_async_call_mt([fn, shutdownPolicy]() { async_invoke_impl(fn, shutdownPolicy); });
	}
}
} // namespace

LIBUTILSAPI_API void pls_async_invoke(const std::function<void()> &fn)
{
	async_invoke_impl([fn](QThread *) { pls_invoke_safe(fn); }, async_invoke_shutdown_policy_t::WaitForCompletion);
}
LIBUTILSAPI_API void pls_async_invoke(const std::function<void(QThread *thread)> &fn)
{
	async_invoke_impl(fn, async_invoke_shutdown_policy_t::WaitForCompletion);
}
LIBUTILSAPI_API void pls_async_invoke_shutdown_tolerant(const std::function<void()> &fn)
{
	async_invoke_impl([fn](QThread *) { pls_invoke_safe(fn); }, async_invoke_shutdown_policy_t::ShutdownTolerant);
}

LIBUTILSAPI_API QVariant pls_get_qsetting_value(const QString &key, const QVariant &defaultVal)
{
	auto product_name = get_qsetting_product_name();
	if (product_name.isEmpty())
		return defaultVal;

#if defined(Q_OS_WIN)
	QSettings setting(QStringLiteral("NAVER Corporation"), product_name);
#elif defined(Q_OS_MACOS)
	QSettings setting(QStringLiteral("prismlive"), product_name);
#endif
	return setting.value(key, defaultVal);
}
LIBUTILSAPI_API void pls_set_qsetting_value(const QString &key, const QVariant &value)
{
	auto product_name = get_qsetting_product_name();
	if (product_name.isEmpty())
		return;

#if defined(Q_OS_WIN)
	QSettings setting(QStringLiteral("NAVER Corporation"), product_name);
#elif defined(Q_OS_MACOS)
	QSettings setting(QStringLiteral("prismlive"), product_name);
#endif
	setting.setValue(key, value);
}

LIBUTILSAPI_API bool pls_is_dev()
{
	if (!LocalGlobalVars::g_is_dev.has_value()) {
		std::lock_guard guard(pls_global_mutex());
		if (!LocalGlobalVars::g_is_dev.has_value()) {
			LocalGlobalVars::g_is_dev = pls_get_qsetting_value(QStringLiteral("DevServer")).toBool();
		}
	}
	return LocalGlobalVars::g_is_dev.value();
}

LIBUTILSAPI_API bool pls_save_local_log()
{
	if (!LocalGlobalVars::g_is_local_log.has_value()) {
		std::lock_guard guard(pls_global_mutex());
		if (!LocalGlobalVars::g_is_local_log.has_value()) {
			LocalGlobalVars::g_is_local_log = pls_get_qsetting_value(QStringLiteral("LocalLog")).toBool();
		}
	}
	return LocalGlobalVars::g_is_local_log.value();
}

LIBUTILSAPI_API void pls_set_get_system_locale_cb(const std::function<QString()> &getSystemLocaleCb)
{
	std::lock_guard guard(pls_global_mutex());
	LocalGlobalVars::g_getSystemLocaleCb = getSystemLocaleCb;
}
LIBUTILSAPI_API QString pls_get_locale()
{
	if (!LocalGlobalVars::g_locale) {
		std::lock_guard guard(pls_global_mutex());
		if (!LocalGlobalVars::g_locale) {
			auto path = pls_get_app_user_data_dir_path_pn("user.ini", false);
			QSettings settings(path, QSettings::IniFormat);
			QString language = settings.value("Language").toString();
			if (language.isEmpty()) {
				settings.beginGroup("General");
				language = settings.value("Language").toString();
				settings.endGroup();
			}

			if (language.isEmpty()) {
				language = pls_invoke_safe(QStringLiteral("en-US"), LocalGlobalVars::g_getSystemLocaleCb);
			}

			LocalGlobalVars::g_locale = language.isEmpty() ? QStringLiteral("en-US") : language;
		}
	}

	return LocalGlobalVars::g_locale.value(); //en-US
}

LIBUTILSAPI_API QString pls_get_current_language()
{
	return pls_get_locale();
}
LIBUTILSAPI_API QString pls_get_current_language_short_str()
{
	return pls_get_locale().section(QRegularExpression("\\W+"), 0, 0);
}
LIBUTILSAPI_API QString pls_get_current_country_short_str()
{
	return pls_get_locale().section(QRegularExpression("\\W+"), 1, 1);
}

namespace {
class Translator : public QTranslator {
public:
	explicit Translator(QObject *parent = nullptr) : QTranslator(parent) {}

public:
	QString translate(const char *context, const char *sourceText, const char *disambiguation = nullptr, int n = -1) const override
	{
		if (!pls_is_empty(sourceText))
			return pls_translate_language(m_texts, sourceText);
		return QString();
	}
	bool isEmpty() const override
	{
		return m_texts.isEmpty(); //
	}

public:
	QHash<QByteArray, QString> m_texts;
};
}
static void insert_text(QHash<QByteArray, QString> &texts, const QString &key, const QString &value)
{
	texts.insert(key.toLower().toUtf8(), value);
}
static void insert_text(QHash<QByteArray, QByteArray> &texts, const QString &key, const QString &value)
{
	texts.insert(key.toLower().toUtf8(), value.toUtf8());
}
template<typename Text> static void add_text(QHash<QByteArray, Text> &texts, const QString &languageFile, const QString &relativeFileName)
{
	PLS_INFO("libui", "Load locale file %s", relativeFileName.toUtf8().constData());

	QSettings settings(languageFile, QSettings::IniFormat);
	for (const QString &key : settings.allKeys()) {
		QString value = pls_remove_quotes(settings.value(key).toString());
		value.replace("\\n", "\n").replace("\\\"", "\"");
		insert_text(texts, key, value);
	}
}
template<typename Text> static void load_language(QHash<QByteArray, Text> &texts, const QString &languageDir, const QString &language, const QString &relativeFileName = QString())
{
	QDir dir(languageDir);
	auto fis = dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot, QDir::DirsLast | QDir::Name);
	for (const auto &fi : fis) {
		QString relFileName;
		if (!relativeFileName.isEmpty()) {
			relFileName = relativeFileName + '/' + fi.fileName();
		} else {
			relFileName = fi.fileName();
		}

		if (fi.isDir()) {
			load_language(texts, fi.absoluteFilePath(), language, relFileName);
		} else if (fi.completeBaseName() == language) {
			add_text(texts, fi.absoluteFilePath(), relFileName);
		} else if (!language.contains('-') && fi.completeBaseName().startsWith(language + '-')) {
			add_text(texts, fi.absoluteFilePath(), relFileName);
		}
	}
}
LIBUTILSAPI_API QHash<QByteArray, QString> pls_load_language_values(const QString &languageDir, const QString &language, const QString &defaultLanguage)
{
	QHash<QByteArray, QString> texts;
	load_language(texts, languageDir, defaultLanguage);
	if (language != defaultLanguage)
		load_language(texts, languageDir, language);
	return texts;
}
LIBUTILSAPI_API QHash<QByteArray, QByteArray> pls_load_language_values_utf8(const QString &languageDir, const QString &language, const QString &defaultLanguage)
{
	QHash<QByteArray, QByteArray> texts;
	load_language(texts, languageDir, defaultLanguage);
	if (language != defaultLanguage)
		load_language(texts, languageDir, language);
	return texts;
}
LIBUTILSAPI_API QString pls_translate_language(const QHash<QByteArray, QString> &texts, const QByteArray &key)
{
	if (auto iter = texts.find(key.toLower()); iter != texts.end())
		return iter.value();
	return QString::fromUtf8(key);
}
LIBUTILSAPI_API QByteArray pls_translate_language_utf8(const QHash<QByteArray, QByteArray> &texts, const QByteArray &key)
{
	if (auto iter = texts.find(key.toLower()); iter != texts.end())
		return iter.value();
	return key;
}
LIBUTILSAPI_API QTranslator *pls_load_language_translator(const QString &languageDir, const QString &language, const QString &defaultLanguage)
{
	Translator *translator = pls_new<Translator>(qApp);
	translator->m_texts = pls_load_language_values(languageDir, language, defaultLanguage);
	return translator;
}
LIBUTILSAPI_API void pls_load_language(const QString &languageDir, const QString &language, const QString &defaultLanguage)
{
	QTranslator *translator = pls_load_language_translator(languageDir, language, defaultLanguage);
	QCoreApplication::installTranslator(translator);
}

LIBUTILSAPI_API QString pls_get_local_ip()
{
	static std::mutex mutex;
	static std::optional<QString> ipAddr = std::nullopt;
	static bool networkStatus = false;
	std::lock_guard lock(mutex);

	auto currentNetworkStatus = pls::NetworkState::instance()->isAvailable();
	if (!ipAddr.has_value() || networkStatus != currentNetworkStatus) {
		networkStatus = currentNetworkStatus;
		ipAddr.reset();
		for (const auto &addr : QNetworkInterface::allAddresses()) {
			if (!addr.isLoopback() && (addr.protocol() == QAbstractSocket::IPv4Protocol)) {
				ipAddr = addr.toString();
				break;
			}
		}
	}
	return ipAddr.value_or(QString());
}

LIBUTILSAPI_API QString pls_get_local_mac()
{
	static std::mutex mutex;
	static std::optional<QString> macAddr = std::nullopt;
	static bool networkStatus = false;
	std::lock_guard lock(mutex);

	auto currentNetworkStatus = pls::NetworkState::instance()->isAvailable();
	if (!macAddr.has_value() || networkStatus != currentNetworkStatus) {
		networkStatus = currentNetworkStatus;
		macAddr.reset();
		for (const auto &ni : QNetworkInterface::allInterfaces()) {
			auto flags = ni.flags();
			if (flags.testFlag(QNetworkInterface::IsUp) && flags.testFlag(QNetworkInterface::IsRunning) && !flags.testFlag(QNetworkInterface::IsLoopBack)) {
				macAddr = ni.hardwareAddress();
				break;
			}
		}
	}
	return macAddr.value_or(QString());
}

LIBUTILSAPI_API QList<QHostAddress> pls_get_valid_hosts()
{
	auto interfaces = QNetworkInterface::allInterfaces();

	qDebug() << "net interface fond" << interfaces.size();

	QList<QHostAddress> validAddresses;
	for (const auto &inter : interfaces) {
		if (!inter.isValid()) {
			qDebug() << " invalid interface " << inter;
			continue;
		}
		auto type = inter.type();
		pls_used(type);
		if (type != QNetworkInterface::Ethernet && type != QNetworkInterface::Wifi) {
			qDebug() << " not wifi or ethernet " << inter;
			continue;
		}
		auto flags = inter.flags();
		pls_used(flags);
		if (flags.testFlag(QNetworkInterface::IsLoopBack) || !flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) ||
		    !flags.testFlag(QNetworkInterface::CanBroadcast) || !flags.testFlag(QNetworkInterface::CanMulticast) || flags.testFlag(QNetworkInterface::IsPointToPoint)) {
			qDebug() << " flags not right " << inter;
			continue;
		}
		auto entries = inter.addressEntries();
		for (auto entry : entries) {

			auto dnsEli = entry.dnsEligibility();
			pls_used(dnsEli);
#if _WIN32
			if (dnsEli != QNetworkAddressEntry::DnsEligible) {
				qDebug() << " dns is not compable" << entry.ip();
				continue;
			}
#endif
			auto ip = entry.ip();
			if (ip.isLoopback() || !ip.isGlobal() || ip.isLinkLocal() || ip.isSiteLocal() || ip.isUniqueLocalUnicast() || ip.isMulticast() || ip.isBroadcast() ||
			    ip.protocol() != QAbstractSocket::IPv4Protocol) {
				qDebug() << " local address";
				continue;
			}
			validAddresses.append(ip);
		}
	}

	qDebug() << " available ips " << validAddresses;
	return validAddresses;
}

LIBUTILSAPI_API const char *pls_bool_2_string(bool b)
{
	return b ? "true" : "false";
}

LIBUTILSAPI_API bool pls_show_in_graphical_shell(const QString &pathIn)
{
	const QFileInfo fileInfo(pathIn);

	if (!QFile(pathIn).exists()) {
		QFileInfo fi(pathIn);
		auto path = fi.absolutePath();
		if (path.isEmpty() || path.isNull())
			return false;
		if (!pls_mkdir(path))
			return false;

		QFile file(pathIn);
		if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
			return false;
		QTextStream out(&file);
		out << Qt::endl << Qt::flush;
		file.close();
	}

#if _WIN32
	QString cmd = "explorer.exe";
	QStringList param;
	param += QLatin1String("/select,");
	param += QDir::toNativeSeparators(fileInfo.canonicalFilePath());
	return QProcess::startDetached(cmd, param);
#else
	QStringList scriptArgs;
	scriptArgs << QLatin1String("-e") << QString::fromLatin1("tell application \"Finder\" to reveal POSIX file \"%1\"").arg(fileInfo.canonicalFilePath());
	QProcess::execute(QLatin1String("/usr/bin/osascript"), scriptArgs);
	scriptArgs.clear();
	scriptArgs << QLatin1String("-e") << QLatin1String("tell application \"Finder\" to activate");
	QProcess::execute(QLatin1String("/usr/bin/osascript"), scriptArgs);
	return true;
#endif // _WIN32
}

LIBUTILSAPI_API void pls_bring_window_to_front(WId winId)
{
#if defined(Q_OS_WIN)
	pls_bring_win_window_to_front(winId);
#elif defined(Q_OS_MACOS)
	pls_bring_mac_window_to_front(winId);
#endif
}

#ifdef Q_OS_MACOS
LIBUTILSAPI_API pls_mac_ver_t pls_get_mac_systerm_ver()
{
	return pls_libutil_api_mac::pls_get_mac_systerm_ver();
}

LIBUTILSAPI_API bool pls_unZipFile(const QString &dstDirPath, const QString &srcFilePath)
{
	return pls_libutil_api_mac::unZip(dstDirPath, srcFilePath);
}

LIBUTILSAPI_API bool pls_zipFile(const QString &destZipPath, const QString &sourceDirName, const QString &sourceFolderPath)
{
	return pls_libutil_api_mac::zip(destZipPath, sourceDirName, sourceFolderPath);
}

LIBUTILSAPI_API bool pls_copy_file_with_error_code(const QString &fileName, const QString &newName, bool overwrite, int &errorCode)
{
	return pls_libutil_api_mac::pls_copy_file(fileName, newName, overwrite, errorCode);
}

LIBUTILSAPI_API QString pls_get_system_identifier()
{
	return pls_libutil_api_mac::pls_get_system_identifier();
}

LIBUTILSAPI_API bool pls_file_is_existed(const QString &filePath)
{
	return pls_libutil_api_mac::pls_file_is_existed(filePath);
}


LIBUTILSAPI_API QString pls_get_existed_downloaded_mac_app(const QString &downloadedBundleDir, const QString &downloadedVersion, bool deleteBundleExceptUpdatedBundle)
{
	return pls_libutil_api_mac::pls_get_existed_downloaded_mac_app(downloadedBundleDir, downloadedVersion, deleteBundleExceptUpdatedBundle);
}

LIBUTILSAPI_API bool pls_remove_all_downloaded_mac_app_small_equal_version(const QString &downloadedBundleDir, const QString &softwareVersion)
{
	return pls_libutil_api_mac::pls_remove_all_downloaded_mac_app_small_equal_version(downloadedBundleDir, softwareVersion);
}

LIBUTILSAPI_API void pls_bring_mac_window_to_front(WId winId)
{
	pls_libutil_api_mac::bring_mac_window_to_front(winId);
}


QString pls_get_app_resource_dir()
{
	return pls_libutil_api_mac::pls_get_app_resource_dir();
}

LIBUTILSAPI_API QString pls_get_app_plugin_dir()
{
	return pls_libutil_api_mac::pls_get_app_plugin_dir();
}

LIBUTILSAPI_API QString pls_get_app_macos_dir()
{
	return pls_libutil_api_mac::pls_get_app_macos_dir();
}

LIBUTILSAPI_API QString pls_get_bundle_dir()
{
	return pls_libutil_api_mac::pls_get_bundle_dir();
}

LIBUTILSAPI_API bool pls_is_install_app(const QString &identifier, QString &appPath)
{
	return pls_libutil_api_mac::pls_is_install_app(identifier, appPath);
}

LIBUTILSAPI_API QString pls_get_install_app(const QString &identifier)
{
	return pls_libutil_api_mac::pls_get_install_app(identifier);
}

bool pls_check_mac_app_is_existed(const wchar_t *executableName)
{
	return pls_libutil_api_mac::pls_check_mac_app_is_existed(executableName);
}

bool pls_activiate_mac_app()
{
	return pls_libutil_api_mac::pls_activiate_app();
}

bool pls_activiate_mac_app_except_self()
{
	return pls_libutil_api_mac::pls_activiate_mac_app_except_self();
}

bool pls_activiate_mac_app(int pid)
{
	return pls_libutil_api_mac::pls_activiate_app_pid(pid);
}

QString pls_get_mac_app_data_dir()
{
	return pls_libutil_api_mac::pls_get_mac_app_data_dir();
}

LIBUTILSAPI_API void pls_add_monitor_process_exit_event(pls_process_t *process)
{
	if (!process) {
		return;
	}
	pls_libutil_api_mac::addObserverProcessExit(process->m_process);
}

LIBUTILSAPI_API void pls_remove_monitor_process_exit_event(pls_process_t *process)
{
	pls_libutil_api_mac::removeObserverProcessExit(process->m_process);
}

LIBUTILSAPI_API void pls_application_show_dock_icon(bool isShow)
{
	pls_libutil_api_mac::pls_application_show_dock_icon(isShow);
}

LIBUTILSAPI_API QString pls_get_app_content_dir()
{
	return pls_libutil_api_mac::pls_get_app_content_dir();
}

LIBUTILSAPI_API bool pls_is_app_running(const char *bundle_id)
{
	return pls_libutil_api_mac::pls_is_app_running(bundle_id);
}

LIBUTILSAPI_API bool pls_launch_app(const char *bundle_id, const char *app_name)
{
	return pls_libutil_api_mac::pls_launch_app(bundle_id, app_name);
}

LIBUTILSAPI_API QString pls_get_current_system_language_id()
{
	return pls_libutil_api_mac::pls_get_current_system_language_id();
}

#endif

LIBUTILSAPI_API QString pls_get_os_ver_string()
{
#ifdef Q_OS_WIN
	auto wv = pls_get_win_ver();
	return QString("Windows %1.%2.%3.%4").arg(wv.major).arg(wv.minor).arg(wv.build).arg(wv.revis);
#else
	pls_mac_ver_t ver = pls_get_mac_systerm_ver();
	return QString("Mac %1.%2.%3").arg(ver.major).arg(ver.minor).arg(ver.patch);
#endif
}
LIBUTILSAPI_API QString pls_get_user_agent()
{
#ifdef Q_OS_WIN
	LANGID langId = GetUserDefaultUILanguage();
	auto mv = pls_get_win_ver();
	return QString("%1/%2 (Windows %3 Build %4 Architecture x64 Language %5)").arg(get_product_name()).arg(QStringLiteral(PLS_VERSION)).arg(mv.major).arg(mv.build).arg(langId);
#else
	pls_mac_ver_t mv = pls_get_mac_systerm_ver();
	QString langId = pls_get_current_system_language_id();
	return QString("%1/%2 (MacOS %3 Build %4 Architecture arm Language %5)").arg(get_product_name()).arg(QStringLiteral(PLS_VERSION)).arg(mv.major).arg(mv.buildNum.c_str()).arg(langId);
#endif
}

LIBUTILSAPI_API std::wstring pls_utf8_to_unicode(const char *utf8)
{
	if (pls_is_empty(utf8)) {
		return {};
	}
#if defined(Q_OS_WIN)
	if (int unicode_length = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0); unicode_length > 0) {
		std::wstring unicode(unicode_length, '\0');
		MultiByteToWideChar(CP_UTF8, 0, utf8, -1, unicode.data(), unicode_length);
		unicode.pop_back();
		return unicode;
	}
	return {};
#elif defined(Q_OS_MACOS)
	return pls_libutil_api_mac::pls_utf8_to_unicode(utf8);
#endif
}
LIBUTILSAPI_API std::string pls_unicode_to_utf8(const wchar_t *unicode)
{
	if (pls_is_empty(unicode)) {
		return {};
	}
#if defined(Q_OS_WIN)
	if (int utf8_length = WideCharToMultiByte(CP_UTF8, 0, unicode, -1, nullptr, 0, nullptr, nullptr); utf8_length > 0) {
		std::string utf8(utf8_length, '\0');
		WideCharToMultiByte(CP_UTF8, 0, unicode, -1, utf8.data(), utf8_length, nullptr, nullptr);
		utf8.pop_back();
		return utf8;
	}
	return {};
#elif defined(Q_OS_MACOS)
	return pls_libutil_api_mac::pls_unicode_to_utf8(unicode);
#endif
}

LIBUTILSAPI_API bool pls_get_app_exiting()
{
	if (LocalGlobalVars::g_app_exiting)
		return true;
	else if (!LocalGlobalVars::g_app_is_exiting_ready)
		return false;
	else if (LocalGlobalVars::g_app_is_exiting()) {
		LocalGlobalVars::g_app_exiting = true;
		return true;
	}
	return false;
}

LIBUTILSAPI_API void pls_set_app_exiting(bool value)
{
	LocalGlobalVars::g_app_exiting = value;
}
LIBUTILSAPI_API void pls_set_app_is_exiting(std::function<bool()> &&value)
{
	LocalGlobalVars::g_app_is_exiting = std::move(value);
	LocalGlobalVars::g_app_is_exiting_ready = true;
}

LIBUTILSAPI_API void pls_env_add_path(const QByteArray &path)
{
	if (auto paths = qgetenv("PATH").split(';'); !paths.contains(path)) {
		paths.prepend(path);
		qputenv("PATH", paths.join(';'));
	}
}
LIBUTILSAPI_API void pls_env_add_paths(const QByteArrayList &paths)
{
	for (const auto &path : paths) {
		pls_env_add_path(path);
	}
}
LIBUTILSAPI_API void pls_env_add_path(const QString &path)
{
	pls_env_add_path(path.toLocal8Bit());
}
LIBUTILSAPI_API void pls_env_add_paths(const QStringList &paths)
{
	for (const auto &path : paths) {
		pls_env_add_path(path);
	}
}

#if defined(Q_OS_WIN)
LIBUTILSAPI_API bool pls_is_process_running(const wchar_t *executableName, int &pid)
{
	PROCESSENTRY32 entry;
	entry.dwSize = sizeof(PROCESSENTRY32);
	const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);

	if (!Process32First(snapshot, &entry)) {
		CloseHandle(snapshot);
		return false;
	}

	do {
		if (!_wcsicmp(entry.szExeFile, executableName)) {
			pid = static_cast<int>(entry.th32ProcessID);
			CloseHandle(snapshot);
			return true;
		}
	} while (Process32Next(snapshot, &entry));

	CloseHandle(snapshot);
	return false;
}

#elif defined(Q_OS_MACOS)
LIBUTILSAPI_API bool pls_is_process_running(const char *executableName, int &pid)
{
	return pls_libutil_api_mac::pls_is_process_running(executableName, pid);
}

#endif

LIBUTILSAPI_API int pls_get_platform_window_height_by_windows_height(int windowsHeight)
{
#if defined(Q_OS_WIN)
	return windowsHeight;
#elif defined(Q_OS_MACOS)
	return windowsHeight - 40;
#else
	return windowsHeight;
#endif
}

bool pls_dlopen_i(pls_dl_t &dl, const QString &dl_path)
{
#if defined(Q_OS_WIN)
	auto path = dl_path.toStdWString();
	if (auto handle = GetModuleHandleW(path.c_str()); handle) {
		dl.handle = handle;
		dl.close = false;
		return true;
	} else if (handle = LoadLibraryW(path.c_str()); handle) {
		dl.handle = handle;
		dl.close = true;
		return true;
	}
	pls_set_last_error(GetLastError());
	PLS_WARN(UTILS_API_MODULE, "load library failed, path: %s, error code: %u", pls_get_path_file_name(dl_path).toUtf8().constData(), GetLastError());
#elif defined(Q_OS_MACOS)
	auto path = dl_path.toStdString();
	if (auto handle = dlopen(path.c_str(), RTLD_LAZY | RTLD_FIRST); handle) {
		dl.handle = handle;
		dl.close = true;
		return true;
	}
	PLS_WARN(UTILS_API_MODULE, "load library failed, path: %s, error code: %s", pls_get_path_file_name(dl_path).toUtf8().constData(), dlerror());
#endif
	return false;
}
LIBUTILSAPI_API bool pls_dlopen(pls_dl_t &dl, const QString &dl_path)
{
	if (dl_path.isEmpty()) {
		return false;
	} else if (pls_dlopen_i(dl, dl_path)) {
		return true;
	}
#if defined(Q_OS_WIN)
	else if (dl_path.contains(QLatin1String(".dll"), Qt::CaseInsensitive)) {
		return false;
	} else if (pls_dlopen_i(dl, dl_path + ".dll")) {
		return true;
	}
#elif defined(Q_OS_MACOS)
	else if (dl_path.contains(QLatin1String(".framework"), Qt::CaseInsensitive) //
		 || dl_path.contains(QLatin1String(".plugin"), Qt::CaseInsensitive) //
		 || dl_path.contains(QLatin1String(".dylib"), Qt::CaseInsensitive)  //
		 || dl_path.contains(QLatin1String(".so"), Qt::CaseInsensitive)) {
		return false;
	} else if (pls_dlopen_i(dl, dl_path + ".framework")) {
		return true;
	} else if (pls_dlopen_i(dl, dl_path + ".plugin")) {
		return true;
	} else if (pls_dlopen_i(dl, dl_path + ".dylib")) {
		return true;
	} else if (pls_dlopen_i(dl, dl_path + ".so")) {
		return true;
	}
#endif
	return false;
}
LIBUTILSAPI_API pls_fn_ptr_t pls_dlsym(pls_dl_t &dl, const char *func)
{
#if defined(Q_OS_WIN)
	return dl.handle ? (pls_fn_ptr_t)GetProcAddress((HMODULE)dl.handle, func) : nullptr;
#else
	return dl.handle ? (pls_fn_ptr_t)dlsym(dl.handle, func) : nullptr;
#endif
}
LIBUTILSAPI_API void pls_dlclose(pls_dl_t &dl)
{
	if (dl.handle && dl.close) {
#if defined(Q_OS_WIN)
		pls_delete((HMODULE &)dl.handle, FreeLibrary, nullptr);
#else
		pls_delete(dl.handle, dlclose, nullptr);
#endif
	}
}

LIBUTILSAPI_API std::string pls_get_cpu_name()
{
	std::string cpu_name = "";
#if defined(Q_OS_WIN)
	HKEY key;
	std::array<wchar_t, 1024> data{0};
	LSTATUS status;

	status = RegOpenKeyW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", &key);
	if (status != ERROR_SUCCESS)
		return "";

	auto size = (DWORD)data.size();
	status = RegQueryValueExW(key, L"ProcessorNameString", nullptr, nullptr, (LPBYTE)data.data(), &size);
	if (status == ERROR_SUCCESS) {
		cpu_name = pls_unicode_to_utf8(data.data());
	}

	RegCloseKey(key);
#else
	return pls_libutil_api_mac::pls_get_cpu_name();
#endif
	return cpu_name;
}

LIBUTILSAPI_API pls_language_t pls_get_os_language()
{
#if defined(Q_OS_WIN)
	auto lid = GetUserDefaultUILanguage();
	return pls_get_os_language_from_lid(lid);
#elif defined(Q_OS_MACOS)
	return pls_language_t::NotImplement;
#endif
}
// return zh-CN en-US ko-KR ...
LIBUTILSAPI_API QString pls_get_os_language(pls_language_t language)
{
	switch (language) {
	case pls_language_t::SimpleChinese:
		return QStringLiteral("zh-CN");
	case pls_language_t::TraditionalChinese:
		return QStringLiteral("zh-TW");
	case pls_language_t::English:
		return QStringLiteral("en-US");
	case pls_language_t::Korean:
		return QStringLiteral("ko-KR");
	case pls_language_t::Vietnamese:
		return QStringLiteral("vi-VN");
	case pls_language_t::Spanish:
		return QStringLiteral("es-ES");
	case pls_language_t::Indonesian:
		return QStringLiteral("id-ID");
	case pls_language_t::Japanese:
		return QStringLiteral("ja-JP");
	case pls_language_t::Portuguese:
		return QStringLiteral("pt-BR");
	case pls_language_t::Other:
	default:
		return QStringLiteral("other");
	}
}

#if defined(Q_OS_WIN)
LIBUTILSAPI_API pls_language_t pls_get_os_language_from_lid(uint16_t lid)
{
	auto plid = PRIMARYLANGID(lid);
	auto slid = SUBLANGID(lid);

	if (plid == LANG_CHINESE) {
		if (slid == SUBLANG_CHINESE_SIMPLIFIED)
			return pls_language_t::SimpleChinese;
		else if (slid == SUBLANG_CHINESE_TRADITIONAL)
			return pls_language_t::TraditionalChinese;
	} else if (plid == LANG_ENGLISH) {
		return pls_language_t::English;
	} else if (plid == LANG_KOREAN) {
		return pls_language_t::Korean;
	} else if (plid == LANG_VIETNAMESE) {
		return pls_language_t::Vietnamese;
	} else if (plid == LANG_SPANISH) {
		return pls_language_t::Spanish;
	} else if (plid == LANG_INDONESIAN) {
		return pls_language_t::Indonesian;
	} else if (plid == LANG_JAPANESE) {
		return pls_language_t::Japanese;
	} else if (plid == LANG_PORTUGUESE) {
		return pls_language_t::Portuguese;
	}
	return pls_language_t::Other;
}
#elif defined(Q_OS_MACOS)
#endif

LIBUTILSAPI_API bool pls_is_mouse_pressed(Qt::MouseButton button)
{
#if defined(Q_OS_WIN)
	switch (button) {
	case Qt::LeftButton:
		return GetAsyncKeyState(VK_LBUTTON) < 0;
	case Qt::RightButton:
		return GetAsyncKeyState(VK_RBUTTON) < 0;
	case Qt::MiddleButton:
		return GetAsyncKeyState(VK_MBUTTON) < 0;
	default:
		return false;
	}
#elif defined(Q_OS_MACOS)
	return pls_libutil_api_mac::pls_is_mouse_pressed_by_mac(button);
#endif
}

#if defined(Q_OS_MACOS)
LIBUTILSAPI_API void pls_open_app(const QString &program, const QStringList &arguments, const std::function<void(const bool created, const bool launched)> &callback)
{
	if (callback) {
		auto data = pls_new<pls_open_app_cb_t>();
		data->callback = callback;
		pls_libutil_api_mac::pls_create_and_observe_process(program, arguments, data, [](void *user_data, bool created, bool launched) {
			if (user_data) {
				pls_open_app_cb_t *cb = static_cast<pls_open_app_cb_t *>(user_data);
				cb->callback(created, launched);
				pls_delete(cb);
			}
		});
	} else {
		pls_libutil_api_mac::pls_create_and_observe_process(program, arguments, NULL, NULL);
	}
}

#endif

LIBUTILSAPI_API bool pls_is_os_sys_macos()
{
#if defined(Q_OS_MACOS)
	return true;
#else
	return false;
#endif
}
LIBUTILSAPI_API bool pls_set_temp_sharememory(const QString &key, const QString &val)
{
	QSharedMemory objSharedMemory(key);
	if (!objSharedMemory.isAttached()) {
		if (!objSharedMemory.attach()) {
			PLS_INFO("sharememory", "Failed to attach shared memory to the process!!!!, %s", objSharedMemory.errorString().toUtf8().constData());
			return false;
		}
	}
	QBuffer buffer;
	buffer.open(QBuffer::WriteOnly);
	QDataStream out(&buffer);
	QString fileName = val;
	out << fileName;
	objSharedMemory.lock();
	auto to = objSharedMemory.data();
	const char *from = buffer.data().data();
	memcpy(to, from, qMin(static_cast<qint64>(objSharedMemory.size()), buffer.size()));
	objSharedMemory.unlock();
	buffer.close();

	objSharedMemory.detach();
	return true;
}

LIBUTILSAPI_API void pls_generate_prism_session_subsession(QString &session, QString &subsession, int argc, char **argv)
{
	if (session.isEmpty())
		session = pls_get_prism_session();
	if (subsession.isEmpty())
		subsession = pls_get_prism_subsession();

	if (argv) {
		const QByteArray sessionArgName = shared_values::k_launcher_command_log_prism_session.toUtf8();
		const QByteArray subsessionArgName = shared_values::k_launcher_command_log_sub_prism_session.toUtf8();
		if (session.isEmpty()) {
			if (const auto value = pls_cmdline_get_arg(argc, argv, sessionArgName.constData()); value.has_value())
				session = QString::fromUtf8(value.value());
		}
		if (subsession.isEmpty()) {
			if (const auto value = pls_cmdline_get_arg(argc, argv, subsessionArgName.constData()); value.has_value())
				subsession = QString::fromUtf8(value.value());
		}
	}
	if (session.isEmpty())
		session = QUuid::createUuid().toString();
	if (subsession.isEmpty())
		subsession = QUuid::createUuid().toString();
}

class pls_thread_t {
public:
	pls_thread_t(const pls_thread_entry_t &entry) : m_entry(entry), m_sem(0) {}
	~pls_thread_t() {}

	static void entry(pls_thread_t *thread)
	{
		thread->m_entry(thread);
		thread->m_exited = true;
	}

	void start(bool delay_start)
	{
		if (!delay_start && !m_running) {
			m_running = true;
			m_exited = false;
			m_thread = std::thread(entry, this);
		}
	}

public:
	std::thread m_thread;
	pls_thread_entry_t m_entry;
	pls_locked_queue_t m_queue;
	QSemaphore m_sem;
	bool m_running = false;
	bool m_exited = true;
};
LIBUTILSAPI_API pls_thread_t *pls_thread_create(const pls_thread_entry_t &entry, bool delay_start)
{
	pls_thread_t *thread = pls_new<pls_thread_t>(entry);
	thread->start(delay_start);
	return thread;
}
LIBUTILSAPI_API void pls_thread_destroy(pls_thread_t *thread)
{
	pls_thread_quit(thread);
	thread->m_sem.release(1);
	thread->m_thread.join();
	pls_delete(thread);
}
LIBUTILSAPI_API bool pls_thread_running(pls_thread_t *thread)
{
	return thread->m_running;
}
LIBUTILSAPI_API void pls_thread_start(pls_thread_t *thread)
{
	thread->start(false);
}
LIBUTILSAPI_API void pls_thread_quit(pls_thread_t *thread)
{
	thread->m_running = false;
	thread->m_sem.release(1);
}
LIBUTILSAPI_API bool pls_thread_joinable(pls_thread_t *thread)
{
	return thread->m_thread.joinable();
}
LIBUTILSAPI_API void pls_thread_join(pls_thread_t *thread)
{
	thread->m_thread.join();
}
LIBUTILSAPI_API bool pls_thread_exited(pls_thread_t *thread)
{
	return thread->m_exited;
}
LIBUTILSAPI_API bool pls_thread_queue_empty(const pls_thread_t *thread)
{
	return pls_locked_queue_empty(&thread->m_queue);
}
LIBUTILSAPI_API pls_queue_item_t *pls_thread_queue_top(pls_thread_t *thread)
{
	return pls_locked_queue_top(&thread->m_queue);
}
LIBUTILSAPI_API void pls_thread_queue_push(pls_thread_t *thread, pls_queue_item_t *new_one)
{
	pls_locked_queue_push(&thread->m_queue, new_one);
	thread->m_sem.release(1);
}
LIBUTILSAPI_API pls_queue_item_t *pls_thread_queue_pop(pls_thread_t *thread)
{
	thread->m_sem.acquire();
	return pls_locked_queue_pop(&thread->m_queue);
}
LIBUTILSAPI_API pls_queue_item_t *pls_thread_queue_try_pop(pls_thread_t *thread)
{
	return thread->m_sem.try_acquire() ? pls_locked_queue_pop(&thread->m_queue) : nullptr;
}
LIBUTILSAPI_API bool pls_open_url(const QString &url)
{
#if defined(Q_OS_WIN)
	bool isUrl = url.startsWith("http");

	SHELLEXECUTEINFO sei;
	ZeroMemory(&sei, sizeof(sei));
	sei.cbSize = sizeof(sei);
	sei.fMask = SEE_MASK_NOCLOSEPROCESS;
	sei.nShow = SW_SHOWNORMAL;
	sei.lpVerb = L"open";
	sei.lpParameters = reinterpret_cast<const wchar_t *>(url.utf16());

	std::wstring browserPath{};
	if (!isUrl) {
		WCHAR explorerPath[255] = {0};
		GetWindowsDirectory(explorerPath, 255);
		PathAppend(explorerPath, TEXT("explorer.exe"));
		browserPath = explorerPath;
	} else {
		QSettings settings("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\http\\UserChoice", QSettings::NativeFormat);
		auto proId = settings.value("Progid").toString();
		QSettings settings_2(QString("HKEY_CLASSES_ROOT\\%1\\shell\\open\\command").arg(proId), QSettings::NativeFormat);
		auto path = settings_2.value("Default").toString();
		QRegularExpression reg("\"([^\"]*)\"");
		path = reg.match(path).captured(0).remove('"');
		browserPath = path.toStdWString();
	}
	sei.lpFile = browserPath.c_str();
	bool ret = false;
	return ShellExecuteEx(&sei);
#elif defined(Q_OS_MACOS)
	return pls_libutil_api_mac::pls_open_url_mac(url);
#endif
}

QString pls_get_local_hostname()
{
	try {
		return QHostInfo::localHostName();
	} catch (const std::exception &e) {
		PLS_WARN(UTILS_API_MODULE, "Failed to get local hostname: %s", e.what());
		return QString();
	} catch (...) {
		PLS_WARN(UTILS_API_MODULE, "Unknown error when getting local hostname %s", "");
		return QString();
	}
}

LIBUTILSAPI_API bool pls_check_local_host()
{
	QString hostname = pls_get_local_hostname();
	if (hostname.isEmpty()) {
		return false;
	}
	const std::regex localHostAddressPattern(R"(10\.(34|25)\..*)");
	QHostInfo info = QHostInfo::fromName(hostname);
	for (const auto &address : info.addresses()) {
		if (address.protocol() == QAbstractSocket::IPv4Protocol) {
			if (std::regex_match(address.toString().toStdString(), localHostAddressPattern)) {
				return true;
			}
		}
	}
	return false;
}

struct Condition {
	enum class Op {
		Unknown,          // unknown
		And,              // &&
		Or,               // ||
		Equal,            // =
		LessThan,         // <
		LessThanEqual,    // <=
		GreaterThan,      // >
		GreaterThanEqual, // >=
		LeftBracket,      // (
		RightBracket      // )
	} op;
	enum class OS { //
		All,
		Windows,
		MacOS
	};
	bool value;

	static bool isLogic(Op op) { return op == Op::And || op == Op::Or; }
	static bool isCompare(Op op) { return op == Op::Equal || op == Op::LessThan || op == Op::LessThanEqual || op == Op::GreaterThan || op == Op::GreaterThanEqual; }
	static bool isBracket(Op op) { return op == Op::LeftBracket || op == Op::RightBracket; }

	static void skipSpace(const QByteArray &expression, int &pos, int length)
	{
		while (pos < length) {
			if (expression[pos] == ' ')
				++pos;
			else
				break;
		}
	}
	static Op getOp(const QByteArray &expression, int &pos, int length)
	{
		skipSpace(expression, pos, length);

		if (pos >= length)
			return Op::Unknown;

		if ((length - pos) > 1) {
			if (expression[pos] == '&' && expression[pos + 1] == '&') {
				pos += 2;
				return Op::And;
			} else if (expression[pos] == '|' && expression[pos + 1] == '|') {
				pos += 2;
				return Op::Or;
			} else if (expression[pos] == '<' && expression[pos + 1] == '=') {
				pos += 2;
				return Op::LessThanEqual;
			} else if (expression[pos] == '>' && expression[pos + 1] == '=') {
				pos += 2;
				return Op::GreaterThanEqual;
			}
		}

		if (expression[pos] == '<') {
			pos += 1;
			return Op::LessThan;
		} else if (expression[pos] == '>') {
			pos += 1;
			return Op::GreaterThan;
		} else if (expression[pos] == '=') {
			pos += 1;
			return Op::Equal;
		} else if (expression[pos] == '(') {
			pos += 1;
			return Op::LeftBracket;
		} else if (expression[pos] == ')') {
			pos += 1;
			return Op::RightBracket;
		} else {
			return Op::Unknown;
		}
	}
	static bool getVer(QPair<Condition::OS, QVersionNumber> &ver, const QByteArray &expression, int &pos, int length)
	{
		Condition::skipSpace(expression, pos, length);

		if (qstrnicmp("win", expression.data() + pos, 3) == 0) {
			ver.first = Condition::OS::Windows;
			pos += 3;
		} else if (qstrnicmp("mac", expression.data() + pos, 3) == 0) {
			ver.first = Condition::OS::MacOS;
			pos += 3;
		} else {
			ver.first = Condition::OS::All;
		}

		int start = pos;
		while (pos < length) {
			auto ch = expression[pos];
			if ((ch >= '0' && ch <= '9') || (ch == '.'))
				++pos;
			else
				break;
		}

		if (pos <= start)
			return false;

		auto version = expression.mid(start, pos - start);
		ver.second = QVersionNumber::fromString(QString::fromUtf8(version));
		return true;
	}

	static Op topOp(const QStack<Condition> &conditions)
	{
		if (!conditions.isEmpty())
			return conditions.top().op;
		return Op::Unknown;
	}
	static bool calc(Op op, const QVersionNumber &ver, const QVersionNumber &version)
	{
		switch (op) {
		case Op::Equal:
			return version == ver;
		case Op::LessThan:
			return version < ver;
		case Op::LessThanEqual:
			return version <= ver;
		case Op::GreaterThan:
			return version > ver;
		case Op::GreaterThanEqual:
			return version >= ver;
		default:
			return false;
		}
	}
	static bool calc(QStack<Condition> &conditions)
	{
		if (conditions.size() < 2)
			return false;

		auto v1 = conditions.top();
		conditions.pop();
		auto op = conditions.top();
		conditions.pop();
		switch (op.op) {
		case Op::Or:
			if (conditions.isEmpty()) {
				return false;
			} else if (auto &v2 = conditions.top(); isCompare(v2.op)) {
				v2.value = v2.value || v1.value;
				return calc(conditions);
			} else {
				return false;
			}
		case Op::LeftBracket:
			conditions.push(v1);
			return true;
		default:
			return false;
		}
	}
	static bool checkOS(Condition::OS os)
	{
		return (os == Condition::OS::All
#ifdef Q_OS_WIN
			|| os == Condition::OS::Windows
#else // mac os
			|| os == Condition::OS::MacOS
#endif
		);
	}
	static bool push(QStack<Condition> &conditions, const Condition &condition)
	{
		switch (condition.op) {
		case Condition::Op::And:
		case Condition::Op::Or:
			if (!isCompare(topOp(conditions)))
				return false;
			conditions.push(condition);
			return true;
		case Condition::Op::Equal:
		case Condition::Op::LessThan:
		case Condition::Op::LessThanEqual:
		case Condition::Op::GreaterThan:
		case Condition::Op::GreaterThanEqual:
			if (auto topOp = Condition::topOp(conditions); topOp == Op::Unknown || topOp == Op::Or || topOp == Op::LeftBracket) {
				conditions.push(condition);
				return true;
			} else if (topOp == Op::And) {
				conditions.pop();
				auto &top = conditions.top();
				top.value = top.value && condition.value;
				return true;
			} else {
				return false;
			}
		case Condition::Op::LeftBracket:
			if (!(conditions.isEmpty() || isLogic(topOp(conditions))))
				return false;
			conditions.push(condition);
			return true;
		case Condition::Op::RightBracket: {
			if (!isCompare(topOp(conditions)))
				return false;
			else if (!Condition::calc(conditions))
				return false;
			return true;
		}
		case Condition::Op::Unknown:
		default:
			return false;
		}
	}
};

std::optional<bool> pls_check_version(const QByteArray &expression, const QVersionNumber &version)
{
	int pos = 0;
	int length = expression.length();

	QStack<Condition> conditions;
	while (pos < length) {
		auto op = Condition::getOp(expression, pos, length);
		switch (op) {
		case Condition::Op::And:
		case Condition::Op::Or:
		case Condition::Op::LeftBracket:
		case Condition::Op::RightBracket:
			if (!Condition::push(conditions, {op, true}))
				return std::nullopt;
			break;
		case Condition::Op::Equal:
		case Condition::Op::LessThan:
		case Condition::Op::LessThanEqual:
		case Condition::Op::GreaterThan:
		case Condition::Op::GreaterThanEqual:
			if (QPair<Condition::OS, QVersionNumber> ver; !Condition::getVer(ver, expression, pos, length))
				return std::nullopt;
			else if (!Condition::push(conditions, {op, Condition::checkOS(ver.first) && Condition::calc(op, ver.second, version)}))
				return std::nullopt;
			break;
		case Condition::Op::Unknown:
		default:
			return std::nullopt;
		}
	}

	if (conditions.size() > 1)
		Condition::calc(conditions);

	if (conditions.size() != 1)
		return std::nullopt;
	else if (auto condition = conditions.top(); Condition::isCompare(condition.op))
		return condition.value;
	return std::nullopt;
}

LIBUTILSAPI_API bool pls_is_equal(const QVariant &v1, const QVariant &v2, Qt::CaseSensitivity cs)
{
	if (v1.isNull() && v2.isNull())
		return true;
	else if (v1.typeId() != v2.typeId())
		return false;
	switch (v1.typeId()) {
	case QMetaType::Bool:
		return v1.toBool() == v2.toBool();
	case QMetaType::Short:
	case QMetaType::Int:
	case QMetaType::Long:
	case QMetaType::LongLong:
		return v1.toLongLong() == v2.toLongLong();
	case QMetaType::UShort:
	case QMetaType::UInt:
	case QMetaType::ULong:
	case QMetaType::ULongLong:
		return v1.toULongLong() == v2.toULongLong();
	case QMetaType::Float:
	case QMetaType::Double:
		return pls_is_equal(v1.toDouble(), v2.toDouble());
	case QMetaType::QString:
		return pls_is_equal(v1.toString(), v2.toString(), cs);
	case QMetaType::QStringList:
		return pls_is_equal(v1.toStringList(), v2.toStringList(), cs);
	case QMetaType::QVariantList:
		return pls_is_equal(v1.toList(), v2.toList(), cs);
	case QMetaType::QVariantHash:
		return pls_is_equal(v1.toHash(), v2.toHash(), cs);
	case QMetaType::QVariantMap:
		return pls_is_equal(v1.toMap(), v2.toMap(), cs);
	default:
		return false;
	}
}

LIBUTILSAPI_API int pls_compare_version(const QString &v1, const QString &v2)
{
	QVersionNumber version1 = QVersionNumber::fromString(v1);
	QVersionNumber version2 = QVersionNumber::fromString(v2);

	if (version1 > version2) {
		return 1;
	} else if (version1 < version2) {
		return -1;
	} else {
		return 0;
	}
}
