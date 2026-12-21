/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <windows.h>
#include <dbghelp.h>
#include <tlhelp32.h>

static DWORD spawningProcessId()
{
	const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE)
		return 0;
	DWORD parent = 0;
	PROCESSENTRY32W entry{};
	entry.dwSize = sizeof(entry);
	for (BOOL valid = Process32FirstW(snapshot, &entry); valid; valid = Process32NextW(snapshot, &entry)) {
		if (entry.th32ProcessID == GetCurrentProcessId()) {
			parent = entry.th32ParentProcessID;
			break;
		}
	}
	CloseHandle(snapshot);
	return parent;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int)
{
	if (arguments && *arguments)
		return 1;

	// The frontend creates both ends of an anonymous pipe. The kernel identifies
	// its writer independently of the two handles the frontend duplicates into us.
	HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
	ULONG writer = 0;
	HANDLE handles[2]{};
	DWORD received = 0;
	if (!GetNamedPipeClientProcessId(input, &writer) || !ReadFile(input, handles, sizeof(handles), &received, nullptr) || received != sizeof(handles))
		return 1;
	if (writer == 0 || writer != spawningProcessId() || GetProcessId(handles[0]) != writer || GetFileType(handles[1]) != FILE_TYPE_DISK)
		return 1;

	return MiniDumpWriteDump(handles[0], writer, handles[1], MiniDumpNormal, nullptr, nullptr, nullptr) ? 0 : 1;
}
