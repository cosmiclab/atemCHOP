#pragma once

#include <atomic>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <comutil.h>
#include <atlbase.h>

#pragma comment(lib, "comsuppw.lib")

#include "BMDSwitcherAPI.h"
#include "ErrorLog.h"

class SwitcherMonitor;
class MixEffectBlockMonitor;
class DownstreamKeyMonitor;

// A plain copy of everything the CHOP reports. Filled in one go under the Atem state
// lock so a single cook always sees a consistent set of values, even though the SDK
// updates that state from its own threads.
struct AtemSnapshot
{
	static const int MAX_MIXER_EFFECTS = 8;
	static const int MAX_DOWN_STREAM_KEYS = 8;

	int mixerEffectCount = 0;
	int downstreamKeyCount = 0;

	int    programIds[MAX_MIXER_EFFECTS] = {};
	int    previewIds[MAX_MIXER_EFFECTS] = {};
	double faderPositions[MAX_MIXER_EFFECTS] = {};
	int    inTransition[MAX_MIXER_EFFECTS] = {};

	// T-bar view of the fader: absolute handle position, and which way the next
	// transition travels. See Atem::UpdateFaderDirection.
	double tBarPositions[MAX_MIXER_EFFECTS] = {};
	int    faderDirections[MAX_MIXER_EFFECTS] = {};
	int    downstreamKeysOnAir[MAX_DOWN_STREAM_KEYS] = {};
};

struct Atem {
	private:
		enum class EConnectionState
		{
			Closed = 0x01,
			Connecting = 0x02,
			Connected = 0x03
		};

		// Serialises connecting and disconnecting, which happen on the cook thread and on
		// the connection thread. Always taken before stateMutex, never the other way round.
		std::mutex connectionMutex;

		// Guards everything below that both the switcher callback threads and the
		// TouchDesigner cook thread touch. Recursive because the SDK is free to deliver a
		// notification on the calling thread while we are still inside a Set/Perform call.
		mutable std::recursive_mutex stateMutex;

		std::string ipAddress;
		std::atomic<EConnectionState> connectionState { Atem::EConnectionState::Closed };
		std::string productName;
		std::string status;

		// Set by a callback thread when the switcher drops out; the cook thread does the
		// actual COM teardown, since releasing interfaces from inside a callback is not safe.
		std::atomic<bool> teardownPending { false };

		// Failures from any thread land here and are surfaced through the CHOP's Info DAT.
		ErrorLog errors;

		BMDSwitcherConnectToFailure failureReason = (BMDSwitcherConnectToFailure)0;
		CComPtr<IBMDSwitcher> switcher;
		SwitcherMonitor* switcherMonitor = nullptr;

		std::vector<CComPtr<IBMDSwitcherDownstreamKey>> downstreamKeys;
		std::vector<CComPtr<IBMDSwitcherInput>> inputs;
		std::vector<CComPtr<IBMDSwitcherMixEffectBlock>> mixerEffectBlocks;

		std::vector<MixEffectBlockMonitor*> mixerEffectMonitors;
		std::vector<DownstreamKeyMonitor*> downstreamKeyMonitors;

		std::vector<BOOL> downstreamKeysOnAir;
		std::vector<unsigned int> downstreamKeyRates;
		std::vector<BOOL> mixerEffectInTransition;

		// 0 = the next transition runs the T-bar 0 -> 1, 1 = it runs 1 -> 0. Synthesized
		// locally; the switcher has no concept of it.
		std::vector<int> mixerEffectFaderDirections;
		std::vector<BOOL> mixerEffectFaderAtFarEnd;
		std::vector<BMDSwitcherInputId> mixerEffectPreviewIds;
		std::vector<BMDSwitcherInputId> mixerEffectProgramIds;
		std::vector<double> mixerEffectTransitionPositions;

public:
		Atem();
		virtual ~Atem();

		void Connect(std::string ipAddress);

		// Releases the switcher and every callback registered with it. Only ever call this
		// from the cook thread or the connection thread - never from inside a callback.
		// Does nothing if a connection attempt is in flight; that attempt tears down its
		// own state, so the caller can simply try again later.
		void Disconnect();

		// Called from a switcher callback thread. Flags the connection as dead and leaves
		// the teardown to the next cook.
		void OnDisconnect();

	private:
		void DisconnectLocked(); // callers must hold connectionMutex
		void UpdateFaderDirection(int mixerEffectId, double position); // callers must hold stateMutex
		void LoadDownstreamKeys();
		void LoadInputs();
		void LoadMixerEffects();
		void SetStatus(const std::string& message);

	public:
		bool IsClosed()     { return this->connectionState == Atem::EConnectionState::Closed; }
		bool IsConnected()  { return this->connectionState == Atem::EConnectionState::Connected; }
		bool IsConnecting() { return this->connectionState == Atem::EConnectionState::Connecting; }
		bool IsTeardownPending() const { return teardownPending; }

		// Copies the whole reported state in one locked read.
		void GetSnapshot(AtemSnapshot& snapshot) const;

		size_t GetDownstreamKeyCount() const;
		size_t GetInputCount() const;
		size_t GetMixerEffectCount() const;
		std::string GetIpAddress() const;
		std::string GetProductName() const;
		std::string GetStatusMessage() const;

		void GetErrorEntries(std::vector<ErrorLog::Entry>& out) const { errors.GetEntries(out); }
		size_t GetErrorDroppedCount() const { return errors.GetDroppedCount(); }
		std::string GetLatestError() const { return errors.GetLatest(ErrorLog::Severity::Error); }
		std::string GetLatestWarning() const { return errors.GetLatest(ErrorLog::Severity::Warning); }
		void ClearErrors() { errors.Clear(); }
		void ReportError(const std::string& message) { errors.Add(ErrorLog::Severity::Error, message); }

		double GetMixerEffectFaderPosition(uint8_t mixerEffectId) const;
		BOOL GetMixerEffectInTransition(uint8_t mixerEffectId) const;
		int GetMixerEffectFaderDirection(uint8_t mixerEffectId) const;

		// Takes an absolute T-bar handle position and converts it to the transition
		// progress the switcher expects, according to the current direction.
		void SetMixerEffectTBarPosition(uint8_t mixerEffectId, double tBarPosition);
		BMDSwitcherInputId GetMixerEffectPreviewId(uint8_t mixerEffectId) const;
		BMDSwitcherInputId GetMixerEffectProgramId(uint8_t mixerEffectId) const;
		void SetMixerEffectFaderPosition(uint8_t mixerEffectId, double position);
		void SetMixerEffectPreviewInput(uint8_t mixerEffectId, uint16_t sourceId);
		void SetMixerEffectProgramInput(uint8_t mixerEffectId, uint16_t sourceId);

		void SwitchMixerEffectProgramToPreview(uint8_t mixerEffectId);
		void PerformMixerEffectAutoTransition(uint8_t mixerEffectId);
		void PerformMixerEffectCut(uint8_t mixerEffectId);

		BOOL GetDownstreamKeyOnAir(uint8_t keyerId) const;
		unsigned int GetDownstreamKeyRate(uint8_t keyerId) const;
		void SetDownstreamKeyRate(uint8_t keyerId, int rate);

		void PerformDownstreamKeyAutoTransition(uint8_t keyerId);
		void ToggleDownstreamKey(uint8_t keyerId);

		// Called from the switcher callback threads when the state changes, whichever
		// client caused the change. These re-read the value straight from the SDK.
		void OnMixerEffectProgramInputChanged(int mixerEffectId);
		void OnMixerEffectPreviewInputChanged(int mixerEffectId);
		void OnMixerEffectTransitionPositionChanged(int mixerEffectId);
		void OnMixerEffectInTransitionChanged(int mixerEffectId);
		void OnDownstreamKeyOnAirChanged(int downstreamKeyId);
		void OnDownstreamKeyRateChanged(int downstreamKeyId);
};
