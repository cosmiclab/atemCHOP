#pragma once

#include "AtemCallback.h"

// Reports program / preview / fader changes for a single Mix Effect block, no matter
// whether they were made by this plugin, a hardware panel, ATEM Software Control or
// any other client on the network.
class MixEffectBlockMonitor : public AtemCallback<IBMDSwitcherMixEffectBlockCallback>
{
public:
	MixEffectBlockMonitor(Atem* atem, int mixerEffectId);

	int GetMixerEffectId() const { return mixerEffectId; }

	HRESULT STDMETHODCALLTYPE Notify(BMDSwitcherMixEffectBlockEventType eventType) override;

protected:
	virtual ~MixEffectBlockMonitor() = default;

private:
	int mixerEffectId;
};
