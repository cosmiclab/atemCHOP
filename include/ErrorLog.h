#pragma once

#include <mutex>
#include <string>
#include <vector>
#include <windows.h>

// A small bounded record of things that went wrong, surfaced through the CHOP's Info DAT.
//
// Entries are written from the cook thread, the connection thread and the switcher
// callback threads, and read from the cook thread, so every operation takes a lock.
// Consecutive identical messages are collapsed into a repeat count - a call that fails
// once per cook would otherwise flush the whole log within a second.
class ErrorLog
{
public:
	enum class Severity { Warning, Error };

	struct Entry
	{
		Severity severity = Severity::Error;
		std::string message;
		int repeats = 1;
	};

	static const size_t MAX_ENTRIES = 32;

	void Add(Severity severity, const std::string& message);

	// Records an entry only when result is a failure code. Returns true when the call
	// succeeded, so it can wrap a call site directly.
	bool Check(HRESULT result, const std::string& context, Severity severity = Severity::Error);

	void Clear();

	void GetEntries(std::vector<Entry>& out) const;
	size_t GetCount() const;
	size_t GetDroppedCount() const;

	// The most recent message of exactly this severity, or an empty string.
	std::string GetLatest(Severity severity) const;

private:
	mutable std::mutex mutex;
	std::vector<Entry> entries; // oldest first
	size_t droppedCount = 0;
};
