#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"
#include <array>

namespace alui
{
    const juce::Colour background { 0xff1d1f23 };
    const juce::Colour panel      { 0xff2a2d33 };
    const juce::Colour line       { 0xff353941 };
    const juce::Colour accent     { 0xff3fa9f5 };
    const juce::Colour orange     { 0xffff9f1a };
    const juce::Colour text       { 0xffe8e8e8 };
    const juce::Colour dimText    { 0xff9aa0a8 };
    const juce::Colour good       { 0xff3ccf6e };
    const juce::Colour warn       { 0xffffc23d };
    const juce::Colour bad        { 0xffff5a5a };

    juce::String u (const char* utf8);
    juce::String samplesText (int samples, double sr);
    juce::String timeText (juce::int64 epochMs);
}

//==============================================================================
// Canal e Retorno: fim (os que têm atraso).
class DelayPanel final : public juce::Component
{
public:
    DelayPanel (AlAudioProcessor&, bool isReturnEnd);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

private:
    AlAudioProcessor& proc;
    const bool retEnd;

    juce::Label nameLabel, delayBig, delayLabel, fxLabel, pairLabel, lastLabel, refLabel, hintLabel;
    juce::TextEditor nameEditor;
    juce::ToggleButton autoToggle, fxMeasureToggle;
    juce::Slider delaySlider, fxSlider;
    juce::TextButton delayMinus { "-1" }, delayPlus { "+1" }, fxMinus { "-1" }, fxPlus { "+1" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> autoAtt, fxMeasureAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> delayAtt, fxAtt;
};

// Retorno: início (só mede).
class InicioPanel final : public juce::Component
{
public:
    explicit InicioPanel (AlAudioProcessor&, bool enviosMode = false);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

private:
    AlAudioProcessor& proc;
    const bool envios;
    juce::Label nameLabel, pairLabel, hintLabel;
    juce::TextEditor nameEditor;
};

// Lista de canais e resultados na janela da Referência.
class ResultsList final : public juce::Component
{
public:
    struct Item
    {
        juce::String name, role, delay, path, status;
        juce::Colour colour;
    };

    void setItems (std::vector<Item>);
    void paint (juce::Graphics&) override;
    int rowHeight() const { return 22; }

    // Colunas (x inicial de cada uma) para uma largura dada: nome, função, atraso, caminho, situação.
    static std::array<int, 6> columns (int width);
    static void paintHeader (juce::Graphics&, juce::Rectangle<int> area);

private:
    std::vector<Item> items;
};

class ReferenciaPanel final : public juce::Component
{
public:
    explicit ReferenciaPanel (AlAudioProcessor&);
    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

private:
    void layoutList();

    AlAudioProcessor& proc;
    juce::Label countsLabel, stateLabel, summaryLabel, hintLabel, holdLabel;
    juce::Slider holdSlider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> holdAtt;
    juce::Rectangle<int> headerArea;
    juce::TextButton measureButton, confirmButton, cancelButton, undoButton;
    juce::Viewport viewport;
    ResultsList list;
    bool confirming = false;
    float progress = 0.0f;
    bool showProgress = false;
    juce::String startError;
    int numInjectorsEstimate = 0;
};

//==============================================================================
class AlEditor final : public juce::AudioProcessorEditor,
                       private juce::Timer
{
public:
    explicit AlEditor (AlAudioProcessor&);
    ~AlEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;
    void buildPanel();

    AlAudioProcessor& proc;
    juce::Label titleLabel, roleLabel;
    juce::ComboBox roleBox;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> roleAtt;

    int shownRole = -1;
    std::unique_ptr<DelayPanel> delayPanel;
    std::unique_ptr<InicioPanel> inicioPanel;
    std::unique_ptr<ReferenciaPanel> refPanel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AlEditor)
};
