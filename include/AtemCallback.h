#pragma once

#include <mutex>

#include "BMDSwitcherAPI.h"

struct Atem;

// Shared plumbing for the IBMDSwitcher*Callback objects the SDK calls into.
//
// The switcher library invokes Notify() on its own threads, so every monitor holds
// a lock that Detach() also takes. Detach() therefore blocks until any callback in
// flight has returned, after which the monitor can never touch the Atem instance
// again. That is what makes it safe to tear the Atem object down while a switcher
// is still connected.
//
// Detach() must never be called from inside Notify() - the lock is not recursive.
template <class TCallbackInterface>
class AtemCallback : public TCallbackInterface
{
public:
	explicit AtemCallback(Atem* atem) : atem(atem) { }

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, LPVOID* ppv) override
	{
		if (!ppv) { return E_POINTER; }

		if (IsEqualGUID(iid, __uuidof(TCallbackInterface)))
		{
			*ppv = static_cast<TCallbackInterface*>(this);
			AddRef();
			return S_OK;
		}

		if (IsEqualGUID(iid, IID_IUnknown))
		{
			*ppv = static_cast<IUnknown*>(static_cast<TCallbackInterface*>(this));
			AddRef();
			return S_OK;
		}

		*ppv = nullptr;
		return E_NOINTERFACE;
	}

	ULONG STDMETHODCALLTYPE AddRef(void) override { return InterlockedIncrement(&refCount); }

	ULONG STDMETHODCALLTYPE Release(void) override
	{
		ULONG newCount = InterlockedDecrement(&refCount);
		if (newCount == 0) { delete this; }
		return newCount;
	}

	// Waits for any in-flight callback, then permanently stops this monitor from
	// reporting anything back to the Atem instance.
	void Detach()
	{
		std::lock_guard<std::mutex> lock(callbackMutex);
		atem = nullptr;
	}

protected:
	virtual ~AtemCallback() = default;

	std::mutex callbackMutex;
	Atem* atem = nullptr;

private:
	LONG refCount = 1;
};
