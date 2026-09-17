#include "SwitcherMonitor.h"

#include "atem.h"

SwitcherMonitor::SwitcherMonitor(Atem* atem) : AtemCallback<IBMDSwitcherCallback>(atem) {}

// Switcher event callback
HRESULT SwitcherMonitor::Notify(BMDSwitcherEventType eventType, BMDSwitcherVideoMode coreVideoMode)
{
	std::lock_guard<std::mutex> lock(callbackMutex);

	if (atem == nullptr) { return S_OK; }

	switch (eventType) {
	case bmdSwitcherEventTypeVideoModeChanged:					OnVideoModeChanged();					break;
	case bmdSwitcherEventTypeMethodForDownConvertedSDChanged:	OnMethodForDownConvertedSDChanged();	break;
	case bmdSwitcherEventTypeDownConvertedHDVideoModeChanged:	OnDownConvertedHDVideoModeChanged();	break;
	case bmdSwitcherEventTypeMultiViewVideoModeChanged:			OnMultiViewVideoModeChanged();			break;
	case bmdSwitcherEventTypePowerStatusChanged:				OnPowerStatusChanged();					break;
	case bmdSwitcherEventTypeDisconnected:						OnDisconnected();						break;
	case bmdSwitcherEventType3GSDIOutputLevelChanged:			On3GSDIOutputLevelChanged();			break;
	case bmdSwitcherEventTypeTimeCodeChanged:					OnTimeCodeChanged();					break;
	case bmdSwitcherEventTypeTimeCodeLockedChanged:				OnTimeCodeLockedChanged();				break;
	case bmdSwitcherEventTypeTimeCodeModeChanged:				OnTimeCodeModeChanged();				break;
	case bmdSwitcherEventTypeSuperSourceCascadeChanged:			OnSuperSourceCascadeChanged();			break;
	case bmdSwitcherEventTypeAutoVideoModeChanged:				OnAutoVideoModeChanged();				break;
	case bmdSwitcherEventTypeAutoVideoModeDetectedChanged:		OnAutoVideoModeDetectedChanged();		break;
	}

	return S_OK;
}

void SwitcherMonitor::OnVideoModeChanged() {}
void SwitcherMonitor::OnMethodForDownConvertedSDChanged() {}
void SwitcherMonitor::OnDownConvertedHDVideoModeChanged() {}
void SwitcherMonitor::OnMultiViewVideoModeChanged() {}
void SwitcherMonitor::OnPowerStatusChanged() {}
void SwitcherMonitor::OnDisconnected() { atem->OnDisconnect(); }
void SwitcherMonitor::On3GSDIOutputLevelChanged() {}
void SwitcherMonitor::OnTimeCodeChanged() {}
void SwitcherMonitor::OnTimeCodeLockedChanged() {}
void SwitcherMonitor::OnTimeCodeModeChanged() {}
void SwitcherMonitor::OnSuperSourceCascadeChanged() {}
void SwitcherMonitor::OnAutoVideoModeChanged() {}
void SwitcherMonitor::OnAutoVideoModeDetectedChanged() {}