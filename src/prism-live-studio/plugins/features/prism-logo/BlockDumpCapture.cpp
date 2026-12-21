/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "BlockDumpCapture.h"

#ifdef _WIN32
#include <QCoreApplication>
#include <QDir>
#include <QScopeGuard>
#include <vector>

namespace {
bool capture(HANDLE file, HANDLE exitEvent)
{
	HANDLE readPipe = nullptr, writePipe = nullptr;
	if (!CreatePipe(&readPipe, &writePipe, nullptr, 0))
		return false;
	const auto closePipe = qScopeGuard([&] {
		CloseHandle(readPipe);
		CloseHandle(writePipe);
	});
	if (!SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT))
		return false;

	SIZE_T bytes = 0;
	InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
	std::vector<unsigned char> storage(bytes);
	auto *attributes = reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
	if (!attributes || !InitializeProcThreadAttributeList(attributes, 1, 0, &bytes))
		return false;
	const auto freeAttributes = qScopeGuard([&] { DeleteProcThreadAttributeList(attributes); });
	if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &readPipe, sizeof(readPipe), nullptr, nullptr))
		return false;

	STARTUPINFOEXW startup{};
	startup.StartupInfo.cb = sizeof(startup);
	startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
	startup.StartupInfo.hStdInput = startup.StartupInfo.hStdOutput = startup.StartupInfo.hStdError = readPipe;
	startup.lpAttributeList = attributes;
	PROCESS_INFORMATION worker{};
	const auto program = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + QStringLiteral("/prism-block-dump.exe")).toStdWString();
	auto command = L"\"" + program + L"\"";
	if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &startup.StartupInfo, &worker))
		return false;
	CloseHandle(worker.hThread);
	const auto closeProcess = qScopeGuard([&] { CloseHandle(worker.hProcess); });

	// Duplicate only our own process and the file we created directly into this
	// worker. Neither handle is inheritable by other concurrently launched children.
	HANDLE handles[2]{};
	DWORD sent = 0;
	const HANDLE current = GetCurrentProcess();
	if (DuplicateHandle(current, current, worker.hProcess, &handles[0], PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, 0) &&
	    DuplicateHandle(current, file, worker.hProcess, &handles[1], GENERIC_WRITE, FALSE, 0) && WriteFile(writePipe, handles, sizeof(handles), &sent, nullptr) && sent == sizeof(handles)) {
		HANDLE events[] = {exitEvent, worker.hProcess};
		if (WaitForMultipleObjects(2, events, FALSE, 60000) == WAIT_OBJECT_0 + 1) {
			DWORD result = 1;
			return GetExitCodeProcess(worker.hProcess, &result) && result == 0;
		}
	}

	TerminateProcess(worker.hProcess, 1);
	WaitForSingleObject(worker.hProcess, 1000);
	return false;
}
} // namespace

bool writeLocalBlockDump(const QString &filename, HANDLE exitEvent)
{
	if (!exitEvent || WaitForSingleObject(exitEvent, 0) != WAIT_TIMEOUT)
		return false;
	const auto path = QDir::toNativeSeparators(filename).toStdWString();
	HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE | DELETE, FILE_SHARE_DELETE, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE)
		return false;
	const auto closeFile = qScopeGuard([&] { CloseHandle(file); });
	// Unfinished captures disappear when the last handle closes, including if the
	// frontend exits during collection. Publish only the successfully completed dump.
	FILE_DISPOSITION_INFO disposition{TRUE};
	if (!SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition))) {
		DeleteFileW(path.c_str());
		return false;
	}
	if (!capture(file, exitEvent))
		return false;
	disposition.DeleteFile = FALSE;
	return SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition));
}
#endif
