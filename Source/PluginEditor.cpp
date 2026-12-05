#include "PluginEditor.h"

using namespace juce;

namespace alui
{
    String u (const char* utf8) { return String::fromUTF8 (utf8); }

    String samplesText (int samples, double sr)
    {
        const double ms = 1000.0 * samples / (sr > 0 ? sr : 48000.0);
        return String (samples) + u (" amostras · ") + String (ms, 1).replaceCharacter ('.', ',') + " ms";
    }

    String timeText (juce::int64 epochMs)
    {
        if (epochMs <= 0) return {};
        return Time (epochMs).formatted ("%d/%m %H:%M");
    }

    static void style (Label& l, float size, Colour c, bool bold = false)
    {
        l.setFont (FontOptions (size, bold ? Font::bold : Font::plain));
        l.setColour (Label::textColourId, c);
        l.setJustificationType (Justification::centredLeft);
        l.setMinimumHorizontalScale (1.0f);
    }

    static void styleEditor (TextEditor& e)
    {
        e.setFont (FontOptions (15.0f));
        e.setColour (TextEditor::backgroundColourId, panel);
        e.setColour (TextEditor::textColourId, text);
        e.setColour (TextEditor::outlineColourId, line);
    }

    static void styleSlider (Slider& s)
    {
        s.setSliderStyle (Slider::LinearHorizontal);
        s.setTextBoxStyle (Slider::TextBoxRight, false, 110, 22);
        s.setColour (Slider::trackColourId, accent);
        s.setColour (Slider::backgroundColourId, line);
        s.setColour (Slider::thumbColourId, text);
        s.setColour (Slider::textBoxTextColourId, text);
        s.setColour (Slider::textBoxBackgroundColourId, panel);
        s.setColour (Slider::textBoxOutlineColourId, line);
    }

    static void styleToggle (ToggleButton& t)
    {
        t.setColour (ToggleButton::textColourId, text);
        t.setColour (ToggleButton::tickColourId, accent);
        t.setColour (ToggleButton::tickDisabledColourId, dimText);
    }

    // Botões -1/+1: ajuste fino de uma amostra, só com o mouse.
    static void styleNudge (TextButton& b, const String& id)
    {
        b.setComponentID (id);
        b.setColour (TextButton::buttonColourId, panel);
        b.setColour (TextButton::textColourOffId, text);
        b.setColour (TextButton::textColourOnId, text);
        b.setTooltip (u ("Ajuste fino: uma amostra"));
    }

    static void nudge (RangedAudioParameter* p, int delta)
    {
        if (p == nullptr) return;
        const auto& range = p->getNormalisableRange();
        const int current = roundToInt (p->convertFrom0to1 (p->getValue()));
        const int next = jlimit ((int) range.start, (int) range.end, current + delta);
        if (next == current) return;
        p->beginChangeGesture();
        p->setValueNotifyingHost (p->convertTo0to1 ((float) next));
        p->endChangeGesture();
    }

    static void styleButton (TextButton& b, Colour bg)
    {
        b.setColour (TextButton::buttonColourId, bg);
        b.setColour (TextButton::textColourOffId, Colours::black);
        b.setColour (TextButton::textColourOnId, Colours::black);
    }

    // Procura um plugin vivo com a função e (opcional) o nome dados.
    static String findLive (int role, const String& nameOrEmpty, int exceptSlot)
    {
        auto& reg = aln::registry();
        const auto now = AlAudioProcessor::wallClockNs();
        const auto key = aln::lowerTrim (nameOrEmpty.toStdString());

        for (int i = 0; i < aln::kMaxSlots; ++i)
        {
            auto& s = reg.slots[i];
            if (i == exceptSlot || s.claimed.load() != 1 || s.role.load() != role || ! aln::isSlotLive (s, now)) continue;
            const auto nm = s.getName();
            if (nameOrEmpty.isEmpty() || aln::lowerTrim (nm) == key)
                return String::fromUTF8 (nm.c_str());
        }
        return {};
    }

    static String referenceLine (int selfSlot)
    {
        const auto ref = findLive (aln::roleReferencia, {}, selfSlot);
        if (ref.isNotEmpty())
            return u ("Referência ativa: ") + ref;
        return u ("Sem Referência ativa: coloque o plugin, na função Referência, no aux onde tudo se soma (ex.: LIVE).");
    }

    static String flagsText (int flags, bool retEnd)
    {
        String t;
        if ((flags & aln::flagTwoPaths) && (flags & aln::flagHaas))
            t << u ("\nHaas no canal (um lado atrasado): valeu o lado que chega primeiro. O atraso do Haas fica como está.");
        else if (flags & aln::flagTwoPaths)
            t << u ("\nAtenção: o teste chegou por dois caminhos com tempos diferentes no mesmo lado. Quase sempre é um envio para um aux paralelo sem o par \"Retorno: início/fim\". Valeu o caminho mais forte; coloque o par no aux para ter certeza.");
        if (flags & aln::flagFiltered)
            t << u ("\nCaminho só de graves (passa-baixa forte): medido pela resposta do caminho.");
        if (flags & aln::flagInverted)
            t << u ("\nObs.: chega na Referência com a polaridade invertida.");
        if (retEnd && (flags & aln::flagSpread))
            t << u ("\nOs canais que mandam para este retorno têm caminhos secos diferentes; usei o de quem manda mais forte.");
        if (retEnd && (flags & aln::flagFxFailed))
            t << u ("\nNão deu para medir os plugins do retorno; usei o valor manual.");
        return t;
    }
}

//==============================================================================
DelayPanel::DelayPanel (AlAudioProcessor& p, bool isReturnEnd) : proc (p), retEnd (isReturnEnd)
{
    alui::style (nameLabel, 13.0f, alui::dimText);
    nameLabel.setText (alui::u ("Nome (vazio = nome da trilha no Logic)"), dontSendNotification);
    addAndMakeVisible (nameLabel);

    alui::styleEditor (nameEditor);
    nameEditor.setText (proc.getCustomName(), false);
    nameEditor.setTextToShowWhenEmpty (proc.getTrackName(), alui::dimText);
    nameEditor.onTextChange = [this] { proc.setCustomName (nameEditor.getText()); };
    addAndMakeVisible (nameEditor);

    alui::style (delayBig, 26.0f, alui::text, true);
    delayBig.setJustificationType (Justification::centred);
    addAndMakeVisible (delayBig);

    alui::styleToggle (autoToggle);
    autoToggle.setButtonText (alui::u ("Ajuste automático (a medição define o atraso)"));
    autoAtt = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "auto", autoToggle);
    addAndMakeVisible (autoToggle);

    alui::style (delayLabel, 13.0f, alui::dimText);
    delayLabel.setText (alui::u ("Atraso (amostras) — dá para ajustar à mão"), dontSendNotification);
    addAndMakeVisible (delayLabel);

    alui::styleSlider (delaySlider);
    delayAtt = std::make_unique<AudioProcessorValueTreeState::SliderAttachment> (proc.apvts, "delay", delaySlider);
    delaySlider.setTextValueSuffix ("");
    addAndMakeVisible (delaySlider);

    alui::styleNudge (delayMinus, "delayMinus");
    alui::styleNudge (delayPlus, "delayPlus");
    delayMinus.onClick = [this] { alui::nudge (proc.apvts.getParameter ("delay"), -1); };
    delayPlus.onClick  = [this] { alui::nudge (proc.apvts.getParameter ("delay"), +1); };
    addAndMakeVisible (delayMinus);
    addAndMakeVisible (delayPlus);

    if (retEnd)
    {
        alui::style (fxLabel, 13.0f, alui::dimText);
        fxLabel.setText (alui::u ("Latência dos plugins do efeito (entre o início e o fim), em amostras"), dontSendNotification);
        addAndMakeVisible (fxLabel);

        alui::styleSlider (fxSlider);
        fxAtt = std::make_unique<AudioProcessorValueTreeState::SliderAttachment> (proc.apvts, "fxLat", fxSlider);
        addAndMakeVisible (fxSlider);

        alui::styleNudge (fxMinus, "fxMinus");
        alui::styleNudge (fxPlus, "fxPlus");
        fxMinus.onClick = [this] { alui::nudge (proc.apvts.getParameter ("fxLat"), -1); };
        fxPlus.onClick  = [this] { alui::nudge (proc.apvts.getParameter ("fxLat"), +1); };
        addAndMakeVisible (fxMinus);
        addAndMakeVisible (fxPlus);

        alui::styleToggle (fxMeasureToggle);
        fxMeasureToggle.setButtonText (alui::u ("Medir sozinho (compressão/saturação paralela; NÃO use em reverb ou delay)"));
        fxMeasureAtt = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment> (proc.apvts, "fxMeasure", fxMeasureToggle);
        addAndMakeVisible (fxMeasureToggle);

        alui::style (pairLabel, 13.0f, alui::text);
        addAndMakeVisible (pairLabel);
    }

    alui::style (lastLabel, 13.0f, alui::text);
    lastLabel.setJustificationType (Justification::topLeft);
    addAndMakeVisible (lastLabel);

    alui::style (refLabel, 13.0f, alui::dimText);
    addAndMakeVisible (refLabel);

    alui::style (hintLabel, 12.0f, alui::dimText);
    hintLabel.setJustificationType (Justification::topLeft);
    hintLabel.setText (retEnd
        ? alui::u ("Use no ÚLTIMO insert do aux de efeito/paralelo, e um \"Retorno: início\" no 1º insert do mesmo aux.\nO atraso deste retorno alinha o efeito com o som seco de quem manda para ele.")
        : alui::u ("Use no 1º insert do canal (no lugar do Sample Delay).\nNa medição ele solta um ruído de teste; depois vira só o atraso que alinha o canal."),
        dontSendNotification);
    addAndMakeVisible (hintLabel);

    refresh();
}

void DelayPanel::paint (Graphics& g) { g.fillAll (alui::background); }

void DelayPanel::resized()
{
    auto r = getLocalBounds().reduced (12);
    nameLabel.setBounds (r.removeFromTop (18));
    nameEditor.setBounds (r.removeFromTop (28));
    r.removeFromTop (8);
    delayBig.setBounds (r.removeFromTop (40));
    r.removeFromTop (4);
    autoToggle.setBounds (r.removeFromTop (24));
    r.removeFromTop (6);
    delayLabel.setBounds (r.removeFromTop (18));
    {
        auto row = r.removeFromTop (26);
        delayPlus.setBounds (row.removeFromRight (40));
        row.removeFromRight (4);
        delayMinus.setBounds (row.removeFromRight (40));
        row.removeFromRight (6);
        delaySlider.setBounds (row);
    }

    if (retEnd)
    {
        r.removeFromTop (8);
        fxLabel.setBounds (r.removeFromTop (18));
        {
            auto row = r.removeFromTop (26);
            fxPlus.setBounds (row.removeFromRight (40));
            row.removeFromRight (4);
            fxMinus.setBounds (row.removeFromRight (40));
            row.removeFromRight (6);
            fxSlider.setBounds (row);
        }
        fxMeasureToggle.setBounds (r.removeFromTop (24));
        r.removeFromTop (4);
        pairLabel.setBounds (r.removeFromTop (20));
    }

    r.removeFromTop (8);
    hintLabel.setBounds (r.removeFromBottom (36));
    refLabel.setBounds (r.removeFromBottom (20));
    lastLabel.setBounds (r);
}

void DelayPanel::refresh()
{
    const double sr = proc.getSampleRateNow();
    delayBig.setText (alui::u ("Atraso: ") + alui::samplesText (proc.getDelay(), sr), dontSendNotification);
    nameEditor.setTextToShowWhenEmpty (proc.getTrackName(), alui::dimText);

    const auto r = proc.getLastResult();
    String last;

    if (r.status == aln::stNone)
    {
        last = alui::u ("Ainda não medido. A medição é feita pela janela da Referência.");
    }
    else
    {
        last << alui::u ("Última medição (") << alui::timeText (r.timeMs) << "): " << alui::u (aln::statusText (r.status));

        if (! retEnd && (r.status == aln::stOk || r.status == aln::stOkManual || r.status == aln::stTooLong))
            last << alui::u ("\nCaminho até a Referência: ") << alui::samplesText (r.path, sr)
                 << alui::u ("\nCaminho mais lento: ") << alui::samplesText (r.ref, sr);

        if (retEnd && (r.status == aln::stOk || r.status == aln::stOkManual || r.status == aln::stRetLate || r.status == aln::stTooLong))
            last << alui::u ("\nSeco menos molhado: ") << alui::samplesText (r.path, sr)
                 << ((r.flags & aln::flagFxMeasured) ? alui::u (" (efeito medido)") : alui::u (" (efeito: valor manual)"));

        if (r.status == aln::stOk && r.delay != proc.getDelay())
            last << alui::u ("\nO atraso foi mudado à mão depois da medição (medido: ") << r.delay << ")";

        last << alui::flagsText (r.flags, retEnd);
    }

    lastLabel.setText (last, dontSendNotification);
    refLabel.setText (alui::referenceLine (proc.getSlot()), dontSendNotification);

    if (retEnd)
    {
        const auto partner = alui::findLive (aln::roleRetInicio, proc.getDisplayName(), proc.getSlot());
        if (partner.isNotEmpty())
        {
            pairLabel.setText (alui::u ("Par encontrado: \"Retorno: início\" neste aux (") + partner + ")", dontSendNotification);
            pairLabel.setColour (Label::textColourId, alui::good);
        }
        else
        {
            pairLabel.setText (alui::u ("Falta o \"Retorno: início\" no 1º insert deste aux (mesmo nome)."), dontSendNotification);
            pairLabel.setColour (Label::textColourId, alui::warn);
        }
        fxSlider.setEnabled (! fxMeasureToggle.getToggleState());
        fxMinus.setEnabled (fxSlider.isEnabled());
        fxPlus.setEnabled (fxSlider.isEnabled());
    }
}

//==============================================================================
InicioPanel::InicioPanel (AlAudioProcessor& p, bool enviosMode) : proc (p), envios (enviosMode)
{
    alui::style (nameLabel, 13.0f, alui::dimText);
    nameLabel.setText (envios ? alui::u ("Nome (vazio = nome da trilha no Logic)")
                              : alui::u ("Nome (vazio = nome da trilha; tem que ser igual ao do \"Retorno: fim\")"), dontSendNotification);
    addAndMakeVisible (nameLabel);

    alui::styleEditor (nameEditor);
    nameEditor.setText (proc.getCustomName(), false);
    nameEditor.setTextToShowWhenEmpty (proc.getTrackName(), alui::dimText);
    nameEditor.onTextChange = [this] { proc.setCustomName (nameEditor.getText()); };
    addAndMakeVisible (nameEditor);

    alui::style (pairLabel, 14.0f, alui::text, true);
    addAndMakeVisible (pairLabel);

    alui::style (hintLabel, 13.0f, alui::dimText);
    hintLabel.setJustificationType (Justification::topLeft);
    hintLabel.setText (envios
        ? alui::u ("Use numa trilha que só alimenta auxes pelos envios (ex.: BAIXO-IN, que manda para BAIXO-LO, BAIXO-HI e BAIXO-STR).\n"
                   "Não muda o som e não é medida. Na medição, manda pelos envios um chiado inaudível (-96 dB) para o Logic "
                   "continuar processando esses auxes mesmo com a entrada em silêncio. Os auxes levam o plugin como \"Canal\".")
        : alui::u ("Use no 1º insert do aux de efeito ou do bus paralelo.\n"
                   "Ele não muda o som: só mede, na hora da medição, o que chega pelos envios.\n"
                   "O atraso do retorno fica no \"Retorno: fim\" (último insert do mesmo aux)."),
        dontSendNotification);
    addAndMakeVisible (hintLabel);
    refresh();
}

void InicioPanel::paint (Graphics& g) { g.fillAll (alui::background); }

void InicioPanel::resized()
{
    auto r = getLocalBounds().reduced (12);
    nameLabel.setBounds (r.removeFromTop (18));
    nameEditor.setBounds (r.removeFromTop (28));
    r.removeFromTop (14);
    pairLabel.setBounds (r.removeFromTop (24));
    r.removeFromTop (10);
    hintLabel.setBounds (r);
}

void InicioPanel::refresh()
{
    nameEditor.setTextToShowWhenEmpty (proc.getTrackName(), alui::dimText);
    if (envios)
    {
        const auto ref = alui::findLive (aln::roleReferencia, {}, proc.getSlot());
        pairLabel.setText (ref.isNotEmpty() ? alui::u ("Mantendo os auxes rodando na medição (Referência: ") + ref + ")"
                                            : alui::u ("Sem Referência ativa no projeto"), dontSendNotification);
        pairLabel.setColour (Label::textColourId, ref.isNotEmpty() ? alui::good : alui::warn);
        return;
    }
    const auto partner = alui::findLive (aln::roleRetFim, proc.getDisplayName(), proc.getSlot());
    if (partner.isNotEmpty())
    {
        pairLabel.setText (alui::u ("Par encontrado: \"Retorno: fim\" (") + partner + ")", dontSendNotification);
        pairLabel.setColour (Label::textColourId, alui::good);
    }
    else
    {
        pairLabel.setText (alui::u ("Falta o \"Retorno: fim\" no último insert deste aux"), dontSendNotification);
        pairLabel.setColour (Label::textColourId, alui::warn);
    }
}

//==============================================================================
void ResultsList::setItems (std::vector<Item> v)
{
    items = std::move (v);
    setSize (getWidth(), jmax (1, (int) items.size() * rowHeight()));
    repaint();
}

std::array<int, 6> ResultsList::columns (int w)
{
    // nome | função | atraso | caminho | situação | fim
    const int c0 = 6, c1 = c0 + (int) (w * 0.19f), c2 = c1 + (int) (w * 0.15f), c3 = c2 + (int) (w * 0.11f), c4 = c3 + (int) (w * 0.11f) + 14;
    return { c0, c1, c2, c3, c4, w - 6 };
}

void ResultsList::paintHeader (Graphics& g, Rectangle<int> a)
{
    const auto c = columns (a.getWidth());
    g.setFont (FontOptions (12.0f));
    g.setColour (alui::dimText);
    const int y = a.getY(), h = a.getHeight(), x = a.getX();
    g.drawText ("Nome", x + c[0], y, c[1] - c[0], h, Justification::centredLeft);
    g.drawText (alui::u ("Função"), x + c[1], y, c[2] - c[1], h, Justification::centredLeft);
    g.drawText ("Atraso", x + c[2], y, c[3] - c[2] - 6, h, Justification::centredRight);
    g.drawText ("Caminho", x + c[3], y, c[4] - c[3] - 20, h, Justification::centredRight);
    g.drawText (alui::u ("Situação (valores em amostras)"), x + c[4], y, c[5] - c[4], h, Justification::centredLeft);
}

void ResultsList::paint (Graphics& g)
{
    const int w = getWidth();
    const auto c = columns (w);

    for (size_t i = 0; i < items.size(); ++i)
    {
        const auto& it = items[i];
        const int y = (int) i * rowHeight(), h = rowHeight();
        if (i % 2 == 0) { g.setColour (alui::panel); g.fillRect (0, y, w, h); }

        g.setFont (FontOptions (13.0f, Font::bold));
        g.setColour (alui::text);
        g.drawFittedText (it.name, c[0], y, c[1] - c[0] - 6, h, Justification::centredLeft, 1, 0.8f);
        g.setFont (FontOptions (12.5f));
        g.setColour (alui::dimText);
        g.drawFittedText (it.role, c[1], y, c[2] - c[1] - 6, h, Justification::centredLeft, 1, 0.8f);
        g.setColour (alui::text);
        g.drawFittedText (it.delay, c[2], y, c[3] - c[2] - 6, h, Justification::centredRight, 1, 0.8f);
        g.drawFittedText (it.path, c[3], y, c[4] - c[3] - 20, h, Justification::centredRight, 1, 0.8f);
        g.setColour (it.colour);
        g.drawFittedText (it.status, c[4], y, c[5] - c[4], h, Justification::centredLeft, 1, 0.75f);
    }
}

//==============================================================================
ReferenciaPanel::ReferenciaPanel (AlAudioProcessor& p) : proc (p)
{
    alui::style (countsLabel, 14.0f, alui::text, true);
    addAndMakeVisible (countsLabel);

    measureButton.setButtonText (alui::u ("Medir e ajustar tudo"));
    alui::styleButton (measureButton, alui::orange);
    measureButton.onClick = [this] { confirming = true; startError.clear(); refresh(); resized(); };
    addAndMakeVisible (measureButton);

    confirmButton.setButtonText (alui::u ("Cortar o som e medir agora"));
    alui::styleButton (confirmButton, alui::bad);
    confirmButton.onClick = [this]
    {
        confirming = false;
        String err;
        if (! proc.startMeasurement (err)) startError = err;
        refresh(); resized();
    };
    addChildComponent (confirmButton);

    cancelButton.setButtonText ("Cancelar");
    alui::styleButton (cancelButton, alui::line.brighter (0.4f));
    cancelButton.onClick = [this] { confirming = false; refresh(); resized(); };
    addChildComponent (cancelButton);

    undoButton.setButtonText (alui::u ("Desfazer a última medição"));
    alui::styleButton (undoButton, alui::line.brighter (0.6f));
    undoButton.onClick = [this] { proc.undoMeasurement(); refresh(); };
    addAndMakeVisible (undoButton);

    alui::style (stateLabel, 13.5f, alui::text);
    stateLabel.setJustificationType (Justification::topLeft);
    addAndMakeVisible (stateLabel);

    alui::style (summaryLabel, 13.5f, alui::text);
    summaryLabel.setJustificationType (Justification::topLeft);
    addAndMakeVisible (summaryLabel);

    alui::style (holdLabel, 13.0f, alui::dimText);
    holdLabel.setText (alui::u ("Alvo guardado (amostras): canais não medidos continuam alinhados a ele"), dontSendNotification);
    addAndMakeVisible (holdLabel);

    alui::styleSlider (holdSlider);
    holdAtt = std::make_unique<AudioProcessorValueTreeState::SliderAttachment> (proc.apvts, "refHold", holdSlider);
    addAndMakeVisible (holdSlider);

    viewport.setViewedComponent (&list, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    alui::style (hintLabel, 12.0f, alui::dimText);
    hintLabel.setJustificationType (Justification::topLeft);
    hintLabel.setText (alui::u ("Use no 1º insert do aux onde tudo se soma (ex.: LIVE). Ao medir, cada canal solta um ruído de teste "
                                "e aqui se mede quanto cada caminho atrasa (plugins + buses + grupos); cada canal recebe o atraso que falta "
                                "para empatar com o mais lento. Canais mudos ou com fader em -∞ não dão para medir (ficam como estão)."),
                       dontSendNotification);
    addAndMakeVisible (hintLabel);

    refresh();
}

void ReferenciaPanel::paint (Graphics& g)
{
    g.fillAll (alui::background);

    if (showProgress)
    {
        auto bar = Rectangle<float> (12.0f, 96.0f, (float) getWidth() - 24.0f, 8.0f);
        g.setColour (alui::line);
        g.fillRoundedRectangle (bar, 4.0f);
        g.setColour (alui::orange);
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * progress), 4.0f);
    }

    ResultsList::paintHeader (g, headerArea.withWidth (list.getWidth()));
}

void ReferenciaPanel::resized()
{
    auto r = getLocalBounds().reduced (12);
    countsLabel.setBounds (r.removeFromTop (22));
    r.removeFromTop (6);

    auto buttons = r.removeFromTop (34);
    measureButton.setVisible (! confirming);
    confirmButton.setVisible (confirming);
    cancelButton.setVisible (confirming);
    if (confirming)
    {
        confirmButton.setBounds (buttons.removeFromLeft (250));
        buttons.removeFromLeft (8);
        cancelButton.setBounds (buttons.removeFromLeft (110));
    }
    else
    {
        measureButton.setBounds (buttons.removeFromLeft (220));
    }
    undoButton.setBounds (buttons.removeFromRight (210));

    r.removeFromTop (24);   // barra de progresso
    stateLabel.setBounds (r.removeFromTop (38));
    summaryLabel.setBounds (r.removeFromTop (54));
    {
        auto row = r.removeFromTop (26);
        holdLabel.setBounds (row.removeFromLeft (row.getWidth() / 2));
        holdSlider.setBounds (row);
    }
    r.removeFromTop (6);
    hintLabel.setBounds (r.removeFromBottom (48));
    headerArea = r.removeFromTop (18);
    viewport.setBounds (r);
    layoutList();
}

void ReferenciaPanel::layoutList()
{
    list.setSize (jmax (100, viewport.getMaximumVisibleWidth()), list.getHeight());
}

void ReferenciaPanel::refresh()
{
    auto& reg = aln::registry();
    auto* ctrl = proc.getController();
    const auto now = AlAudioProcessor::wallClockNs();
    const double sr = proc.getSampleRateNow();

    // Quem está no projeto agora.
    struct Live { int slot; uint32_t serial; int role; String name; int delay; bool live; };
    std::vector<Live> lives;
    int nCanal = 0, nIni = 0, nFim = 0, nRef = 0, nEnv = 0, notLive = 0;
    for (int i = 0; i < aln::kMaxSlots; ++i)
    {
        auto& s = reg.slots[i];
        if (s.claimed.load() != 1) continue;
        if (i != proc.getSlot() && aln::isPhantomSlot (s, now)) continue;   // instância do Logic fora das trilhas
        const bool live = aln::isSlotLive (s, now);
        const int role = s.role.load();
        if (role == aln::roleReferencia) { if (live) ++nRef; continue; }
        if (role == aln::roleEnvios) { if (live) ++nEnv; continue; }
        lives.push_back ({ i, s.serial.load(), role, String::fromUTF8 (s.getName().c_str()), s.delay.load(), live });
        if (! live) { ++notLive; continue; }
        if (role == aln::roleCanal) ++nCanal;
        else if (role == aln::roleRetInicio) ++nIni;
        else if (role == aln::roleRetFim) ++nFim;
    }

    String counts;
    counts << nCanal << (nCanal == 1 ? " canal" : " canais") << "  |  " << nFim << " retorno" << (nFim == 1 ? "" : "s")
           << alui::u (" (fim) e ") << nIni << alui::u (" (início)");
    if (nEnv > 0) counts << alui::u ("  |  ") << nEnv << alui::u (nEnv == 1 ? " envios" : " envios");
    if (notLive > 0) counts << alui::u ("  |  ") << notLive << alui::u (" sem áudio agora");
    if (nRef > 1) counts << alui::u ("  |  ATENÇÃO: ") << nRef << alui::u (" Referências ativas");
    countsLabel.setText (counts, dontSendNotification);
    numInjectorsEstimate = nCanal + nFim;

    // Estado da medição.
    const int ph = ctrl ? ctrl->phase() : aln::phaseIdle;
    String state;
    showProgress = ph != aln::phaseIdle;
    progress = ctrl ? ctrl->progress (now) : 0.0f;

    if (confirming)
    {
        const double secs = 1.5 + numInjectorsEstimate * aln::MeasureTiming::forRate (sr).spacingSec;
        state << alui::u ("Confirma? Durante uns ") << (int) std::ceil (secs)
              << alui::u (" s o som da Referência fica cortado e cada canal solta um ruído de teste (cuidado com fones/monitores que "
                          "pegam o sinal antes daqui). Os canais precisam estar com o fader aberto e sem mute.");
        stateLabel.setColour (Label::textColourId, alui::warn);
    }
    else if (ph == aln::phaseRunning)
    {
        state << alui::u ("Medindo... ") << ctrl->injected() << " de " << ctrl->injectorsTotal() << alui::u (" (som cortado)");
        stateLabel.setColour (Label::textColourId, alui::orange);
    }
    else if (ph == aln::phaseAnalyzing)
    {
        state << alui::u ("Calculando os atrasos...");
        stateLabel.setColour (Label::textColourId, alui::orange);
    }
    else if (ph == aln::phaseApplying)
    {
        state << alui::u ("Aplicando os atrasos...");
        stateLabel.setColour (Label::textColourId, alui::orange);
    }
    else if (startError.isNotEmpty())
    {
        state << alui::u ("Não deu para medir: ") << startError;
        stateLabel.setColour (Label::textColourId, alui::bad);
    }
    else if (ctrl && ! ctrl->error().empty())
    {
        state << alui::u ("A medição terminou com problema: ") << String::fromUTF8 (ctrl->error().c_str());
        stateLabel.setColour (Label::textColourId, alui::bad);
    }
    else
    {
        state << alui::u ("Pronto para medir.");
        stateLabel.setColour (Label::textColourId, alui::dimText);
    }
    stateLabel.setText (state, dontSendNotification);

    measureButton.setEnabled (ph == aln::phaseIdle);
    undoButton.setEnabled (ph == aln::phaseIdle && ctrl && ctrl->canUndo());

    // Resumo da última medição.
    std::vector<aln::Controller::Row> rows;
    String summary;
    if (ctrl)
    {
        rows = ctrl->rows();
        const auto sum = ctrl->summary();
        if (sum.timeMs > 0 && sum.ok)
        {
            summary << alui::u ("Última medição (") << alui::timeText (sum.timeMs) << alui::u ("): alvo ")
                    << alui::samplesText (sum.reference, sr) << " (" << String::fromUTF8 (sum.referenceName.c_str()) << ")"
                    << alui::u ("  |  sincronia: ")
                    << (sum.method == aln::methodCycle ? alui::u ("exata, ao vivo")
                                                       : sum.method == aln::methodClock ? alui::u ("exata, relógio do Logic") : String ("?"));
            if (sum.notMeasured > 0)
                summary << alui::u ("\nAtenção: ") << sum.notMeasured
                        << (sum.notMeasured == 1 ? alui::u (" canal não foi medido e ficou") : alui::u (" canais não foram medidos e ficaram"))
                        << alui::u (" com o atraso de antes")
                        << (sum.usedHold ? alui::u (" (o alvo guardado foi mantido para eles continuarem alinhados).")
                                         : alui::u (". Abra o fader / tire o mute e meça de novo."));
        }
    }
    if (summary.isEmpty())
        summary = alui::u ("Ainda não medido nesta sessão.");
    summaryLabel.setText (summary, dontSendNotification);

    // Lista: todos os plugins do projeto + resultado da última medição.
    std::sort (lives.begin(), lives.end(), [] (const Live& a, const Live& b)
    {
        auto rank = [] (int r) { return r == aln::roleCanal ? 0 : r == aln::roleRetFim ? 1 : 2; };
        if (rank (a.role) != rank (b.role)) return rank (a.role) < rank (b.role);
        return a.name.compareNatural (b.name) < 0;
    });

    std::vector<ResultsList::Item> items;
    for (auto& l : lives)
    {
        ResultsList::Item it;
        it.name = l.name;
        it.role = alui::u (aln::roleName (l.role));
        it.delay = l.role == aln::roleRetInicio ? String ("-") : String (l.delay);
        it.path = "-";
        it.colour = alui::dimText;
        it.status = l.live ? alui::u ("ainda não medido") : alui::u ("sem áudio agora (o Logic não está processando)");

        for (auto& row : rows)
            if (row.slot == l.slot && row.serial == l.serial)
            {
                const auto& rr = row.res;
                it.status = alui::u (aln::statusText (rr.status));
                if (rr.status == aln::stOk || rr.status == aln::stOkManual || rr.status == aln::stTooLong || rr.status == aln::stRetLate)
                    it.path = String (rr.path);
                const bool good = rr.status == aln::stOk || rr.status == aln::stRetInfo;
                const bool twoWarn = (rr.flags & aln::flagTwoPaths) && ! (rr.flags & aln::flagHaas);
                const bool warnS = rr.status == aln::stOkManual || rr.status == aln::stRetLate || twoWarn || (rr.flags & (aln::flagSpread | aln::flagFxFailed));
                it.colour = good && ! warnS ? alui::good : (warnS || rr.status == aln::stTooLong ? alui::warn : alui::bad);
                if ((rr.flags & aln::flagTwoPaths) && (rr.flags & aln::flagHaas)) it.status << alui::u (" | Haas: valeu o lado que chega primeiro");
                else if (rr.flags & aln::flagTwoPaths) it.status << alui::u (" | DOIS CAMINHOS: falta o par de Retorno num aux paralelo?");
                if (rr.flags & aln::flagFiltered) it.status << alui::u (" | só graves");
                if (rr.flags & aln::flagSpread)   it.status << alui::u (" | secos diferentes (") << rr.spreadMin << ".." << rr.spreadMax << ")";
                if (rr.flags & aln::flagFxMeasured) it.status << alui::u (" | efeito medido: ") << rr.fxUsed;
                if ((rr.status == aln::stOk || rr.status == aln::stOkManual) && row.role != aln::roleRetInicio && rr.levelDb > -150.0f)
                    it.status << alui::u (" | nível ") << String (roundToInt (rr.levelDb)) << " dB";
                break;
            }

        items.push_back (it);
    }

    list.setItems (std::move (items));
    layoutList();
    repaint();
}

//==============================================================================
AlEditor::AlEditor (AlAudioProcessor& p) : AudioProcessorEditor (&p), proc (p)
{
    alui::style (titleLabel, 16.0f, alui::text, true);
    titleLabel.setText (alui::u ("Compensação Automática"), dontSendNotification);
    addAndMakeVisible (titleLabel);

    alui::style (roleLabel, 14.0f, alui::dimText);
    roleLabel.setText (alui::u ("Função:"), dontSendNotification);
    roleLabel.setJustificationType (Justification::centredRight);
    addAndMakeVisible (roleLabel);

    roleBox.addItem (alui::u ("Canal (1º insert do canal)"), 1);
    roleBox.addItem (alui::u ("Retorno: início (1º insert do aux)"), 2);
    roleBox.addItem (alui::u ("Retorno: fim (último insert do aux)"), 3);
    roleBox.addItem (alui::u ("Referência (aux onde tudo se soma)"), 4);
    roleBox.addItem (alui::u ("Envios (trilha que só alimenta auxes)"), 5);
    roleBox.setColour (ComboBox::backgroundColourId, alui::panel);
    roleBox.setColour (ComboBox::textColourId, alui::text);
    roleBox.setColour (ComboBox::outlineColourId, alui::line);
    roleAtt = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment> (proc.apvts, "role", roleBox);
    addAndMakeVisible (roleBox);

    setResizeLimits (420, 300, 1600, 1200);
    buildPanel();
    startTimerHz (10);
}

AlEditor::~AlEditor() { stopTimer(); }

void AlEditor::paint (Graphics& g)
{
    g.fillAll (alui::background);
    g.setColour (alui::line);
    g.fillRect (0, 44, getWidth(), 1);
}

void AlEditor::resized()
{
    auto r = getLocalBounds();
    auto top = r.removeFromTop (44).reduced (12, 8);
    titleLabel.setBounds (top.removeFromLeft (212));
    roleBox.setBounds (top.removeFromRight (258));
    roleLabel.setBounds (top);
    r.removeFromTop (1);

    if (delayPanel) delayPanel->setBounds (r);
    if (inicioPanel) inicioPanel->setBounds (r);
    if (refPanel) refPanel->setBounds (r);
}

void AlEditor::buildPanel()
{
    const int role = proc.getRole();
    shownRole = role;
    delayPanel.reset(); inicioPanel.reset(); refPanel.reset();

    if (role == aln::roleCanal || role == aln::roleRetFim)
    {
        delayPanel = std::make_unique<DelayPanel> (proc, role == aln::roleRetFim);
        addAndMakeVisible (*delayPanel);
        setResizable (false, false);
        setSize (560, role == aln::roleRetFim ? 610 : 470);
    }
    else if (role == aln::roleRetInicio || role == aln::roleEnvios)
    {
        inicioPanel = std::make_unique<InicioPanel> (proc, role == aln::roleEnvios);
        addAndMakeVisible (*inicioPanel);
        setResizable (false, false);
        setSize (560, 300);
    }
    else
    {
        refPanel = std::make_unique<ReferenciaPanel> (proc);
        addAndMakeVisible (*refPanel);
        setResizable (true, true);
        setSize (900, 640);
    }
    resized();
}

void AlEditor::timerCallback()
{
    if (proc.getRole() != shownRole)
        buildPanel();

    if (delayPanel) delayPanel->refresh();
    if (inicioPanel) inicioPanel->refresh();
    if (refPanel) refPanel->refresh();
}
