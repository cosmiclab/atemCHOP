#include "Atem.h"

#include "DownstreamKeyMonitor.h"
#include "Logger.h"
#include "MixEffectBlockMonitor.h"
#include "SwitcherMonitor.h"
#include <algorithm>
#include <cmath>
#include <map>

// The switcher quantises transition position to 1/10000, so anything closer than half a
// step is the same position as far as it is concerned. Comparing with a tolerance keeps a
// value that has round-tripped through a float32 CHOP channel from being sent back.
static const double kFaderEpsilon = 5e-5;

// Only a position of exactly 1.0 completes a transition. This threshold sits well above
// the last quantisation step (0.9999) and well outside float32 noise near 1.0.
static const double kFaderFarEnd = 1.0 - 1e-6;

static const std::map<BMDSwitcherConnectToFailure, std::string> kConnectFailReasonCodes =
{
    { bmdSwitcherConnectToFailureNoResponse,			"No response" },
    { bmdSwitcherConnectToFailureIncompatibleFirmware,	"Incompatible firmware" },
    { bmdSwitcherConnectToFailureCorruptData,			"Corrupt data" },
    { bmdSwitcherConnectToFailureStateSync,				"State synchronisation failed" },
    { bmdSwitcherConnectToFailureStateSyncTimedOut,		"State synchronisation timed-out" },
};

static const char* StateName(bool closed, bool connecting)
{
    return closed ? "Closed" : connecting ? "Connecting" : "Connected";
}

template<typename T>
std::string LookupString(const std::map<T, std::string>& stringMap, T index)
{
    std::string connectFailReasonStr;
    auto iter = stringMap.find(index);

    if (iter != stringMap.end())
        return iter->second;
    else
        return "Unknown";
}

std::string get_product_name(const CComPtr<IBMDSwitcher>& switcher)
{
    CComBSTR productNameString;

    // *** Print the product name of the Switcher
    if (switcher->GetProductName(&productNameString) != S_OK)
    {
        return "N/A";
    }

    int wlen = ::SysStringLen(productNameString);
    int mblen = ::WideCharToMultiByte(CP_ACP, 0, (wchar_t*)productNameString, wlen, NULL, 0, NULL, NULL);

    std::string productName(mblen, '\0');
    mblen = ::WideCharToMultiByte(CP_ACP, 0, (wchar_t*)productNameString, wlen, &productName[0], mblen, NULL, NULL);

    return productName;
}

Atem::Atem() {}

Atem::~Atem()
{
    std::lock_guard<std::mutex> connectionLock(connectionMutex);
    DisconnectLocked();
}

void Atem::SetStatus(const std::string& message)
{
    {
        std::lock_guard<std::recursive_mutex> lock(stateMutex);
        status = message;
    }

    std::cout << message << std::endl;
}

void Atem::Connect(std::string ipAddress)
{
    LogLine("Connect") << "ipAddress=" << ipAddress
        << ", currentIpAddress=" << GetIpAddress()
        << ", state=" << StateName(IsClosed(), IsConnecting());

    std::lock_guard<std::mutex> connectionLock(connectionMutex);

    if (GetIpAddress() == ipAddress && !IsClosed()) { return; }

    DisconnectLocked();

    {
        std::lock_guard<std::recursive_mutex> lock(stateMutex);
        this->ipAddress = ipAddress;
    }

    connectionState = EConnectionState::Connecting;
    SetStatus("Connecting...");

    CComPtr<IBMDSwitcherDiscovery> switcherDiscovery;

    try
    {
        // Create an IBMDSwitcherDiscovery object to access switcher device
        HRESULT result = switcherDiscovery.CoCreateInstance(CLSID_CBMDSwitcherDiscovery, NULL, CLSCTX_ALL);
        if (result != S_OK)
        {
            LogLine("Connect") << "failed, could not create switcher discovery, result=0x" << std::hex << (unsigned long)result;
            DisconnectLocked();
            SetStatus("A Switcher Discovery instance could not be created.  The Switcher drivers may not be installed.");
            return;
        }

        // Connect to switcher with the address provided by the Atem IP parameter
        CComBSTR addressString = _com_util::ConvertStringToBSTR(ipAddress.c_str());
        result = switcherDiscovery->ConnectTo(addressString, &switcher, &failureReason);

        if (result != S_OK || failureReason > 0)
        {
            std::string connectFailReasonStr = LookupString<BMDSwitcherConnectToFailure>(kConnectFailReasonCodes, failureReason);
            LogLine("Connect") << "failed, ipAddress=" << ipAddress
                << ", reason=" << connectFailReasonStr
                << ", result=0x" << std::hex << (unsigned long)result;
            DisconnectLocked();
            SetStatus("Failed to connect to switcher at address " + ipAddress + ", reason = " + connectFailReasonStr);
            return;
        }

        {
            std::lock_guard<std::recursive_mutex> lock(stateMutex);
            productName = get_product_name(switcher);
        }

        switcherMonitor = new SwitcherMonitor(this);
        switcher->AddCallback(switcherMonitor);

        LoadInputs();
        LoadMixerEffects();
        LoadDownstreamKeys();

        // The switcher can drop out while we are still reading its state, in which case
        // there is nothing to report and the CHOP should go straight back to reconnecting.
        if (teardownPending)
        {
            LogLine("Connect") << "failed, switcher dropped out while loading, ipAddress=" << ipAddress;
            DisconnectLocked();
            return;
        }

        // Only advertise the connection once every block, keyer and callback is in place,
        // otherwise a cook could size its output from a half-loaded switcher.
        connectionState = EConnectionState::Connected;
        SetStatus("Switcher connected");
        LogLine("Connect") << "succeeded, ipAddress=" << ipAddress
            << ", productName=" << GetProductName()
            << ", mixerEffectCount=" << GetMixerEffectCount()
            << ", downstreamKeyCount=" << GetDownstreamKeyCount()
            << ", inputCount=" << GetInputCount();
    }
    catch (const std::exception& e)
    {
        LogLine("Connect") << "failed, ipAddress=" << ipAddress << ", exception=" << e.what();
        DisconnectLocked();
        SetStatus(std::string("Failed to connect to switcher: ") + e.what());
    }
}

void Atem::OnDisconnect()
{
    LogLine("OnDisconnect") << "ipAddress=" << GetIpAddress()
        << ", state=" << StateName(IsClosed(), IsConnecting());

    connectionState = EConnectionState::Closed;
    teardownPending = true;
    SetStatus("Disconnected");
}

void Atem::Disconnect()
{
    LogLine("Disconnect") << "ipAddress=" << GetIpAddress()
        << ", state=" << StateName(IsClosed(), IsConnecting())
        << ", teardownPending=" << IsTeardownPending();

    // A connection attempt does its own teardown, so rather than stalling the cook thread
    // for however long that attempt takes, leave teardownPending set and come back later.
    std::unique_lock<std::mutex> connectionLock(connectionMutex, std::try_to_lock);
    if (!connectionLock.owns_lock())
    {
        LogLine("Disconnect") << "deferred, a connection attempt is in progress";
        return;
    }

    DisconnectLocked();
}

void Atem::DisconnectLocked()
{
    connectionState = EConnectionState::Closed;

    // Detach before taking the state lock: Detach() waits on callbacks that take that
    // same lock, so holding it here would deadlock.
    for (MixEffectBlockMonitor* monitor : mixerEffectMonitors) { monitor->Detach(); }
    for (DownstreamKeyMonitor* monitor : downstreamKeyMonitors) { monitor->Detach(); }
    if (switcherMonitor != nullptr) { switcherMonitor->Detach(); }

    for (MixEffectBlockMonitor* monitor : mixerEffectMonitors)
    {
        size_t mixerEffectId = size_t(monitor->GetMixerEffectId());
        if (mixerEffectId < mixerEffectBlocks.size()) { mixerEffectBlocks[mixerEffectId]->RemoveCallback(monitor); }
        monitor->Release();
    }
    mixerEffectMonitors.clear();

    for (DownstreamKeyMonitor* monitor : downstreamKeyMonitors)
    {
        size_t downstreamKeyId = size_t(monitor->GetDownstreamKeyId());
        if (downstreamKeyId < downstreamKeys.size()) { downstreamKeys[downstreamKeyId]->RemoveCallback(monitor); }
        monitor->Release();
    }
    downstreamKeyMonitors.clear();

    if (switcherMonitor != nullptr)
    {
        if (switcher != nullptr) { switcher->RemoveCallback(switcherMonitor); }
        switcherMonitor->Release();
        switcherMonitor = nullptr;
    }

    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    mixerEffectBlocks.clear();
    mixerEffectProgramIds.clear();
    mixerEffectPreviewIds.clear();
    mixerEffectTransitionPositions.clear();
    mixerEffectInTransition.clear();
    mixerEffectFaderDirections.clear();
    mixerEffectFaderAtFarEnd.clear();

    downstreamKeys.clear();
    downstreamKeysOnAir.clear();
    downstreamKeyRates.clear();

    inputs.clear();
    switcher.Release();

    teardownPending = false;
}

void Atem::LoadDownstreamKeys()
{
    if (switcher == nullptr) { return; }

    CComPtr<IBMDSwitcherDownstreamKeyIterator> downstreamKeyIterator;
    if (switcher->CreateIterator(IID_IBMDSwitcherDownstreamKeyIterator, (void**)&downstreamKeyIterator) != S_OK) { return; }

    // Load Keys
    std::vector<CComPtr<IBMDSwitcherDownstreamKey>> keys;
    CComPtr<IBMDSwitcherDownstreamKey> downstreamKey;
    while (downstreamKeyIterator->Next(&downstreamKey) == S_OK)
    {
        keys.push_back(std::move(downstreamKey));
    }

    // Load Key Settings
    size_t downstreamKeyCount = keys.size();
    std::vector<BOOL> onAir(downstreamKeyCount, 0);
    std::vector<unsigned int> rates(downstreamKeyCount, 0);

    for (size_t downstreamKeyId = 0; downstreamKeyId < downstreamKeyCount; ++downstreamKeyId)
    {
        keys[downstreamKeyId]->GetOnAir(&onAir[downstreamKeyId]);
        keys[downstreamKeyId]->GetRate(&rates[downstreamKeyId]);
    }

    {
        std::lock_guard<std::recursive_mutex> lock(stateMutex);
        downstreamKeys = std::move(keys);
        downstreamKeysOnAir = std::move(onAir);
        downstreamKeyRates = std::move(rates);
    }

    for (size_t downstreamKeyId = 0; downstreamKeyId < downstreamKeyCount; ++downstreamKeyId)
    {
        DownstreamKeyMonitor* monitor = new DownstreamKeyMonitor(this, int(downstreamKeyId));
        downstreamKeyMonitors.push_back(monitor);
        downstreamKeys[downstreamKeyId]->AddCallback(monitor);
    }
}

void Atem::LoadInputs()
{
    if (switcher == nullptr) { return; }

    CComPtr<IBMDSwitcherInputIterator> switcherInputIterator;
    if (switcher->CreateIterator(IID_IBMDSwitcherInputIterator, (void**)&switcherInputIterator) != S_OK) { return; }

    std::vector<CComPtr<IBMDSwitcherInput>> loadedInputs;
    CComPtr<IBMDSwitcherInput> switcherInput;
    while (switcherInputIterator->Next(&switcherInput) == S_OK)
    {
        loadedInputs.push_back(std::move(switcherInput));
    }

    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    inputs = std::move(loadedInputs);
}

void Atem::LoadMixerEffects()
{
    if (switcher == nullptr) { return; }

    CComPtr<IBMDSwitcherMixEffectBlockIterator> mixerEffectBlockIterator;
    if (switcher->CreateIterator(IID_IBMDSwitcherMixEffectBlockIterator, (void**)&mixerEffectBlockIterator) != S_OK) { return; }

    std::vector<CComPtr<IBMDSwitcherMixEffectBlock>> blocks;
    CComPtr<IBMDSwitcherMixEffectBlock> mixEffectBlock;
    while (mixerEffectBlockIterator->Next(&mixEffectBlock) == S_OK)
    {
        blocks.push_back(std::move(mixEffectBlock));
    }

    size_t mixerEffectCount = blocks.size();
    std::vector<BMDSwitcherInputId> programIds(mixerEffectCount, 0);
    std::vector<BMDSwitcherInputId> previewIds(mixerEffectCount, 0);
    std::vector<double> transitionPositions(mixerEffectCount, 0.0);
    std::vector<BOOL> inTransition(mixerEffectCount, 0);
    std::vector<int> faderDirections(mixerEffectCount, 0);
    std::vector<BOOL> faderAtFarEnd(mixerEffectCount, 0);

    for (size_t mixerEffectId = 0; mixerEffectId < mixerEffectCount; ++mixerEffectId)
    {
        blocks[mixerEffectId]->GetProgramInput(&programIds[mixerEffectId]);
        blocks[mixerEffectId]->GetPreviewInput(&previewIds[mixerEffectId]);
        blocks[mixerEffectId]->GetTransitionPosition(&transitionPositions[mixerEffectId]);
        blocks[mixerEffectId]->GetInTransition(&inTransition[mixerEffectId]);
    }

    {
        std::lock_guard<std::recursive_mutex> lock(stateMutex);
        mixerEffectBlocks = std::move(blocks);
        mixerEffectProgramIds = std::move(programIds);
        mixerEffectPreviewIds = std::move(previewIds);
        mixerEffectTransitionPositions = std::move(transitionPositions);
        mixerEffectInTransition = std::move(inTransition);

        // Nothing on the switcher says which end a notional T-bar is resting at, so a
        // fresh connection assumes the bottom.
        mixerEffectFaderDirections = std::move(faderDirections);
        mixerEffectFaderAtFarEnd = std::move(faderAtFarEnd);
    }

    // Registering the callbacks last means the state above is already in place by the
    // time the first notification can arrive.
    for (size_t mixerEffectId = 0; mixerEffectId < mixerEffectCount; ++mixerEffectId)
    {
        MixEffectBlockMonitor* monitor = new MixEffectBlockMonitor(this, int(mixerEffectId));
        mixerEffectMonitors.push_back(monitor);
        mixerEffectBlocks[mixerEffectId]->AddCallback(monitor);
    }
}

void Atem::GetSnapshot(AtemSnapshot& snapshot) const
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    snapshot.mixerEffectCount = int((std::min)(mixerEffectBlocks.size(), size_t(AtemSnapshot::MAX_MIXER_EFFECTS)));
    snapshot.downstreamKeyCount = int((std::min)(downstreamKeys.size(), size_t(AtemSnapshot::MAX_DOWN_STREAM_KEYS)));

    for (int mixerEffectId = 0; mixerEffectId < snapshot.mixerEffectCount; ++mixerEffectId)
    {
        snapshot.programIds[mixerEffectId] = int(mixerEffectProgramIds[mixerEffectId]);
        snapshot.previewIds[mixerEffectId] = int(mixerEffectPreviewIds[mixerEffectId]);
        snapshot.faderPositions[mixerEffectId] = mixerEffectTransitionPositions[mixerEffectId];
        snapshot.inTransition[mixerEffectId] = mixerEffectInTransition[mixerEffectId] ? 1 : 0;

        int direction = mixerEffectFaderDirections[mixerEffectId];
        double position = mixerEffectTransitionPositions[mixerEffectId];

        snapshot.faderDirections[mixerEffectId] = direction;
        snapshot.tBarPositions[mixerEffectId] = direction ? 1.0 - position : position;
    }

    for (int downstreamKeyId = 0; downstreamKeyId < snapshot.downstreamKeyCount; ++downstreamKeyId)
    {
        snapshot.downstreamKeysOnAir[downstreamKeyId] = downstreamKeysOnAir[downstreamKeyId] ? 1 : 0;
    }
}

size_t Atem::GetDownstreamKeyCount() const
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    return downstreamKeys.size();
}

size_t Atem::GetInputCount() const
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    return inputs.size();
}

size_t Atem::GetMixerEffectCount() const
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    return mixerEffectBlocks.size();
}

std::string Atem::GetIpAddress() const
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    return ipAddress;
}

std::string Atem::GetProductName() const
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    return productName;
}

std::string Atem::GetStatusMessage() const
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    return status;
}

double Atem::GetMixerEffectFaderPosition(uint8_t mixerEffectId) const
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    return mixerEffectId < mixerEffectTransitionPositions.size() ? mixerEffectTransitionPositions[mixerEffectId] : 0.0;
}

BOOL Atem::GetMixerEffectInTransition(uint8_t mixerEffectId) const
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    return mixerEffectId < mixerEffectInTransition.size() ? mixerEffectInTransition[mixerEffectId] : FALSE;
}

int Atem::GetMixerEffectFaderDirection(uint8_t mixerEffectId) const
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    return mixerEffectId < mixerEffectFaderDirections.size() ? mixerEffectFaderDirections[mixerEffectId] : 0;
}

BMDSwitcherInputId Atem::GetMixerEffectPreviewId(uint8_t mixerEffectId) const
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    return mixerEffectId < mixerEffectPreviewIds.size() ? mixerEffectPreviewIds[mixerEffectId] : 0;
}

BMDSwitcherInputId Atem::GetMixerEffectProgramId(uint8_t mixerEffectId) const
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    return mixerEffectId < mixerEffectProgramIds.size() ? mixerEffectProgramIds[mixerEffectId] : 0;
}

void Atem::UpdateFaderDirection(int mixerEffectId, double position)
{
    // A transition completes when the position reaches 1.0, at which point the switcher
    // swaps program and preview and resets the position to 0. A real T-bar cannot travel
    // back to where it started, so from then on it runs the other way - which is what
    // keeps a UI fader from diving to the far end every time a transition lands.
    //
    // The latch means one completed transition flips the direction exactly once, however
    // many times the switcher reports the far end. Only the reported position drives this;
    // see SetMixerEffectFaderPosition for why the commanded value must not.
    bool atFarEnd = position >= kFaderFarEnd;

    if (atFarEnd && !mixerEffectFaderAtFarEnd[mixerEffectId])
    {
        mixerEffectFaderDirections[mixerEffectId] = mixerEffectFaderDirections[mixerEffectId] ? 0 : 1;
    }

    mixerEffectFaderAtFarEnd[mixerEffectId] = atFarEnd;
}

void Atem::SetMixerEffectFaderPosition(uint8_t mixerEffectId, double position)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    if (mixerEffectId >= mixerEffectBlocks.size()) { return; }
    if (std::fabs(position - mixerEffectTransitionPositions[mixerEffectId]) < kFaderEpsilon) { return; }

    mixerEffectBlocks[mixerEffectId]->SetTransitionPosition(position);

    // Deliberately no UpdateFaderDirection() here. The direction is driven purely by the
    // position the switcher reports, so a transition taken from this plugin and one taken
    // from a hardware panel flip it identically. Flipping on the commanded value as well
    // used to race with that: stateMutex is recursive, so the SDK can deliver the position
    // notification on this thread inside the SetTransitionPosition() call above, and the
    // nested handler would flip and then clear the latch before this frame got to run -
    // producing a second flip that cancelled the first.
}

void Atem::SetMixerEffectTBarPosition(uint8_t mixerEffectId, double tBarPosition)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    if (mixerEffectId >= mixerEffectFaderDirections.size()) { return; }

    double position = mixerEffectFaderDirections[mixerEffectId] ? 1.0 - tBarPosition : tBarPosition;
    SetMixerEffectFaderPosition(mixerEffectId, position);
}

void Atem::SetMixerEffectPreviewInput(uint8_t mixerEffectId, uint16_t sourceId)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    LogLine("SetMixerEffectPreviewInput") << "mixerEffectId=" << int(mixerEffectId)
        << ", sourceId=" << sourceId
        << ", currentPreviewId=" << GetMixerEffectPreviewId(mixerEffectId)
        << ", mixerEffectCount=" << mixerEffectBlocks.size();

    if (mixerEffectId >= mixerEffectBlocks.size()) { return; }
    if (sourceId == mixerEffectPreviewIds[mixerEffectId]) { return; }

    mixerEffectBlocks[mixerEffectId]->SetPreviewInput(sourceId);
}

void Atem::SetMixerEffectProgramInput(uint8_t mixerEffectId, uint16_t sourceId)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    LogLine("SetMixerEffectProgramInput") << "mixerEffectId=" << int(mixerEffectId)
        << ", sourceId=" << sourceId
        << ", currentProgramId=" << GetMixerEffectProgramId(mixerEffectId)
        << ", mixerEffectCount=" << mixerEffectBlocks.size();

    if (mixerEffectId >= mixerEffectBlocks.size()) { return; }
    if (sourceId == mixerEffectProgramIds[mixerEffectId]) { return; }

    mixerEffectBlocks[mixerEffectId]->SetProgramInput(sourceId);
}

void Atem::SwitchMixerEffectProgramToPreview(uint8_t mixerEffectId)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    LogLine("SwitchMixerEffectProgramToPreview") << "mixerEffectId=" << int(mixerEffectId)
        << ", programId=" << GetMixerEffectProgramId(mixerEffectId)
        << ", previewId=" << GetMixerEffectPreviewId(mixerEffectId)
        << ", mixerEffectCount=" << mixerEffectBlocks.size();

    if (mixerEffectId >= mixerEffectBlocks.size()) { return; }

    BMDSwitcherInputId programId = mixerEffectProgramIds[mixerEffectId];
    BMDSwitcherInputId previewId = mixerEffectPreviewIds[mixerEffectId];

    mixerEffectBlocks[mixerEffectId]->SetProgramInput(previewId);
    mixerEffectBlocks[mixerEffectId]->SetPreviewInput(programId);
}

void Atem::PerformMixerEffectAutoTransition(uint8_t mixerEffectId)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    if (mixerEffectId >= mixerEffectBlocks.size()) { return; }

    // No need to swap the cached program/preview here - the switcher reports the new
    // values through MixEffectBlockMonitor once the transition actually happens.
    mixerEffectBlocks[mixerEffectId]->PerformAutoTransition();
}

void Atem::PerformMixerEffectCut(uint8_t mixerEffectId)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    if (mixerEffectId >= mixerEffectBlocks.size()) { return; }

    mixerEffectBlocks[mixerEffectId]->PerformCut();
}

BOOL Atem::GetDownstreamKeyOnAir(uint8_t downstreamKeyId) const
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    return downstreamKeyId < downstreamKeysOnAir.size() ? downstreamKeysOnAir[downstreamKeyId] : FALSE;
}

unsigned int Atem::GetDownstreamKeyRate(uint8_t downstreamKeyId) const
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    return downstreamKeyId < downstreamKeyRates.size() ? downstreamKeyRates[downstreamKeyId] : 0;
}

void Atem::SetDownstreamKeyRate(uint8_t downstreamKeyId, int rate)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    if (downstreamKeyId >= downstreamKeys.size() || rate < 0) { return; }
    if ((unsigned int)rate == downstreamKeyRates[downstreamKeyId]) { return; }

    downstreamKeys[downstreamKeyId]->SetRate(rate);
}

void Atem::PerformDownstreamKeyAutoTransition(uint8_t downstreamKeyId)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    if (downstreamKeyId >= downstreamKeys.size()) { return; }

    downstreamKeys[downstreamKeyId]->PerformAutoTransition();
}

void Atem::ToggleDownstreamKey(uint8_t downstreamKeyId) // perform a downstream key cut
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    if (downstreamKeyId >= downstreamKeys.size()) { return; }

    downstreamKeys[downstreamKeyId]->SetOnAir(!downstreamKeysOnAir[downstreamKeyId]);
}

void Atem::OnMixerEffectProgramInputChanged(int mixerEffectId)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    if (mixerEffectId < 0 || size_t(mixerEffectId) >= mixerEffectBlocks.size())
    {
        LogLine("OnMixerEffectProgramInputChanged") << "ignored, mixerEffectId=" << mixerEffectId
            << ", mixerEffectCount=" << mixerEffectBlocks.size();
        return;
    }

    BMDSwitcherInputId previousId = mixerEffectProgramIds[mixerEffectId];
    mixerEffectBlocks[mixerEffectId]->GetProgramInput(&mixerEffectProgramIds[mixerEffectId]);

    LogLine("OnMixerEffectProgramInputChanged") << "mixerEffectId=" << mixerEffectId
        << ", programId=" << mixerEffectProgramIds[mixerEffectId]
        << ", previousId=" << previousId;
}

void Atem::OnMixerEffectPreviewInputChanged(int mixerEffectId)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    if (mixerEffectId < 0 || size_t(mixerEffectId) >= mixerEffectBlocks.size())
    {
        LogLine("OnMixerEffectPreviewInputChanged") << "ignored, mixerEffectId=" << mixerEffectId
            << ", mixerEffectCount=" << mixerEffectBlocks.size();
        return;
    }

    BMDSwitcherInputId previousId = mixerEffectPreviewIds[mixerEffectId];
    mixerEffectBlocks[mixerEffectId]->GetPreviewInput(&mixerEffectPreviewIds[mixerEffectId]);

    LogLine("OnMixerEffectPreviewInputChanged") << "mixerEffectId=" << mixerEffectId
        << ", previewId=" << mixerEffectPreviewIds[mixerEffectId]
        << ", previousId=" << previousId;
}

void Atem::OnMixerEffectTransitionPositionChanged(int mixerEffectId)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    if (mixerEffectId < 0 || size_t(mixerEffectId) >= mixerEffectBlocks.size())
    {
        LogLine("OnMixerEffectTransitionPositionChanged") << "ignored, mixerEffectId=" << mixerEffectId
            << ", mixerEffectCount=" << mixerEffectBlocks.size();
        return;
    }

    double previousPosition = mixerEffectTransitionPositions[mixerEffectId];
    mixerEffectBlocks[mixerEffectId]->GetTransitionPosition(&mixerEffectTransitionPositions[mixerEffectId]);

    // Catches a transition driven to completion by a hardware panel or another client.
    UpdateFaderDirection(mixerEffectId, mixerEffectTransitionPositions[mixerEffectId]);

    LogLine("OnMixerEffectTransitionPositionChanged") << "mixerEffectId=" << mixerEffectId
        << ", position=" << mixerEffectTransitionPositions[mixerEffectId]
        << ", previousPosition=" << previousPosition
        << ", faderDirection=" << mixerEffectFaderDirections[mixerEffectId];
}

void Atem::OnMixerEffectInTransitionChanged(int mixerEffectId)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    if (mixerEffectId < 0 || size_t(mixerEffectId) >= mixerEffectBlocks.size()) { return; }

    mixerEffectBlocks[mixerEffectId]->GetInTransition(&mixerEffectInTransition[mixerEffectId]);
    mixerEffectBlocks[mixerEffectId]->GetTransitionPosition(&mixerEffectTransitionPositions[mixerEffectId]);

    UpdateFaderDirection(mixerEffectId, mixerEffectTransitionPositions[mixerEffectId]);
}

void Atem::OnDownstreamKeyOnAirChanged(int downstreamKeyId)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    if (downstreamKeyId < 0 || size_t(downstreamKeyId) >= downstreamKeys.size()) { return; }

    downstreamKeys[downstreamKeyId]->GetOnAir(&downstreamKeysOnAir[downstreamKeyId]);
}

void Atem::OnDownstreamKeyRateChanged(int downstreamKeyId)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);

    if (downstreamKeyId < 0 || size_t(downstreamKeyId) >= downstreamKeys.size()) { return; }

    downstreamKeys[downstreamKeyId]->GetRate(&downstreamKeyRates[downstreamKeyId]);
}