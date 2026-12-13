#pragma once
// GROUVI - escala de volume por participante (0..1000, padrão 100) e regras do aviso. Comum às duas interfaces.
#include <cmath>

namespace grv { namespace vol {

constexpr int kMin = 0, kMax = 1000, kDefault = 100;
constexpr int kElevatedFrom = 101, kExtremeFrom = 500;
constexpr int kSafeCap = kExtremeFrom - 1;       // enquanto o aviso não foi aceito, o áudio nunca passa disto

enum Zone { Normal = 0, Elevated = 1, Extreme = 2 };

inline int  clampPct(int p) { return p < kMin ? kMin : (p > kMax ? kMax : p); }
inline Zone zoneOf(int p)   { return p >= kExtremeFrom ? Extreme : (p >= kElevatedFrom ? Elevated : Normal); }
inline float gainOf(int p)  { return float(clampPct(p)) / 100.f; }                  // 100 -> 1.0 ; 1000 -> 10.0
inline int  pctOfGain(float g) { return clampPct(int(std::lround(g * 100.f))); }

// Barra: a metade esquerda cobre 0..100 (onde se mexe mais) e a direita 100..1000; o "100" recomendado fica no centro.
inline int pctFromPos(float t)
{
    if (t <= 0.f) return kMin;
    if (t >= 1.f) return kMax;
    return clampPct(t < 0.5f ? int(std::lround(t * 2.f * 100.f)) : int(std::lround(100.f + (t - 0.5f) * 2.f * 900.f)));
}
inline float posFromPct(int p)
{
    p = clampPct(p);
    return p <= 100 ? float(p) / 200.f : 0.5f + float(p - 100) / 1800.f;
}
inline int snapToDefault(int p) { return (p >= kDefault - 3 && p <= kDefault + 3) ? kDefault : p; }   // "ímã" no 100

inline const char *zoneName(Zone z) { return z == Normal ? "Normal (recomendado)" : (z == Elevated ? "Amplificação elevada" : "Volume extremamente elevado"); }
inline const char *warningText()
{
    return "ATENÇÃO: Volume extremamente elevado! Esse nível pode prejudicar sua audição, dependendo do dispositivo e do tempo de exposição. Utilize com cuidado.";
}

// Aviso inteligente: nunca durante o arrasto. Pergunta quando o usuário SOLTA a barra em >= 500 e ainda não aceitou nesta sessão
// do programa; depois de aceito, não pergunta de novo (nem em outros participantes).
struct Warning {
    bool accepted = false;
    bool needsConfirm(int releasedPct) const { return releasedPct >= kExtremeFrom && !accepted; }
    int  applied(int draggedPct) const { return accepted ? draggedPct : (draggedPct > kSafeCap ? kSafeCap : draggedPct); }   // valor realmente ouvido durante o arrasto
};

}} // namespace grv::vol
