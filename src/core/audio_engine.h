#pragma once
// GROUVI - Audio Engine (Etapa 1)
// Captura (miniaudio) -> ring SPSC -> thread de codificação Opus -> callback de envio.
// Recepção: decodifica Opus por participante -> FIFO por fonte -> mixagem no callback de reprodução.
// Etapa 1: dispositivos padrão do sistema, 48 kHz mono, transmissão contínua (PTT/VAD na Etapa 2).
#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <deque>
#include <thread>
#include "common.h"
#include "ringbuffer.h"
#include "dsp.h"
#include "volume.h"

struct OpusEncoder;
struct OpusDecoder;
struct DenoiseState;      // RNNoise

namespace grv {

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    bool start(std::string *error = nullptr);
    void stop();
    bool running() const { return m_running.load(); }

    void setMuted(bool m)    { m_muted.store(m); }
    void setDeafened(bool d) { m_deaf.store(d); }

    // Supressão de ruído em tempo real (RNNoise). Desligada = custo zero de CPU.
    void setNoiseSuppression(bool on) { m_ns.store(on); }
    bool noiseSuppression() const { return m_ns.load(); }
    // Qualidade do codificador (aplicada na hora, mesmo durante a call).
    void setQuality(int complexity, int bitrate) { m_complexity.store(complexity); m_bitrate.store(bitrate); m_encDirty.store(true); }

    // Chamado na thread de codificação com cada frame Opus pronto (20 ms).
    std::function<void(const uint8_t *, size_t)> onEncodedFrame;

    void pushIncoming(uint8_t sender, const uint8_t *opus, size_t n);
    void removeSource(uint8_t sender);

    // Volume local de cada participante (1.0 = normal = 100; até 10.0 = 1000). Só afeta o que VOCÊ ouve.
    void  setSourceGain(uint8_t sender, float gain);
    float sourceGain(uint8_t sender) const;

    float inputLevel() const { return m_inLevel.load(); }     // 0..1
    bool  isSpeaking(uint8_t sender) const;                    // voz recebida nos últimos 300 ms
    bool  localSpeaking() const { return m_localSpeaking.load(); }

    // Para testes (sem dispositivo de áudio).
    // Processa 960 amostras (2 blocos de 480) com o RNNoise; usado pelo encoder e pelos testes.
    static DenoiseState *denoiseCreate();
    static void denoiseDestroy(DenoiseState *st);
    static void denoise960(DenoiseState *st, short *pcm);
    static Bytes encodeOnce(const std::vector<short> &pcm960, int bitrate = 32000);
    static std::vector<short> decodeOnce(const Bytes &opus);

    void captureCallback(const short *in, unsigned frames);
    void playbackCallback(short *out, unsigned frames);

private:
    struct Source {
        OpusDecoder *dec = nullptr;
        std::deque<short> fifo;
        bool primed = false;
        float curGain = -1.f;               // ganho realmente aplicado (rampa suave até o alvo; evita estalos ao mexer na barra)
        int64_t lastVoiceMs = 0;
    };
    void encoderLoop();

    struct Impl;
    std::unique_ptr<Impl> m_impl;

    std::atomic<bool> m_running{false}, m_muted{false}, m_deaf{false}, m_ns{false}, m_encDirty{true};
    std::atomic<int> m_complexity{5}, m_bitrate{32000};
    DenoiseState *m_dn = nullptr;               // só existe enquanto a supressão está ligada
    std::atomic<float> m_inLevel{0.f};
    std::atomic<bool> m_localSpeaking{false};
    SpscRing<short> m_capRing{1 << 15};          // ~680 ms de áudio (64 KB)
    std::mutex m_wakeMutex;
    std::condition_variable m_wake;              // acorda o encoder só quando há 20 ms de áudio
    std::thread m_encThread;

    mutable std::mutex m_srcMutex;
    std::map<uint8_t, Source> m_sources;
    std::map<uint8_t, float> m_gains;
    BusProcessor m_bus;                         // compressor + limiter da mixagem (só a thread de reprodução usa)
};

} // namespace grv
