#include "Logger.h"

#include <cstdio>
#include <fstream>
#include <mutex>
#include <windows.h>

// The folder holding this DLL, with a trailing backslash. Asking for the module by address
// matters: the default would be the folder of TouchDesigner.exe.
static std::wstring GetPluginFolder()
{
	HMODULE module = NULL;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCWSTR>(&GetPluginFolder), &module);

	wchar_t path[MAX_PATH] = {};
	DWORD length = GetModuleFileNameW(module, path, MAX_PATH);

	std::wstring folder(path, length);
	return folder.substr(0, folder.find_last_of(L'\\') + 1);
}

static void WriteLine(const std::string& line)
{
	static std::mutex logMutex;
	std::lock_guard<std::mutex> lock(logMutex);

	static std::ofstream file((GetPluginFolder() + L"AtemCHOP.log").c_str(), std::ios::app);

	// Flushed every time so the last lines survive a crash.
	file << line << std::flush;
	OutputDebugStringA(line.c_str());
}

LogLine::LogLine(const char* functionName)
{
	SYSTEMTIME now;
	GetLocalTime(&now);

	char timestamp[32];
	snprintf(timestamp, sizeof(timestamp), "%04u-%02u-%02u %02u:%02u:%02u.%03u",
		unsigned(now.wYear), unsigned(now.wMonth), unsigned(now.wDay),
		unsigned(now.wHour), unsigned(now.wMinute), unsigned(now.wSecond), unsigned(now.wMilliseconds));

	stream << timestamp << " [thread " << GetCurrentThreadId() << "] " << functionName << ": ";
}

LogLine::~LogLine()
{
	// Logging must never be the thing that takes the plugin down.
	try
	{
		stream << "\n";
		WriteLine(stream.str());
	}
	catch (...) {}
}
