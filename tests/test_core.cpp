// Testes da Etapa 1. NÃO usam microfone/alto-falante: validam protocolo, Opus e a rede (loopback).
#define _USE_MATH_DEFINES
#include <cmath>
#include <cstdio>
#include <functional>
#include <thread>
#include <atomic>
#include <mutex>
#include "ids.h"
#include "ringbuffer.h"
#include "protocol.h"
#include "audio_engine.h"
#include "session.h"
#include "config.h"
#include <chrono>
#include <random>
#include <set>

using namespace grv;
static int g_fail = 0, g_pass = 0;
#define CHECK(cond) do { if (cond) { ++g_pass; } else { ++g_fail; std::printf("  FALHOU: %s (linha %d)\n", #cond, __LINE__); } } while (0)

static bool waitFor(const std::function<bool()> &c, int ms = 4000)
{
    const int64_t t0 = nowMs();
    while (!c() && nowMs() - t0 < ms) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return c();
}
static void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

static std::vector<short> sine(double hz, double amp)
{
    std::vector<short> v(kFrameSamples);
    for (int i = 0; i < kFrameSamples; ++i) v[i] = short(amp * 32767 * std::sin(2 * M_PI * hz * i / kSampleRate));
    return v;
}

static void testIds()
{
    std::printf("[ids]\n");
    for (int i = 0; i < 200; ++i) CHECK(isValidRoomId(generateRoomId()));
    CHECK(generateRoomId() != generateRoomId());
    CHECK(!isValidRoomId("GRV-0O1I1"));
    CHECK(!isValidRoomId("XYZ-82K91"));
    CHECK(!isValidRoomId("GRV-82K9"));
    CHECK(generateToken() != 0);
}

static void testRing()
{
    std::printf("[ringbuffer]\n");
    SpscRing<short> r(8);
    short in[6] = {1,2,3,4,5,6}, out[6] = {};
    CHECK(r.write(in, 6) == 6);
    CHECK(!r.read(out, 7));
    CHECK(r.read(out, 4) && out[0] == 1 && out[3] == 4);
    CHECK(r.write(in, 6) == 6);
    CHECK(r.available() == 8);
    CHECK(r.write(in, 1) == 0);
}

static void testProtocol()
{
    std::printf("[protocolo]\n");
    UdpHeader h; h.type = UdpVoice; h.sender = 7; h.token = 0xDEADBEEF; h.seq = 0xABCD;
    const uint8_t pl[3] = {'a', 'b', 'c'};
    Bytes pkt = packUdp(h, pl, 3);
    UdpHeader o; const uint8_t *p = nullptr; size_t n = 0;
    CHECK(pkt.size() == size_t(kUdpHeader + 3));
    CHECK(parseUdp(pkt.data(), pkt.size(), o, p, n) && o.type == UdpVoice && o.sender == 7 && o.token == 0xDEADBEEF && o.seq == 0xABCD && n == 3 && p[0] == 'a');
    CHECK(!parseUdp((const uint8_t *)"xx", 2, o, p, n));
    Bytes z = pkt; z[0] = 'Z';
    CHECK(!parseUdp(z.data(), z.size(), o, p, n));
    UdpHeader bad = h; bad.type = 9; Bytes bp = packUdp(bad, pl, 3);
    CHECK(!parseUdp(bp.data(), bp.size(), o, p, n));
    Bytes empty = packUdp(h);
    CHECK(!parseUdp(empty.data(), empty.size(), o, p, n));                 // voz sem payload
    Bytes big(kMaxOpusBytes + 1, 'x'); Bytes bg = packUdp(h, big.data(), big.size());
    CHECK(!parseUdp(bg.data(), bg.size(), o, p, n));

    Bytes f = frameCtrl(C_Hello, Writer().str("GRV-AAAAA").str("Ana").str("x"));
    Bytes part(f.begin(), f.begin() + 3); uint8_t t; Bytes body;
    CHECK(takeFrame(part, t, body) == 0);
    Bytes two = f; two.insert(two.end(), f.begin(), f.end());
    CHECK(takeFrame(two, t, body) == 1 && t == C_Hello);
    Reader r(body.data(), body.size());
    CHECK(r.str() == "GRV-AAAAA" && r.str() == "Ana" && r.str() == "x" && r.ok);
    CHECK(takeFrame(two, t, body) == 1 && takeFrame(two, t, body) == 0);
    Bytes huge = {0xFF, 0xFF, 1};
    CHECK(takeFrame(huge, t, body) == -1);
    Bytes zero = {0, 0};
    CHECK(takeFrame(zero, t, body) == -1);
    Reader trunc(body.data(), 2); trunc.str();
    CHECK(!trunc.ok);
}

static void testOpus()
{
    std::printf("[opus]\n");
    auto enc = AudioEngine::encodeOnce(sine(440, 0.4));
    CHECK(!enc.empty() && enc.size() < size_t(kMaxOpusBytes));
    auto dec = AudioEngine::decodeOnce(enc);
    CHECK(int(dec.size()) == kFrameSamples);
    double e = 0; for (short s : dec) e += double(s) * s;
    CHECK(std::sqrt(e / dec.size()) / 32768.0 > 0.01);
}

static double rmsOf(const std::vector<short> &v)
{ double e = 0; for (short s : v) e += double(s) * s; return std::sqrt(e / v.size()); }

static void testVolume()
{
    std::printf("[volume por participante]\n");
    AudioEngine au;                                   // sem dispositivo: usa só o mixer
    Bytes frame = AudioEngine::encodeOnce(sine(440, 0.1));
    for (int i = 0; i < 8; ++i) au.pushIncoming(5, frame.data(), frame.size());
    CHECK(au.sourceGain(5) == 1.f);
    std::vector<short> out(960);
    au.playbackCallback(out.data(), 960);             // 1.0 (aquece a linha de atraso do limiter)
    au.playbackCallback(out.data(), 960);
    const double r1 = rmsOf(out);
    CHECK(r1 > 100);
    au.setSourceGain(5, 2.f);
    au.playbackCallback(out.data(), 960);             // rampa suave de ~10 ms até o ganho novo
    au.playbackCallback(out.data(), 960);
    const double r2 = rmsOf(out);
    CHECK(r2 > r1 * 1.7 && r2 < r1 * 2.3);            // ~2x
    au.setSourceGain(5, 0.f);
    for (int k = 0; k < 4; ++k) { for (int i = 0; i < 2; ++i) au.pushIncoming(5, frame.data(), frame.size()); au.playbackCallback(out.data(), 960); }
    CHECK(rmsOf(out) < 1.0);                          // mudo
    au.setSourceGain(5, 4.f); CHECK(au.sourceGain(5) == 4.f);
    au.setSourceGain(5, 99.f); CHECK(au.sourceGain(5) == 10.f);   // limitado a 1000%
    au.removeSource(5); CHECK(au.sourceGain(5) == 1.f);          // id reaproveitado volta ao normal
    // outra pessoa não é afetada
    for (int i = 0; i < 8; ++i) { au.pushIncoming(6, frame.data(), frame.size()); }
    au.setSourceGain(5, 0.f);
    for (int k = 0; k < 3; ++k) au.playbackCallback(out.data(), 960);
    CHECK(rmsOf(out) > 100);
}

// ---- escala 0..1000, barra e aviso ----
static void testVolumeScale()
{
    std::printf("[volume 0-1000: escala, barra e aviso]\n");
    CHECK(vol::kMin == 0 && vol::kDefault == 100 && vol::kMax == 1000);
    CHECK(vol::clampPct(-5) == 0 && vol::clampPct(5000) == 1000);
    CHECK(vol::gainOf(0) == 0.f && vol::gainOf(100) == 1.f && vol::gainOf(1000) == 10.f);
    CHECK(vol::pctFromPos(0.f) == 0 && vol::pctFromPos(0.5f) == 100 && vol::pctFromPos(1.f) == 1000);
    int prev = -1; bool mono = true, round = true;
    for (int p = 0; p <= 1000; ++p) {
        const float t = vol::posFromPct(p);
        if (t < 0.f || t > 1.f) round = false;
        if (vol::pctFromPos(t) != p) round = false;
        if (p > 0 && vol::posFromPct(p) <= vol::posFromPct(p - 1)) mono = false;
        prev = p;
    }
    (void)prev; CHECK(mono); CHECK(round);                           // cada valor 0..1000 é alcançável e a barra é monotônica
    CHECK(vol::zoneOf(0) == vol::Normal && vol::zoneOf(100) == vol::Normal && vol::zoneOf(101) == vol::Elevated);
    CHECK(vol::zoneOf(499) == vol::Elevated && vol::zoneOf(500) == vol::Extreme && vol::zoneOf(1000) == vol::Extreme);
    CHECK(vol::snapToDefault(98) == 100 && vol::snapToDefault(103) == 100 && vol::snapToDefault(104) == 104 && vol::snapToDefault(96) == 96);
    vol::Warning w;
    CHECK(!w.needsConfirm(499) && w.needsConfirm(500) && w.needsConfirm(1000) && !w.needsConfirm(100));
    CHECK(w.applied(900) == 499 && w.applied(300) == 300);           // antes de aceitar: nunca passa de 499 no áudio
    w.accepted = true;
    CHECK(!w.needsConfirm(1000) && w.applied(900) == 900);           // depois de aceitar: não pergunta de novo
    CHECK(std::string(vol::warningText()).find("Volume extremamente elevado") != std::string::npos);
    AudioEngine au; au.setSourceGain(1, vol::gainOf(1000)); CHECK(au.sourceGain(1) == 10.f);
    au.setSourceGain(1, vol::gainOf(0)); CHECK(au.sourceGain(1) == 0.f);
}

// ---- qualidade: amplificar sem estourar ----
static double harmonicAmp(const std::vector<float> &x, int startIdx, int n, double hz, double fs)
{
    double re = 0, im = 0;
    for (int i = 0; i < n; ++i) { const double w = 0.5 - 0.5 * std::cos(2 * M_PI * i / (n - 1)); const double ph = 2 * M_PI * hz * (startIdx + i) / fs; re += w * x[startIdx + i] * std::cos(ph); im += w * x[startIdx + i] * std::sin(ph); }
    return std::sqrt(re * re + im * im);
}
static double thd(const std::vector<float> &x, int start, int n, double f0)
{
    const double f = harmonicAmp(x, start, n, f0, kSampleRate); double h = 0;
    for (int k = 2; k <= 9; ++k) { const double a = harmonicAmp(x, start, n, f0 * k, kSampleRate); h += a * a; }
    return std::sqrt(h) / f;
}
static void testAudioQuality()
{
    std::printf("[qualidade do audio amplificado]\n");
    // 1) transparente: em 100% e abaixo do teto, a saída é idêntica à entrada (atrasada pelo lookahead)
    { BusProcessor b; std::vector<float> in(4800), x;
      for (size_t i = 0; i < in.size(); ++i) in[i] = float(int(8000 * std::sin(2 * M_PI * 440 * i / 48000.0) + 3000 * std::sin(2 * M_PI * 1700 * i / 48000.0)));
      x = in; b.process(x.data(), int(x.size()), 1.f);
      bool same = true; for (size_t i = BusProcessor::kLookahead; i < x.size(); ++i) if (x[i] != in[i - BusProcessor::kLookahead]) same = false;
      CHECK(same); }
    // 2) seno de 1 kHz muito acima do fundo de escala: sem corte duro e com distorção bem menor que o clipping simples
    for (float g : {3.f, 5.f, 10.f}) {
        const int n = 48000; std::vector<float> in(n), x, hard(n);
        for (int i = 0; i < n; ++i) { in[i] = float(0.3 * 32768 * std::sin(2 * M_PI * 1000.0 * i / 48000.0)) * g; hard[i] = std::max(-32768.f, std::min(32767.f, in[i])); }
        x = in; BusProcessor b; for (int o = 0; o < n; o += 480) b.process(x.data() + o, 480, g);
        float pk = 0; int flat = 0, run = 0;
        for (int i = 24000; i < n; ++i) { pk = std::max(pk, std::fabs(x[i])); if (std::fabs(x[i]) >= 32767.f) { if (++run > flat) flat = run; } else run = 0; }
        const double tOut = thd(x, 24000, 16000, 1000), tHard = thd(hard, 24000, 16000, 1000);
        std::printf("  ganho %2.0fx: pico %.0f, distorcao %.2f%% (clipping simples: %.1f%%)\n", g, pk, tOut * 100, tHard * 100);
        CHECK(pk <= 32767.f); CHECK(flat < 2); CHECK(tOut < 0.05); if (tHard > 0.01) CHECK(tOut < tHard * 0.3);
    }
    // 3) via motor (decodifica Opus, mistura, limita): nenhum clipping duro e sem estalo ao mexer na barra
    { AudioEngine au; const Bytes fr = AudioEngine::encodeOnce(sine(500, 0.1));   // 500 Hz = 10 ciclos por quadro: sem salto de fase na emenda
      std::vector<short> out(960), all; double prevRms = 0; bool grows = true;
      for (float g : {1.f, 2.f, 5.f, 10.f}) {
          au.setSourceGain(7, g); all.clear();
          for (int k = 0; k < 40; ++k) { for (int j = 0; j < 2; ++j) au.pushIncoming(7, fr.data(), fr.size()); au.playbackCallback(out.data(), 960); au.playbackCallback(out.data(), 960); if (k >= 20) all.insert(all.end(), out.begin(), out.end()); }
          const double r = rmsOf(all); if (r < prevRms * 0.99) grows = false; prevRms = r;
          int run = 0, maxrun = 0; for (short s : all) { if (s >= 32767 || s <= -32768) maxrun = std::max(maxrun, ++run); else run = 0; }
          CHECK(maxrun < 2);
      }
      CHECK(grows);                                                    // mais volume = mais alto, sempre
      // arrastar a barra de 100 para 1000 com a voz tocando: sem saltos bruscos (estalos)
      AudioEngine a2; a2.setSourceGain(3, 1.f); int maxJump = 0; short last = 0;
      for (int k = 0; k < 60; ++k) {
          if (k == 20) a2.setSourceGain(3, 10.f);
          for (int j = 0; j < 2; ++j) a2.pushIncoming(3, fr.data(), fr.size());
          for (int c = 0; c < 2; ++c) {
              a2.playbackCallback(out.data(), 960);
              if (k >= 8) for (short s : out) { maxJump = std::max(maxJump, std::abs(int(s) - int(last))); last = s; }
          }
      }
      std::printf("  maior salto entre amostras ao ir de 100 para 1000: %d\n", maxJump);
      CHECK(maxJump < 4500); }
}

static void testRoomIds()
{
    std::printf("[room ids unicos]\n");
    std::set<std::string> seen;
    std::vector<std::string> ids;
    for (int i = 0; i < 3000; ++i) {
        std::string id = roomids::acquire();
        CHECK(isValidRoomId(id) && roomids::isActive(id) && seen.insert(id).second);   // válido, ativo e nunca repetido
        ids.push_back(id);
    }
    CHECK(!roomids::claim(ids[0]));                      // um ID ativo não pode ser reservado de novo
    roomids::release(ids[0]);
    CHECK(!roomids::isActive(ids[0]));                   // descartado ao desfazer a sala
    CHECK(roomids::claim(ids[0]) && roomids::isActive(ids[0]));
    for (auto &id : ids) roomids::release(id);
    CHECK(!roomids::isActive(ids[5]));
    for (int i = 0; i < 2000; ++i) { std::string id = roomids::acquire(); CHECK(seen.insert(id).second); roomids::release(id); }   // nunca reaproveita
}

static void testConfig()
{
    std::printf("[configuracoes]\n");
    Config d = Config::defaults();
    CHECK(d.profile == Lite && !d.setupDone && d.animations && !d.effects && !d.noise);
    CHECK(d.keys[A_Mute].vk == 'M' && d.keys[A_Mute].mods == (kModCtrl | kModShift));
    for (int i = 0; i < A_Count; ++i) CHECK(findConflict(d, i, d.keys[i]) == -1);       // padrões não colidem entre si
    CHECK(findConflict(d, A_Deafen, d.keys[A_Mute]) == A_Mute);                          // detecta conflito
    CHECK(findConflict(d, A_Mute, Key{}) == -1);
    // atualizador: config de versão antiga (sem "auto_update") continua válida e herda o padrão; valor salvo é preservado
    CHECK(d.autoUpdate);
    CHECK(Config::parse("profile=2\ntheme=0\nsetup_done=1\n").autoUpdate);
    CHECK(Config::parse("profile=2\ntheme=0\nsetup_done=1\n").profile == Normal);
    { Config o = d; o.autoUpdate = false; const Config r = Config::parse(o.serialize()); CHECK(!r.autoUpdate); }

    // atalhos globais: bloqueia teclas soltas e combinações comuns que travariam o PC inteiro
    CHECK(keyAllowed(Key{'M', kModCtrl | kModShift}) && keyAllowed(Key{'G', kModCtrl | kModAlt}));
    CHECK(keyAllowed(Key{0x77, 0}) && keyAllowed(Key{0x78, kModCtrl}) && keyAllowed(Key{0x13, 0}));   // F8, Ctrl+F9, Pause
    CHECK(!keyAllowed(Key{'M', 0}) && !keyAllowed(Key{'C', kModCtrl}) && !keyAllowed(Key{'A', kModShift}) && !keyAllowed(Key{}));
    CHECK(!keyAllowed(Key{0x20, 0}) && !keyAllowed(Key{0x0D, kModAlt}));                                 // Espaço, Alt+Enter
    for (int i = 0; i < A_Count; ++i) CHECK(keyAllowed(d.keys[i]));                                     // padrões são válidos

    // ida e volta (salvar -> carregar)
    Config c = d; c.profile = UltraLite; c.setupDone = true; c.animations = false; c.autostart = true; c.tray = true;
    c.notifications = false; c.noise = true; c.keys[A_Window] = {0x78, kModAlt}; c.keys[A_Leave] = Key{};
    Config r = Config::parse(c.serialize());
    CHECK(r.profile == UltraLite && r.setupDone && !r.animations && r.autostart && r.tray && !r.notifications && r.noise);
    CHECK(r.keys[A_Window].vk == 0x78 && r.keys[A_Window].mods == kModAlt && r.keys[A_Leave].empty());
    CHECK(r.serialize() == c.serialize());

    // arquivo ausente/vazio/lixo -> padrões seguros; valores absurdos são limitados
    CHECK(Config::parse("").profile == Lite && Config::parse("").theme == 1);
    CHECK(Config::parse("theme=0").theme == 0 && Config::parse("theme=2").theme == 2 && Config::parse("theme=9").theme == 2 && Config::parse("theme=-3").theme == 0);
    { Config tc = d; tc.theme = 2; CHECK(Config::parse(tc.serialize()).theme == 2); }
    Config g = Config::parse("lixo sem igual\nprofile=99\nkey_mute=999,9\nkey_noise=abc\n\n=\n");
    CHECK(g.profile == Normal && g.keys[A_Mute].vk == 'M' && g.keys[A_Noise].vk == 'N');
    CHECK(Config::parse("profile=-5\r\n").profile == UltraLite);
    // atalhos duplicados num arquivo editado à mão: o segundo é limpo
    Config dup = Config::parse("key_mute=77,6\nkey_deafen=77,6\n");
    CHECK(dup.keys[A_Mute].vk == 77 && dup.keys[A_Deafen].empty());

    // o perfil controla recursos reais e cresce de Ultra Lite para Normal
    Config u, l, n; u.applyProfileDefaults(UltraLite); l.applyProfileDefaults(Lite); n.applyProfileDefaults(Normal);
    CHECK(u.uiIntervalMs() > l.uiIntervalMs() && l.uiIntervalMs() > n.uiIntervalMs());
    CHECK(u.opusComplexity() < l.opusComplexity() && l.opusComplexity() < n.opusComplexity());
    CHECK(u.opusBitrate() < n.opusBitrate());
    CHECK(!u.showMeter() && l.showMeter() && u.trimMemory() && !n.trimMemory());
    CHECK(!u.animationsOn() && !u.effectsOn() && l.animationsOn() && !l.effectsOn() && n.animationsOn() && n.effectsOn());
    u.animations = true; u.effects = true;                                              // Ultra Lite nunca liga animações/efeitos
    CHECK(!u.animationsOn() && !u.effectsOn());
}

static double rmsF(const std::vector<short> &v, size_t a, size_t b)
{ double e = 0; for (size_t i = a; i < b; ++i) e += double(v[i]) * v[i]; return std::sqrt(e / double(b - a)); }

static void runDenoise(std::vector<short> &v)
{
    DenoiseState *st = AudioEngine::denoiseCreate();
    for (size_t f = 0; f + kFrameSamples <= v.size(); f += kFrameSamples) AudioEngine::denoise960(st, v.data() + f);
    AudioEngine::denoiseDestroy(st);
}

static void testNoise()
{
    std::printf("[supressao de ruido (RNNoise)]\n");
    std::mt19937 rng(1234);
    std::uniform_int_distribution<int> uni(-2500, 2500);
    const size_t frames = 300, n = frames * kFrameSamples, a = n / 2;     // 6 s; mede só a 2ª metade (depois de adaptar)
    auto db = [](double x, double y) { return 20 * std::log10(y / x); };

    // 1) chiado/ruído branco constante
    std::vector<short> w(n); for (auto &s : w) s = short(uni(rng));
    std::vector<short> wo = w; runDenoise(wo);
    std::printf("  chiado constante      : %.0f -> %.0f (%.1f dB)\n", rmsF(w, a, n), rmsF(wo, a, n), db(rmsF(w, a, n), rmsF(wo, a, n)));
    CHECK(rmsF(wo, a, n) < rmsF(w, a, n) * 0.18);                          // >= ~15 dB

    // 2) ventilador/ar-condicionado: ruído grave (passa-baixa), nível alto
    std::vector<short> f(n); double y = 0;
    for (auto &s : f) { y += 0.04 * (uni(rng) * 6.0 - y); s = short(std::max(-30000.0, std::min(30000.0, y))); }
    const double scale = 1500.0 / rmsF(f, a, n); for (auto &s : f) s = short(s * scale);
    std::vector<short> fo = f; runDenoise(fo);
    std::printf("  ventilador (grave)    : %.0f -> %.0f (%.1f dB)\n", rmsF(f, a, n), rmsF(fo, a, n), db(rmsF(f, a, n), rmsF(fo, a, n)));
    CHECK(rmsF(fo, a, n) < rmsF(f, a, n) * 0.35);                          // >= ~9 dB

    // 3) cliques isolados (rajadas curtas que decaem, tipo tecla): o pico deve cair
    std::vector<short> c(n, 0); std::normal_distribution<double> nd(0, 1);
    for (int k = 0; k < 20; ++k) for (int i = 0; i < 600; ++i) { size_t p = size_t(k) * 14400 + 4000 + size_t(i); if (p < n) c[p] = short(std::max(-30000.0, std::min(30000.0, nd(rng) * std::exp(-i / 60.0) * 9000))); }
    std::vector<short> co = c; runDenoise(co);
    int pin = 0, pout = 0; for (size_t i = a; i < n; ++i) { pin = std::max(pin, std::abs(int(c[i]))); pout = std::max(pout, std::abs(int(co[i]))); }
    std::printf("  cliques de teclado    : pico %d -> %d (%.1f dB)\n", pin, pout, db(pin, pout));
    CHECK(pout < pin * 0.6);

    // 4) sinal parecido com voz (harmônicos de 120 Hz com modulação silábica) deve passar quase intacto
    std::vector<short> v(n);
    for (size_t i = 0; i < n; ++i) {
        const double t = double(i) / kSampleRate, env = 0.5 + 0.5 * std::sin(2 * M_PI * 3.5 * t);
        double s = 0; for (int h = 1; h <= 12; ++h) s += std::sin(2 * M_PI * 120.0 * h * t) / h;
        v[i] = short(4000 * env * s);
    }
    std::vector<short> vo = v; runDenoise(vo);
    std::printf("  sinal tipo voz        : %.0f -> %.0f (%.1f dB)\n", rmsF(v, a, n), rmsF(vo, a, n), db(rmsF(v, a, n), rmsF(vo, a, n)));
    CHECK(rmsF(vo, a, n) > rmsF(v, a, n) * 0.7);

    // custo de CPU (mede neste servidor; num PC doméstico varia)
    std::vector<short> t2 = w;
    DenoiseState *st = AudioEngine::denoiseCreate();
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t k = 0; k + kFrameSamples <= t2.size(); k += kFrameSamples) AudioEngine::denoise960(st, t2.data() + k);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / double(frames);
    std::printf("  custo: %.3f ms por frame de 20 ms = %.2f%% de 1 nucleo (neste servidor)\n", ms, ms / 20.0 * 100.0);
    CHECK(ms < 10.0);                                                       // cabe com folga em tempo real

    // extremos: silêncio e sinal estourado não podem travar nem gerar valores fora da faixa
    std::vector<short> ext(kFrameSamples, 0);
    for (int i = 0; i < 20; ++i) AudioEngine::denoise960(st, ext.data());
    for (int i = 0; i < kFrameSamples; ++i) ext[i] = (i & 1) ? 32767 : -32768;
    for (int i = 0; i < 20; ++i) AudioEngine::denoise960(st, ext.data());
    AudioEngine::denoiseDestroy(st);
    AudioEngine au; au.setNoiseSuppression(true); CHECK(au.noiseSuppression());
    au.setQuality(2, 24000);                                                // não deve travar fora de uma call
    CHECK(true);
}

struct Node {
    AudioEngine audio; Session session; std::mutex m; std::string lastDisc;
    Node() : session(&audio) {
        session.setEventHandler([this](Session::EventType t, const std::string &s) {
            if (t == Session::EvDisconnected) { std::lock_guard<std::mutex> l(m); lastDisc = s; }
        });
    }
    std::string disc() { std::lock_guard<std::mutex> l(m); return lastDisc; }
    void clearDisc() { std::lock_guard<std::mutex> l(m); lastDisc.clear(); }
    bool has(const char *s) { return disc().find(s) != std::string::npos; }
};

static void feed(Node &n, const Bytes &frame, int times = 5)
{ for (int i = 0; i < times; ++i) n.audio.onEncodedFrame(frame.data(), frame.size()); }

static void testNetwork()
{
    std::printf("[rede loopback: host + clientes]\n");
    const uint16_t port = 47123;
    Node host, a, b;
    std::string err;
    CHECK(host.session.createRoom("Host", port, "segredo", 3, &err));
    const std::string room = host.session.roomId();
    CHECK(isValidRoomId(room));

    // ciclo de vida do Room ID: dois hosts ao mesmo tempo têm IDs diferentes; ao desfazer a sala o ID some e a próxima sala ganha outro
    {
        Node h2; std::string e3;
        CHECK(h2.session.createRoom("Outro", 47124, "", 4, &e3));
        CHECK(h2.session.roomId() != room && isValidRoomId(h2.session.roomId()));
        CHECK(roomids::isActive(room) && roomids::isActive(h2.session.roomId()));
        const std::string old2 = h2.session.roomId();
        h2.session.leave();
        CHECK(h2.session.roomId().empty() && !roomids::isActive(old2) && roomids::isActive(room));
        CHECK(h2.session.createRoom("Outro", 47124, "", 4, &e3));
        CHECK(h2.session.roomId() != old2);              // a sala nova nunca reutiliza o ID da anterior
        Node c2; c2.session.joinRoom("Z", "127.0.0.1", 47124, old2, "");
        CHECK(waitFor([&] { return !c2.disc().empty(); }));
        CHECK(c2.has("Sala"));                           // o ID antigo não vale mais
        h2.session.leave();
    }

    // porta já em uso
    { Node dup; std::string e2; CHECK(!dup.session.createRoom("X", port, "", 4, &e2) && !e2.empty()); }

    a.session.joinRoom("A", "127.0.0.1", port, "GRV-22222", "segredo");
    CHECK(waitFor([&] { return !a.disc().empty(); }));
    CHECK(a.has("Sala"));
    a.clearDisc();
    a.session.joinRoom("A", "127.0.0.1", port, room, "errada");
    CHECK(waitFor([&] { return !a.disc().empty(); }));
    CHECK(a.has("Senha"));
    a.clearDisc();
    CHECK(host.session.participants().size() == 1);

    // sem host ouvindo
    { Node n; n.session.joinRoom("Z", "127.0.0.1", 47999, room, ""); CHECK(waitFor([&] { return !n.disc().empty(); })); CHECK(n.has("Falha")); }
    // endereço inválido
    { Node n; n.session.joinRoom("Z", "host.invalido.grouvi.test", port, room, ""); CHECK(waitFor([&] { return !n.disc().empty(); }, 8000)); }

    // minúsculas no Room ID são aceitas
    std::string lower = room; for (auto &c : lower) c = char(std::tolower((unsigned char)c));
    a.session.joinRoom("Ana", "127.0.0.1", port, lower, "segredo");
    CHECK(waitFor([&] { return a.session.participants().size() == 2 && host.session.participants().size() == 2; }));
    b.session.joinRoom("Bia", "127.0.0.1", port, room, "segredo");
    CHECK(waitFor([&] { return b.session.participants().size() == 3 && a.session.participants().size() == 3; }));
    CHECK(a.session.myId() != b.session.myId() && a.session.myId() != 0);
    CHECK(a.session.role() == Session::Client && host.session.role() == Session::Host);

    sleepMs(300);   // UDP hello registra os endpoints

    Bytes frame = AudioEngine::encodeOnce(sine(440, 0.4));
    feed(a, frame);
    CHECK(waitFor([&] { return host.audio.isSpeaking(a.session.myId()) && b.audio.isSpeaking(a.session.myId()); }));
    feed(host, frame);
    CHECK(waitFor([&] { return a.audio.isSpeaking(0) && b.audio.isSpeaking(0); }));
    CHECK(!a.audio.isSpeaking(b.session.myId()));
    CHECK(!a.audio.isSpeaking(a.session.myId()));                 // não ouve a si mesmo

    Node c;
    c.session.joinRoom("Cris", "127.0.0.1", port, room, "segredo");
    CHECK(waitFor([&] { return !c.disc().empty(); }));
    CHECK(c.has("cheia"));

    const uint8_t bid = b.session.myId();
    host.session.kick(bid);
    CHECK(waitFor([&] { return !b.disc().empty(); }));
    CHECK(b.has("removido"));
    CHECK(waitFor([&] { return host.session.participants().size() == 2 && a.session.participants().size() == 2; }));

    a.session.leave();
    CHECK(waitFor([&] { return host.session.participants().size() == 1; }));

    Node d; d.session.joinRoom("Dan", "127.0.0.1", port, room, "segredo");
    CHECK(waitFor([&] { return d.session.participants().size() == 2; }));
    {   // voz com token falso é ignorada
        sock_t s = ::socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in to{}; to.sin_family = AF_INET; to.sin_port = htons(port); inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);
        UdpHeader h; h.type = UdpVoice; h.sender = d.session.myId(); h.token = 12345; h.seq = 1;
        Bytes pkt = packUdp(h, frame.data(), frame.size());
        for (int i = 0; i < 5; ++i) ::sendto(s, (const char *)pkt.data(), int(pkt.size()), 0, (sockaddr *)&to, sizeof to);
        sleepMs(300); closeSock(s);
        CHECK(!host.audio.isSpeaking(d.session.myId()));
    }
    host.session.leave();
    CHECK(waitFor([&] { return !d.disc().empty(); }));
    CHECK(d.has("encerrou"));
}

int main()
{
    netInit();
    testIds(); testRing(); testProtocol(); testOpus(); testVolume(); testVolumeScale(); testAudioQuality(); testRoomIds(); testConfig(); testNoise(); testNetwork();
    std::printf("\nResultado: %d ok, %d falhas\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
