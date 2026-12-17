#include "MixEffectBlockMonitor.h"

#include "atem.h"

MixEffectBlockMonitor::MixEffectBlockMonitor(Atem* atem, int mixerEffectId)
	: AtemCallback<IBMDSwitcherMixEffectBlockCallback>(atem), mixerEffectId(mixerEffectId) { }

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

	case bmdSwitcherMixEffectBlockEventTypeTransitionPositionChanged:
		atem->OnMixerEffectTransitionPositionChanged(mixerEffectId);
		break;

	// InTransition falls at the start and the end of a transition. The handler re-reads
	// the fader too, because the position resets to 0 on completion and that reset can
	// arrive as part of this event rather than as its own position update.
	case bmdSwitcherMixEffectBlockEventTypeInTransitionChanged:
		atem->OnMixerEffectInTransitionChanged(mixerEffectId);
		break;
	}

	return S_OK;
}
