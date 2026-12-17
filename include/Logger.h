#pragma once

#include <sstream>
#include <string>

// Builds one log line and writes it out when the statement ends:
//
//     LogLine("Connect") << "ipAddress=" << ipAddress;
//
// gives
//
//     2026-01-31 12:34:56.789 [thread 1234] Connect: ipAddress=192.168.1.240
//
// Lines are appended to logs\AtemCHOP_<start time>.log, where the logs folder sits next to the
// plugin folder (Plugins\..\logs) and <start time> is when TouchDesigner started, e.g.
// AtemCHOP_2026-01-31_12-34-56.log. They are also sent to the debugger (the Visual Studio
// Output window). Safe to use from any thread.
//
// Remember to cast uint8_t values to int, otherwise they are printed as characters.
class LogLine
{
public:
	explicit LogLine(const char* functionName);
	~LogLine();

	LogLine(const LogLine&) = delete;
	LogLine& operator=(const LogLine&) = delete;

	template <typename T>
	LogLine& operator<<(const T& value)
	{
		stream << value;
		return *this;
	}

private:
	std::ostringstream stream;
};
