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

// The "logs" folder next to the plugin folder (Plugins\..\logs\), with a trailing backslash.
// Created if it does not exist yet.
static std::wstring GetLogFolder()
{
	std::wstring pluginFolder = GetPluginFolder();

	// Drop the trailing backslash, then the plugin folder's own name.
	std::wstring parent = pluginFolder.substr(0, pluginFolder.size() - 1);
	parent = parent.substr(0, parent.find_last_of(L'\\') + 1);

	std::wstring logFolder = parent + L"logs\\";
	CreateDirectoryW(logFolder.c_str(), NULL);
	return logFolder;
}

// When the host program (TouchDesigner) started, in local time, formatted for a file name:
// 2026-01-31_12-34-56. Falls back to the current time if the process start time is unavailable.
static std::wstring GetProgramStartTimestamp()
{
	SYSTEMTIME start;
	FILETIME creation, exitTime, kernel, user;
	SYSTEMTIME utc;
	if (!GetProcessTimes(GetCurrentProcess(), &creation, &exitTime, &kernel, &user)
		|| !FileTimeToSystemTime(&creation, &utc)
		|| !SystemTimeToTzSpecificLocalTime(NULL, &utc, &start))
	{
		GetLocalTime(&start);
	}

	wchar_t timestamp[32];
	swprintf(timestamp, sizeof(timestamp) / sizeof(timestamp[0]), L"%04u-%02u-%02u_%02u-%02u-%02u",
		unsigned(start.wYear), unsigned(start.wMonth), unsigned(start.wDay),
		unsigned(start.wHour), unsigned(start.wMinute), unsigned(start.wSecond));
	return timestamp;
}

static void WriteLine(const std::string& line)
{
	static std::mutex logMutex;
	std::lock_guard<std::mutex> lock(logMutex);

	static std::ofstream file((GetLogFolder() + L"AtemCHOP_" + GetProgramStartTimestamp() + L".log").c_str(), std::ios::app);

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
