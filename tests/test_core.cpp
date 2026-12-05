// Teste do núcleo do Alinhador com um "Logic de mentira":
// trilhas de entrada (relógio com -96 amostras, como o Logic mostrou), auxes,
// buses com latência, retornos de efeito (reverb com pre-delay, doubler com eco),
// compressão paralela, canal com fader em -inf e canal mudo.
// Confere os atrasos calculados com os valores que dão alinhamento exato.

#include <algorithm>
#include "../Source/AlCore.h"
#include <chrono>
#include <cstdio>
#include <functional>
#include <iostream>
#include <map>
#include <random>

using namespace aln;

static int failures = 0;
#define CHECK(cond, msg) do { if (! (cond)) { ++failures; std::cout << "FALHOU: " << msg << std::endl; } } while (0)

//==============================================================================
struct DelayLine
{
    std::vector<float> buf; int w = 0; int d = 0;
    explicit DelayLine (int delay) : buf (65536, 0.0f), d (delay) {}
    float tick (float x) { buf[(size_t) w] = x; float y = buf[(size_t) ((w - d) & 65535)]; w = (w + 1) & 65535; return y; }
};

struct Insert
{
    enum Kind { Eng, Lat, Reverb, Echo, Lpf, Haas, Gate } kind;
    float gEnv = 0.0f, gGain = 1.0f, gThr = 0.0f; double gOpen = 0, gTotal = 0;
    // passa-baixa (2 biquads por canal)
    double bq[2][2][5] {}; double st[2][2][2] {};
    int role = 0;
    int lat = 0;
    bool fxMeasure = false;
    // estado
    std::unique_ptr<Engine> eng;
    int slot = -1;
    int param = 0;            // parâmetro "Atraso"
    uint32_t cmdSeen = 0;
    std::vector<DelayLine> dl;
    std::vector<float> ir; std::vector<std::vector<float>> hist; int hpos = 0;
};

struct Node
{
    std::string name;
    bool input = false;
    std::vector<Insert> ins;
    float fader = 1.0f;
    bool mute = false;
    int out = -1;                        // índice do aux de destino, -1 = nenhum
    std::vector<std::pair<int, float>> sends;
    std::vector<std::vector<float>> acc; // entrada do aux no ciclo
};

static float db (float d) { return std::pow (10.0f, d / 20.0f); }

struct Sim
{
    std::vector<Node> nodes;
    std::map<std::string, int> idx;
    int n = 1024;
    double sr = 48000.0;
    int labelOffsetInput = -96;
    bool clockOk = true;
    bool bursts = false;         // reprodução: blocos em rajadas
    bool silentInputs = false;   // madrugada: entradas em silêncio digital
    std::string floorInput;      // ...menos esta, que tem o chiado de um DI ligado (-90 dBFS)
    bool skipSilentAux = true;   // como o Logic: aux sem nada chegando não é processado
    std::map<std::string, int> processedCycles;
    int64_t cycle = 0;
    int64_t wallNs = 1'000'000'000;
    std::mt19937 rng { 7 };
    Registry& reg = registry();
    int refSlot = -1;

    int add (const std::string& name, bool input)
    {
        Node nd; nd.name = name; nd.input = input;
        nodes.push_back (std::move (nd));
        idx[name] = (int) nodes.size() - 1;
        return (int) nodes.size() - 1;
    }

    Node& at (const std::string& name) { return nodes[(size_t) idx.at (name)]; }

    void eng (const std::string& node, int role, bool fxMeasure = false)
    {
        Insert in; in.kind = Insert::Eng; in.role = role; in.fxMeasure = fxMeasure;
        in.eng = std::make_unique<Engine>();
        in.eng->prepare (sr);
        in.slot = reg.claim();
        auto& s = reg.slots[in.slot];
        s.sampleRate.store (sr);
        s.role.store (role);
        s.setName (node.c_str());
        s.fxMeasure.store (fxMeasure ? 1 : 0);
        if (role == roleReferencia) refSlot = in.slot;
        at (node).ins.push_back (std::move (in));
    }

    void lat (const std::string& node, int samples)
    {
        Insert in; in.kind = Insert::Lat; in.lat = samples;
        in.dl.emplace_back (samples); in.dl.emplace_back (samples);
        at (node).ins.push_back (std::move (in));
    }

    void reverb (const std::string& node, int predelay, int length, uint32_t seed)
    {
        Insert in; in.kind = Insert::Reverb;
        in.ir.assign ((size_t) (predelay + length), 0.0f);
        std::mt19937 r (seed);
        std::normal_distribution<float> g (0.0f, 1.0f);
        for (int i = 0; i < length; ++i) in.ir[(size_t) (predelay + i)] = 0.05f * g (r) * std::exp (-4.0f * i / length);
        in.hist.assign (2, std::vector<float> (in.ir.size(), 0.0f));
        at (node).ins.push_back (std::move (in));
    }

    void echo (const std::string& node, int samples)
    {
        Insert in; in.kind = Insert::Echo; in.lat = samples;
        in.dl.emplace_back (samples); in.dl.emplace_back (samples);
        at (node).ins.push_back (std::move (in));
    }

    // Passa-baixa Butterworth de 4a ordem (como o F6 do BAIXO-LO, 278 Hz, 24 dB/oit).
    void lpf (const std::string& node, double fc)
    {
        Insert in; in.kind = Insert::Lpf;
        const double Qs[2] = { 0.5411961, 1.3065630 };
        for (int s = 0; s < 2; ++s)
        {
            const double w0 = 2.0 * 3.14159265358979 * fc / sr, cw = std::cos (w0), al = std::sin (w0) / (2.0 * Qs[s]);
            const double a0 = 1.0 + al;
            const double b0 = (1.0 - cw) / 2.0 / a0, b1 = (1.0 - cw) / a0, b2 = b0, a1 = -2.0 * cw / a0, a2 = (1.0 - al) / a0;
            for (int ch = 0; ch < 2; ++ch) { in.bq[ch][s][0] = b0; in.bq[ch][s][1] = b1; in.bq[ch][s][2] = b2; in.bq[ch][s][3] = a1; in.bq[ch][s][4] = a2; }
        }
        at (node).ins.push_back (std::move (in));
    }

    // Gate/expansor simples (como o do bx_console): abaixo do limiar, -20 dB.
    void gate (const std::string& node, float thresholdDb)
    {
        Insert in; in.kind = Insert::Gate; in.gThr = std::pow (10.0f, thresholdDb / 20.0f);
        at (node).ins.push_back (std::move (in));
    }

    // Sample Delay de efeito (Haas): atrasa só o lado direito.
    void haas (const std::string& node, int samples)
    {
        Insert in; in.kind = Insert::Haas; in.lat = samples;
        in.dl.emplace_back (samples);
        at (node).ins.push_back (std::move (in));
    }

    void route (const std::string& from, const std::string& to) { at (from).out = idx.at (to); }
    void send (const std::string& from, const std::string& to, float dB) { at (from).sends.push_back ({ idx.at (to), db (dB) }); }

    void releaseAll()
    {
        for (auto& nd : nodes) for (auto& in : nd.ins) if (in.slot >= 0) reg.release (in.slot);
    }

    // Um ciclo de áudio: processa todos os nós na ordem (fontes antes dos destinos).
    void runCycle()
    {
        for (auto& nd : nodes) { nd.acc.assign (2, std::vector<float> ((size_t) n, 0.0f)); }

        std::uniform_int_distribution<int> jitter (20'000, 300'000);
        const int64_t period = (int64_t) (1.0e9 * n / sr);
        int64_t t = bursts ? wallNs : (cycle * period + 1'000'000'000 + jitter (rng) * 2);

        std::vector<std::vector<float>> buf (2, std::vector<float> ((size_t) n));
        for (auto& nd : nodes)
        {
            if (nd.input)
            {
                for (int i = 0; i < n; ++i)   // "som ao vivo": seno + ruído baixinho
                {
                    const float v = silentInputs ? (nd.name == floorInput ? 3.0e-5f * ((float) (rng() % 1000) / 500.0f - 1.0f) : 0.0f) : 0.1f * std::sin ((float) (cycle * n + i) * 0.03f) + 0.01f * ((float) (rng() % 1000) / 500.0f - 1.0f);
                    buf[0][(size_t) i] = v; buf[1][(size_t) i] = v;
                }
            }
            else
            {
                buf = nd.acc;
                bool silent = true;
                for (auto& ch : buf) for (float v : ch) if (v != 0.0f) { silent = false; break; }
                if (skipSilentAux && silent)
                {
                    t += jitter (rng) / 4;
                    continue;   // o Logic não processa: nem os plugins do aux rodam
                }
            }
            processedCycles[nd.name]++;

            float* io[2] = { buf[0].data(), buf[1].data() };
            const double label = (double) (cycle * n + (nd.input ? labelOffsetInput : 0));

            for (auto& in : nd.ins)
            {
                switch (in.kind)
                {
                    case Insert::Eng:
                        t += jitter (rng);
                        in.eng->process (io, 2, n, label, clockOk, t, reg, in.slot, in.role, in.param);
                        break;
                    case Insert::Lat:
                    case Insert::Echo:
                        for (int ch = 0; ch < 2; ++ch)
                            for (int i = 0; i < n; ++i) io[ch][i] = in.dl[(size_t) ch].tick (io[ch][i]);
                        break;
                    case Insert::Lpf:
                        for (int ch = 0; ch < 2; ++ch)
                            for (int i = 0; i < n; ++i)
                            {
                                double x = io[ch][i];
                                for (int s = 0; s < 2; ++s)
                                {
                                    const double* b = in.bq[ch][s]; double* z = in.st[ch][s];
                                    const double yv = b[0] * x + z[0];
                                    z[0] = b[1] * x - b[3] * yv + z[1];
                                    z[1] = b[2] * x - b[4] * yv;
                                    x = yv;
                                }
                                io[ch][i] = (float) x;
                            }
                        break;
                    case Insert::Gate:
                    {
                        const float att = 1.0f - std::exp (-1.0f / (0.002f * (float) sr));
                        const float rel = 1.0f - std::exp (-1.0f / (0.050f * (float) sr));
                        for (int i = 0; i < n; ++i)
                        {
                            const float x = 0.5f * (std::abs (io[0][i]) + std::abs (io[1][i]));
                            in.gEnv += (x > in.gEnv ? att : rel) * (x - in.gEnv);
                            const float target = in.gEnv * 1.41f >= in.gThr ? 1.0f : 0.01f;   // ~RMS; fechado: -40 dB
                            in.gGain += 0.01f * (target - in.gGain);
                            io[0][i] *= in.gGain; io[1][i] *= in.gGain;
                            in.gTotal += 1; if (target > 0.5f) in.gOpen += 1;
                        }
                        break;
                    }
                    case Insert::Haas:
                        for (int i = 0; i < n; ++i) io[1][i] = in.dl[0].tick (io[1][i]);
                        break;
                    case Insert::Reverb:
                    {
                        const int L = (int) in.ir.size();
                        for (int ch = 0; ch < 2; ++ch)
                        {
                            auto& h = in.hist[(size_t) ch];
                            int pos = in.hpos;
                            for (int i = 0; i < n; ++i)
                            {
                                h[(size_t) pos] = io[ch][i];
                                double y = 0.0;
                                // convolução esparsa: só taps a cada 7 amostras (rápido e suficiente)
                                for (int k = 0; k < L; k += 13) y += in.ir[(size_t) k] * h[(size_t) ((pos - k + L) % L)];
                                io[ch][i] = (float) y;
                                pos = (pos + 1) % L;
                            }
                            if (ch == 1) in.hpos = pos;
                        }
                        break;
                    }
                }
            }

            const float g = nd.mute ? 0.0f : nd.fader;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < n; ++i)
                {
                    const float v = io[ch][i] * g;
                    if (nd.out >= 0) nodes[(size_t) nd.out].acc[(size_t) ch][(size_t) i] += v;
                    for (auto& s : nd.sends) nodes[(size_t) s.first].acc[(size_t) ch][(size_t) i] += v * s.second;
                }

            t += jitter (rng);
        }

        if (! bursts) wallNs = t;
        ++cycle;
    }

    // O que o timer de cada plugin faz: publica ajustes e aplica comandos.
    void timers()
    {
        for (auto& nd : nodes)
            for (auto& in : nd.ins)
            {
                if (in.kind != Insert::Eng) continue;
                auto& s = reg.slots[in.slot];
                const uint32_t c = s.cmdSeq.load();
                if (c != in.cmdSeen) { in.cmdSeen = c; in.param = s.cmdDelay.load(); }
                s.delay.store (in.param);
            }
    }

    Insert* findEng (const std::string& node, int role)
    {
        for (auto& in : at (node).ins) if (in.kind == Insert::Eng && in.role == role) return &in;
        return nullptr;
    }

    int delayOf (const std::string& node, int role) { auto* e = findEng (node, role); return e ? e->param : -1; }
};

// Roda uma medição completa. Devolve as linhas do controlador.
static std::vector<Controller::Row> measure (Sim& sim, Controller& ctrl, std::string& err, MeasResult& summary, int refHold = 0)
{
    // aquecimento: todos ficam "vivos"
    for (int i = 0; i < 30; ++i) { sim.runCycle(); sim.timers(); }

    if (! ctrl.start (sim.refSlot, sim.wallNs, err, refHold))
        return {};

    const auto t0 = std::chrono::steady_clock::now();
    int cycles = 0;
    while (ctrl.phase() != phaseIdle)
    {
        if (sim.bursts)
        {
            // reprodução: 4 blocos de uma vez, depois espera
            for (int b = 0; b < 4; ++b) sim.runCycle();
            sim.wallNs += (int64_t) (4 * 1.0e9 * sim.n / sim.sr);
        }
        else
        {
            sim.runCycle();
        }
        ++cycles;
        if (cycles % 2 == 0) { ctrl.tick (sim.wallNs, 1700000000000LL); sim.timers(); }
        if (ctrl.phase() == phaseAnalyzing) std::this_thread::sleep_for (std::chrono::milliseconds (2));
        if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds (120)) { err = "tempo esgotado"; break; }
    }
    for (int i = 0; i < 20; ++i) { sim.runCycle(); sim.timers(); }
    summary = ctrl.summary();
    if (err.empty()) err = ctrl.error();
    return ctrl.rows();
}

static const Controller::Row* rowOf (const std::vector<Controller::Row>& rows, const std::string& name, int role)
{
    for (auto& r : rows) if (r.name == name && r.role == role) return &r;
    return nullptr;
}

//==============================================================================
// Topologia parecida com o template (simplificada).
static void buildTemplate (Sim& s)
{
    for (auto nm : { "BUMBO", "TOM-1", "CAIXA-TOP", "CAIXA-ARO", "GUITARRA", "BACK", "CORAL", "BAIXO-IN", "PC VIDEO", "MUDO" })
        s.add (nm, true);
    for (auto nm : { "BAIXO-LO", "BAIXO-HI", "CAIXA-BUS", "BAT-BUS", "BAIXO-BUS", "EF-BACK", "VOCAL-BUS", "COMP", "BAT-COMP",
                     "VOCAIS", "AMB-ORQ", "HARMONICS", "BAT+BAIX", "REV-VOZ", "EF-BANDA", "PLATE-BANDA", "EF-BAT", "EF-B-PLATE",
                     "M-FXS", "LIVE" })
        s.add (nm, false);

    // Canais (Alinhador no 1º insert).
    s.eng ("BUMBO", roleCanal);     s.lat ("BUMBO", 1113);           s.route ("BUMBO", "BAT-BUS");
    s.send ("BUMBO", "EF-BANDA", -23.6f); s.send ("BUMBO", "BAT-COMP", 0); s.send ("BUMBO", "EF-B-PLATE", -20.4f);
    s.eng ("TOM-1", roleCanal);                                       s.route ("TOM-1", "BAT-BUS");
    s.send ("TOM-1", "EF-BANDA", -15.6f); s.send ("TOM-1", "BAT-COMP", 0); s.send ("TOM-1", "EF-B-PLATE", -21.8f);
    s.eng ("CAIXA-TOP", roleCanal); s.lat ("CAIXA-TOP", 1113);       s.route ("CAIXA-TOP", "CAIXA-BUS");
    s.send ("CAIXA-TOP", "EF-BAT", -11.2f);
    s.eng ("CAIXA-ARO", roleCanal); s.lat ("CAIXA-ARO", 64);         s.route ("CAIXA-ARO", "CAIXA-BUS");
    s.send ("CAIXA-ARO", "EF-BANDA", -5.1f); s.send ("CAIXA-ARO", "EF-BAT", -9.1f);
    s.eng ("GUITARRA", roleCanal);                                    s.route ("GUITARRA", "HARMONICS");
    s.send ("GUITARRA", "EF-BANDA", -24.2f); s.send ("GUITARRA", "PLATE-BANDA", -17.6f);
    s.eng ("BACK", roleCanal);      s.lat ("BACK", 160);             s.route ("BACK", "VOCAL-BUS");
    s.send ("BACK", "REV-VOZ", -5.5f); s.send ("BACK", "EF-BACK", 0);
    s.eng ("CORAL", roleCanal);     s.lat ("CORAL", 100);            s.route ("CORAL", "AMB-ORQ");
    s.send ("CORAL", "REV-VOZ", -14.1f);
    s.send ("BAIXO-IN", "BAIXO-LO", -1.2f); s.send ("BAIXO-IN", "BAIXO-HI", 0);   // sem saída
    s.eng ("PC VIDEO", roleCanal);  s.route ("PC VIDEO", "LIVE"); s.at ("PC VIDEO").fader = 0.0f;   // -inf
    s.eng ("MUDO", roleCanal);      s.route ("MUDO", "VOCAL-BUS"); s.at ("MUDO").mute = true;

    // Baixos: auxes que funcionam como canais.
    s.eng ("BAIXO-LO", roleCanal);  s.lat ("BAIXO-LO", 2304); s.lat ("BAIXO-LO", 64); s.route ("BAIXO-LO", "BAIXO-BUS");
    s.eng ("BAIXO-HI", roleCanal);  s.lat ("BAIXO-HI", 96);                         s.route ("BAIXO-HI", "BAIXO-BUS");

    // Buses.
    s.lat ("CAIXA-BUS", 129); s.route ("CAIXA-BUS", "BAT-BUS"); s.send ("CAIXA-BUS", "BAT-COMP", 0); s.send ("CAIXA-BUS", "EF-B-PLATE", -16.4f);
    s.lat ("BAT-BUS", 64);    s.route ("BAT-BUS", "BAT+BAIX");  s.send ("BAT-BUS", "EF-BANDA", -27.1f);
    s.lat ("BAIXO-BUS", 64);  s.route ("BAIXO-BUS", "BAT+BAIX");
    s.route ("VOCAL-BUS", "VOCAIS"); s.send ("VOCAL-BUS", "COMP", 0);
    for (auto nm : { "VOCAIS", "AMB-ORQ", "HARMONICS", "BAT+BAIX", "M-FXS" }) { s.lat (nm, 44); s.route (nm, "LIVE"); }

    // Paralelos e efeitos.
    s.eng ("BAT-COMP", roleRetInicio); s.lat ("BAT-COMP", 64); s.eng ("BAT-COMP", roleRetFim, true); s.route ("BAT-COMP", "BAT+BAIX");
    s.at ("BAT-COMP").fader = db (-11.2f);
    s.eng ("COMP", roleRetInicio); s.eng ("COMP", roleRetFim, true); s.route ("COMP", "VOCAIS"); s.at ("COMP").fader = db (-12.8f);
    s.eng ("EF-BACK", roleRetInicio); s.echo ("EF-BACK", 600); s.eng ("EF-BACK", roleRetFim); s.route ("EF-BACK", "VOCAL-BUS");
    uint32_t seed = 11;
    for (auto nm : { "REV-VOZ", "EF-BANDA", "PLATE-BANDA", "EF-BAT", "EF-B-PLATE" })
    {
        s.eng (nm, roleRetInicio); s.reverb (nm, 1000, 3000, seed++); s.eng (nm, roleRetFim); s.route (nm, "M-FXS");
    }

    s.eng ("LIVE", roleReferencia); s.lat ("LIVE", 2304); s.lat ("LIVE", 64);
}

static void checkTemplate (Sim& sim, const std::vector<Controller::Row>& rows, const MeasResult& sum, const char* label)
{
    std::cout << "-- " << label << ": método " << (sum.method == methodCycle ? "ciclos" : sum.method == methodClock ? "relógio" : "?")
              << ", referência " << sum.reference << " (" << sum.referenceName << ")" << std::endl;

    const std::map<std::string, int> path {
        { "BUMBO", 1113 + 64 + 44 }, { "TOM-1", 64 + 44 }, { "CAIXA-TOP", 1113 + 129 + 64 + 44 },
        { "CAIXA-ARO", 64 + 129 + 64 + 44 }, { "GUITARRA", 44 }, { "BACK", 160 + 44 }, { "CORAL", 100 + 44 },
        { "BAIXO-LO", 2304 + 64 + 64 + 44 }, { "BAIXO-HI", 96 + 64 + 44 } };
    const int ref = 2476;

    CHECK (sum.reference == ref, label << ": referência " << sum.reference << " (esperado " << ref << ")");
    CHECK (sum.referenceName == "BAIXO-LO", label << ": canal mais lento " << sum.referenceName);

    for (auto& [name, p] : path)
    {
        const auto* r = rowOf (rows, name, roleCanal);
        CHECK (r != nullptr, label << ": sem linha para " << name);
        if (! r) continue;
        CHECK (r->res.status == stOk, label << ": " << name << " status " << statusText (r->res.status));
        CHECK (r->res.path == p, label << ": " << name << " caminho " << r->res.path << " (esperado " << p << ")");
        CHECK (sim.delayOf (name, roleCanal) == ref - p, label << ": " << name << " atraso " << sim.delayOf (name, roleCanal) << " (esperado " << ref - p << ")");
        CHECK ((r->res.flags & flagTwoPaths) == 0, label << ": " << name << " acusou dois caminhos (lag " << r->res.secondLag << ")");
    }

    for (auto nm : { "PC VIDEO", "MUDO" })
    {
        const auto* r = rowOf (rows, nm, roleCanal);
        CHECK (r && r->res.status == stNotDetected, label << ": " << nm << " deveria ser 'não chegou'");
        CHECK (sim.delayOf (nm, roleCanal) == 777, label << ": " << nm << " atraso deveria continuar 777, está " << sim.delayOf (nm, roleCanal));
    }

    // Retornos: valores do plano manual (v2) e os que zeram.
    const std::map<std::string, int> ret { { "EF-BAT", 193 }, { "EF-B-PLATE", 64 }, { "BAT-COMP", 0 }, { "COMP", 0 },
                                           { "EF-BACK", 0 }, { "REV-VOZ", 0 }, { "PLATE-BANDA", 0 } };
    for (auto& [name, d] : ret)
    {
        const auto* r = rowOf (rows, name, roleRetFim);
        CHECK (r != nullptr, label << ": sem linha do retorno " << name);
        if (! r) continue;
        CHECK (r->res.status == stOk, label << ": retorno " << name << " status " << statusText (r->res.status));
        CHECK (sim.delayOf (name, roleRetFim) == d, label << ": retorno " << name << " atraso " << sim.delayOf (name, roleRetFim) << " (esperado " << d << ")");
        if (std::string (name) == "BAT-COMP" || std::string (name) == "COMP")
            CHECK ((r->res.flags & flagFxMeasured) != 0 && r->res.fxUsed == (std::string (name) == "BAT-COMP" ? 64 : 0),
                   label << ": " << name << " latência do efeito medida = " << r->res.fxUsed);
    }

    const auto* band = rowOf (rows, "EF-BANDA", roleRetFim);
    CHECK (band && (band->res.flags & flagSpread) != 0 && band->res.spreadMin == 0 && band->res.spreadMax == 193,
           label << ": EF-BANDA deveria avisar caminhos secos diferentes (0..193), veio " << (band ? band->res.spreadMin : -1) << ".." << (band ? band->res.spreadMax : -1));
    std::cout << "   EF-BANDA: atraso " << sim.delayOf ("EF-BANDA", roleRetFim) << " (mediana ponderada; secos de "
              << (band ? band->res.spreadMin : 0) << " a " << (band ? band->res.spreadMax : 0) << ")" << std::endl;

    for (auto& r : rows)
        if (r.role == roleCanal || r.role == roleRetFim)
            std::printf ("   %-12s %-16s caminho %5d  atraso %5d  nível %6.1f dB  %s\n", r.name.c_str(), roleName (r.role), r.res.path,
                         r.res.newDelay, r.res.levelDb, statusText (r.res.status));

    CHECK (registry().phase.load() == phaseIdle, label << ": medição não voltou ao estado normal");
}

static void setManualDelays (Sim& sim, int v)
{
    for (auto nm : { "PC VIDEO", "MUDO" }) sim.findEng (nm, roleCanal)->param = v;
}

int main()
{
    // 1) Ao vivo: blocos de 1024 no ritmo do áudio, entradas com relógio -96.
    {
        Sim sim; buildTemplate (sim); setManualDelays (sim, 777);
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum);
        CHECK (err.empty(), "ao vivo: erro " << err);
        checkTemplate (sim, rows, sum, "ao vivo");
        CHECK (sum.method == methodCycle, "ao vivo deveria usar ciclos");

        // Depois de medir: o som volta e os canais estão alinhados de fato.
        float g = 0;
        for (auto& nd : sim.nodes) for (auto& in : nd.ins) if (in.kind == Insert::Eng) g += in.eng->currentMuteGain();
        CHECK (g > 0, "som não voltou");

        // Desfazer: volta aos atrasos anteriores.
        CHECK (ctrl.undo(), "desfazer");
        sim.timers();
        CHECK (sim.delayOf ("BUMBO", roleCanal) == 0 && sim.delayOf ("EF-BAT", roleRetFim) == 0, "desfazer não voltou os atrasos");
        sim.releaseAll();
    }

    // 2) Ao vivo com o transporte parado (sample time congelado/inválido).
    {
        Sim sim; buildTemplate (sim); setManualDelays (sim, 777); sim.clockOk = false;
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum);
        CHECK (err.empty(), "sem relógio: erro " << err);
        checkTemplate (sim, rows, sum, "ao vivo sem relógio");
        sim.releaseAll();
    }

    // 3) Reprodução: blocos de 2048 em rajadas, relógio do Logic igual para todos.
    {
        Sim sim; buildTemplate (sim); setManualDelays (sim, 777); sim.n = 2048; sim.bursts = true; sim.labelOffsetInput = 0;
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum);
        CHECK (err.empty(), "reprodução: erro " << err);
        checkTemplate (sim, rows, sum, "reprodução");
        CHECK (sum.method == methodClock, "reprodução deveria usar o relógio");
        sim.releaseAll();
    }

    // 3b) Madrugada: entradas em silêncio digital, então o Logic não processa
    //     nenhum aux (nem a Referência) antes de medir. A medição tem que acordar tudo.
    {
        Sim sim; buildTemplate (sim); setManualDelays (sim, 777); sim.silentInputs = true; sim.floorInput = "BAIXO-IN";
        for (int i = 0; i < 30; ++i) { sim.runCycle(); sim.timers(); }
        CHECK (sim.processedCycles["REV-VOZ"] == 0 && sim.processedCycles["EF-BAT"] == 0 && sim.processedCycles["VOCAIS"] == 0, "com as vozes em silêncio, os auxes delas não deveriam rodar");
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum);
        CHECK (err.empty(), "madrugada: erro " << err);
        checkTemplate (sim, rows, sum, "madrugada (auxes acordam na medição)");
        sim.releaseAll();
    }

    // 3c) Silêncio digital absoluto, até no BAIXO-IN: os auxes de baixo (que só recebem
    //     envios do BAIXO-IN, sem plugin) não rodam e são avisados; o resto mede certo.
    {
        Sim sim; buildTemplate (sim); setManualDelays (sim, 777); sim.silentInputs = true;
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum);
        CHECK (err.empty(), "silêncio total: erro " << err);
        for (auto nm : { "BAIXO-LO", "BAIXO-HI" })
        {
            const auto* r = rowOf (rows, nm, roleCanal);
            CHECK (r && r->res.status == stNotProcessed, "silêncio total: " << nm << " deveria ser 'não processado'");
        }
        CHECK (sum.reference == 1350 && sim.delayOf ("TOM-1", roleCanal) == 1350 - 108 && sim.delayOf ("EF-BAT", roleRetFim) == 193,
               "silêncio total: os outros deveriam medir certo (ref " << sum.reference << ")");
        sim.releaseAll();
    }

    // 3d) Captura com buraco (o Logic parou de processar no meio) é recusada.
    {
        Sim sim; buildTemplate (sim); sim.silentInputs = true;
        // Desliga o chiado tirando a parte do canal: um aux "retorno" sem par alimentado só por silêncio
        // não chega a rodar; aqui só conferimos que a análise recusa capturas com buracos.
        Capture c; c.reset (10000, 64);
        c.started = true; c.localStart = 0;
        for (int b = 0; b < 8; ++b) { c.blocks[(size_t) b] = { (int64_t) b * 1024, (int64_t) (b < 4 ? b : b + 3) * 21'333'333LL, 0.0, 1024, 0 }; }
        c.numBlocks = 8; c.written = 8 * 1024;
        CHECK (! captureContinuous (c, methodCycle, 48000.0, 0, 6000), "captura com buraco deveria ser recusada");
        CHECK (captureContinuous (c, methodCycle, 48000.0, 0, 3000), "trecho contínuo deveria ser aceito");
        // Com relógio: bloco atrasado (sem pular) passa; bloco pulado (salto no relógio) é recusado.
        Capture d = c;
        for (int b = 0; b < 8; ++b) { d.blocks[(size_t) b].clockOk = 1; d.blocks[(size_t) b].clock = 1024.0 * b; }
        CHECK (captureContinuous (d, methodCycle, 48000.0, 0, 6000), "bloco só atrasado não é buraco");
        d.blocks[5].clock += 1024.0; d.blocks[6].clock += 1024.0; d.blocks[7].clock += 1024.0;
        CHECK (! captureContinuous (d, methodCycle, 48000.0, 0, 6000), "salto no relógio é buraco");
        sim.releaseAll();
    }

    // 3e) O canal mais lento (BAIXO-LO) está mudo. Com o alvo guardado (2476), os
    //     outros ficam com os mesmos atrasos de antes e o BAIXO-LO continua alinhado.
    {
        Sim sim; buildTemplate (sim); setManualDelays (sim, 777);
        sim.findEng ("BAIXO-LO", roleCanal)->param = 0;   // alinhado ao alvo 2476
        sim.at ("BAIXO-LO").mute = true;
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum, 2476);
        CHECK (err.empty(), "alvo guardado: erro " << err);
        CHECK (sum.reference == 2476 && sum.usedHold && sum.measuredMax == 1350 && sum.notMeasured == 3,
               "alvo guardado: referência " << sum.reference << " medido " << sum.measuredMax << " não medidos " << sum.notMeasured);
        CHECK (sim.delayOf ("TOM-1", roleCanal) == 2476 - 108 && sim.delayOf ("CAIXA-TOP", roleCanal) == 1126 && sim.delayOf ("BAIXO-LO", roleCanal) == 0,
               "alvo guardado: atrasos TOM-1 " << sim.delayOf ("TOM-1", roleCanal) << " CAIXA-TOP " << sim.delayOf ("CAIXA-TOP", roleCanal));
        CHECK (sim.delayOf ("EF-BAT", roleRetFim) == 193, "alvo guardado: EF-BAT " << sim.delayOf ("EF-BAT", roleRetFim));
        sim.releaseAll();
    }

    // 3h) Silêncio total, mas com uma Compensação (Canal, automático desligado, atraso 0)
    //     no BAIXO-IN: o chiado dela pelos envios acorda os auxes de baixo, que passam
    //     a ser medidos. O próprio BAIXO-IN não chega (os auxes calam a entrada) e,
    //     por estar no manual, não conta como canal faltando.
    {
        Sim sim; buildTemplate (sim); sim.silentInputs = true;
        sim.at ("PC VIDEO").fader = 1.0f; sim.at ("MUDO").mute = false;
        {   // insere no 1º insert do BAIXO-IN
            sim.eng ("BAIXO-IN", roleEnvios);
            auto& ins = sim.at ("BAIXO-IN").ins;
            std::rotate (ins.begin(), ins.end() - 1, ins.end());
        }
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum, 3000);
        CHECK (err.empty(), "baixo com chiado: erro " << err);
        const auto* lo = rowOf (rows, "BAIXO-LO", roleCanal);
        const auto* hi = rowOf (rows, "BAIXO-HI", roleCanal);
        const auto* in = rowOf (rows, "BAIXO-IN", roleCanal);
        CHECK (lo && lo->res.status == stOk && lo->res.path == 2476, "baixo com chiado: BAIXO-LO " << (lo ? statusText (lo->res.status) : "?") << " caminho " << (lo ? lo->res.path : -1));
        CHECK (hi && hi->res.status == stOk && hi->res.path == 204, "baixo com chiado: BAIXO-HI " << (hi ? statusText (hi->res.status) : "?") << " caminho " << (hi ? hi->res.path : -1));
        CHECK (in == nullptr, "baixo com chiado: a trilha de Envios não deveria entrar na lista");
        CHECK (sum.reference == 2476 && sum.referenceName == "BAIXO-LO" && ! sum.usedHold && sum.notMeasured == 0,
               "baixo com chiado: referência " << sum.reference << " (" << sum.referenceName << ") não medidos " << sum.notMeasured);
        CHECK (sim.delayOf ("BAIXO-LO", roleCanal) == 0 && sim.delayOf ("BAIXO-HI", roleCanal) == 2476 - 204,
               "baixo com chiado: atrasos LO " << sim.delayOf ("BAIXO-LO", roleCanal) << " HI " << sim.delayOf ("BAIXO-HI", roleCanal));
        CHECK (sim.delayOf ("TOM-1", roleCanal) == 2476 - 108 && sim.delayOf ("EF-BAT", roleRetFim) == 193, "baixo com chiado: os outros");
        std::cout << "-- baixo com chiado (Envios no BAIXO-IN): referência " << sum.reference << " (" << sum.referenceName << ")" << std::endl;
        sim.releaseAll();
    }

    // 3i) BAIXO-LO com passa-baixa forte (só graves): a correlação direta fica fraca,
    //     o plano B (resposta do caminho) mede. O pico da resposta inclui o atraso de
    //     grupo do filtro (alguns ms em grave), então aceita uma folga.
    {
        Sim sim; buildTemplate (sim);
        sim.at ("PC VIDEO").fader = 1.0f; sim.at ("MUDO").mute = false;
        {   // passa-baixa logo depois da Compensação do BAIXO-LO
            sim.lpf ("BAIXO-LO", 278.0);
            auto& ins = sim.at ("BAIXO-LO").ins;
            std::rotate (ins.begin() + 1, ins.end() - 1, ins.end());
        }
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum, 2476);
        const auto* lo = rowOf (rows, "BAIXO-LO", roleCanal);
        std::cout << "-- passa-baixa: BAIXO-LO " << (lo ? statusText (lo->res.status) : "?") << " caminho " << (lo ? lo->res.path : -1)
                  << ((lo && (lo->res.flags & flagFiltered)) ? " (plano B)" : "") << ", referência " << sum.reference << std::endl;
        CHECK (lo && lo->res.status == stOk && lo->res.path >= 2476 && lo->res.path <= 2476 + 150,
               "passa-baixa: BAIXO-LO deveria medir perto de 2476, veio " << (lo ? lo->res.path : -1));
        CHECK (sum.notMeasured == 0 && ! sum.usedHold, "passa-baixa: não medidos " << sum.notMeasured);
        CHECK (sim.delayOf ("TOM-1", roleCanal) == sum.reference - 108, "passa-baixa: TOM-1 " << sim.delayOf ("TOM-1", roleCanal));
        sim.releaseAll();
    }

    // 3k) Filtragem ainda mais forte (passa-baixa de 8a ordem em 120 Hz): só o plano B mede.
    {
        Sim sim; buildTemplate (sim);
        sim.at ("PC VIDEO").fader = 1.0f; sim.at ("MUDO").mute = false;
        {
            sim.lpf ("BAIXO-LO", 120.0); sim.lpf ("BAIXO-LO", 120.0);
            auto& ins = sim.at ("BAIXO-LO").ins;
            std::rotate (ins.begin() + 1, ins.end() - 2, ins.end());
        }
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum, 2476);
        const auto* lo = rowOf (rows, "BAIXO-LO", roleCanal);
        std::cout << "-- passa-baixa forte: BAIXO-LO " << (lo ? statusText (lo->res.status) : "?") << " caminho " << (lo ? lo->res.path : -1)
                  << ((lo && (lo->res.flags & flagFiltered)) ? " (plano B)" : "") << std::endl;
        CHECK (lo && lo->res.status == stOk && lo->res.path >= 2476 && lo->res.path <= 2476 + 600,
               "passa-baixa forte: BAIXO-LO veio " << (lo ? lo->res.path : -1));
        sim.releaseAll();
    }

    // 3j) Haas no canal (Sample Delay de efeito atrasando um lado): vale o caminho que
    //     chega primeiro; o atraso do Haas fica como está.
    {
        Sim sim; buildTemplate (sim); setManualDelays (sim, 777);
        sim.haas ("GUITARRA", 1262);
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum);
        const auto* g = rowOf (rows, "GUITARRA", roleCanal);
        std::cout << "-- Haas: GUITARRA caminho " << (g ? g->res.path : -1) << " segundo " << (g ? g->res.secondLag : -1) << std::endl;
        CHECK (g && g->res.status == stOk && g->res.path == 44 && (g->res.flags & flagTwoPaths) != 0 && (g->res.flags & flagHaas) != 0,
               "Haas: GUITARRA deveria medir o seco (44), veio " << (g ? g->res.path : -1));
        CHECK (sum.reference == 2476 && sim.delayOf ("GUITARRA", roleCanal) == 2476 - 44, "Haas: atraso GUITARRA " << sim.delayOf ("GUITARRA", roleCanal));
        sim.releaseAll();
    }

    // 3l) Gate depois de um passa-baixa forte (BAIXO-LO do template: F6 em 278 Hz e o
    //     expansor do bx_console): o ruído de teste não abre o gate e o canal fica sem
    //     medir. O alvo guardado mantém todo mundo alinhado com ele.
    {
        Sim sim; buildTemplate (sim); sim.silentInputs = true;   // baixo em silêncio
        sim.at ("PC VIDEO").fader = 1.0f; sim.at ("MUDO").mute = false;
        {
            sim.eng ("BAIXO-IN", roleEnvios);
            sim.lpf ("BAIXO-LO", 278.0); sim.gate ("BAIXO-LO", -28.0f);
            auto& ins = sim.at ("BAIXO-LO").ins;
            std::rotate (ins.begin() + 1, ins.end() - 2, ins.end());
        }
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum, 2476);
        const auto* lo = rowOf (rows, "BAIXO-LO", roleCanal);
        std::cout << "-- gate: BAIXO-LO " << (lo ? statusText (lo->res.status) : "?") << ", referência " << sum.reference
                  << (sum.usedHold ? " (alvo guardado)" : "") << std::endl;
        CHECK (lo && lo->res.status == stNotDetected && sum.usedHold && sum.reference == 2476
               && sim.delayOf ("TOM-1", roleCanal) == 2476 - 108 && sim.delayOf ("BAIXO-LO", roleCanal) == 0,
               "gate: o alvo guardado deveria manter 2476, veio " << sum.reference);
        sim.releaseAll();
    }

    // 3o) Canal com Haas que manda para um retorno: o envio também chega pelos dois lados;
    //     a conta do retorno usa o mesmo lado do seco e o retorno continua em 0.
    {
        Sim sim; buildTemplate (sim); setManualDelays (sim, 777);
        sim.haas ("CORAL", 1262);
        { auto& ins = sim.at ("CORAL").ins; std::rotate (ins.begin() + 1, ins.end() - 1, ins.end()); }   // depois da Compensação
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum);
        const auto* rv = rowOf (rows, "REV-VOZ", roleRetFim);
        const auto* co = rowOf (rows, "CORAL", roleCanal);
        std::cout << "-- Haas no envio: CORAL caminho " << (co ? co->res.path : -1) << ((co && (co->res.flags & flagHaas)) ? " (Haas)" : "")
                  << ", REV-VOZ atraso " << sim.delayOf ("REV-VOZ", roleRetFim) << " secos " << (rv ? rv->res.spreadMin : 0) << ".." << (rv ? rv->res.spreadMax : 0) << std::endl;
        CHECK (co && co->res.path == 144 && (co->res.flags & flagHaas) != 0, "Haas no envio: CORAL " << (co ? co->res.path : -1));
        CHECK (rv && sim.delayOf ("REV-VOZ", roleRetFim) == 0 && rv->res.spreadMin > -100, "Haas no envio: REV-VOZ secos " << (rv ? rv->res.spreadMin : 0));
        sim.releaseAll();
    }

    // 3m) Aux paralelo SEM o par de Retorno, mais rápido que o seco: os dois caminhos
    //     aparecem nos dois lados, então não é Haas. Vale o mais forte (o seco) e avisa.
    {
        Sim sim; buildTemplate (sim); setManualDelays (sim, 777);
        sim.add ("PAR-SEM", false);
        // o nó novo precisa ser processado antes do LIVE: move para antes dele
        {
            auto nd = std::move (sim.nodes.back()); sim.nodes.pop_back();
            const int liveIdx = sim.idx.at ("LIVE");
            sim.nodes.insert (sim.nodes.begin() + liveIdx, std::move (nd));
            sim.idx.clear(); for (size_t k = 0; k < sim.nodes.size(); ++k) sim.idx[sim.nodes[k].name] = (int) k;
            for (auto& n2 : sim.nodes) { if (n2.out >= liveIdx) n2.out++; for (auto& s2 : n2.sends) if (s2.first >= liveIdx) s2.first++; }
        }
        sim.route ("PAR-SEM", "LIVE");
        sim.send ("BACK", "PAR-SEM", -6.0f);
        sim.lat ("VOCAL-BUS", 300);   // seco mais lento: 160 + 300 + 44 = 504; paralelo: 160
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum);
        const auto* b = rowOf (rows, "BACK", roleCanal);
        std::cout << "-- paralelo sem par: BACK caminho " << (b ? b->res.path : -1) << " segundo " << (b ? b->res.secondLag : -1)
                  << ((b && (b->res.flags & flagHaas)) ? " (Haas)" : "") << std::endl;
        CHECK (b && b->res.status == stOk && b->res.path == 504 && (b->res.flags & flagTwoPaths) != 0 && (b->res.flags & flagHaas) == 0,
               "paralelo sem par: BACK deveria medir o seco (504) e avisar, veio " << (b ? b->res.path : -1));
        sim.releaseAll();
    }

    // 3n) Canal no MANUAL que fica sem medir (mudo): o alvo guardado também vale para ele.
    {
        Sim sim; buildTemplate (sim);
        sim.at ("PC VIDEO").fader = 1.0f; sim.at ("MUDO").mute = false;
        auto* lo = sim.findEng ("BAIXO-LO", roleCanal);
        lo->param = 0;
        registry().slots[lo->slot].autoOn.store (0);
        sim.at ("BAIXO-LO").mute = true;
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        measure (sim, ctrl, err, sum, 2476);
        std::cout << "-- manual sem medir: referência " << sum.reference << (sum.usedHold ? " (alvo guardado)" : "") << std::endl;
        CHECK (sum.reference == 2476 && sum.usedHold && sum.notMeasured == 1, "manual sem medir: referência " << sum.reference << " não medidos " << sum.notMeasured);
        CHECK (sim.delayOf ("TOM-1", roleCanal) == 2476 - 108 && sim.delayOf ("BAIXO-LO", roleCanal) == 0, "manual sem medir: atrasos");
        sim.releaseAll();
    }

    // 3f) Sem alvo guardado o alvo é o mais lento medido (e avisa os não medidos).
    {
        Sim sim; buildTemplate (sim); setManualDelays (sim, 777);
        sim.at ("BAIXO-LO").mute = true;
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        measure (sim, ctrl, err, sum, 0);
        CHECK (sum.reference == 1350 && ! sum.usedHold && sum.notMeasured == 3, "sem alvo: referência " << sum.reference);
        sim.releaseAll();
    }

    // 3g) Todos medidos: o alvo pode diminuir (menos latência) mesmo com alvo guardado maior.
    {
        Sim sim; buildTemplate (sim);
        sim.at ("PC VIDEO").fader = 1.0f; sim.at ("MUDO").mute = false;
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        measure (sim, ctrl, err, sum, 3000);
        CHECK (sum.reference == 2476 && ! sum.usedHold && sum.notMeasured == 0, "todos medidos: referência " << sum.reference << " não medidos " << sum.notMeasured);
        sim.releaseAll();
    }

    // 3p) Instância que o Logic cria fora das trilhas (sem nome de trilha, sem processar):
    //     não entra na medição nem segura o alvo guardado.
    {
        Sim sim; buildTemplate (sim);
        sim.at ("PC VIDEO").fader = 1.0f; sim.at ("MUDO").mute = false;
        const int ph = registry().claim();
        registry().slots[ph].named.store (0);
        registry().slots[ph].role.store (roleCanal);
        registry().slots[ph].delay.store (0);
        registry().slots[ph].setName ("Canal 42");
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum, 3000);
        bool listed = false;
        for (auto& r : rows) if (r.slot == ph) listed = true;
        std::cout << "-- instância fora das trilhas: referência " << sum.reference << (sum.usedHold ? " (alvo guardado)" : "")
                  << (listed ? " | APARECEU NA LISTA" : " | fora da lista") << std::endl;
        CHECK (! listed && sum.reference == 2476 && ! sum.usedHold && sum.notMeasured == 0,
               "instância fora das trilhas: lista " << listed << " referência " << sum.reference << " não medidos " << sum.notMeasured);
        registry().release (ph);

        // Com nome (trilha de verdade que o Logic não processa) ela continua contando e segura o alvo.
        const int real = registry().claim();
        registry().slots[real].role.store (roleCanal);
        registry().slots[real].delay.store (0);
        registry().slots[real].setName ("CANAL PARADO");
        Controller c2 (registry());
        auto rows2 = measure (sim, c2, err, sum, 3000);
        bool listed2 = false;
        for (auto& r : rows2) if (r.slot == real) listed2 = true;
        CHECK (listed2 && sum.usedHold && sum.reference == 3000, "trilha parada com nome: lista " << listed2 << " referência " << sum.reference);
        registry().release (real);
        sim.releaseAll();
    }

    // 4) Canal com automático desligado entra na referência com o atraso dele.
    {
        Sim sim; buildTemplate (sim); setManualDelays (sim, 777);
        sim.findEng ("BAIXO-LO", roleCanal)->param = 100;
        registry().slots[sim.findEng ("BAIXO-LO", roleCanal)->slot].autoOn.store (0);
        Controller ctrl (registry());
        std::string err; MeasResult sum;
        auto rows = measure (sim, ctrl, err, sum);
        CHECK (sum.reference == 2576, "manual: referência deveria ser 2476+100, veio " << sum.reference);
        CHECK (sim.delayOf ("BAIXO-LO", roleCanal) == 100, "manual: atraso do BAIXO-LO não podia mudar");
        CHECK (sim.delayOf ("TOM-1", roleCanal) == 2576 - 108, "manual: TOM-1 " << sim.delayOf ("TOM-1", roleCanal));
        sim.releaseAll();
    }

    // 5) Segurança: a Referência some no meio da medição -> todos voltam a tocar.
    {
        Sim sim; buildTemplate (sim);
        auto ctrl = std::make_unique<Controller> (registry());
        for (int i = 0; i < 30; ++i) { sim.runCycle(); sim.timers(); }
        std::string err;
        CHECK (ctrl->start (sim.refSlot, sim.wallNs, err), "início: " << err);
        for (int i = 0; i < 60; ++i) sim.runCycle();
        float g = 0; for (auto& nd : sim.nodes) for (auto& in : nd.ins) if (in.kind == Insert::Eng) g = std::max (g, in.eng->currentMuteGain());
        CHECK (g == 0.0f, "durante a medição tudo deveria estar mudo");
        ctrl.reset();   // plugin removido
        for (int i = 0; i < 10; ++i) sim.runCycle();
        float gmin = 1; for (auto& nd : sim.nodes) for (auto& in : nd.ins) if (in.kind == Insert::Eng) gmin = std::min (gmin, in.eng->currentMuteGain());
        CHECK (gmin == 1.0f, "o som não voltou depois que a Referência sumiu");

        // E o vigia: se o controlador travar, o prazo devolve o som sozinho.
        Controller c2 (registry());
        CHECK (c2.start (sim.refSlot, sim.wallNs, err), "início 2: " << err);
        for (int i = 0; i < 2000 && registry().phase.load() == phaseRunning; ++i) sim.runCycle();   // sem tick nenhum
        for (int i = 0; i < 400; ++i) sim.runCycle();
        gmin = 1; for (auto& nd : sim.nodes) for (auto& in : nd.ins) if (in.kind == Insert::Eng) gmin = std::min (gmin, in.eng->currentMuteGain());
        CHECK (gmin == 1.0f, "o vigia não devolveu o som");
        c2.abort();
        sim.releaseAll();
    }

    // 6) Troca de atraso sem estalo (fade) e atraso exato.
    {
        Engine e; e.prepare (48000.0);
        Registry& reg = registry();
        std::vector<float> a (512), b (512);
        float* io[2] = { a.data(), b.data() };
        int64_t w = 5'000'000'000LL;
        // impulso com atraso 300
        for (int blk = 0; blk < 4; ++blk)
        {
            std::fill (a.begin(), a.end(), 0.0f); std::fill (b.begin(), b.end(), 0.0f);
            if (blk == 0) { a[10] = 1.0f; b[10] = 1.0f; }
            e.process (io, 2, 512, 0, false, w += 10'000'000, reg, -1, roleCanal, 300);
            if (blk == 0) CHECK (a[310] == 1.0f, "atraso de 300 amostras");
        }
        float maxJump = 0, prev = 0;
        for (int blk = 0; blk < 20; ++blk)
        {
            for (int i = 0; i < 512; ++i) { a[(size_t) i] = 0.5f; b[(size_t) i] = 0.5f; }
            e.process (io, 2, 512, 0, false, w += 10'000'000, reg, -1, roleCanal, blk < 10 ? 300 : 1300);
            if (blk >= 4)   // depois que o 0,5 encheu a linha (antes disso o salto é do próprio sinal)
                for (int i = 0; i < 512; ++i) { maxJump = std::max (maxJump, std::abs (a[(size_t) i] - prev)); prev = a[(size_t) i]; }
            else prev = a[511];
        }
        CHECK (maxJump < 0.01f, "troca de atraso com salto " << maxJump);
    }

    std::cout << (failures == 0 ? "TODOS OS TESTES PASSARAM" : "HOUVE FALHAS") << std::endl;
    return failures == 0 ? 0 : 1;
}
