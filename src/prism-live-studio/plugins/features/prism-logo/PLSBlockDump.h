/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <QObject>
#include <QEvent>

#if defined(_WIN32)
#include <Windows.h>
#endif

// %APPDATA%\PRISMLiveStudio\blockDump
class PLSBlockDump : public QObject {
	Q_OBJECT

	PLSBlockDump();

public:
	static PLSBlockDump *Instance();

	~PLSBlockDump() override;

	PLSBlockDump(const PLSBlockDump &) = delete;
	PLSBlockDump &operator=(const PLSBlockDump &) = delete;
	PLSBlockDump(PLSBlockDump &&) = delete;
	PLSBlockDump &operator=(PLSBlockDump &&) = delete;

	void StartMonitor();
	void StopMonitor();
	void SignExitEvent();

	void UpdateNotifyEvent(QObject *watched, QEvent *event);
	std::string GetPreviousObject();

protected:
	void InitSavePath();
	void CheckThreadInner();
	bool IsBlockState(uint64_t preHeartbeat, uint64_t currentTime, int timeoutMs) const;
	std::string SaveDumpFile(int index);

#if defined(_WIN32)
	static unsigned __stdcall CheckThread(void *pParam);
	bool IsHandleSigned(const HANDLE &hEvent, DWORD dwMilliSecond) const;
#endif

private:
	std::atomic<bool> m_bStartMonitor{false};
	std::wstring dumpDirectory = L""; // include "\" at the tail

	std::atomic<uint64_t> preEventTime{0};
	QString preObjectName;
	QString preClassName;
	std::recursive_mutex lockPreName;

#if defined(_WIN32)
	HANDLE checkBlockThread = nullptr;
	HANDLE threadExitEvent = nullptr;
#endif
};
