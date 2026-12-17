#include <AtemChop.h>

#include <algorithm>

AtemCHOP::AtemCHOP(const OP_NodeInfo* info)
{
    if (atem == nullptr)
    {
        atem = new Atem();
    }
}

AtemCHOP::~AtemCHOP()
{
    // Let any connection attempt finish first, otherwise it would keep working on an
    // Atem instance that is about to go away.
    if (futureObj.valid()) { futureObj.wait(); }

    // Deleting the Atem removes every switcher callback, so nothing can call back into
    // this node once we return.
    delete atem;
    atem = nullptr;
}

void AtemCHOP::threadedConnect(std::string ipAddress)
{
    reconnectTimer = 0;

    if (isThreadFinished)
    {
        futureObj = std::async(std::launch::async, &Atem::Connect, atem, ipAddress);
        isThreadFinished = false;
    }

    if (futureObj.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        isThreadFinished = true;
        futureObj.get();
    }
}

void AtemCHOP::getGeneralInfo(CHOP_GeneralInfo* ginfo, const OP_Inputs* inputs, void* reserved1)
{
    ginfo->cookEveryFrameIfAsked = true;
    ginfo->inputMatchIndex = 0;
    ginfo->timeslice = false;
}

bool AtemCHOP::getOutputInfo(CHOP_OutputInfo* info, const OP_Inputs* inputs, void* reserved1)
{
    // Take the switcher state once here and reuse it for the rest of the cook, so the
    // channel count, the channel names and the values can't disagree with each other.
    if (atem != nullptr && atem->IsConnected())
    {
        atem->GetSnapshot(snapshot);
    }
    else
    {
        snapshot = AtemSnapshot();
    }

    setOutputs();

    info->numChannels = int32_t(outputs.size());
    info->numSamples = outputs.empty() ? 0 : 1;

    return true;
}

void AtemCHOP::getChannelName(int32_t index, OP_String* name, const OP_Inputs* inputs, void* reserved1)
{
    if (index < 0 || size_t(index) >= outputs.size()) { return; }

    name->setString(outputs[index].c_str());
}

void AtemCHOP::EnableParameters(const OP_Inputs* inputs)
{
    for (int i = 0; i < MAX_MIXER_EFFECT_COUNT; ++i)
    {
        bool enable = i < snapshot.mixerEffectCount;
        std::string indexStr = std::to_string(i + 1);

        inputs->enablePar(std::string("Program").append(indexStr).c_str(), enable);
        inputs->enablePar(std::string("Preview").append(indexStr).c_str(), enable);
        inputs->enablePar(std::string("Fader").append(indexStr).c_str(), enable);
        inputs->enablePar(std::string("Cut").append(indexStr).c_str(), enable);
        inputs->enablePar(std::string("Auto").append(indexStr).c_str(), enable);
    }

    for (int i = 0; i < MAX_DOWN_STREAM_KEYER_COUNT; ++i)
    {
        bool enable = i < snapshot.downstreamKeyCount;
        std::string indexStr = std::to_string(i + 1);

        inputs->enablePar(std::string("Dskcut").append(indexStr).c_str(), enable);
        inputs->enablePar(std::string("Dskauto").append(indexStr).c_str(), enable);
        inputs->enablePar(std::string("Dskrate").append(indexStr).c_str(), enable);
    }
}

void AtemCHOP::execute(CHOP_Output* output, const OP_Inputs* inputs, void* reserved)
{
    if (atem == nullptr) { return; }

    // A callback thread only flags a dropped switcher; the COM objects are released here
    // on the cook thread, where no callback can be running through them.
    if (atem->IsTeardownPending() && !atem->IsConnecting()) { atem->Disconnect(); }

    // Whatever the switcher is doing when we (re)connect wins, so the parameters have to
    // be re-adopted rather than pushed.
    if (!atem->IsConnected()) { parametersInitialised = false; }

    EnableParameters(inputs);

    executeHandleParameters(inputs);
    executeHandleInputs(inputs);

    if (atem->IsClosed() && reconnectTimer++ > RECONNECT_TIMER)
    {
        std::string ipAddress = inputs->getParString("Atemip");
        if (!ipAddress.empty()) { threadedConnect(ipAddress); }
    }

    UpdateOutputs(output);
}

void AtemCHOP::UpdateOutputs(CHOP_Output* output)
{
    // Re-read the state rather than reusing the snapshot taken in getOutputInfo() so the
    // values are as fresh as possible, but keep the channel layout that was reported there.
    AtemSnapshot state;
    if (atem != nullptr) { atem->GetSnapshot(state); }

    int channelIndex = 0;

    auto writeChannel = [&](float value)
    {
        if (channelIndex < output->numChannels) { output->channels[channelIndex][0] = value; }
        ++channelIndex;
    };

    for (int mixerEffectId = 0; mixerEffectId < snapshot.mixerEffectCount; ++mixerEffectId)
    {
        bool reported = mixerEffectId < state.mixerEffectCount;

        writeChannel(reported ? float(state.programIds[mixerEffectId]) : 0.0f);
        writeChannel(reported ? float(state.previewIds[mixerEffectId]) : 0.0f);
        writeChannel(reported ? float(state.faderPositions[mixerEffectId]) : 0.0f);
        writeChannel(reported && state.inTransition[mixerEffectId] ? 1.0f : 0.0f);
        writeChannel(reported ? float(state.tBarPositions[mixerEffectId]) : 0.0f);
        writeChannel(reported ? float(state.faderDirections[mixerEffectId]) : 0.0f);
    }

    for (int downstreamKeyId = 0; downstreamKeyId < snapshot.downstreamKeyCount; ++downstreamKeyId)
    {
        bool onAir = downstreamKeyId < state.downstreamKeyCount && state.downstreamKeysOnAir[downstreamKeyId];
        writeChannel(onAir ? 1.0f : 0.0f);
    }
}

std::string AtemCHOP::connectionStateText() const
{
    if (atem == nullptr)     { return "N/A"; }
    if (atem->IsConnected())  { return "Connected"; }
    if (atem->IsConnecting()) { return "Connecting"; }
    return "Closed";
}

void AtemCHOP::buildInfoRows()
{
    infoRows.clear();

    if (atem == nullptr)
    {
        infoRows.emplace_back("Status", "No switcher instance");
        return;
    }

    infoRows.emplace_back("Product Id", atem->GetProductName());
    infoRows.emplace_back("Status", atem->GetStatusMessage());
    infoRows.emplace_back("Connection", connectionStateText());

    std::vector<ErrorLog::Entry> entries;
    atem->GetErrorEntries(entries);

    size_t errorCount = 0;
    size_t warningCount = 0;
    for (const ErrorLog::Entry& entry : entries)
    {
        if (entry.severity == ErrorLog::Severity::Error) { ++errorCount; } else { ++warningCount; }
    }

    infoRows.emplace_back("Errors", std::to_string(errorCount));
    infoRows.emplace_back("Warnings", std::to_string(warningCount));

    size_t dropped = atem->GetErrorDroppedCount();
    if (dropped > 0)
    {
        infoRows.emplace_back("Errors Dropped", std::to_string(dropped));
    }

    // Newest first, so the interesting one is at the top of the table.
    for (size_t i = entries.size(); i > 0; --i)
    {
        const ErrorLog::Entry& entry = entries[i - 1];

        std::string label = entry.severity == ErrorLog::Severity::Error ? "Error " : "Warning ";
        label.append(std::to_string(entries.size() - i + 1));

        std::string message = entry.message;
        if (entry.repeats > 1) { message.append(" (x").append(std::to_string(entry.repeats)).append(")"); }

        infoRows.emplace_back(label, message);
    }
}

bool AtemCHOP::getInfoDATSize(OP_InfoDATSize* infoSize, void* reserved1)
{
    buildInfoRows();

    infoSize->rows = int32_t(infoRows.size());
    infoSize->cols = 2;
    infoSize->byColumn = false;
    return true;
}

void AtemCHOP::getInfoDATEntries(int32_t index, int32_t nEntries, OP_InfoDATEntries* entries, void* reserved1)
{
    if (index < 0 || size_t(index) >= infoRows.size() || nEntries < 2) { return; }

    entries->values[0]->setString(infoRows[index].first.c_str());
    entries->values[1]->setString(infoRows[index].second.c_str());
}

void AtemCHOP::getErrorString(OP_String* error, void* reserved1)
{
    if (atem == nullptr) { return; }

    std::string message = atem->GetLatestError();
    if (!message.empty()) { error->setString(message.c_str()); }
}

void AtemCHOP::getWarningString(OP_String* warning, void* reserved1)
{
    if (atem == nullptr) { return; }

    std::string message = atem->GetLatestWarning();
    if (!message.empty()) { warning->setString(message.c_str()); }
}

void AtemCHOP::appendParameter(OP_NumericParameter& par, OP_ParameterManager* manager, ParameterType type)
{
    OP_ParAppendResult res = OP_ParAppendResult::InvalidSize;

    switch (type)
    {
    case IntParam:
        res = manager->appendInt(par);
        break;
    case FloatParam:
        res = manager->appendFloat(par);
        break;
    case PulseParam:
        res = manager->appendPulse(par);
        break;
    case FaderParam:
        par.minSliders[0] = 0.0;
        par.maxSliders[0] = 1.0;// 000;
        par.clampMins[0] = true;
        par.clampMaxes[0] = true;
        par.minValues[0] = 0.0;
        par.maxValues[0] = 1.0;// 000;
        res = manager->appendFloat(par);
        break;
    case ToggleParam:
        res = manager->appendToggle(par);
        break;
    }

    assert(res == OP_ParAppendResult::Success);
}

void AtemCHOP::addGeneralParameter(std::string page, std::string name, std::string label, OP_ParameterManager* manager, ParameterType type)
{
    if (type == StringParam)
    {
        OP_StringParameter par;
        par.name  = name.c_str();
        par.label = label.c_str();
        par.page  = page.c_str();
        OP_ParAppendResult res = manager->appendString(par);
        assert(res == OP_ParAppendResult::Success);
    }
    else
    {
        OP_NumericParameter par;
        par.name  = name.c_str();
        par.label = label.c_str();
        par.page  = page.c_str();
        appendParameter(par, manager, type);
    }
}


void AtemCHOP::addMixerParameter(std::string page, std::string name, std::string label, int ind, OP_ParameterManager* manager, ParameterType type, int min, int max)
{
    OP_NumericParameter pa;

    std::string indexStr = std::to_string(ind + 1);
    pa.name  = name.append(indexStr).c_str();
    pa.label = label.append(" ").append(indexStr).c_str();
    pa.page  = page.c_str();

    if (min >= 0)
    {
        pa.clampMins[0] = true;
        pa.minSliders[0] = min;
        pa.minValues[0] = min;
    }

    if (max >= 0)
    {
        pa.clampMaxes[0] = true;
        pa.maxSliders[0] = max;
        pa.maxValues[0] = max;
    }

    appendParameter(pa, manager, type);
}

void AtemCHOP::setupParameters(OP_ParameterManager* manager, void* reserved1)
{
    addGeneralParameter("General", "Atemip", "Atem IP", manager, StringParam);

    // On (the default), the Fader parameter and the tbar# channel are an absolute T-bar
    // handle position that reverses each time a transition completes, the way a hardware
    // T-bar does. Off, they are raw transition progress that always runs 0 -> 1.
    {
        OP_NumericParameter par;
        par.name = "Fadermirroring";
        par.label = "Fader Mirroring";
        par.page = "General";
        par.defaultValues[0] = 1.0;
        appendParameter(par, manager, ToggleParam);
    }

    // Errors stay in the Info DAT until they are cleared, so a failure during a show is
    // still there to read afterwards rather than being wiped by the next reconnect.
    addGeneralParameter("General", "Clearerrors", "Clear Errors", manager, PulseParam);

    for (int i = 0; i < MAX_MIXER_EFFECT_COUNT; ++i)
    {
        std::string page = std::string("ME ").append(std::to_string(i + 1));
        addMixerParameter(page, "Program", "Program", i, manager, IntParam); // , 0, int(atem->inputs.size()));
        addMixerParameter(page, "Preview", "Preview", i, manager, IntParam); // , 0, int(atem->inputs.size()));
        addMixerParameter(page, "Fader",   "Fader",   i, manager, FaderParam);
        addMixerParameter(page, "Cut",     "Cut",     i, manager, PulseParam);
        addMixerParameter(page, "Auto",    "Auto",    i, manager, PulseParam);
    }

    for (int i = 0; i < MAX_DOWN_STREAM_KEYER_COUNT; ++i)
    {
        addMixerParameter("DSK", "Dskcut",  "Cut",       i, manager, PulseParam);
        addMixerParameter("DSK", "Dskauto", "Auto",      i, manager, PulseParam);
        addMixerParameter("DSK", "Dskrate", "Auto Rate", i, manager, IntParam);
    }
}

void AtemCHOP::setOutputs()
{
    outputs.clear();

    for (int i = 0; i < snapshot.mixerEffectCount; ++i)
    {
        std::string indexStr = std::to_string(i + 1);
        outputs.push_back(std::string("prgi").append(indexStr)); // program input id
        outputs.push_back(std::string("prvi").append(indexStr)); // preview input id
        outputs.push_back(std::string("fadr").append(indexStr)); // raw transition progress, 0.0-1.0
        outputs.push_back(std::string("intr").append(indexStr)); // 1 while a transition is running
        outputs.push_back(std::string("tbar").append(indexStr)); // absolute T-bar handle position
        outputs.push_back(std::string("fdir").append(indexStr)); // 0 = T-bar travels up next, 1 = down
    }

    for (int i = 0; i < snapshot.downstreamKeyCount; ++i)
    {
        std::string indexStr = std::to_string(i + 1);
        outputs.push_back(std::string("dsks").append(indexStr)); // downstream keyer on air
    }
}

bool AtemCHOP::isNamedParameter(std::string parameterName, std::string correctName, int& index)
{
    index = -1;

    if (parameterName.rfind(correctName, 0) != 0) { return false; }

    std::string suffix = parameterName.substr(correctName.length());
    if (suffix.empty()) { return false; }

    for (char c : suffix)
    {
        if (!isdigit((unsigned char)c)) { return false; }
    }

    index = std::stoi(suffix);
    return true;
}

void AtemCHOP::pulsePressed(const char* name, void* reserved1)
{
    if (atem == nullptr) { return; }

    std::string parameterName = std::string(name);
    int effectIndex = -1;

    if (parameterName == "Clearerrors") { atem->ClearErrors(); return; }

    if      (isNamedParameter(parameterName, "Cut", effectIndex))     { atem->PerformMixerEffectCut(effectIndex-1); }
    else if (isNamedParameter(parameterName, "Auto", effectIndex))    { atem->PerformMixerEffectAutoTransition(effectIndex-1); }
    else if (isNamedParameter(parameterName, "Dskauto", effectIndex)) { atem->PerformDownstreamKeyAutoTransition(effectIndex-1); }
    else if (isNamedParameter(parameterName, "Dskcut", effectIndex))  { atem->ToggleDownstreamKey(effectIndex-1); }
}

void AtemCHOP::executeHandleParameters(const OP_Inputs* inputs)
{
    std::string ipAddress = inputs->getParString("Atemip");

    // Connect straight away when the address changes; periodic retries are left to the
    // reconnect timer in execute().
    if (!ipAddress.empty() && atem->GetIpAddress() != ipAddress)
    {
        threadedConnect(ipAddress);
    }

    bool faderMirroring = inputs->getParInt("Fadermirroring") != 0;

    int mixerEffectCount = (std::min)(snapshot.mixerEffectCount, MAX_MIXER_EFFECT_COUNT);
    int downstreamKeyCount = (std::min)(snapshot.downstreamKeyCount, MAX_DOWN_STREAM_KEYER_COUNT);

    for (int i = 0; i < mixerEffectCount; ++i)
    {
        std::string indexStr = std::to_string(i + 1);

        int programId = inputs->getParInt(std::string("Program").append(indexStr).c_str());
        int previewId = inputs->getParInt(std::string("Preview").append(indexStr).c_str());
        double faderPosition = inputs->getParDouble(std::string("Fader").append(indexStr).c_str());

        // Only send a parameter that the user actually moved. Comparing against the
        // switcher state instead would fight any change made from a panel or another
        // application, since the CHOP would keep pushing its own value straight back.
        if (parametersInitialised)
        {
            if (programId != lastProgramPar[i])         { atem->SetMixerEffectProgramInput(i, uint16_t(programId)); }
            if (previewId != lastPreviewPar[i])         { atem->SetMixerEffectPreviewInput(i, uint16_t(previewId)); }

            if (faderPosition != lastFaderPar[i])
            {
                if (faderMirroring) { atem->SetMixerEffectTBarPosition(i, faderPosition); }
                else                { atem->SetMixerEffectFaderPosition(i, faderPosition); }
            }
        }

        lastProgramPar[i] = programId;
        lastPreviewPar[i] = previewId;
        lastFaderPar[i] = faderPosition;
    }

    for (int i = 0; i < downstreamKeyCount; ++i)
    {
        int downstreamKeyRate = inputs->getParInt(std::string("Dskrate").append(std::to_string(i + 1)).c_str());

        if (parametersInitialised && downstreamKeyRate != lastDownstreamKeyRatePar[i])
        {
            atem->SetDownstreamKeyRate(i, downstreamKeyRate);
        }

        lastDownstreamKeyRatePar[i] = downstreamKeyRate;
    }

    if (atem->IsConnected()) { parametersInitialised = true; }
}

void AtemCHOP::executeHandleInputs(const OP_Inputs* inputs) //these remaining functions are to be replaced with params
{
    for (int i = 0; i < inputs->getNumInputs(); i++)
    {
        const OP_CHOPInput* cinput = inputs->getInputCHOP(i);
        for (int j = 0; j < cinput->numChannels; j++)
        {
            std::string cname = cinput->getChannelName(j);

            if (!strncmp(cname.c_str(), "caus", 4))
            {
                int index = stoi(cname.substr(4, 1)) - 1;
                uint16_t source = uint16_t(cinput->getChannelData(j)[0]);
            }

            if (!strncmp(cname.c_str(), "ddsa", 4))
            {
                int keyer = stoi(cname.substr(4, 1)) - 1;
                BOOL flag = cinput->getChannelData(j)[0] >= 1;
                if (atem->GetDownstreamKeyCount() > keyer && atem->GetDownstreamKeyOnAir(keyer) != flag)
                {
                    if (flag)
                    {
                        atem->PerformDownstreamKeyAutoTransition(keyer);
                    }
                }
            }
        }
    }
}

extern "C"
{
    DLLEXPORT void FillCHOPPluginInfo(CHOP_PluginInfo* info)
    {
        info->apiVersion = CHOPCPlusPlusAPIVersion;
        info->customOPInfo.opType->setString("Atem");
        info->customOPInfo.opLabel->setString("Atem");
        info->customOPInfo.authorName->setString("Cosmic Lab");
        info->customOPInfo.authorEmail->setString("staff@cosmiclab.jp");

        info->customOPInfo.opIcon->setString("ATM");

        info->customOPInfo.minInputs = 0;
        info->customOPInfo.maxInputs = 1;
    }

    DLLEXPORT CHOP_CPlusPlusBase* CreateCHOPInstance(const OP_NodeInfo* info)
    {
      return new AtemCHOP(info);
    }

    DLLEXPORT void DestroyCHOPInstance(CHOP_CPlusPlusBase* instance)
    {
        delete (AtemCHOP*)instance;
    }
};
