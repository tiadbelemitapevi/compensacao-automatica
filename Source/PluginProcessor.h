#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "AlCore.h"

// Auto Latência: uma instância do plugin. A função (Canal, Retorno: início,
// Retorno: fim, Referência) é um parâmetro; o slot no registro compartilhado
// é sempre o mesmo durante a vida da instância.
class AlAudioProcessor final : public juce::AudioProcessor,
                               private juce::Timer
{
public:
    AlAudioProcessor();
    ~AlAudioProcessor() override;

    //==========================================================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return juce::String::fromUTF8 ("Compensação Automática"); }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;
    void updateTrackProperties (const TrackProperties&) override;

    //==========================================================================
    juce::AudioProcessorValueTreeState apvts;

    int getRole() const noexcept;
    int getDelay() const noexcept;
    bool getAuto() const noexcept;
    int getRefHold() const noexcept;
    int getSlot() const noexcept { return slot; }
    double getSampleRateNow() const noexcept { return currentSampleRate.load(); }
    bool isLive() const noexcept;

    juce::String getCustomName() const;
    void setCustomName (const juce::String&);
    juce::String getTrackName() const;
    juce::String getDisplayName() const;

    // Resultado da última medição deste plugin (fica salvo no projeto).
    struct LastResult
    {
        int status = aln::stNone, path = 0, delay = 0, flags = 0, ref = 0;
        float levelDb = -200.0f;
        juce::int64 timeMs = 0;
    };
    LastResult getLastResult() const;

    // Só na Referência.
    bool startMeasurement (juce::String& error);
    bool undoMeasurement();
    aln::Controller* getController() noexcept { return controller.get(); }

    static juce::int64 wallClockNs() noexcept;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    void timerCallback() override;
    void publishToSlot();

    aln::Registry& reg;
    int slot = -1;
    aln::Engine engine;
    std::unique_ptr<aln::Controller> controller;

    std::atomic<float>* roleParam = nullptr;
    std::atomic<float>* delayParam = nullptr;
    std::atomic<float>* autoParam = nullptr;
    std::atomic<float>* fxLatParam = nullptr;
    std::atomic<float>* fxMeasureParam = nullptr;
    std::atomic<float>* refHoldParam = nullptr;
    juce::int64 lastSummaryTime = 0;

    std::atomic<double> currentSampleRate { 48000.0 };
    std::atomic<bool> isPrepared { false };
    double lastRenderSampleTime = -1.0;
    int lastRenderN = 0;

    mutable juce::SpinLock nameLock;
    juce::String customName, trackName, lastWrittenName;

    mutable juce::SpinLock resultLock;
    LastResult lastResult;
    uint32_t cmdSeen = 0, resSeen = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AlAudioProcessor)
};
