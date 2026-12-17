#include "DownstreamKeyMonitor.h"

#include "atem.h"

DownstreamKeyMonitor::DownstreamKeyMonitor(Atem* atem, int downstreamKeyId)
	: AtemCallback<IBMDSwitcherDownstreamKeyCallback>(atem), downstreamKeyId(downstreamKeyId) { }

HRESULT DownstreamKeyMonitor::Notify(BMDSwitcherDownstreamKeyEventType eventType)
{
	std::lock_guard<std::mutex> lock(callbackMutex);

	if (atem == nullptr) { return S_OK; }

	switch (eventType)
	{
	case bmdSwitcherDownstreamKeyEventTypeOnAirChanged:
		atem->OnDownstreamKeyOnAirChanged(downstreamKeyId);
		break;

	case bmdSwitcherDownstreamKeyEventTypeRateChanged:
		atem->OnDownstreamKeyRateChanged(downstreamKeyId);
		break;
	}

	return S_OK;
}
