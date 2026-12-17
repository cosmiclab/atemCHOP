#pragma once

#include "AtemCallback.h"

// Reports on air / rate changes for a single Downstream Keyer, from any source.
class DownstreamKeyMonitor : public AtemCallback<IBMDSwitcherDownstreamKeyCallback>
{
public:
	DownstreamKeyMonitor(Atem* atem, int downstreamKeyId);

	int GetDownstreamKeyId() const { return downstreamKeyId; }

	HRESULT STDMETHODCALLTYPE Notify(BMDSwitcherDownstreamKeyEventType eventType) override;

protected:
	virtual ~DownstreamKeyMonitor() = default;

private:
	int downstreamKeyId;
};
