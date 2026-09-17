#include "MixEffectBlockMonitor.h"

#include "atem.h"

MixEffectBlockMonitor::MixEffectBlockMonitor(Atem* atem, int mixerEffectId)
	: AtemCallback<IBMDSwitcherMixEffectBlockCallback>(atem), mixerEffectId(mixerEffectId) {}

HRESULT MixEffectBlockMonitor::Notify(BMDSwitcherMixEffectBlockEventType eventType)
{
	std::lock_guard<std::mutex> lock(callbackMutex);

	if (atem == nullptr) { return S_OK; }

	switch (eventType)
	{
	case bmdSwitcherMixEffectBlockEventTypeProgramInputChanged:
		atem->OnMixerEffectProgramInputChanged(mixerEffectId);
		break;

	case bmdSwitcherMixEffectBlockEventTypePreviewInputChanged:
		atem->OnMixerEffectPreviewInputChanged(mixerEffectId);
		break;

		// InTransition fires at the start and end of an auto transition; refreshing the
		// fader there makes sure the final position (which snaps back to 0) is reported
		// even if the last position update is coalesced away.
	case bmdSwitcherMixEffectBlockEventTypeTransitionPositionChanged:
	case bmdSwitcherMixEffectBlockEventTypeInTransitionChanged:
		atem->OnMixerEffectTransitionPositionChanged(mixerEffectId);
		break;
	}

	return S_OK;
}