// Teste do plugin inteiro (processador + telas), sem host, em tempo real:
// três canais com latências diferentes, um bus com latência, um retorno de
// reverb (par início/fim) e a Referência. Mede pela Referência, confere os
// atrasos aplicados nos parâmetros e salva prints das telas em PNG.

#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include <random>
#include <thread>

using namespace juce;

namespace pflhost
{
    extern thread_local double       renderSampleTime;
    extern thread_local unsigned int renderTimeFlags;
}

static int failures = 0;
#define CHECK(cond, msg) do { if (! (cond)) { ++failures; std::cout << "FALHOU: " << msg << std::endl; } } while (0)

struct DLine
{
    std::vector<float> b; int w = 0, d;
    explicit DLine (int delay) : b (65536, 0.0f), d (delay) {}
    void run (float* x, int n) { for (int i = 0; i < n; ++i) { b[(size_t) w] = x[i]; x[i] = b[(size_t) ((w - d) & 65535)]; w = (w + 1) & 65535; } }
};

struct StereoLine
{
    DLine l, r;
    explicit StereoLine (int d) : l (d), r (d) {}
    void run (AudioBuffer<float>& b, int n) { l.run (b.getWritePointer (0), n); r.run (b.getWritePointer (1), n); }
};

static void pump (int ms) { MessageManager::getInstance()->runDispatchLoopUntil (ms); }

static void setParam (AlAudioProcessor& p, const String& id, float plain)
{
    if (auto* prm = p.apvts.getParameter (id))
        prm->setValueNotifyingHost (prm->convertTo0to1 (plain));
}

static Component* findById (Component& c, const String& id)
{
    if (c.getComponentID() == id) return &c;
    for (auto* ch : c.getChildren())
        if (auto* f = findById (*ch, id)) return f;
    return nullptr;
}

static void snapshot (AudioProcessorEditor& ed, const File& out)
{
    auto img = ed.createComponentSnapshot (ed.getLocalBounds(), true, 1.0f);
    out.deleteFile();
    FileOutputStream os (out);
    PNGImageFormat().writeImageToStream (img, os);
    std::cout << "print: " << out.getFullPathName() << " (" << img.getWidth() << "x" << img.getHeight() << ")" << std::endl;
}

int main (int argc, char** argv)
{
    ScopedJuceInitialiser_GUI gui;
    const double sr = 48000.0;
    const int n = 1024;
    const File outDir = argc > 1 ? File (argv[1]) : File::getCurrentWorkingDirectory();

    auto make = [&] (const String& track, int role)
    {
        auto p = std::make_unique<AlAudioProcessor>();
        AudioProcessor::TrackProperties tp; tp.name = track;
        p->updateTrackProperties (tp);
        setParam (*p, "role", (float) role);
        p->prepareToPlay (sr, n);
        return p;
    };

    auto chA = make ("VOZ", aln::roleCanal);          // -> BUS (200) -> Referência; envio para o REVERB
    auto chB = make ("GUITARRA", aln::roleCanal);     // plugin de 300 -> Referência
    auto chC = make ("BAIXO", aln::roleCanal);        // plugin de 1000 -> Referência
    auto chD = make ("PC (fader -inf)", aln::roleCanal);
    auto rIn = make ("REVERB", aln::roleRetInicio);
    auto rFim = make ("REVERB", aln::roleRetFim);
    auto ref = make ("LIVE", aln::roleReferencia);
    setParam (*chD, "delay", 555.0f);

    StereoLine latB (300), latC (1000), bus (200), revPre (900);
    std::mt19937 rng (3);
    MidiBuffer midi;
    pump (200);

    auto cycle = [&] (int64_t c)
    {
        pflhost::renderSampleTime = (double) (c * n);
        pflhost::renderTimeFlags = 1u;

        auto live = [&] (AudioBuffer<float>& b, float f)
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < n; ++i) b.setSample (ch, i, 0.05f * std::sin ((float) (c * n + i) * f));
        };

        AudioBuffer<float> a (2, n), b (2, n), cc (2, n), d (2, n), sum (2, n), rev (2, n);
        live (a, 0.01f); live (b, 0.02f); live (cc, 0.005f); live (d, 0.03f);
        sum.clear();

        chA->processBlock (a, midi);
        rev.makeCopyOf (a);                 // envio do canal A para o reverb
        bus.run (a, n);
        chB->processBlock (b, midi);
        latB.run (b, n);
        chC->processBlock (cc, midi);
        latC.run (cc, n);
        chD->processBlock (d, midi);
        d.clear();                          // fader em -inf

        rIn->processBlock (rev, midi);
        revPre.run (rev, n);
        rev.applyGain (0.3f);               // "reverb": pre-delay de 900, 100% molhado
        rFim->processBlock (rev, midi);

        for (int ch = 0; ch < 2; ++ch)
        {
            sum.addFrom (ch, 0, a, ch, 0, n);
            sum.addFrom (ch, 0, b, ch, 0, n);
            sum.addFrom (ch, 0, cc, ch, 0, n);
            sum.addFrom (ch, 0, rev, ch, 0, n);
        }
        ref->processBlock (sum, midi);
    };

    // Tempo real: um bloco a cada 21,3 ms, com as mensagens (timers) rodando.
    const auto period = std::chrono::nanoseconds ((int64_t) (1.0e9 * n / sr));
    auto next = std::chrono::steady_clock::now();
    int64_t c = 0;
    auto runFor = [&] (double seconds, std::function<bool()> stop = {})
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds ((int) (seconds * 1000));
        while (std::chrono::steady_clock::now() < end)
        {
            cycle (c++);
            next += period;
            while (std::chrono::steady_clock::now() < next) pump (1);
            if (stop && stop()) break;
        }
    };

    runFor (0.5);
    CHECK (ref->isLive() && chA->isLive(), "plugins deveriam estar vivos");

    // Prints antes de medir.
    {
        std::unique_ptr<AudioProcessorEditor> e (ref->createEditor()); runFor (0.3);
        snapshot (*e, outDir.getChildFile ("tela-referencia-antes.png"));
    }

    String err;
    CHECK (ref->startMeasurement (err), "não começou a medir: " << err);
    std::unique_ptr<AudioProcessorEditor> refEd (ref->createEditor());
    runFor (1.0);
    snapshot (*refEd, outDir.getChildFile ("tela-referencia-medindo.png"));
    runFor (20.0, [&] { return ref->getController() && ref->getController()->phase() == aln::phaseIdle; });
    runFor (0.6);

    auto* ctrl = ref->getController();
    CHECK (ctrl != nullptr && ctrl->error().empty(), "erro na medição: " << (ctrl ? ctrl->error() : std::string ("sem controlador")));
    const auto sum = ctrl->summary();
    std::cout << "referência " << sum.reference << " (" << sum.referenceName << "), método " << sum.method << std::endl;
    CHECK (sum.reference == 1000, "referência " << sum.reference);
    CHECK (sum.method == aln::methodCycle, "deveria medir por ciclos (tempo real)");
    CHECK (chA->getDelay() == 800, "VOZ atraso " << chA->getDelay());
    CHECK (chB->getDelay() == 700, "GUITARRA atraso " << chB->getDelay());
    CHECK (chC->getDelay() == 0, "BAIXO atraso " << chC->getDelay());
    CHECK (chD->getDelay() == 555, "PC (fader -inf) deveria manter 555, está " << chD->getDelay());
    CHECK (rFim->getDelay() == 200, "REVERB (fim) atraso " << rFim->getDelay());
    CHECK (ref->getRefHold() == 1000, "alvo guardado na Referência: " << ref->getRefHold());
    CHECK (chA->getLastResult().status == aln::stOk && chA->getLastResult().path == 200, "resultado salvo no canal VOZ");
    CHECK (chD->getLastResult().status == aln::stNotDetected, "PC deveria ficar como 'não chegou'");

    // O resultado fica salvo no estado do plugin (projeto).
    {
        MemoryBlock mb; chA->getStateInformation (mb);
        AlAudioProcessor copy; copy.setStateInformation (mb.getData(), (int) mb.getSize());
        CHECK (copy.getDelay() == 800 && copy.getLastResult().path == 200 && copy.getRole() == aln::roleCanal, "estado salvo/restaurado");
    }

    // Som voltou e o atraso de fato está no áudio (cópia nova do canal B com o mesmo atraso): impulso no canal B sai 700 depois.
    {
        AudioBuffer<float> imp (2, n); imp.clear();
        imp.setSample (0, 5, 1.0f); imp.setSample (1, 5, 1.0f);
        pflhost::renderTimeFlags = 0;
        chB->processBlock (imp, midi);
        AudioBuffer<float> z (2, n); z.clear();
        chB->processBlock (z, midi);
        float at = 0; int pos = -1;
        for (int i = 0; i < n; ++i) if (std::abs (imp.getSample (0, i)) > at) { at = std::abs (imp.getSample (0, i)); pos = i; }
        for (int i = 0; i < n; ++i) if (std::abs (z.getSample (0, i)) > at) { at = std::abs (z.getSample (0, i)); pos = n + i; }
        CHECK (pos == 705 && at > 0.99f, "impulso deveria sair na amostra 705, saiu em " << pos << " (" << at << ")");
    }

    next = std::chrono::steady_clock::now();
    runFor (0.4);
    snapshot (*refEd, outDir.getChildFile ("tela-referencia.png"));
    refEd.reset();
    { std::unique_ptr<AudioProcessorEditor> e (chA->createEditor()); runFor (0.4); snapshot (*e, outDir.getChildFile ("tela-canal.png")); }
    { std::unique_ptr<AudioProcessorEditor> e (rFim->createEditor()); runFor (0.4); snapshot (*e, outDir.getChildFile ("tela-retorno-fim.png")); }

    // Ajuste fino -1/+1 (só mouse): mexe exatamente uma amostra.
    {
        std::unique_ptr<AudioProcessorEditor> e (chA->createEditor()); runFor (0.2);
        const int before = chA->getDelay();
        auto* plus  = dynamic_cast<Button*> (findById (*e, "delayPlus"));
        auto* minus = dynamic_cast<Button*> (findById (*e, "delayMinus"));
        CHECK (plus != nullptr && minus != nullptr, "botões -1/+1 do atraso");
        if (plus != nullptr && minus != nullptr)
        {
            plus->triggerClick(); plus->triggerClick(); runFor (0.2);
            CHECK (chA->getDelay() == before + 2, "+1 +1: esperado " << before + 2 << ", ficou " << chA->getDelay());
            minus->triggerClick(); runFor (0.2);
            CHECK (chA->getDelay() == before + 1, "-1: esperado " << before + 1 << ", ficou " << chA->getDelay());
            minus->triggerClick(); runFor (0.2);
            CHECK (chA->getDelay() == before, "volta ao valor medido");
        }
        std::unique_ptr<AudioProcessorEditor> f (rFim->createEditor()); runFor (0.2);
        auto* fxp = dynamic_cast<Button*> (findById (*f, "fxPlus"));
        CHECK (fxp != nullptr, "botão +1 da latência do efeito");
        if (fxp != nullptr && fxp->isEnabled())
        {
            const float b = rFim->apvts.getRawParameterValue ("fxLat")->load();
            fxp->triggerClick(); runFor (0.2);
            CHECK ((int) rFim->apvts.getRawParameterValue ("fxLat")->load() == (int) b + 1, "fxLat +1");
            if (auto* fxm = dynamic_cast<Button*> (findById (*f, "fxMinus"))) { fxm->triggerClick(); runFor (0.2); }
        }
    }
    { std::unique_ptr<AudioProcessorEditor> e (rIn->createEditor()); runFor (0.4); snapshot (*e, outDir.getChildFile ("tela-retorno-inicio.png")); }

    // Desfazer.
    CHECK (ref->undoMeasurement(), "desfazer");
    pump (300);
    CHECK (chA->getDelay() == 0 && rFim->getDelay() == 0 && chD->getDelay() == 555, "desfazer: VOZ " << chA->getDelay() << ", REVERB " << rFim->getDelay());

    std::cout << (failures == 0 ? "TODOS OS TESTES PASSARAM" : "HOUVE FALHAS") << std::endl;
    return failures == 0 ? 0 : 1;
}
