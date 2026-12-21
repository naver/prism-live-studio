/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSBlockDump.h"
#include "BlockDumpCapture.h"
#include "PLSBlockRecorder.hpp"
#include "libutils-api.h"
#include <liblog.h>

#include <QCoreApplication>
#include <QThread>
#include <QMetaObject>
#include <QDateTime>
#include <QDir>
#include <array>
#include <chrono>

#if defined(_WIN32)
#include <process.h>
#endif

const auto SAVE_DUMP_INTERVAL = 10000; // in milliseconds
const auto MAX_BLOCK_DUMP_COUNT = 3;

#define info(module, format, ...) PLS_INFO(module, "[PLSBlockDump] " format, ##__VA_ARGS__)
#define warn(module, format, ...) PLS_WARN(module, "[PLSBlockDump] " format, ##__VA_ARGS__)

#if defined(_WIN32)
unsigned __stdcall PLSBlockDump::CheckThread(void *pParam)
{
	info("MainFrame", "Thread for UI block entered.");
	auto self = static_cast<PLSBlockDump *>(pParam);
	self->CheckThreadInner();
	info("MainFrame", "Thread for UI block to exit.");
	return 0;
}
#endif

PLSBlockDump *PLSBlockDump::Instance()
{
	static PLSBlockDump ins;
	return &ins;
}

PLSBlockDump::PLSBlockDump()
{
#if defined(_WIN32)
	threadExitEvent = ::CreateEvent(nullptr, TRUE, FALSE, nullptr);
#endif
	InitSavePath();
}

PLSBlockDump::~PLSBlockDump()
{
	StopMonitor();
#if defined(_WIN32)
	if (threadExitEvent) {
		::CloseHandle(threadExitEvent);
		threadExitEvent = nullptr;
	}
#endif
}

void PLSBlockDump::StartMonitor()
{
#if !defined(_WIN32)
	return;
#else
	if (m_bStartMonitor.exchange(true))
		return;

	preEventTime = GetTickCount64();

	if (!checkBlockThread) {
		::ResetEvent(threadExitEvent);
		checkBlockThread = (HANDLE)_beginthreadex(nullptr, 0, CheckThread, this, 0, nullptr);
	}
#endif
}

void PLSBlockDump::StopMonitor()
{
	if (!m_bStartMonitor.exchange(false))
		return;

	SignExitEvent();

#if defined(_WIN32)
	if (checkBlockThread) {
#ifdef _DEBUG
		::WaitForSingleObject(checkBlockThread, INFINITE);
#else
		if (WAIT_OBJECT_0 != ::WaitForSingleObject(checkBlockThread, 5000)) {
			warn("MainFrame", "Failed to wait block thread exit, terminate it");
			TerminateThread(checkBlockThread, 1);
		}
#endif
		::CloseHandle(checkBlockThread);
		checkBlockThread = nullptr;
	}
#endif
}

void PLSBlockDump::SignExitEvent()
{
#if defined(_WIN32)
	if (threadExitEvent) {
		info("MainFrame", "Notify to exit block thread");
		::SetEvent(threadExitEvent);
	}
#endif
}

void PLSBlockDump::UpdateNotifyEvent(QObject *watched, QEvent *)
{
#if !defined(_WIN32)
	Q_UNUSED(watched);
	return;
#else
	if (!m_bStartMonitor.load(std::memory_order_relaxed))
		return;

	preEventTime = GetTickCount64();

	if (!watched)
		return;

	std::lock_guard<std::recursive_mutex> lock(lockPreName);
	preObjectName = watched->objectName();
	if (watched->metaObject()) {
		preClassName = watched->metaObject()->className();
	}
#endif
}

std::string PLSBlockDump::GetPreviousObject()
{
	QString preObject;
	QString preClass;

	{
		std::lock_guard<std::recursive_mutex> lock(lockPreName);
		preObject = preObjectName;
		preClass = preClassName;
	}

	if (!preObject.isEmpty() && !preClass.isEmpty()) {
		return QString("%1::%2").arg(preClass).arg(preObject).toStdString();
	} else if (!preObject.isEmpty()) {
		return preObject.toStdString();
	} else if (!preClass.isEmpty()) {
		return preClass.toStdString();
	} else {
		return "unknown";
	}
}

void PLSBlockDump::InitSavePath()
{
	QString temp = pls_get_app_user_data_dir_path_pn("blockDump", true);
	if (!temp.endsWith('/') && !temp.endsWith('\\')) {
		temp += '/';
	}
	dumpDirectory = temp.toStdWString();
}

#if defined(_WIN32)
#define RESET_CHECK \
	{ \
		preEventTime = GetTickCount64(); \
		preDumpTime = 0; \
		dumpCount = 0; \
		recorder.Reset(); \
		if (isBlocked) { \
			isBlocked = false; \
			PLS_LOGEX(PLS_LOG_INFO, "MainFrame", {{"UIRecover", "session"}}, "[PLSBlockDump] %s UI thread recovered and PC may have slept", \
				  debug_mode ? "[Debug Mode]" : ""); \
		} \
	}

void PLSBlockDump::CheckThreadInner()
{
	preEventTime = GetTickCount64();

	bool isBlocked = false;
	int fileIndex = 1;
	int dumpCount = 0;
	DWORD64 preDumpTime = 0;

#ifdef _DEBUG
	bool debug_mode = true;
#else
	bool debug_mode = false;
#endif

	uint64_t timeoutSec = 10; // 10 seconds default

	PLSBlockRecorder recorder;
	DWORD64 preLoopTime = GetTickCount64();

	while (m_bStartMonitor.load(std::memory_order_relaxed) && !IsHandleSigned(threadExitEvent, HEARTBEAT_INTERVAL)) {
		auto crtTime = GetTickCount64();
		if (crtTime - preLoopTime > (10 * 1000)) {
			RESET_CHECK;
		}

		preLoopTime = crtTime;

		bool sreBlocked = IsBlockState(preEventTime.load(std::memory_order_relaxed), crtTime, SRE_BLOCK_TIMEOUT);
		recorder.UpdateBlockState(sreBlocked, sreBlocked ? GetPreviousObject() : std::string());

		bool blocked = IsBlockState(preEventTime.load(std::memory_order_relaxed), crtTime, (int)(timeoutSec * 1000));
		if (blocked != isBlocked) {
			isBlocked = blocked;
			if (blocked) {
				std::string preObj = GetPreviousObject();
				PLS_LOGEX(PLS_LOG_WARN, "MainFrame",
					  {
						  {"UIBlock", "session"},
						  {"Position", preObj.c_str()},
					  },
					  "[PLSBlockDump] %s UI thread is blocked at %s", debug_mode ? "[Debug Mode]" : "", preObj.c_str());

			} else {
				PLS_LOGEX(PLS_LOG_INFO, "MainFrame", {{"UIRecover", "session"}}, "[PLSBlockDump] %s UI thread recovered", debug_mode ? "[Debug Mode]" : "");
			}
		}

		if (!blocked) {
			preDumpTime = 0;
			dumpCount = 0;
			continue;
		}

		if (dumpCount < MAX_BLOCK_DUMP_COUNT) {
			DWORD dumpInterval = dumpCount * SAVE_DUMP_INTERVAL;
			if (crtTime - preDumpTime < dumpInterval) {
				continue;
			}

			std::string path = SaveDumpFile(fileIndex);
			// Reset the heartbeat baseline after writing the local dump.
			preLoopTime = GetTickCount64();

			if (IsHandleSigned(threadExitEvent, 0)) {
				info("MainFrame", "Ignore the saved block dump because thread is exiting");
				break;
			}

			if (!path.empty())
				info("MainFrame", "Saved local UI block dump: %s", path.c_str());

			preDumpTime = GetTickCount64();
			++fileIndex;
			++dumpCount;
		}
	}

	if (isBlocked) {
		PLS_LOGEX(PLS_LOG_INFO, "MainFrame", {{"UIRecover", "session"}}, "[PLSBlockDump] %s PRISM is exiting, UI thread recovered",
			  debug_mode ? "[Debug Mode]" : "");
	}
}
#else
void PLSBlockDump::CheckThreadInner()
{
}
#endif

#if defined(_WIN32)
bool PLSBlockDump::IsHandleSigned(const HANDLE &hEvent, DWORD dwMilliSecond) const
{
	if (!hEvent)
		return false;

	DWORD res = WaitForSingleObject(hEvent, dwMilliSecond);
	return (res == WAIT_OBJECT_0);
}
#endif

bool PLSBlockDump::IsBlockState(uint64_t preHeartbeat, uint64_t currentTime, int timeoutMs) const
{
	if (currentTime <= preHeartbeat) {
		return false;
	}

	uint64_t heartbeatSpace = (currentTime - preHeartbeat);
	if (heartbeatSpace < (uint64_t)timeoutMs) {
		return false;
	}

	return true;
}

std::string PLSBlockDump::SaveDumpFile(int index)
{
#if defined(_WIN32)
	const auto filename = QStringLiteral("%1BLOCK_%2_%3_%4.dmp")
				      .arg(QString::fromStdWString(dumpDirectory), QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-hhmmsszzz")))
				      .arg(GetCurrentProcessId())
				      .arg(index);
	if (writeLocalBlockDump(filename, threadExitEvent))
		return filename.toStdString();
	if (!IsHandleSigned(threadExitEvent, 0))
		warn("MainFrame", "Could not save the local UI block dump");
	return {};
#else
	return "";
#endif
}
