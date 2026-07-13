#include "Atem.h"

#include "SwitcherMonitor.h"
#include <map>

static const std::map<BMDSwitcherConnectToFailure, std::string> kConnectFailReasonCodes =
{
    { bmdSwitcherConnectToFailureNoResponse,			"No response" },
    { bmdSwitcherConnectToFailureIncompatibleFirmware,	"Incompatible firmware" },
    { bmdSwitcherConnectToFailureCorruptData,			"Corrupt data" },
    { bmdSwitcherConnectToFailureStateSync,				"State synchronisation failed" },
    { bmdSwitcherConnectToFailureStateSyncTimedOut,		"State synchronisation timed-out" },
};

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

Atem::~Atem() { OnDisconnect(); }

void Atem::Connect(std::string ipAddress)
{
    if (this->ipAddress == ipAddress && 
        (connectionState == EConnectionState::Connected || connectionState == EConnectionState::Connecting)) { return; }

    this->ipAddress = ipAddress;

    connectionState = EConnectionState::Closed;
    switcherMonitor = new SwitcherMonitor(this);
  
    inputs.clear();
    mixerEffectBlocks.clear();
    downstreamKeys.clear();

    //IBMDSwitcherDiscovery* switcherDiscovery = nullptr;
    CComPtr<IBMDSwitcherDiscovery> switcherDiscovery;
    status = "Connecting...";

    try
    {
        //HRESULT result = CoCreateInstance(CLSID_CBMDSwitcherDiscovery, nullptr, CLSCTX_ALL, IID_IBMDSwitcherDiscovery, (void**)&switcherDiscovery);
        // Create an IBMDSwitcherDiscovery object to access switcher device
        HRESULT result = switcherDiscovery.CoCreateInstance(CLSID_CBMDSwitcherDiscovery, NULL, CLSCTX_ALL);
        if (result != S_OK)
        {
            status = "A Switcher Discovery instance could not be created.  The Switcher drivers may not be installed.";
            std::cerr << status << std::endl;
        }
        else
        {
            //CComBSTR addressString = _com_util::ConvertStringToBSTR(ipAddress.c_str());
            //result = switcherDiscovery->ConnectTo(addressString, &switcher, &failure);
            // Connect to switcher with address provided by argv
            CComBSTR addressString = _com_util::ConvertStringToBSTR(ipAddress.c_str());
            result = switcherDiscovery->ConnectTo(addressString, &switcher, &failureReason);

            if (result == S_OK && failureReason <= 0)
            {
                //BSTR temp;
                //switcher->GetProductName(&temp);
                //std::wstring wProductName = temp;
                //productName = std::string(wProductName.begin(), wProductName.end());
                productName = get_product_name(switcher);

                status = "Switcher connected";
                std::cout << status << std::endl;
                switcher->AddCallback(switcherMonitor);
                connectionState = EConnectionState::Connected;
  
                LoadInputs();
                LoadMixerEffects();
                LoadDownstreamKeys();
            }
            else
            {
                //std::cout << failure << std::endl;
                std::string connectFailReasonStr = LookupString<BMDSwitcherConnectToFailure>(kConnectFailReasonCodes, failureReason);
                status = "Failed to connect to switcher at address " + ipAddress + ", reason = " + connectFailReasonStr.c_str();
                std::cout << status << std::endl;
            }
        }
    }
    catch (std::exception e)
    {
        std::cout << e.what() << std::endl;
    }
    
    if (switcherDiscovery != nullptr) { switcherDiscovery.Release(); }
    switcher = nullptr;
}

void Atem::OnDisconnect()
{
    connectionState = EConnectionState::Closed;
    status = "Disconnected";
    std::cout << status << std::endl;

    mixerEffectBlocks.clear();
    mixerEffectProgramIds.clear();
    mixerEffectPreviewIds.clear();
    mixerEffectTransitionPositions.clear();
    
    downstreamKeys.clear();
    downstreamKeysOnAir.clear();
}

void Atem::LoadDownstreamKeys()
{
    downstreamKeys.clear();
    downstreamKeysOnAir.clear();

    if (switcher == nullptr) { return; }

    CComPtr<IBMDSwitcherDownstreamKeyIterator> downstreamKeyIterator;
    if (switcher->CreateIterator(IID_IBMDSwitcherDownstreamKeyIterator, (void**)&downstreamKeyIterator) == S_OK)
    {
        // Load Key
        CComPtr<IBMDSwitcherDownstreamKey> downstreamKey;
        while (downstreamKeyIterator->Next(&downstreamKey) == S_OK)
        {
            downstreamKeys.push_back(std::move(downstreamKey));
        }
    
        // Load Key Settings
        size_t downstreamKeyCount = downstreamKeys.size();
        downstreamKeysOnAir.assign(downstreamKeyCount, 0);
        downstreamKeyRates.assign(downstreamKeyCount, 0);
    
        for (size_t downstreamKeyId = 0; downstreamKeyId < downstreamKeyCount; ++downstreamKeyId)
        {
            downstreamKeys[downstreamKeyId]->GetOnAir(&downstreamKeysOnAir[downstreamKeyId]);
            downstreamKeys[downstreamKeyId]->GetRate(&downstreamKeyRates[downstreamKeyId]);
        }
    }
}

void Atem::LoadInputs()
{
    inputs.clear();

    if (switcher == nullptr) { return; }

    CComPtr<IBMDSwitcherInputIterator> switcherInputIterator;
    if (switcher->CreateIterator(IID_IBMDSwitcherInputIterator, (void**)&switcherInputIterator) == S_OK)
    {
        CComPtr<IBMDSwitcherInput> switcherInput;
        while (switcherInputIterator->Next(&switcherInput) == S_OK)
        {
            inputs.push_back(std::move(switcherInput));
        }
    }
}

void Atem::LoadMixerEffects()
{
    mixerEffectBlocks.clear();
    mixerEffectProgramIds.clear();
    mixerEffectPreviewIds.clear();
    mixerEffectTransitionPositions.clear();

    if (switcher == nullptr) { return; }

    CComPtr<IBMDSwitcherMixEffectBlockIterator> mixerEffectBlockIterator;
    if (switcher->CreateIterator(IID_IBMDSwitcherMixEffectBlockIterator, (void**)&mixerEffectBlockIterator) == S_OK)
    {
        CComPtr<IBMDSwitcherMixEffectBlock> mixEffectBlock;
        while (mixerEffectBlockIterator->Next(&mixEffectBlock) == S_OK)
        {
            mixerEffectBlocks.push_back(std::move(mixEffectBlock));
        }

        size_t mixerEffectCount = mixerEffectBlocks.size();
        mixerEffectProgramIds.assign(mixerEffectCount, 0);
        mixerEffectPreviewIds.assign(mixerEffectCount, 0);
        mixerEffectTransitionPositions.assign(mixerEffectCount, 0);
    
        for (size_t mixerEffectId = 0; mixerEffectId < mixerEffectCount; ++mixerEffectId)
        {
            mixerEffectBlocks[mixerEffectId]->GetProgramInput(&mixerEffectProgramIds[mixerEffectId]);
            mixerEffectBlocks[mixerEffectId]->GetPreviewInput(&mixerEffectPreviewIds[mixerEffectId]);
            mixerEffectBlocks[mixerEffectId]->GetTransitionPosition(&mixerEffectTransitionPositions[mixerEffectId]);
        }
    }
}

void Atem::SetMixerEffectFaderPosition(uint8_t mixerEffectId, double position)
{
    if (mixerEffectId >= 0 && mixerEffectId < mixerEffectBlocks.size())
    {
        if (position == mixerEffectTransitionPositions[mixerEffectId]) { return; }
    
        mixerEffectTransitionPositions[mixerEffectId] = position;
        mixerEffectBlocks[mixerEffectId]->SetTransitionPosition(position); 
    }
}

void Atem::SetMixerEffectPreviewInput(uint8_t mixerEffectId, uint16_t sourceId)
{
    if (mixerEffectId >= 0 && mixerEffectId < mixerEffectBlocks.size() && sourceId != mixerEffectPreviewIds[mixerEffectId])
    {
        mixerEffectBlocks[mixerEffectId]->SetPreviewInput(sourceId);
        mixerEffectPreviewIds[mixerEffectId] = sourceId;
    }
}

void Atem::SetMixerEffectProgramInput(uint8_t mixerEffectId, uint16_t sourceId)
{
    if (mixerEffectId >= 0 && mixerEffectId < mixerEffectBlocks.size() && sourceId != mixerEffectProgramIds[mixerEffectId])
    {
        mixerEffectBlocks[mixerEffectId]->SetProgramInput(sourceId);
        mixerEffectProgramIds[mixerEffectId] = sourceId;
    }
}

void Atem::SwitchMixerEffectProgramToPreview(uint8_t mixerEffectId)
{
    // Get current program and preview into opposite cache
    mixerEffectBlocks[mixerEffectId]->GetProgramInput(&mixerEffectPreviewIds[mixerEffectId]);
    mixerEffectBlocks[mixerEffectId]->GetPreviewInput(&mixerEffectProgramIds[mixerEffectId]);

    // Set new program and preview
    mixerEffectBlocks[mixerEffectId]->SetProgramInput(mixerEffectProgramIds[mixerEffectId]);
    mixerEffectBlocks[mixerEffectId]->SetPreviewInput(mixerEffectPreviewIds[mixerEffectId]);
}

void Atem::PerformMixerEffectAutoTransition(uint8_t mixerEffectId)
{
    if (mixerEffectId >= 0 && mixerEffectId < mixerEffectBlocks.size())
    {
        mixerEffectBlocks[mixerEffectId]->PerformAutoTransition();

        // Switch program and preview cache
        mixerEffectBlocks[mixerEffectId]->GetProgramInput(&mixerEffectPreviewIds[mixerEffectId]);
        mixerEffectBlocks[mixerEffectId]->GetPreviewInput(&mixerEffectProgramIds[mixerEffectId]);
    }
}

void Atem::PerformMixerEffectCut(uint8_t mixerEffectId)
{
    if (mixerEffectId >= 0 && mixerEffectId < mixerEffectBlocks.size())
    {
        mixerEffectBlocks[mixerEffectId]->PerformCut();

        mixerEffectBlocks[mixerEffectId]->GetProgramInput(&mixerEffectProgramIds[mixerEffectId]);
        mixerEffectBlocks[mixerEffectId]->GetPreviewInput(&mixerEffectPreviewIds[mixerEffectId]);
    }
}

void Atem::PerformDownstreamKeyAutoTransition(uint8_t downstreamKeyId) // not quite working yet
{
    if (downstreamKeyId >= 0 && downstreamKeyId < downstreamKeys.size())
    {
        downstreamKeys[downstreamKeyId]->SetRate(downstreamKeyRates[downstreamKeyId]);
        downstreamKeys[downstreamKeyId]->PerformAutoTransition();

        BOOL on;
        downstreamKeys[downstreamKeyId]->GetOnAir(&on);
        downstreamKeysOnAir[downstreamKeyId] = !on;
    }
}

void Atem::ToggleDownstreamKey(uint8_t downstreamKeyId) // perform a downstream key cut
{
    if (downstreamKeyId >= 0 && downstreamKeyId < downstreamKeys.size())
    {
        BOOL on;
        downstreamKeys[downstreamKeyId]->GetOnAir(&on);
        downstreamKeys[downstreamKeyId]->SetOnAir(!on);
        downstreamKeysOnAir[downstreamKeyId] = !on;
    }
}