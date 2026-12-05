#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <chrono>

// Preenchidos pelo wrapper AU (JUCE com um pequeno patch, ver ci/patch_juce.py)
// logo antes de cada processBlock, na mesma thread.
namespace pflhost
{
    thread_local double       renderSampleTime = 0.0;
    thread_local unsigned int renderTimeFlags  = 0;
}

using namespace juce;

//==============================================================================
AudioProcessorValueTreeState::ParameterLayout AlAudioProcessor::createLayout()
{
    AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add (std::make_unique<AudioParameterChoice> (ParameterID { "role", 1 }, String::fromUTF8 ("Função"),
                                                        StringArray { "Canal", String::fromUTF8 ("Retorno: início"),
                                                                      "Retorno: fim", String::fromUTF8 ("Referência"), "Envios" },
                                                        0, AudioParameterChoiceAttributes().withAutomatable (false)));

    layout.add (std::make_unique<AudioParameterInt> (ParameterID { "delay", 1 }, "Atraso", 0, aln::kMaxDelay, 0,
                                                     AudioParameterIntAttributes()
                                                         .withAutomatable (false)
                                                         .withStringFromValueFunction ([] (int v, int) { return String (v) + " amostras"; })
                                                         .withValueFromStringFunction ([] (const String& t) { return t.getIntValue(); })));

    layout.add (std::make_unique<AudioParameterBool> (ParameterID { "auto", 1 }, String::fromUTF8 ("Ajuste automático"), true,
                                                      AudioParameterBoolAttributes().withAutomatable (false)));

    layout.add (std::make_unique<AudioParameterInt> (ParameterID { "fxLat", 1 }, String::fromUTF8 ("Latência do efeito"), 0, 16384, 0,
                                                     AudioParameterIntAttributes()
                                                         .withAutomatable (false)
                                                         .withStringFromValueFunction ([] (int v, int) { return String (v) + " amostras"; })
                                                         .withValueFromStringFunction ([] (const String& t) { return t.getIntValue(); })));

    layout.add (std::make_unique<AudioParameterBool> (ParameterID { "fxMeasure", 1 }, String::fromUTF8 ("Medir plugins do retorno"), false,
                                                      AudioParameterBoolAttributes().withAutomatable (false)));

    // Referência: alvo guardado (caminho mais lento da última medição). Se faltar
    // medir algum canal, o alvo não diminui, para os não medidos continuarem alinhados.
    layout.add (std::make_unique<AudioParameterInt> (ParameterID { "refHold", 1 }, "Alvo guardado", 0, aln::kMaxDelay, 0,
                                                     AudioParameterIntAttributes()
                                                         .withAutomatable (false)
                                                         .withStringFromValueFunction ([] (int v, int) { return String (v) + " amostras"; })
                                                         .withValueFromStringFunction ([] (const String& t) { return t.getIntValue(); })));
    return layout;
}

AlAudioProcessor::AlAudioProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  AudioChannelSet::stereo(), true)
                          .withOutput ("Output", AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "AUTOLATENCIA", createLayout()),
      reg (aln::registry())
{
    roleParam      = apvts.getRawParameterValue ("role");
    delayParam     = apvts.getRawParameterValue ("delay");
    autoParam      = apvts.getRawParameterValue ("auto");
    fxLatParam     = apvts.getRawParameterValue ("fxLat");
    fxMeasureParam = apvts.getRawParameterValue ("fxMeasure");
    refHoldParam   = apvts.getRawParameterValue ("refHold");

    slot = reg.claim();
    publishToSlot();
    startTimerHz (20);
}

AlAudioProcessor::~AlAudioProcessor()
{
    stopTimer();
    controller.reset();     // se estava medindo, devolve o som de todos
    reg.release (slot);
}

//==============================================================================
int AlAudioProcessor::getRole() const noexcept   { return jlimit (0, 4, (int) roleParam->load()); }
int AlAudioProcessor::getDelay() const noexcept  { return jlimit (0, aln::kMaxDelay, (int) std::lround (delayParam->load())); }
bool AlAudioProcessor::getAuto() const noexcept  { return autoParam->load() > 0.5f; }
int AlAudioProcessor::getRefHold() const noexcept { return jlimit (0, aln::kMaxDelay, (int) std::lround (refHoldParam->load())); }

bool AlAudioProcessor::isLive() const noexcept
{
    return slot >= 0 && aln::isSlotLive (reg.slots[slot], wallClockNs());
}

juce::int64 AlAudioProcessor::wallClockNs() noexcept
{
    return (juce::int64) std::chrono::duration_cast<std::chrono::nanoseconds> (
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

//==============================================================================
void AlAudioProcessor::publishToSlot()
{
    if (slot < 0) return;
    auto& s = reg.slots[slot];

    // Não troca de função no meio de uma medição.
    if (reg.phase.load() == aln::phaseIdle)
        s.role.store (getRole());

    s.delay.store (getDelay());
    s.autoOn.store (getAuto() ? 1 : 0);
    if (s.sampleRate.load() <= 0 && isPrepared) s.sampleRate.store (currentSampleRate.load());
    s.fxLatency.store ((int) std::lround (fxLatParam->load()));
    s.fxMeasure.store (fxMeasureParam->load() > 0.5f ? 1 : 0);

    {
        const SpinLock::ScopedLockType sl (nameLock);
        s.named.store (customName.isNotEmpty() || trackName.isNotEmpty() ? 1 : 0);
    }

    const auto name = getDisplayName();
    if (name != lastWrittenName)
    {
        String shortName = name;
        while (shortName.isNotEmpty() && (int) shortName.getNumBytesAsUTF8() >= aln::kMaxNameLen)
            shortName = shortName.dropLastCharacters (1);
        s.setName (shortName.toRawUTF8());
        lastWrittenName = name;
    }
}

void AlAudioProcessor::timerCallback()
{
    publishToSlot();

    if (slot < 0) return;
    auto& s = reg.slots[slot];

    // Novo atraso mandado pela Referência (medição ou desfazer).
    const uint32_t c = s.cmdSeq.load();
    if (c != cmdSeen)
    {
        cmdSeen = c;
        if (auto* p = dynamic_cast<AudioParameterInt*> (apvts.getParameter ("delay")))
        {
            p->beginChangeGesture();
            *p = jlimit (0, aln::kMaxDelay, s.cmdDelay.load());
            p->endChangeGesture();
        }
        s.delay.store (getDelay());
    }

    // Resultado novo para mostrar (e salvar no projeto).
    const uint32_t r = s.resSeq.load();
    if (r != resSeen)
    {
        resSeen = r;
        if (r != 0)
        {
            const SpinLock::ScopedLockType sl (resultLock);
            lastResult.status = s.resStatus.load();
            lastResult.path = s.resPath.load();
            lastResult.delay = s.resDelay.load();
            lastResult.flags = s.resFlags.load();
            lastResult.ref = s.resRef.load();
            lastResult.levelDb = s.resLevelDb.load();
            lastResult.timeMs = s.resTimeMs.load();
        }
    }

    // A Referência controla a medição.
    if (getRole() == aln::roleReferencia)
    {
        if (! controller) controller = std::make_unique<aln::Controller> (reg);
        controller->tick (wallClockNs(), Time::currentTimeMillis());

        // Medição nova aplicada: guarda o alvo usado.
        if (controller->phase() == aln::phaseIdle)
        {
            const auto sum = controller->summary();
            if (sum.ok && sum.timeMs != 0 && sum.timeMs != lastSummaryTime)
            {
                lastSummaryTime = sum.timeMs;
                if (auto* prm = dynamic_cast<AudioParameterInt*> (apvts.getParameter ("refHold")))
                {
                    prm->beginChangeGesture();
                    *prm = jlimit (0, aln::kMaxDelay, sum.reference);
                    prm->endChangeGesture();
                }
            }
        }
    }
    else if (controller && controller->phase() == aln::phaseIdle)
    {
        controller.reset();
    }
}

bool AlAudioProcessor::startMeasurement (String& error)
{
    if (getRole() != aln::roleReferencia) { error = String::fromUTF8 ("só a Referência mede"); return false; }
    if (! controller) controller = std::make_unique<aln::Controller> (reg);
    publishToSlot();

    std::string err;
    if (! controller->start (slot, wallClockNs(), err, getRefHold()))
    {
        error = String::fromUTF8 (err.c_str());
        return false;
    }
    return true;
}

bool AlAudioProcessor::undoMeasurement()
{
    return controller != nullptr && controller->undo();
}

AlAudioProcessor::LastResult AlAudioProcessor::getLastResult() const
{
    const SpinLock::ScopedLockType sl (resultLock);
    return lastResult;
}

//==============================================================================
void AlAudioProcessor::releaseResources()
{
    // O Logic desativa o plugin quando ele é removido (e fica guardado para o desfazer)
    // ou quando a trilha é desativada: aí ele não entra nas medições.
    if (slot >= 0) reg.slots[slot].active.store (0);
}

void AlAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    ignoreUnused (samplesPerBlock);
    currentSampleRate.store (sampleRate);
    engine.prepare (sampleRate);
    isPrepared = true;
    if (slot >= 0) { reg.slots[slot].sampleRate.store (sampleRate); reg.slots[slot].active.store (1); }
    lastRenderSampleTime = -1.0;
    lastRenderN = 0;
}

bool AlAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in  = layouts.getMainInputChannelSet();
    const auto out = layouts.getMainOutputChannelSet();
    if (in != out) return false;
    return in == AudioChannelSet::mono() || in == AudioChannelSet::stereo();
}

void AlAudioProcessor::processBlock (AudioBuffer<float>& buffer, MidiBuffer&)
{
    ScopedNoDenormals noDenormals;

    const int n = buffer.getNumSamples();
    const int numCh = jmin (2, getTotalNumInputChannels(), buffer.getNumChannels());
    if (n <= 0 || numCh <= 0) return;

    // Relógio de amostras do Logic (carimbo do AU), se andar certinho.
    double clock = 0.0;
    bool clockOk = false;
    if ((pflhost::renderTimeFlags & 1u) != 0)   // kAudioTimeStampSampleTimeValid
    {
        clock = pflhost::renderSampleTime;
        clockOk = lastRenderN > 0 && std::abs (clock - (lastRenderSampleTime + lastRenderN)) < 2.0;
        lastRenderSampleTime = clock;
        lastRenderN = n;
    }

    engine.process (buffer.getArrayOfWritePointers(), numCh, n, clock, clockOk, wallClockNs(),
                    reg, slot, getRole(), getDelay());

    for (int ch = numCh; ch < buffer.getNumChannels(); ++ch)
        if (ch >= getTotalNumInputChannels())
            buffer.clear (ch, 0, n);
}

//==============================================================================
String AlAudioProcessor::getCustomName() const
{
    const SpinLock::ScopedLockType sl (nameLock);
    return customName;
}

void AlAudioProcessor::setCustomName (const String& name)
{
    const SpinLock::ScopedLockType sl (nameLock);
    customName = name.trim();
}

String AlAudioProcessor::getTrackName() const
{
    const SpinLock::ScopedLockType sl (nameLock);
    return trackName;
}

String AlAudioProcessor::getDisplayName() const
{
    {
        const SpinLock::ScopedLockType sl (nameLock);
        if (customName.isNotEmpty()) return customName;
        if (trackName.isNotEmpty())  return trackName;
    }
    return slot >= 0 ? "Canal " + String (slot + 1) : String ("Canal");
}

void AlAudioProcessor::updateTrackProperties (const TrackProperties& properties)
{
    const SpinLock::ScopedLockType sl (nameLock);
    trackName = properties.name.trim();
}

//==============================================================================
void AlAudioProcessor::getStateInformation (MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("customName", getCustomName(), nullptr);

    const auto r = getLastResult();
    state.setProperty ("resStatus", r.status, nullptr);
    state.setProperty ("resPath", r.path, nullptr);
    state.setProperty ("resDelay", r.delay, nullptr);
    state.setProperty ("resFlags", r.flags, nullptr);
    state.setProperty ("resRef", r.ref, nullptr);
    state.setProperty ("resLevel", r.levelDb, nullptr);
    state.setProperty ("resTime", r.timeMs, nullptr);

    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void AlAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
    {
        if (xml->hasTagName (apvts.state.getType()))
        {
            auto state = ValueTree::fromXml (*xml);
            setCustomName (state.getProperty ("customName").toString());
            {
                const SpinLock::ScopedLockType sl (resultLock);
                lastResult.status = (int) state.getProperty ("resStatus", aln::stNone);
                lastResult.path = (int) state.getProperty ("resPath", 0);
                lastResult.delay = (int) state.getProperty ("resDelay", 0);
                lastResult.flags = (int) state.getProperty ("resFlags", 0);
                lastResult.ref = (int) state.getProperty ("resRef", 0);
                lastResult.levelDb = (float) (double) state.getProperty ("resLevel", -200.0);
                lastResult.timeMs = (juce::int64) state.getProperty ("resTime", 0);
            }
            apvts.replaceState (state);
            publishToSlot();
        }
    }
}

//==============================================================================
AudioProcessorEditor* AlAudioProcessor::createEditor()
{
    return new AlEditor (*this);
}

AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AlAudioProcessor();
}
