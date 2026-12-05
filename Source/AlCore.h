// Alinhador — núcleo sem JUCE (testável fora do host).
//
// Ideia: cada canal tem um Alinhador no 1º insert (função "Canal"). Ele é ao
// mesmo tempo o atraso (como o Sample Delay) e o ponto onde, na medição, entra
// um ruído de teste. Um Alinhador "Referência" no aux onde tudo se soma (ex.:
// LIVE) recebe esses ruídos e descobre, por correlação, quanto cada caminho
// atrasa de verdade (plugins do canal + buses + grupos). Aí cada canal recebe
// o atraso que falta para empatar com o caminho mais lento.
//
// Retornos de efeito / buses paralelos usam um par: "Retorno: início" (1º
// insert, só mede o que chega pelos envios) e "Retorno: fim" (último insert,
// onde fica o atraso e onde entra o ruído de teste do retorno).
//
// Todas as instâncias vivem no mesmo processo do Logic e se falam por um
// registro estático. A thread de áudio nunca aloca nem trava.
#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace aln
{
constexpr int kMaxSlots   = 192;
constexpr int kMaxNameLen = 48;
constexpr int kMaxDelay   = 32768;   // amostras
constexpr int kRing       = 65536;   // potência de 2, maior que kMaxDelay + maior bloco
constexpr int kFadeLen    = 1024;    // troca de atraso sem estalo
constexpr float kNoiseAmp = 0.25f;   // ruído uniforme: RMS ~ -17 dBFS
constexpr float kKeepAlive = 1.6e-5f; // ~ -96 dBFS: na medição, nada fica em silêncio digital
                                      // (o Logic para de processar um aux quando não chega nada nele)

enum Role : int { roleCanal = 0, roleRetInicio = 1, roleRetFim = 2, roleReferencia = 3, roleEnvios = 4 };
enum Phase : int { phaseIdle = 0, phaseRunning = 1, phaseAnalyzing = 2, phaseApplying = 3 };
enum Method : int { methodNone = 0, methodCycle = 1, methodClock = 2 };

enum Status : int
{
    stNone = 0,       // nunca medido
    stOk,             // medido e ajustado
    stOkManual,       // medido; atraso manual mantido (automático desligado)
    stNotProcessed,   // o Logic não estava processando este canal
    stNotDetected,    // o ruído de teste não chegou na Referência
    stTooLong,        // atraso necessário maior que o máximo
    stRetNoPair,      // retorno sem o par início/fim (mesmo nome)
    stRetNoSenders,   // nenhum canal medido manda para este retorno
    stRetNoReturn,    // o ruído do retorno não chegou na Referência
    stRetLate,        // o retorno já chega depois do seco: atraso 0
    stRetInfo,        // retorno início: só mede
    stReference,      // a própria Referência
    stInterrupted     // o Logic parou de processar este caminho no meio da medição
};

enum Flags : int
{
    flagTwoPaths   = 1,    // chega por mais de um caminho com tempos diferentes
    flagInverted   = 2,    // chega com a polaridade invertida
    flagSpread     = 4,    // canais que alimentam o retorno têm caminhos secos diferentes
    flagFxMeasured = 8,    // latência do efeito medida (retorno paralelo)
    flagFxFailed   = 16,   // pediu para medir o efeito, mas não deu: usou o valor manual
    flagFiltered   = 32,   // caminho muito filtrado (só graves etc.): medido pela resposta do caminho
    flagHaas       = 64    // dois caminhos, um em cada lado (Haas): valeu o lado que chega primeiro
};

inline int64_t nsFromSeconds (double s) { return (int64_t) std::llround (s * 1.0e9); }

//==============================================================================
struct BlockRec
{
    int64_t local = 0;     // contador de amostras da própria instância (início do bloco)
    int64_t wall = 0;      // relógio do sistema na entrada do processBlock (ns)
    double  clock = 0.0;   // sample time do Logic (se válido)
    int32_t n = 0;
    int32_t clockOk = 0;
};

// Gravação de um detector durante a medição. Escrita só pela thread de áudio
// enquanto a medição corre; lida pela análise depois que ela termina.
struct Capture
{
    std::vector<float>    data;
    std::vector<float>    left, right;   // só na Referência: os dois lados separados
    std::vector<BlockRec> blocks;
    int64_t written = 0;
    int     numBlocks = 0;
    int64_t localStart = 0;
    bool    started = false;

    void reset (int64_t capacitySamples, int capacityBlocks, bool sides = false)
    {
        data.assign ((size_t) std::max<int64_t> (0, capacitySamples), 0.0f);
        left.assign (sides ? data.size() : 0, 0.0f);
        right.assign (sides ? data.size() : 0, 0.0f);
        blocks.assign ((size_t) std::max (0, capacityBlocks), BlockRec {});
        written = 0; numBlocks = 0; localStart = 0; started = false;
    }

    // Posição na gravação de uma amostra cujo contador local é 'local'.
    int64_t indexOf (int64_t local) const { return local - localStart; }
};

//==============================================================================
struct Slot
{
    std::atomic<int>      claimed { 0 };
    std::atomic<uint32_t> serial { 0 };
    std::atomic<int>      role { roleCanal };
    std::atomic<int64_t>  lastWallNs { 0 };
    std::atomic<double>   sampleRate { 0.0 };
    std::atomic<int>      active { 1 };   // 0 depois de releaseResources (ex.: plugin removido)
    std::atomic<int>      named { 1 };    // 0: o Logic não deu nome de trilha (instância fora das trilhas)
    std::atomic<int>      blockSize { 0 };

    // Nome (escrito pelo dono, lido pelos outros). Trocas são raras.
    std::atomic_flag      nameLock = ATOMIC_FLAG_INIT;
    char                  name[kMaxNameLen] {};

    // Ajustes publicados pelo dono.
    std::atomic<int>      delay { 0 };
    std::atomic<int>      autoOn { 1 };
    std::atomic<int>      fxLatency { 0 };
    std::atomic<int>      fxMeasure { 0 };

    // Participação na medição (preenchido pelo controlador antes de começar).
    std::atomic<uint32_t> measId { 0 };
    std::atomic<int>      injIndex { -1 };
    std::atomic<int64_t>  injWall { 0 };
    std::atomic<uint32_t> injSeed { 0 };
    std::atomic<int>      injLen { 0 };
    std::atomic<int>      capOn { 0 };

    // Registro da injeção (thread de áudio).
    std::atomic<int>      injState { 0 };   // 0 aguardando, 1 injetando, 2 feito
    BlockRec              injRec {};
    Capture               cap;
    std::atomic<int>      writerBusy { 0 };

    // Comando do controlador para o dono: novo atraso.
    std::atomic<int>      cmdDelay { 0 };
    std::atomic<uint32_t> cmdSeq { 0 };

    // Resultado da última medição (para a janela do dono).
    std::atomic<uint32_t> resSeq { 0 };
    std::atomic<int>      resStatus { stNone };
    std::atomic<int>      resPath { 0 };
    std::atomic<int>      resDelay { 0 };
    std::atomic<int>      resFlags { 0 };
    std::atomic<int>      resRef { 0 };
    std::atomic<float>    resLevelDb { -200.0f };
    std::atomic<int64_t>  resTimeMs { 0 };

    void setName (const char* utf8)
    {
        while (nameLock.test_and_set (std::memory_order_acquire)) {}
        std::memset (name, 0, sizeof (name));
        std::strncpy (name, utf8, sizeof (name) - 1);
        nameLock.clear (std::memory_order_release);
    }

    std::string getName()
    {
        while (nameLock.test_and_set (std::memory_order_acquire)) {}
        std::string s (name);
        nameLock.clear (std::memory_order_release);
        return s;
    }
};

struct Registry
{
    Slot slots[kMaxSlots];

    std::atomic<int>      phase { phaseIdle };
    std::atomic<uint32_t> measId { 0 };
    std::atomic<int64_t>  deadlineWall { 0 };    // vigia: depois disso todos voltam ao normal
    std::atomic<uint32_t> resultSeq { 0 };       // muda a cada medição aplicada
    std::atomic<int>      lastRef { -1 };
    std::atomic<int64_t>  lastRefTimeMs { 0 };

    int claim()
    {
        for (int i = 0; i < kMaxSlots; ++i)
        {
            int expected = 0;
            if (slots[i].claimed.compare_exchange_strong (expected, 2))
            {
                auto& s = slots[i];
                s.measId.store (0);
                s.injIndex.store (-1);
                s.capOn.store (0);
                s.injState.store (0);
                s.cmdSeq.store (0);
                s.resSeq.store (0);
                s.resStatus.store (stNone);
                s.lastWallNs.store (0);
                s.active.store (1);
                s.named.store (1);
                s.setName ("");
                s.serial.fetch_add (1);
                s.claimed.store (1);
                return i;
            }
        }
        return -1;
    }

    void release (int i)
    {
        if (i < 0 || i >= kMaxSlots) return;
        slots[i].capOn.store (0);
        slots[i].injIndex.store (-1);
        slots[i].claimed.store (0);
    }
};

inline Registry& registry()
{
    static Registry r;
    return r;
}

inline bool isSlotLive (const Slot& s, int64_t nowNs, int64_t windowNs = 500'000'000)
{
    const int64_t w = s.lastWallNs.load (std::memory_order_relaxed);
    return w != 0 && nowNs - w < windowNs && nowNs - w > -windowNs;
}

// Instância que o Logic cria por conta própria, fora das trilhas: sem nome de trilha e sem
// processar áudio. Não entra na lista, na medição nem no alvo guardado.
inline bool isPhantomSlot (const Slot& s, int64_t nowNs)
{
    return s.named.load (std::memory_order_relaxed) == 0 && ! isSlotLive (s, nowNs);
}

//==============================================================================
// Ruído de teste determinístico (a análise recria a mesma sequência).
struct Noise
{
    uint32_t x = 1;
    explicit Noise (uint32_t seed) : x (seed ? seed : 0x1234567u) {}
    float next()
    {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        return kNoiseAmp * ((float) ((double) x * (2.0 / 4294967296.0)) - 1.0f);
    }
};

// Prateleira de graves do ruído de teste: +18 dB abaixo de ~250 Hz, para abrir gates de
// canais de graves. A análise desfaz a prateleira antes de correlacionar (filtro inverso,
// estável porque a prateleira é de fase mínima), então a precisão continua a do ruído branco.
struct BassShelf
{
    float a = 0.0f;      // coeficiente do passa-baixa de um polo
    float g1 = 0.0f;     // ganho da prateleira menos 1
    void setup (double sr)
    {
        // Testado no Logic com +18 dB: não abriu o expansor do BAIXO-LO e fez o overdrive do
        // BAIXO-HI distorcer a ponto de não medir. Fica desligada (ruído branco), mas a
        // estrutura (e o filtro inverso na análise) continua, para testes futuros.
        const double fc = 250.0, gainDb = 0.0;
        a = (float) (1.0 - std::exp (-2.0 * 3.14159265358979 * fc / (sr > 0 ? sr : 48000.0)));
        g1 = (float) (std::pow (10.0, gainDb / 20.0) - 1.0);
    }
};

struct ShapedNoise
{
    Noise nz { 1 };
    BassShelf sh;
    float lp = 0.0f;
    ShapedNoise() = default;
    ShapedNoise (uint32_t seed, double sr) : nz (seed) { sh.setup (sr); }
    float next()
    {
        const float x = nz.next();
        lp += sh.a * (x - lp);
        return x + sh.g1 * lp;
    }
};

// Desfaz a prateleira: y = x + g1 * LP(x)  =>  x = y - g1 * LP(x), com LP(x) recursivo.
struct BassShelfInverse
{
    BassShelf sh;
    float lp = 0.0f;
    explicit BassShelfInverse (double sr) { sh.setup (sr); }
    float process (float y)
    {
        // x = (y - g1*(1-a)*lp) / (1 + g1*a);  depois lp += a*(x - lp)
        const float x = (y - sh.g1 * (1.0f - sh.a) * lp) / (1.0f + sh.g1 * sh.a);
        lp += sh.a * (x - lp);
        return x;
    }
};

inline std::vector<float> makeSequence (uint32_t seed, int len)
{
    std::vector<float> s ((size_t) len);
    Noise nz (seed);
    for (auto& v : s) v = nz.next();
    return s;
}

// Tamanho do ruído e janelas de busca, em amostras, conforme a taxa.
struct MeasureTiming
{
    int M = 8192;        // duração do ruído
    int pre = 2048;      // busca antes do ponto previsto (relógios defasados)
    int post = 16384;    // atraso máximo que dá para medir
    double spacingSec = 0.34;

    static MeasureTiming forRate (double sr)
    {
        MeasureTiming t;
        const int mult = sr > 100000.0 ? 4 : (sr > 50000.0 ? 2 : 1);
        t.M = 8192 * mult;
        t.pre = 2048 * mult;
        t.post = 16384 * mult;
        t.spacingSec = 2.0 * t.M / (sr > 0 ? sr : 48000.0);
        return t;
    }
};

//==============================================================================
// Processamento de áudio de uma instância.
class Engine
{
public:
    Engine() : ring (2, std::vector<float> (kRing, 0.0f)) {}

    void prepare (double sr)
    {
        sampleRate = sr > 0 ? sr : 48000.0;
        for (auto& r : ring) std::fill (r.begin(), r.end(), 0.0f);
        wpos = 0;
        curDelay = -1;
        fadeLeft = 0;
    }

    // io: canais do bloco (entrada e saída). targetDelay: o parâmetro "Atraso".
    void process (float* const* io, int numCh, int n, double clock, bool clockOk, int64_t wall,
                  Registry& reg, int slotIndex, int role, int targetDelay)
    {
        if (n <= 0 || numCh <= 0) return;
        numCh = std::min (numCh, 2);

        Slot* s = (slotIndex >= 0 && slotIndex < kMaxSlots) ? &reg.slots[slotIndex] : nullptr;

        if (s != nullptr)
        {
            s->lastWallNs.store (wall, std::memory_order_relaxed);
            s->blockSize.store (n, std::memory_order_relaxed);
            s->sampleRate.store (sampleRate, std::memory_order_relaxed);
        }

        const int phase = reg.phase.load();
        const bool measuring = phase != phaseIdle && wall < reg.deadlineWall.load();
        const bool participant = measuring && s != nullptr && s->measId.load() == reg.measId.load();
        const BlockRec rec { local, wall, clock, n, clockOk ? 1 : 0 };

        // 1) Detectores gravam o que chega (antes de qualquer mudança).
        if (participant && s->capOn.load (std::memory_order_relaxed) != 0)
            captureBlock (reg, *s, io, numCh, n, rec);

        // 2) Atraso (Canal e Retorno: fim).
        if (role == roleCanal || role == roleRetFim)
            applyDelay (io, numCh, n, std::clamp (targetDelay, 0, kMaxDelay));
        else
            curDelay = -1;

        // 3) Mudo durante a medição: só o ruído de teste passa. Fora a Referência,
        //    todos soltam um chiado inaudível (-96 dBFS) em vez de silêncio digital,
        //    para o Logic continuar processando buses, retornos e a Referência.
        const float target = measuring ? 0.0f : 1.0f;
        if (muteGain != target || target != 1.0f)
        {
            const float step = (float) (1.0 / (0.010 * sampleRate));
            const bool keep = measuring && role != roleReferencia;
            for (int i = 0; i < n; ++i)
            {
                muteGain = target > muteGain ? std::min (target, muteGain + step) : std::max (target, muteGain - step);
                const float ka = keep ? kKeepAlive * keepAlive.next() / kNoiseAmp : 0.0f;
                for (int ch = 0; ch < numCh; ++ch) io[ch][i] = io[ch][i] * muteGain + ka;
            }
        }

        // 4) Injeção do ruído de teste, a partir do início do bloco.
        if (participant && s->injIndex.load (std::memory_order_relaxed) >= 0)
            injectBlock (reg, *s, io, numCh, n, rec);

        local += n;
    }

    int  currentDelay() const noexcept { return curDelay < 0 ? 0 : (fadeLeft > 0 ? newDelay : curDelay); }
    float currentMuteGain() const noexcept { return muteGain; }

private:
    void captureBlock (Registry& reg, Slot& s, float* const* io, int numCh, int n, const BlockRec& rec)
    {
        s.writerBusy.store (1);   // seq_cst (par com o controlador)

        if (reg.phase.load() == phaseRunning && s.measId.load() == reg.measId.load())
        {
            auto& c = s.cap;

            if (! c.started)
            {
                c.started = true;
                c.localStart = rec.local;
                c.written = 0;
                c.numBlocks = 0;
            }

            if (c.numBlocks < (int) c.blocks.size())
                c.blocks[(size_t) c.numBlocks++] = rec;

            const float k = numCh > 1 ? 0.5f : 1.0f;
            const int64_t cap = (int64_t) c.data.size();

            const bool sides = numCh > 1 && c.left.size() == c.data.size() && c.right.size() == c.data.size();
            for (int i = 0; i < n && c.written < cap; ++i)
            {
                float v = io[0][i];
                if (numCh > 1) v += io[1][i];
                if (sides) { c.left[(size_t) c.written] = io[0][i]; c.right[(size_t) c.written] = io[1][i]; }
                c.data[(size_t) c.written++] = v * k;
            }
        }

        s.writerBusy.store (0);
    }

    void injectBlock (Registry& reg, Slot& s, float* const* io, int numCh, int n, const BlockRec& rec)
    {
        if (reg.phase.load() != phaseRunning)
            return;

        int st = s.injState.load (std::memory_order_acquire);

        if (st == 0 && rec.wall >= s.injWall.load())
        {
            s.injRec = rec;
            noise = ShapedNoise (s.injSeed.load(), sampleRate);
            injPos = 0;
            injLen = s.injLen.load();
            s.injState.store (1, std::memory_order_release);
            st = 1;
        }

        if (st != 1)
            return;

        for (int i = 0; i < n; ++i)
        {
            const float v = injPos < injLen ? noise.next() : 0.0f;
            for (int ch = 0; ch < numCh; ++ch) io[ch][i] = v;
            ++injPos;
        }

        if (injPos >= injLen)
            s.injState.store (2, std::memory_order_release);
    }

    void applyDelay (float* const* io, int numCh, int n, int d)
    {
        constexpr int mask = kRing - 1;

        if (curDelay < 0) { curDelay = d; fadeLeft = 0; }
        if (fadeLeft == 0 && d != curDelay) { newDelay = d; fadeLeft = kFadeLen; }

        for (int i = 0; i < n; ++i)
        {
            const float g = fadeLeft > 0 ? 1.0f - (float) fadeLeft / (float) kFadeLen : 0.0f;

            for (int ch = 0; ch < numCh; ++ch)
            {
                auto& r = ring[(size_t) ch];
                r[(size_t) wpos] = io[ch][i];
                const float a = r[(size_t) ((wpos - curDelay) & mask)];
                if (fadeLeft > 0)
                {
                    const float b = r[(size_t) ((wpos - newDelay) & mask)];
                    io[ch][i] = a + (b - a) * g;
                }
                else
                {
                    io[ch][i] = a;
                }
            }

            wpos = (wpos + 1) & mask;

            if (fadeLeft > 0 && --fadeLeft == 0)
            {
                curDelay = newDelay;
                if (d != curDelay) { newDelay = d; fadeLeft = kFadeLen; }
            }
        }
    }

    double sampleRate = 48000.0;
    std::vector<std::vector<float>> ring;
    int wpos = 0, curDelay = -1, newDelay = 0, fadeLeft = 0;
    float muteGain = 1.0f;
    int64_t local = 0;
    ShapedNoise noise;
    Noise keepAlive { 0x2468ace1u };
    int injPos = 0, injLen = 0;
};

//==============================================================================
// FFT simples (raiz 2) para a correlação.
class FFT
{
public:
    explicit FFT (int size) : N (size), rev ((size_t) size), tw ((size_t) size / 2)
    {
        int bits = 0;
        while ((1 << bits) < N) ++bits;
        for (int i = 0; i < N; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            rev[(size_t) i] = r;
        }
        for (int k = 0; k < N / 2; ++k)
            tw[(size_t) k] = std::polar (1.0, -2.0 * 3.14159265358979323846 * k / N);
    }

    void transform (std::vector<std::complex<double>>& a, bool inverse) const
    {
        for (int i = 0; i < N; ++i)
            if (i < rev[(size_t) i]) std::swap (a[(size_t) i], a[(size_t) rev[(size_t) i]]);

        for (int len = 2; len <= N; len <<= 1)
        {
            const int step = N / len;
            for (int i = 0; i < N; i += len)
                for (int j = 0; j < len / 2; ++j)
                {
                    auto w = tw[(size_t) (j * step)];
                    if (inverse) w = std::conj (w);
                    const auto u = a[(size_t) (i + j)];
                    const auto v = a[(size_t) (i + j + len / 2)] * w;
                    a[(size_t) (i + j)] = u + v;
                    a[(size_t) (i + j + len / 2)] = u - v;
                }
        }

        if (inverse)
            for (auto& v : a) v /= (double) N;
    }

    int size() const noexcept { return N; }

private:
    int N;
    std::vector<int> rev;
    std::vector<std::complex<double>> tw;
};

inline int nextPow2 (int v) { int p = 1; while (p < v) p <<= 1; return p; }

//==============================================================================
// Resultado da correlação de uma injeção com um detector.
struct Hit
{
    bool  ok = false;
    int   lag = 0;          // atraso medido (amostras)
    float ncc = 0.0f;       // correlação normalizada no pico (com sinal)
    float ratio = 0.0f;     // pico / mediana
    float amp = 0.0f;       // ganho do caminho (aprox.)
    bool  twoPaths = false;
    int   secondLag = 0;
    float secondRel = 0.0f;
    float secondNcc = 0.0f;
    float secondAmp = 0.0f;
    bool  filtered = false;      // achado pelo plano B (caminho muito filtrado)
    bool  interrupted = false;   // o detector ficou sem processar no meio
};

class Correlator
{
public:
    Correlator (const std::vector<float>& sequence, int pre, int post, double sampleRate)
        : M ((int) sequence.size()), pre (pre), post (post), sr (sampleRate),
          fft (nextPow2 (pre + post + (int) sequence.size())), S ((size_t) fft.size())
    {
        std::vector<std::complex<double>> a ((size_t) fft.size(), 0.0);
        for (int i = 0; i < M; ++i) { a[(size_t) i] = sequence[(size_t) i]; es += (double) sequence[(size_t) i] * sequence[(size_t) i]; }
        fft.transform (a, false);
        for (size_t i = 0; i < a.size(); ++i) S[i] = std::conj (a[i]);
    }

    // base: posição na gravação onde o ruído chegaria com atraso zero.
    // Copia um trecho da gravação desfazendo a prateleira de graves do ruído de teste.
    // side: 0 soma, 1 esquerdo, 2 direito.
    void fill (const Capture& cap, int side, int64_t from, int count, std::vector<double>& out) const
    {
        const auto& src = side == 1 ? cap.left : side == 2 ? cap.right : cap.data;
        out.assign ((size_t) count, 0.0);
        BassShelfInverse inv (sr);
        const int warm = 4096;
        for (int t = -warm; t < count; ++t)
        {
            const int64_t idx = from + t;
            const float v = (idx >= 0 && idx < cap.written && idx < (int64_t) src.size()) ? src[(size_t) idx] : 0.0f;
            const float x = inv.process (v);
            if (t >= 0) out[(size_t) t] = x;
        }
    }

    Hit run (const Capture& cap, int64_t base, int side = 0) const
    {
        Hit h;
        const int W = pre + post + M;
        const int N = fft.size();
        std::vector<std::complex<double>> y ((size_t) N, 0.0);
        std::vector<double> prefix ((size_t) W + 1, 0.0);
        std::vector<double> win;
        fill (cap, side, base - pre, W, win);

        for (int t = 0; t < W; ++t)
        {
            const double v = win[(size_t) t];
            y[(size_t) t] = v;
            prefix[(size_t) t + 1] = prefix[(size_t) t] + v * v;
        }

        if (prefix[(size_t) W] < 1.0e-18)
            return h;   // nada chegou

        fft.transform (y, false);
        for (int i = 0; i < N; ++i) y[(size_t) i] *= S[(size_t) i];
        fft.transform (y, true);

        const int numLags = pre + post + 1;
        std::vector<float> ncc ((size_t) numLags, 0.0f);
        int best = 0;
        float bestAbs = 0.0f;

        for (int k = 0; k < numLags; ++k)
        {
            const double ex = prefix[(size_t) k + (size_t) M] - prefix[(size_t) k];
            const double r = y[(size_t) k].real();
            const float v = ex > 1.0e-18 ? (float) (r / std::sqrt (es * ex)) : 0.0f;
            ncc[(size_t) k] = v;
            if (std::abs (v) > bestAbs) { bestAbs = std::abs (v); best = k; }
        }

        std::vector<float> mags ((size_t) numLags);
        for (int k = 0; k < numLags; ++k) mags[(size_t) k] = std::abs (ncc[(size_t) k]);
        auto mid = mags.begin() + numLags / 2;
        std::nth_element (mags.begin(), mid, mags.end());
        const float median = std::max (*mid, 1.0e-6f);

        h.lag = best - pre;
        h.ncc = ncc[(size_t) best];
        h.ratio = bestAbs / median;
        h.amp = (float) (y[(size_t) best].real() / es);
        h.ok = bestAbs >= 0.08f && h.ratio >= 10.0f;

        if (h.ok)
        {
            int second = -1;
            float secondAbs = 0.0f;
            for (int k = 0; k < numLags; ++k)
                if (std::abs (k - best) > 48 && std::abs (ncc[(size_t) k]) > secondAbs)
                {
                    secondAbs = std::abs (ncc[(size_t) k]);
                    second = k;
                }

            if (second >= 0 && secondAbs >= 0.4f * bestAbs && secondAbs / median >= 10.0f)
            {
                // O mais forte fica como principal; quem decide qual vale é a análise
                // (Haas: lado que chega primeiro; paralelo sem par: o mais forte).
                h.twoPaths = true;
                h.secondLag = second - pre;
                h.secondRel = secondAbs / bestAbs;
                h.secondNcc = ncc[(size_t) second];
                h.secondAmp = (float) (y[(size_t) second].real() / es);
            }
            return h;
        }

        // Plano B: caminho muito filtrado (ex.: canal de baixo com passa-baixa forte). A
        // correlação direta fica fraca porque sobra pouca banda; aqui o ruído conhecido é
        // "desfeito" (deconvolução) e o que sobra é a resposta do caminho. Se a energia
        // estiver concentrada num lugar só, o atraso é o pico dessa resposta.
        {
            double meanX2 = 0.0;
            for (int i = 0; i < N; ++i) meanX2 += std::norm (S[(size_t) i]);
            meanX2 /= (double) N;
            const double eps = 0.1 * meanX2;

            // Só o trecho até onde começa o ruído do próximo da fila (2 x M depois do
            // previsto): o resto da janela tem o ruído dos outros canais, que aqui viraria
            // sujeira espalhada.
            const int keep = std::min (W, pre + 2 * M);
            std::vector<std::complex<double>> g ((size_t) N, 0.0);
            for (int t = 0; t < keep; ++t) g[(size_t) t] = win[(size_t) t];
            fft.transform (g, false);
            for (int i = 0; i < N; ++i)
                g[(size_t) i] *= S[(size_t) i] / (std::norm (S[(size_t) i]) + eps);
            fft.transform (g, true);

            int b2 = 0;
            double p2 = 0.0, total = 0.0;
            std::vector<float> a2 ((size_t) numLags);
            for (int k = 0; k < numLags; ++k)
            {
                const double v = g[(size_t) k].real();
                a2[(size_t) k] = (float) std::abs (v);
                total += v * v;
                if (std::abs (v) > p2) { p2 = std::abs (v); b2 = k; }
            }

            double local = 0.0;
            for (int k = std::max (0, b2 - 256); k <= std::min (numLags - 1, b2 + 256); ++k)
                local += g[(size_t) k].real() * g[(size_t) k].real();

            auto mid2 = a2.begin() + numLags / 2;
            std::nth_element (a2.begin(), mid2, a2.end());
            const double med2 = std::max ((double) *mid2, 1.0e-12);
            const double frac = total > 0.0 ? local / total : 0.0;
            const double ratio2 = p2 / med2;

            if (ratio2 >= 20.0 && frac >= 0.5)
            {
                const double sgn = g[(size_t) b2].real() >= 0.0 ? 1.0 : -1.0;
                h.ok = true;
                h.filtered = true;
                h.lag = b2 - pre;
                h.ratio = (float) ratio2;
                h.ncc = (float) (sgn * frac);
                h.amp = (float) (sgn * std::sqrt (local));
            }
        }

        return h;
    }

private:
    int M, pre, post;
    double sr = 48000.0;
    FFT fft;
    double es = 0.0;
    std::vector<std::complex<double>> S;
};

//==============================================================================
// Dados de uma medição já terminada (entrada da análise).
struct Participant
{
    int slot = -1;
    uint32_t serial = 0;
    int role = roleCanal;
    std::string name;
    int injIndex = -1;
    uint32_t seed = 0;
    int injLen = 0;
    bool detector = false;
    bool autoOn = true;
    int delay = 0;
    int fxLatency = 0;
    bool fxMeasure = false;
    int pair = -1;          // índice do par início/fim (no vetor de participantes)
    // preenchidos ao terminar:
    int injState = 0;
    BlockRec injRec {};
    Capture cap;
};

struct MeasInput
{
    double sampleRate = 48000.0;
    MeasureTiming timing;
    uint32_t measId = 0;
    int refIndex = -1;
    int refHold = 0;        // alvo guardado (caminho mais lento da última medição completa)
    std::vector<Participant> parts;
};

struct PartResult
{
    int status = stNone;
    int path = 0;           // Canal: caminho até a Referência. Retorno: seco - molhado - efeito.
    int newDelay = 0;
    int flags = 0;
    int secondLag = 0;
    int spreadMin = 0, spreadMax = 0;
    int fxUsed = 0;
    float levelDb = -200.0f;
    int senders = 0;
};

struct MeasResult
{
    bool ok = false;
    std::string error;
    int method = methodNone;
    int reference = 0;          // alvo usado: caminho mais lento (amostras)
    int measuredMax = 0;        // o mais lento entre os medidos agora
    int notMeasured = 0;        // canais com ajuste automático que não deu para medir
    bool usedHold = false;      // manteve o alvo guardado porque faltou medir canais
    std::string referenceName;
    double sampleRate = 48000.0;
    int64_t timeMs = 0;
    std::vector<PartResult> res;   // mesmo índice de MeasInput::parts
};

inline std::string lowerTrim (const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace ((unsigned char) s[a])) ++a;
    while (b > a && std::isspace ((unsigned char) s[b - 1])) --b;
    std::string r = s.substr (a, b - a);
    for (auto& c : r) c = (char) std::tolower ((unsigned char) c);
    return r;
}

// Liga cada "Retorno: fim" ao "Retorno: início" de mesmo nome.
inline void pairReturns (std::vector<Participant>& parts)
{
    for (auto& p : parts) p.pair = -1;

    for (size_t i = 0; i < parts.size(); ++i)
    {
        if (parts[i].role != roleRetFim) continue;
        const auto key = lowerTrim (parts[i].name);
        if (key.empty()) continue;

        for (size_t j = 0; j < parts.size(); ++j)
            if (parts[j].role == roleRetInicio && parts[j].pair < 0 && lowerTrim (parts[j].name) == key)
            {
                parts[i].pair = (int) j;
                parts[j].pair = (int) i;
                break;
            }
    }
}

// Os blocos chegam no ritmo do áudio ao vivo (um por ciclo), e não em rajadas?
inline bool looksLive (const Capture& c, double sr)
{
    if (c.numBlocks < 8) return false;
    std::vector<double> d;
    int bursts = 0;
    for (int i = 1; i < c.numBlocks; ++i)
    {
        const double dt = (double) (c.blocks[(size_t) i].wall - c.blocks[(size_t) i - 1].wall);
        const double expected = 1.0e9 * c.blocks[(size_t) i - 1].n / sr;
        d.push_back (dt / expected);
        if (dt < 0.25 * expected) ++bursts;
    }
    std::nth_element (d.begin(), d.begin() + (long) d.size() / 2, d.end());
    const double med = d[d.size() / 2];
    return med > 0.6 && med < 1.6 && bursts < (int) d.size() / 5;
}

inline bool allClocksOk (const Capture& c)
{
    if (c.numBlocks == 0) return false;
    for (int i = 0; i < c.numBlocks; ++i)
        if (c.blocks[(size_t) i].clockOk == 0) return false;
    return true;
}

// Os blocos gravados do detector cobrem [base, base + span) sem buracos?
// (o Logic pode parar de processar um aux no meio; aí a conta não vale)
inline bool captureContinuous (const Capture& det, int method, double sr, int64_t base, int64_t span)
{
    int first = -1;
    for (int i = 0; i < det.numBlocks; ++i)
    {
        const auto& b = det.blocks[(size_t) i];
        const int64_t start = det.indexOf (b.local);
        if (start + b.n > base) { first = i; break; }
    }
    if (first < 0) return false;

    for (int i = first + 1; i < det.numBlocks; ++i)
    {
        const auto& a = det.blocks[(size_t) i - 1];
        const auto& b = det.blocks[(size_t) i];
        if (det.indexOf (a.local) >= base + span) break;
        if (a.clockOk && b.clockOk)
        {
            // Com o relógio do Logic: bloco pulado = salto no sample time.
            // (um bloco só atrasado, sem pular, não conta)
            if (std::abs (b.clock - (a.clock + a.n)) > 2.0) return false;
        }
        else if (method == methodCycle)
        {
            const double period = 1.0e9 * a.n / sr;
            if ((double) (b.wall - a.wall) > 2.5 * period) return false;
        }
        else
        {
            return false;
        }
    }
    return true;
}

// Onde, na gravação do detector, cairia a injeção com atraso zero.
inline bool mapInjection (const BlockRec& inj, const Capture& det, int method, double sr, int64_t& base)
{
    if (det.numBlocks == 0) return false;

    if (method == methodCycle)
    {
        // Ao vivo o Logic processa cada ciclo em ordem de dependência: o aux
        // que recebe o canal roda depois dele, no mesmo ciclo. Então o bloco
        // do detector que corresponde ao da injeção é o primeiro que começou
        // depois dela.
        for (int i = 0; i < det.numBlocks; ++i)
        {
            const auto& b = det.blocks[(size_t) i];
            if (b.wall >= inj.wall)
            {
                const double period = 1.0e9 * b.n / sr;
                if ((double) (b.wall - inj.wall) > 1.5 * period) return false;
                base = det.indexOf (b.local);
                return true;
            }
        }
        return false;
    }

    // Relógio do Logic (sample time): mesma marca de tempo nos dois lados.
    const double target = inj.clock;
    for (int i = 0; i < det.numBlocks; ++i)
    {
        const auto& b = det.blocks[(size_t) i];
        if (target >= b.clock - 0.5 && target < b.clock + b.n - 0.5)
        {
            base = det.indexOf (b.local) + (int64_t) std::llround (target - b.clock);
            return true;
        }
    }
    // Fora dos blocos gravados: extrapola do mais próximo (até 4 blocos).
    int bestI = -1; double bestD = 1e300;
    for (int i = 0; i < det.numBlocks; ++i)
    {
        const double dd = std::abs (det.blocks[(size_t) i].clock - target);
        if (dd < bestD) { bestD = dd; bestI = i; }
    }
    if (bestI < 0 || bestD > 4.0 * det.blocks[(size_t) bestI].n) return false;
    base = det.indexOf (det.blocks[(size_t) bestI].local) + (int64_t) std::llround (target - det.blocks[(size_t) bestI].clock);
    return true;
}

inline float toDb (float lin) { return lin > 1.0e-10f ? 20.0f * std::log10 (lin) : -200.0f; }

// Mediana ponderada.
inline int weightedMedian (std::vector<std::pair<int, double>> v)
{
    std::sort (v.begin(), v.end());
    double total = 0.0;
    for (auto& p : v) total += p.second;
    double acc = 0.0;
    for (auto& p : v) { acc += p.second; if (acc >= 0.5 * total) return p.first; }
    return v.empty() ? 0 : v.back().first;
}

//==============================================================================
// A análise: mede todos os caminhos e calcula os atrasos.
inline MeasResult analyze (const MeasInput& in)
{
    MeasResult out;
    out.sampleRate = in.sampleRate;
    out.res.resize (in.parts.size());

    if (in.refIndex < 0 || in.refIndex >= (int) in.parts.size())
    {
        out.error = "sem Referência";
        return out;
    }

    const auto& ref = in.parts[(size_t) in.refIndex];
    if (ref.cap.numBlocks == 0)
    {
        out.error = "a Referência não recebeu áudio durante a medição";
        return out;
    }

    // Método de sincronia: ciclos (ao vivo) ou relógio do Logic (reprodução).
    bool live = true, clocks = true;
    for (auto& p : in.parts)
    {
        if (! p.detector || p.cap.numBlocks == 0) continue;
        live = live && looksLive (p.cap, in.sampleRate);
        clocks = clocks && allClocksOk (p.cap);
    }
    for (auto& p : in.parts)
        if (p.injIndex >= 0 && p.injState == 2) clocks = clocks && p.injRec.clockOk != 0;

    out.method = live ? methodCycle : (clocks ? methodClock : methodCycle);

    const auto& T = in.timing;
    std::vector<std::unique_ptr<Correlator>> corr (in.parts.size());

    auto hitOf = [&] (int injP, int detP) -> Hit
    {
        const auto& inj = in.parts[(size_t) injP];
        const auto& det = in.parts[(size_t) detP];
        if (inj.injIndex < 0 || inj.injState != 2 || det.cap.numBlocks == 0) return {};
        int64_t base = 0;
        if (! mapInjection (inj.injRec, det.cap, out.method, in.sampleRate, base)) return {};
        if (! corr[(size_t) injP])
            corr[(size_t) injP] = std::make_unique<Correlator> (makeSequence (inj.seed, inj.injLen), T.pre, T.post, in.sampleRate);
        Hit h = corr[(size_t) injP]->run (det.cap, base);
        if (h.ok && ! captureContinuous (det.cap, out.method, in.sampleRate, base - T.pre, (int64_t) T.pre + T.post + inj.injLen))
        {
            h.ok = false;
            h.interrupted = true;
        }
        return h;
    };

    // Dois caminhos até a Referência. Se cada lado (esquerdo/direito) tem um caminho só, e
    // eles chegam em tempos diferentes, é um Haas no canal: vale o lado que chega primeiro
    // (o seco). Se os dois caminhos aparecem no mesmo lado, é um caminho paralelo de verdade
    // (aux sem o par de Retorno): vale o mais forte e o canal fica avisado.
    auto chooseTwoPaths = [&] (int injP, Hit h, int& flags) -> Hit
    {
        const auto& inj = in.parts[(size_t) injP];
        const auto& det = in.parts[(size_t) in.refIndex];
        const bool hasSides = det.cap.left.size() == det.cap.data.size() && ! det.cap.left.empty();
        auto useSecond = [&h]
        {
            const int l = h.lag; const float n = h.ncc, a = h.amp;
            h.lag = h.secondLag; h.ncc = h.secondNcc; h.amp = h.secondAmp;
            h.secondLag = l; h.secondNcc = n; h.secondAmp = a;
        };

        if (hasSides && corr[(size_t) injP])
        {
            int64_t base = 0;
            if (mapInjection (inj.injRec, det.cap, out.method, in.sampleRate, base))
            {
                const Hit hl = corr[(size_t) injP]->run (det.cap, base, 1);
                const Hit hr = corr[(size_t) injP]->run (det.cap, base, 2);
                const bool sideL = hl.ok && ! hl.twoPaths, sideR = hr.ok && ! hr.twoPaths;
                if (sideL && sideR && std::abs (hl.lag - hr.lag) > 48)
                {
                    flags |= flagHaas;
                    if (h.secondLag < h.lag) useSecond();
                    return h;
                }
            }
        }

        // Sem os lados (Referência mono) ou paralelo de verdade.
        if (! hasSides && h.secondRel >= 0.7f && h.secondLag < h.lag)
            useSecond();   // níveis parecidos: provavelmente Haas, vale o primeiro
        return h;
    };

    // 1) Canais: caminho até a Referência.
    std::vector<Hit> pathHit (in.parts.size());
    int reference = -1;
    std::string refName;

    for (size_t i = 0; i < in.parts.size(); ++i)
    {
        const auto& p = in.parts[i];
        auto& r = out.res[i];

        if (p.role == roleReferencia) { r.status = stReference; continue; }
        if (p.role != roleCanal) continue;

        if (p.injState != 2) { r.status = stNotProcessed; continue; }

        Hit h = hitOf ((int) i, in.refIndex);
        if (h.ok && h.twoPaths) h = chooseTwoPaths ((int) i, h, r.flags);
        pathHit[i] = h;
        if (! h.ok) { r.status = h.interrupted ? stInterrupted : stNotDetected; continue; }

        r.path = h.lag;
        r.levelDb = toDb (std::abs (h.amp));
        if (h.twoPaths) { r.flags |= flagTwoPaths; r.secondLag = h.secondLag; }
        if (h.filtered) r.flags |= flagFiltered;
        if (h.ncc < 0) r.flags |= flagInverted;

        const int total = p.autoOn ? h.lag : h.lag + p.delay;
        if (total > reference) { reference = total; refName = p.name; }
    }

    if (reference < 0)
    {
        out.error = "nenhum canal chegou na Referência";
        // Mesmo assim devolve os estados de cada canal.
        for (size_t i = 0; i < in.parts.size(); ++i)
            if (in.parts[i].role == roleRetInicio || in.parts[i].role == roleRetFim)
                out.res[i].status = stRetNoSenders;
        return out;
    }

    // Canais com ajuste automático que ficaram sem medir continuam com o atraso
    // antigo, alinhados ao alvo guardado. Nesse caso o alvo não pode diminuir,
    // senão eles ficam desalinhados quando voltarem a tocar.
    int notMeasured = 0;
    for (size_t i = 0; i < in.parts.size(); ++i)
        if (in.parts[i].role == roleCanal && ! pathHit[i].ok) ++notMeasured;   // automáticos e manuais

    out.measuredMax = reference;
    out.notMeasured = notMeasured;
    if (notMeasured > 0 && in.refHold > reference)
    {
        reference = in.refHold;
        refName = "alvo guardado";
        out.usedHold = true;
    }

    out.reference = reference;
    out.referenceName = refName;

    for (size_t i = 0; i < in.parts.size(); ++i)
    {
        const auto& p = in.parts[i];
        auto& r = out.res[i];
        if (p.role != roleCanal || ! pathHit[i].ok) continue;

        if (! p.autoOn)
        {
            r.status = stOkManual;
            r.newDelay = p.delay;
            continue;
        }

        const int d = reference - pathHit[i].lag;
        if (d > kMaxDelay) { r.status = stTooLong; r.newDelay = kMaxDelay; }
        else { r.status = stOk; r.newDelay = std::max (0, d); }
    }

    // 2) Retornos: alinhar o molhado com o seco de quem manda para eles.
    for (size_t f = 0; f < in.parts.size(); ++f)
    {
        const auto& fim = in.parts[f];
        auto& r = out.res[f];

        if (fim.role == roleRetInicio)
        {
            r.status = fim.pair >= 0 ? stRetInfo : stRetNoPair;
            continue;
        }
        if (fim.role != roleRetFim) continue;

        if (fim.pair < 0) { r.status = stRetNoPair; continue; }
        const int ini = fim.pair;

        if (fim.injState != 2 || in.parts[(size_t) ini].cap.numBlocks == 0) { r.status = stNotProcessed; continue; }

        const Hit q = hitOf ((int) f, in.refIndex);
        if (! q.ok) { r.status = q.interrupted ? stInterrupted : stRetNoReturn; continue; }
        r.levelDb = toDb (std::abs (q.amp));

        int fx = fim.fxLatency;
        if (fim.fxMeasure)
        {
            const Hit fh = hitOf (ini, (int) f);
            if (fh.ok) { fx = fh.lag; r.flags |= flagFxMeasured; }
            else r.flags |= flagFxFailed;
        }
        r.fxUsed = fx;

        std::vector<std::pair<int, double>> raws;
        double maxW = 0.0;
        for (size_t i = 0; i < in.parts.size(); ++i)
        {
            if (in.parts[i].role != roleCanal || ! pathHit[i].ok) continue;
            Hit s = hitOf ((int) i, ini);
            if (! s.ok) continue;
            // Canal com Haas: o envio também chega pelos dois lados; vale o mesmo lado que
            // valeu no seco (o que chega primeiro), senão a conta mistura os dois.
            if (s.twoPaths && (out.res[i].flags & flagHaas) && s.secondLag < s.lag)
            {
                s.lag = s.secondLag;
                s.amp = s.secondAmp;
            }
            const int raw = (pathHit[i].lag - s.lag) - q.lag - fx;
            const double w = std::abs ((double) s.amp) + 1.0e-9;
            raws.push_back ({ raw, w });
            maxW = std::max (maxW, w);
        }

        if (raws.empty()) { r.status = stRetNoSenders; continue; }

        int lo = INT32_MAX, hi = INT32_MIN;
        for (auto& v : raws)
            if (v.second >= 0.05 * maxW) { lo = std::min (lo, v.first); hi = std::max (hi, v.first); }
        r.spreadMin = lo; r.spreadMax = hi;
        r.senders = (int) raws.size();
        if (hi - lo > 32) r.flags |= flagSpread;

        const int need = weightedMedian (raws);
        r.path = need;

        int d = need;
        int st = stOk;
        if (d < 0) { if (d < -8) st = stRetLate; d = 0; }
        if (d > kMaxDelay) { st = stTooLong; d = kMaxDelay; }

        if (! fim.autoOn) { r.status = stOkManual; r.newDelay = fim.delay; }
        else { r.status = st; r.newDelay = d; }
    }

    out.ok = true;
    return out;
}

//==============================================================================
// Controlador da medição. Vive na instância "Referência" e roda no timer dela
// (thread de mensagens). A análise pesada roda numa thread à parte.
class Controller
{
public:
    explicit Controller (Registry& r) : reg (r) {}

    ~Controller()
    {
        abort();
        if (worker.joinable()) worker.join();
    }

    struct Row
    {
        int slot = -1;
        uint32_t serial = 0;
        int role = roleCanal;
        std::string name;
        PartResult res;
        int oldDelay = 0;
    };

    // Começa uma medição. selfSlot: o slot desta Referência.
    bool start (int selfSlot, int64_t nowNs, std::string& err, int refHold = 0)
    {
        if (reg.phase.load() != phaseIdle) { err = "já existe uma medição em andamento"; return false; }
        if (worker.joinable()) worker.join();

        // Não exige que a Referência (nem os retornos) já estejam sendo processados:
        // o Logic para de processar um aux quando não chega nada nele, e volta assim
        // que a medição começa (os canais soltam o chiado de -96 dBFS).
        auto& self = reg.slots[selfSlot];
        const double sr = self.sampleRate.load();
        if (sr <= 0) { err = "o Logic ainda não preparou este plugin (dê play ou ligue a monitoração e tente de novo)"; return false; }

        input = std::make_unique<MeasInput>();
        input->sampleRate = sr;
        input->refHold = std::max (0, refHold);
        input->timing = MeasureTiming::forRate (sr);

        int numRefs = 0;
        for (int i = 0; i < kMaxSlots; ++i)
        {
            auto& s = reg.slots[i];
            if (s.claimed.load() != 1) continue;
            const int role = s.role.load();
            if (role == roleReferencia && isSlotLive (s, nowNs)) ++numRefs;
            if (role == roleReferencia && i != selfSlot) continue;
            if (role == roleEnvios) continue;                 // só mantém auxes rodando: não é medido
            if (i != selfSlot && isPhantomSlot (s, nowNs)) continue;   // instância do Logic fora das trilhas
            if (s.active.load() == 0 && i != selfSlot) continue;   // plugin desativado (removido, guardado no desfazer)

            Participant p;
            p.slot = i;
            p.serial = s.serial.load();
            p.role = role;
            p.name = s.getName();
            p.autoOn = s.autoOn.load() != 0;
            p.delay = s.delay.load();
            p.fxLatency = s.fxLatency.load();
            p.fxMeasure = s.fxMeasure.load() != 0;
            const double ssr = s.sampleRate.load();
            p.injState = ssr > 0 ? 0 : -1;   // -1: o Logic nunca preparou este plugin
            if (ssr > 0 && std::abs (ssr - sr) > 1.0)
            {
                if (isSlotLive (s, nowNs)) { err = "há canais com taxa de amostragem diferente"; return false; }
                p.injState = -1;
            }
            input->parts.push_back (std::move (p));
        }

        if (numRefs > 1) { err = "há mais de uma Referência ativa; deixe só uma"; return false; }

        // Ordem: canais (por nome), fins de retorno, inícios de retorno a medir.
        std::stable_sort (input->parts.begin(), input->parts.end(), [] (const Participant& a, const Participant& b)
        {
            auto rank = [] (int role) { return role == roleCanal ? 0 : role == roleRetFim ? 1 : role == roleRetInicio ? 2 : 3; };
            if (rank (a.role) != rank (b.role)) return rank (a.role) < rank (b.role);
            return lowerTrim (a.name) < lowerTrim (b.name);
        });
        pairReturns (input->parts);

        for (size_t i = 0; i < input->parts.size(); ++i)
            if (input->parts[i].role == roleReferencia) input->refIndex = (int) i;

        const auto& T = input->timing;
        const int64_t t0 = nowNs + 400'000'000;   // tempo para todos abaixarem o som
        const int64_t spacing = nsFromSeconds (T.spacingSec);
        int k = 0;

        for (auto& p : input->parts)
        {
            if (p.injState < 0) continue;
            const bool injects = p.role == roleCanal || p.role == roleRetFim
                              || (p.role == roleRetInicio && p.pair >= 0 && input->parts[(size_t) p.pair].fxMeasure);
            p.detector = p.role == roleReferencia || p.role == roleRetInicio
                      || (p.role == roleRetFim && p.fxMeasure && p.pair >= 0);
            if (injects) p.injIndex = k++;
        }

        if (k == 0) { err = "nenhum canal com o plugin está no projeto"; return false; }

        const double durSec = 0.4 + (k - 1) * T.spacingSec + (double) (T.M + T.post) / sr + 0.3;
        endWall = nowNs + nsFromSeconds (durSec);
        const int64_t capSamples = (int64_t) (durSec * sr * 1.25) + 8 * 4096;
        const int capBlocks = (int) (capSamples / 32) + 256;

        const uint32_t id = reg.measId.load() + 1;
        input->measId = id;

        for (auto& p : input->parts)
        {
            auto& s = reg.slots[p.slot];
            s.injState.store (0);
            s.injIndex.store (-1);
            s.capOn.store (0);
            if (p.injState < 0) continue;

            if (p.detector) s.cap.reset (capSamples, capBlocks, p.role == roleReferencia);
            if (p.injIndex >= 0)
            {
                p.seed = 0x9E3779B9u * (uint32_t) (p.injIndex + 1) ^ (id * 0x85EBCA6Bu) ^ 0x5bd1e995u;
                p.injLen = T.M;
                s.injSeed.store (p.seed);
                s.injLen.store (p.injLen);
                s.injWall.store (t0 + spacing * p.injIndex);
                s.injIndex.store (p.injIndex);
            }
            s.capOn.store (p.detector ? 1 : 0);
            s.measId.store (id);
        }

        numInjectors = k;
        startWall = nowNs;
        reg.measId.store (id);
        reg.deadlineWall.store (endWall + 3'000'000'000LL);
        reg.phase.store (phaseRunning);
        lastError.clear();
        return true;
    }

    // Avança a máquina de estados. Chamar ~20x por segundo.
    void tick (int64_t nowNs, int64_t epochMs)
    {
        const int ph = reg.phase.load();

        if (ph == phaseRunning && input)
        {
            int done = 0;
            for (auto& p : input->parts)
                if (p.injIndex >= 0 && reg.slots[p.slot].injState.load() == 2) ++done;
            injectedSoFar = done;

            if ((done == numInjectors && nowNs >= endWall) || nowNs >= endWall + 2'000'000'000LL)
                finishCapture (nowNs, epochMs);
        }
        else if (ph == phaseAnalyzing)
        {
            if (workerDone.load())
            {
                if (worker.joinable()) worker.join();
                apply (nowNs);
            }
            else if (nowNs > reg.deadlineWall.load() - 500'000'000)
            {
                reg.deadlineWall.store (nowNs + 5'000'000'000LL);   // análise ainda rodando
            }
        }
        else if (ph == phaseApplying)
        {
            if (nowNs >= applyUntil)
                reg.phase.store (phaseIdle);
        }
    }

    void abort()
    {
        if (reg.phase.load() != phaseIdle)
        {
            reg.phase.store (phaseIdle);
            waitWriters();
        }
    }

    // Volta os atrasos de antes da última medição.
    bool undo()
    {
        if (undoList.empty() || reg.phase.load() != phaseIdle) return false;
        for (auto& u : undoList)
        {
            auto& s = reg.slots[u.slot];
            if (s.claimed.load() == 1 && s.serial.load() == u.serial)
            {
                s.cmdDelay.store (u.delay);
                s.cmdSeq.fetch_add (1);
            }
        }
        undoList.clear();
        return true;
    }

    bool canUndo() const { return ! undoList.empty(); }
    int phase() const { return reg.phase.load(); }

    float progress (int64_t nowNs) const
    {
        const int ph = reg.phase.load();
        if (ph == phaseIdle) return 0.0f;
        if (ph != phaseRunning) return 1.0f;
        const double total = (double) (endWall - startWall);
        return total > 0 ? (float) std::clamp ((double) (nowNs - startWall) / total, 0.0, 1.0) : 0.0f;
    }

    int injected() const { return injectedSoFar; }
    int injectorsTotal() const { return numInjectors; }

    // Resultado da última medição (cópia, para a interface).
    std::vector<Row> rows() const
    {
        std::lock_guard<std::mutex> g (rowsLock);
        return lastRows;
    }

    MeasResult summary() const
    {
        std::lock_guard<std::mutex> g (rowsLock);
        return lastSummary;
    }

    std::string error() const
    {
        std::lock_guard<std::mutex> g (rowsLock);
        return lastError;
    }

private:
    void waitWriters()
    {
        for (int i = 0; i < kMaxSlots; ++i)
            while (reg.slots[i].writerBusy.load() != 0) std::this_thread::yield();
    }

    void finishCapture (int64_t nowNs, int64_t epochMs)
    {
        reg.phase.store (phaseAnalyzing);   // seq_cst: ninguém mais grava
        waitWriters();
        reg.deadlineWall.store (nowNs + 10'000'000'000LL);

        for (auto& p : input->parts)
        {
            auto& s = reg.slots[p.slot];
            s.capOn.store (0);
            s.injIndex.store (-1);
            if (p.injState < 0) continue;   // não estava sendo processado
            p.injState = s.injState.load();
            p.injRec = s.injRec;
            if (p.detector) p.cap = std::move (s.cap);
            s.cap = Capture {};
        }

        timeMs = epochMs;
        workerDone.store (false);
        auto* job = input.get();
        worker = std::thread ([this, job]
        {
            pending = analyze (*job);
            workerDone.store (true);
        });
    }

    void apply (int64_t nowNs)
    {
        pending.timeMs = timeMs;
        std::vector<Row> rowsNew;
        std::vector<UndoItem> undoNew;

        for (size_t i = 0; i < input->parts.size(); ++i)
        {
            const auto& p = input->parts[i];
            const auto& r = pending.res[i];
            auto& s = reg.slots[p.slot];
            const bool same = s.claimed.load() == 1 && s.serial.load() == p.serial;

            Row row;
            row.slot = p.slot; row.serial = p.serial; row.role = p.role; row.name = p.name;
            row.res = r; row.oldDelay = p.delay;
            rowsNew.push_back (row);

            if (! same) continue;

            s.resStatus.store (r.status);
            s.resPath.store (r.path);
            s.resDelay.store (r.newDelay);
            s.resFlags.store (r.flags);
            s.resRef.store (pending.reference);
            s.resLevelDb.store (r.levelDb);
            s.resTimeMs.store (timeMs);
            s.resSeq.fetch_add (1);

            const bool change = pending.ok && p.autoOn && (r.status == stOk || r.status == stTooLong || r.status == stRetLate)
                             && (p.role == roleCanal || p.role == roleRetFim);
            if (change)
            {
                undoNew.push_back ({ p.slot, p.serial, s.delay.load() });
                s.cmdDelay.store (r.newDelay);
                s.cmdSeq.fetch_add (1);
            }
        }

        {
            std::lock_guard<std::mutex> g (rowsLock);
            lastRows = std::move (rowsNew);
            lastSummary = pending;
            lastSummary.res.clear();
            lastError = pending.ok ? std::string() : pending.error;
        }

        if (pending.ok) undoList = std::move (undoNew);
        reg.lastRef.store (pending.ok ? pending.reference : -1);
        reg.lastRefTimeMs.store (timeMs);
        reg.resultSeq.fetch_add (1);

        input.reset();
        applyUntil = nowNs + 400'000'000;   // tempo para os atrasos entrarem antes de voltar o som
        reg.deadlineWall.store (applyUntil + 2'000'000'000LL);
        reg.phase.store (phaseApplying);
    }

    struct UndoItem { int slot; uint32_t serial; int delay; };

    Registry& reg;
    std::unique_ptr<MeasInput> input;
    std::thread worker;
    std::atomic<bool> workerDone { false };
    MeasResult pending;
    int64_t endWall = 0, startWall = 0, applyUntil = 0, timeMs = 0;
    int numInjectors = 0, injectedSoFar = 0;
    std::vector<UndoItem> undoList;

    mutable std::mutex rowsLock;
    std::vector<Row> lastRows;
    MeasResult lastSummary;
    std::string lastError;
};

//==============================================================================
// Textos para a interface (UTF-8).
inline const char* roleName (int role)
{
    switch (role)
    {
        case roleCanal:      return "Canal";
        case roleRetInicio:  return "Retorno: início";
        case roleRetFim:     return "Retorno: fim";
        case roleReferencia: return "Referência";
        case roleEnvios:     return "Envios";
        default:             return "";
    }
}

inline const char* statusText (int st)
{
    switch (st)
    {
        case stNone:          return "ainda não medido";
        case stOk:            return "ajustado";
        case stOkManual:      return "medido (atraso manual mantido)";
        case stNotProcessed:  return "não medido: o Logic não estava processando este canal (monitoração desligada, ou aux sem nada chegando)";
        case stNotDetected:   return "não medido: o teste não chegou na Referência (mudo, fader em -∞ ou saída diferente?)";
        case stTooLong:       return "atraso necessário passa do máximo";
        case stRetNoPair:     return "falta o par: use \"Retorno: início\" e \"Retorno: fim\" no mesmo aux";
        case stRetNoSenders:  return "nenhum canal medido manda para este retorno";
        case stRetNoReturn:   return "o retorno não chegou na Referência (mudo ou fader em -∞?)";
        case stRetLate:       return "o retorno já chega depois do seco: atraso 0";
        case stRetInfo:       return "mede os envios (o atraso fica no \"Retorno: fim\")";
        case stReference:     return "referência";
        case stInterrupted:   return "não medido: o Logic parou de processar este caminho no meio da medição";
        default:              return "";
    }
}

} // namespace aln
