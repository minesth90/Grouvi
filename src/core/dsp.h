#pragma once
// GROUVI - processamento da mixagem final: compressor (só quando há amplificação alta) + limiter com lookahead.
// Objetivo: volumes bem acima de 100% sem estourar nem estalar. Com tudo em 100% ou menos e sinal abaixo do teto,
// a saída é idêntica à entrada (apenas atrasada em kLookahead amostras). Não faz milagre: o dispositivo de áudio tem limites.
#include <algorithm>
#include <cmath>
#include <cstring>

namespace grv {

class BusProcessor {
public:
    static constexpr int   kLookahead = 64;                 // ~1,3 ms a 48 kHz
    static constexpr float kCeiling   = 0.98f * 32768.f;    // teto do limiter (≈ -0,18 dBFS)

    BusProcessor() { reset(); }
    void reset()
    {
        std::memset(m_dly, 0, sizeof m_dly); std::memset(m_req, 0, sizeof m_req); std::memset(m_min, 0, sizeof m_min);
        for (int i = 0; i < kRing; ++i) m_req[i] = m_min[i] = 1.f;
        m_pos = 0; m_boxSum = float(kLookahead + 1); m_gain = 1.f; m_env = 0.f; m_wet = 0.f;
    }

    // 'boost' = maior ganho entre as vozes ouvidas agora (1.0 = normal). Processa 'n' amostras float (escala de 16 bits) no lugar.
    void process(float *x, int n, float boost)
    {
        const float wetT = std::min(1.f, std::max(0.f, (boost - 2.f) / 4.f));      // compressor entra de 200% a 600%
        const float ratio = 1.f + 1.5f * wetT;                                     // no máximo 2,5:1 (só doma picos; o limiter faz o resto)
        for (int i = 0; i < n; ++i) {
            float v = x[i];
            // ---- compressor (detector de pico suave; sai de cena sozinho quando wet = 0)
            const float a = std::fabs(v);
            m_env += (a > m_env ? kAtt : kRel) * (a - m_env);
            m_wet += (wetT - m_wet) * 0.0005f;
            if (m_wet > 0.0005f && m_env > 1.f) {
                const float over = 20.f * std::log10(m_env / kThr);                 // dB acima do limiar
                float gr = 0.f;
                if (over > kKnee * 0.5f) gr = over * (1.f - 1.f / ratio);
                else if (over > -kKnee * 0.5f) { const float t = over + kKnee * 0.5f; gr = (1.f - 1.f / ratio) * t * t / (2.f * kKnee); }
                if (gr > 0.f) v *= 1.f - m_wet + m_wet * std::pow(10.f, -gr / 20.f);
            }
            // ---- limiter com lookahead: v entra na linha de atraso; o que sai é o de kLookahead amostras atrás
            const int p = m_pos;
            if (p == 0) { m_boxSum = 0.f; for (int k = 0; k <= kLookahead; ++k) m_boxSum += m_min[(kRing - k) % kRing]; }   // evita deriva numérica
            m_dly[p] = v;
            const float peak = std::fabs(v);
            m_req[p] = peak > kCeiling ? kCeiling / peak : 1.f;
            float mn = 1.f;
            for (int k = 0; k <= kLookahead; ++k) mn = std::min(mn, m_req[(p - k + kRing) % kRing]);
            m_boxSum += mn - m_min[(p - kLookahead - 1 + kRing) % kRing]; m_min[p] = mn;   // média móvel dos mínimos (rampa suave)
            const float gs = m_boxSum / float(kLookahead + 1);
            const float rel = m_gain + (1.f - m_gain) * kLimRel;                      // recuperação lenta (≈ 80 ms)
            m_gain = std::min(gs, rel);
            const float out = m_dly[(p - kLookahead + kRing) % kRing] * m_gain;
            x[i] = std::max(-32768.f, std::min(32767.f, out));
            m_pos = (p + 1) % kRing;
        }
    }

private:
    static constexpr int   kRing = 128;                      // potência de 2 ≥ kLookahead + 2
    static constexpr float kThr = 0.355f * 32768.f;          // limiar do compressor: -9 dBFS
    static constexpr float kKnee = 6.f;                      // dB
    static constexpr float kAtt = 0.0042f, kRel = 0.00017f;  // ≈ 5 ms / ≈ 120 ms a 48 kHz
    static constexpr float kLimRel = 0.00026f;
    float m_dly[kRing], m_req[kRing], m_min[kRing];
    int   m_pos = 0;
    float m_boxSum = 0.f, m_gain = 1.f, m_env = 0.f, m_wet = 0.f;
};

} // namespace grv
