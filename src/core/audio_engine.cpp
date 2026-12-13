#include "audio_engine.h"

#define MINIAUDIO_IMPLEMENTATION
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS   // só o backend padrão do sistema: menos código e memória
#ifdef _WIN32
  #define MA_ENABLE_WASAPI
#else
  #define MA_ENABLE_PULSEAUDIO             // PulseAudio/PipeWire-pulse (carregado em tempo de execução, sem dependência de link)
  #define MA_ENABLE_ALSA                   // plano B
#endif
#define MA_NO_ENCODING
#define MA_NO_DECODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#include "../../third_party/miniaudio/miniaudio.h"

#include <opus.h>
extern "C" {
#include <rnnoise.h>
}
#include <algorithm>
#include <cmath>

namespace grv {

struct AudioEngine::Impl {
    ma_context ctx{};
    ma_device cap{};
    ma_device play{};
    bool ctxInit = false, capInit = false, playInit = false;
    OpusEncoder *enc = nullptr;
};

static void capCb(ma_device *d, void *, const void *in, ma_uint32 frames)
{ static_cast<AudioEngine *>(d->pUserData)->captureCallback(static_cast<const short *>(in), frames); }
static void playCb(ma_device *d, void *out, const void *, ma_uint32 frames)
{ static_cast<AudioEngine *>(d->pUserData)->playbackCallback(static_cast<short *>(out), frames); }

AudioEngine::AudioEngine() : m_impl(new Impl) {}
AudioEngine::~AudioEngine() { stop(); }

bool AudioEngine::start(std::string *error)
{
    if (m_running.load()) return true;
    auto fail = [&](const char *msg) { if (error) *error = msg; stop(); return false; };

    int opusErr = 0;
    m_impl->enc = opus_encoder_create(kSampleRate, 1, OPUS_APPLICATION_VOIP, &opusErr);
    if (!m_impl->enc || opusErr != OPUS_OK) return fail("Falha ao criar o encoder Opus.");
    opus_encoder_ctl(m_impl->enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    m_encDirty.store(true);                                  // bitrate/complexidade são aplicados no loop do encoder

    if (ma_context_init(nullptr, 0, nullptr, &m_impl->ctx) != MA_SUCCESS)
        return fail("Falha ao inicializar o sistema de áudio.");
    m_impl->ctxInit = true;

    ma_device_config cc = ma_device_config_init(ma_device_type_capture);
    cc.capture.format = ma_format_s16; cc.capture.channels = 1;
    cc.sampleRate = kSampleRate; cc.dataCallback = capCb; cc.pUserData = this;
    cc.periodSizeInMilliseconds = 10;
    if (ma_device_init(&m_impl->ctx, &cc, &m_impl->cap) != MA_SUCCESS)
        return fail("Não foi possível abrir o microfone padrão do sistema.");
    m_impl->capInit = true;

    ma_device_config pc = ma_device_config_init(ma_device_type_playback);
    pc.playback.format = ma_format_s16; pc.playback.channels = 1;
    pc.sampleRate = kSampleRate; pc.dataCallback = playCb; pc.pUserData = this;
    pc.periodSizeInMilliseconds = 10;
    if (ma_device_init(&m_impl->ctx, &pc, &m_impl->play) != MA_SUCCESS)
        return fail("Não foi possível abrir a saída de áudio padrão do sistema.");
    m_impl->playInit = true;

    m_running.store(true);
    m_encThread = std::thread([this] { encoderLoop(); });
    if (ma_device_start(&m_impl->cap) != MA_SUCCESS || ma_device_start(&m_impl->play) != MA_SUCCESS)
        return fail("Falha ao iniciar os dispositivos de áudio.");
    return true;
}

void AudioEngine::stop()
{
    m_running.store(false);
    m_wake.notify_all();
    if (m_encThread.joinable()) m_encThread.join();
    if (m_impl->capInit)  { ma_device_uninit(&m_impl->cap);  m_impl->capInit = false; }
    if (m_impl->playInit) { ma_device_uninit(&m_impl->play); m_impl->playInit = false; }
    if (m_impl->ctxInit)  { ma_context_uninit(&m_impl->ctx); m_impl->ctxInit = false; }
    if (m_impl->enc)      { opus_encoder_destroy(m_impl->enc); m_impl->enc = nullptr; }
    if (m_dn)             { denoiseDestroy(m_dn); m_dn = nullptr; }
    std::lock_guard<std::mutex> lk(m_srcMutex);
    for (auto &kv : m_sources) if (kv.second.dec) opus_decoder_destroy(kv.second.dec);
    m_sources.clear();
    m_gains.clear();
}

void AudioEngine::captureCallback(const short *in, unsigned frames)
{
    if (in) m_capRing.write(in, frames);
    if (m_capRing.available() >= size_t(kFrameSamples)) m_wake.notify_one();
}

void AudioEngine::encoderLoop()
{
    std::vector<short> pcm(kFrameSamples);
    unsigned char out[kMaxOpusBytes];
    while (m_running.load()) {
        if (!m_capRing.read(pcm.data(), kFrameSamples)) {
            std::unique_lock<std::mutex> lk(m_wakeMutex);     // dorme até o microfone entregar mais áudio
            m_wake.wait_for(lk, std::chrono::milliseconds(20), [this] {
                return !m_running.load() || m_capRing.available() >= size_t(kFrameSamples);
            });
            continue;
        }
        if (m_encDirty.exchange(false)) {
            opus_encoder_ctl(m_impl->enc, OPUS_SET_COMPLEXITY(m_complexity.load()));
            opus_encoder_ctl(m_impl->enc, OPUS_SET_BITRATE(m_bitrate.load()));
        }
        const bool muted = m_muted.load();
        if (m_ns.load() && !muted) {                          // supressão de ruído só roda se ligada e com o mic aberto
            if (!m_dn) m_dn = denoiseCreate();
            if (m_dn) denoise960(m_dn, pcm.data());
        } else if (m_dn && !m_ns.load()) {
            denoiseDestroy(m_dn); m_dn = nullptr;
        }
        double sum = 0;
        for (short s : pcm) sum += double(s) * s;
        const float rms = float(std::sqrt(sum / kFrameSamples) / 32768.0);
        m_inLevel.store(std::min(1.f, rms * 4.f));
        m_localSpeaking.store(!muted && rms > 0.01f);
        if (muted || !onEncodedFrame) continue;
        const int n = opus_encode(m_impl->enc, pcm.data(), kFrameSamples, out, kMaxOpusBytes);
        if (n > 0) onEncodedFrame(out, size_t(n));
    }
}

void AudioEngine::pushIncoming(uint8_t sender, const uint8_t *opus, size_t len)
{
    short pcm[kFrameSamples];
    std::lock_guard<std::mutex> lk(m_srcMutex);
    Source &s = m_sources[sender];
    if (!s.dec) {
        int e = 0;
        s.dec = opus_decoder_create(kSampleRate, 1, &e);
        if (!s.dec || e != OPUS_OK) { s.dec = nullptr; m_sources.erase(sender); return; }
    }
    const int n = opus_decode(s.dec, opus, int(len), pcm, kFrameSamples, 0);
    if (n <= 0) return;
    double sum = 0;
    for (int i = 0; i < n; ++i) { s.fifo.push_back(pcm[i]); sum += double(pcm[i]) * pcm[i]; }
    if (std::sqrt(sum / n) / 32768.0 > 0.01) s.lastVoiceMs = nowMs();
    const size_t cap = size_t(kFrameSamples) * 10;      // máx. 200 ms: descarta o mais antigo
    while (s.fifo.size() > cap) s.fifo.pop_front();
}

void AudioEngine::removeSource(uint8_t sender)
{
    std::lock_guard<std::mutex> lk(m_srcMutex);
    auto it = m_sources.find(sender);
    m_gains.erase(sender);     // o id pode ser reaproveitado por outra pessoa: volta ao normal
    if (it == m_sources.end()) return;
    if (it->second.dec) opus_decoder_destroy(it->second.dec);
    m_sources.erase(it);
}

void AudioEngine::setSourceGain(uint8_t sender, float gain)
{
    gain = std::max(0.f, std::min(vol::gainOf(vol::kMax), gain));
    std::lock_guard<std::mutex> lk(m_srcMutex);
    m_gains[sender] = gain;
}

float AudioEngine::sourceGain(uint8_t sender) const
{
    std::lock_guard<std::mutex> lk(m_srcMutex);
    auto it = m_gains.find(sender);
    return it == m_gains.end() ? 1.f : it->second;
}

bool AudioEngine::isSpeaking(uint8_t sender) const
{
    std::lock_guard<std::mutex> lk(m_srcMutex);
    auto it = m_sources.find(sender);
    return it != m_sources.end() && it->second.lastVoiceMs != 0 && (nowMs() - it->second.lastVoiceMs) < 300;
}

void AudioEngine::playbackCallback(short *out, unsigned frames)
{
    float mixLocal[2048];                                 // sem alocação no thread de áudio
    std::vector<float> mixBig;
    float *mix = mixLocal;
    if (frames > 2048) { mixBig.assign(frames, 0.f); mix = mixBig.data(); }
    else for (unsigned i = 0; i < frames; ++i) mix[i] = 0.f;
    float boost = 1.f;                                    // maior ganho entre as vozes ouvidas (liga o compressor em volumes altos)
    if (!m_deaf.load()) {
        std::lock_guard<std::mutex> lk(m_srcMutex);
        const size_t prime = size_t(kFrameSamples) * 3;     // pré-buffer de 60 ms
        for (auto &kv : m_sources) {
            Source &s = kv.second;
            if (!s.primed && s.fifo.size() >= prime) s.primed = true;
            if (!s.primed) continue;
            auto g = m_gains.find(kv.first);
            const float target = g == m_gains.end() ? 1.f : g->second;
            if (s.curGain < 0.f) s.curGain = target;
            if (target > boost) boost = target;
            for (unsigned i = 0; i < frames; ++i) {
                if (s.fifo.empty()) { s.primed = false; break; }   // underflow: reenche
                if (s.curGain != target) {                          // rampa de ~5 ms até o ganho novo (sem "clique" ao arrastar a barra)
                    s.curGain += (target - s.curGain) * 0.0042f;
                    if (std::fabs(target - s.curGain) < 1e-3f) s.curGain = target;
                }
                mix[i] += float(s.fifo.front()) * s.curGain;
                s.fifo.pop_front();
            }
        }
    }
    m_bus.process(mix, int(frames), boost);               // compressor (volume alto) + limiter: sem estouro nem clipping duro
    for (unsigned i = 0; i < frames; ++i) out[i] = short(std::lrintf(mix[i]));
}

DenoiseState *AudioEngine::denoiseCreate() { return rnnoise_create(nullptr); }
void AudioEngine::denoiseDestroy(DenoiseState *st) { if (st) rnnoise_destroy(st); }

void AudioEngine::denoise960(DenoiseState *st, short *pcm)
{
    float in[480], out[480];
    for (int h = 0; h < 2; ++h) {                            // 960 amostras = 2 blocos de 10 ms (480)
        short *p = pcm + h * 480;
        for (int i = 0; i < 480; ++i) in[i] = float(p[i]);
        rnnoise_process_frame(st, out, in);
        for (int i = 0; i < 480; ++i) {
            const float v = out[i] < -32768.f ? -32768.f : (out[i] > 32767.f ? 32767.f : out[i]);
            p[i] = short(v);
        }
    }
}

Bytes AudioEngine::encodeOnce(const std::vector<short> &pcm, int bitrate)
{
    int e = 0;
    OpusEncoder *enc = opus_encoder_create(kSampleRate, 1, OPUS_APPLICATION_VOIP, &e);
    if (!enc) return {};
    opus_encoder_ctl(enc, OPUS_SET_BITRATE(bitrate));
    unsigned char out[kMaxOpusBytes];
    const int n = opus_encode(enc, pcm.data(), kFrameSamples, out, kMaxOpusBytes);
    opus_encoder_destroy(enc);
    return n > 0 ? Bytes(out, out + n) : Bytes();
}

std::vector<short> AudioEngine::decodeOnce(const Bytes &opus)
{
    int e = 0;
    OpusDecoder *dec = opus_decoder_create(kSampleRate, 1, &e);
    if (!dec) return {};
    std::vector<short> pcm(kFrameSamples);
    const int n = opus_decode(dec, opus.data(), int(opus.size()), pcm.data(), kFrameSamples, 0);
    opus_decoder_destroy(dec);
    if (n <= 0) return {};
    pcm.resize(n);
    return pcm;
}

} // namespace grv
