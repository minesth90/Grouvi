#pragma once
// GROUVI - tipos e utilidades comuns (sem Qt, só C++17 padrão).
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include <chrono>
#include <cstdio>

namespace grv {

using Bytes = std::vector<uint8_t>;

constexpr int kSampleRate   = 48000;
constexpr int kFrameSamples = 960;     // 20 ms @ 48 kHz
constexpr int kMaxOpusBytes = 400;
constexpr int kDefaultPort  = 45000;

inline int64_t nowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Aleatoriedade do sistema operacional (Windows: RtlGenRandom; Linux: /dev/urandom).
void secureRandom(void *buf, size_t n);

} // namespace grv
