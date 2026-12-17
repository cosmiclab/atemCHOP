#include "ErrorLog.h"

#include <cstdio>

void ErrorLog::Add(Severity severity, const std::string& message)
{
	std::lock_guard<std::mutex> lock(mutex);

	if (!entries.empty())
	{
		Entry& last = entries.back();
		if (last.severity == severity && last.message == message)
		{
			++last.repeats;
			return;
		}
	}

	if (entries.size() >= MAX_ENTRIES)
	{
		entries.erase(entries.begin());
		++droppedCount;
	}

	Entry entry;
	entry.severity = severity;
	entry.message = message;
	entries.push_back(entry);
}

bool ErrorLog::Check(HRESULT result, const std::string& context, Severity severity)
{
	if (SUCCEEDED(result)) { return true; }

	char resultText[16];
	snprintf(resultText, sizeof(resultText), "0x%08X", (unsigned int)result);

	Add(severity, context + " (" + resultText + ")");
	return false;
}

void ErrorLog::Clear()
{
	std::lock_guard<std::mutex> lock(mutex);
	entries.clear();
	droppedCount = 0;
}

void ErrorLog::GetEntries(std::vector<Entry>& out) const
{
	std::lock_guard<std::mutex> lock(mutex);
	out = entries;
}

size_t ErrorLog::GetCount() const
{
	std::lock_guard<std::mutex> lock(mutex);
	return entries.size();
}

size_t ErrorLog::GetDroppedCount() const
{
	std::lock_guard<std::mutex> lock(mutex);
	return droppedCount;
}

std::string ErrorLog::GetLatest(Severity severity) const
{
	std::lock_guard<std::mutex> lock(mutex);

	for (size_t i = entries.size(); i > 0; --i)
	{
		const Entry& entry = entries[i - 1];
		if (entry.severity != severity) { continue; }

		if (entry.repeats > 1) { return entry.message + " (x" + std::to_string(entry.repeats) + ")"; }
		return entry.message;
	}

	return std::string();
}
