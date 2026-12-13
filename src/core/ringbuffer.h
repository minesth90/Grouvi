#pragma once
// GROUVI - Core: ring buffer SPSC (1 produtor, 1 consumidor) sem lock.
// Usado entre o callback de captura de áudio (produtor) e a thread de codificação (consumidor).
#include <atomic>
#include <vector>
#include <cstddef>

namespace grv {

template <typename T>
class SpscRing {
public:
    explicit SpscRing(size_t capacityPow2 = 1 << 16)
        : m_buf(capacityPow2), m_mask(capacityPow2 - 1) {}

    // Retorna quantos elementos foram realmente escritos (descarta o excedente se cheio).
    size_t write(const T *data, size_t n) {
        const size_t w = m_w.load(std::memory_order_relaxed);
        const size_t r = m_r.load(std::memory_order_acquire);
        const size_t freeSpace = m_buf.size() - (w - r);
        if (n > freeSpace) n = freeSpace;
        for (size_t i = 0; i < n; ++i) m_buf[(w + i) & m_mask] = data[i];
        m_w.store(w + n, std::memory_order_release);
        return n;
    }

    size_t available() const {
        return m_w.load(std::memory_order_acquire) - m_r.load(std::memory_order_acquire);
    }

    // Lê exatamente n elementos se houver; senão retorna false e não consome nada.
    bool read(T *out, size_t n) {
        const size_t r = m_r.load(std::memory_order_relaxed);
        const size_t w = m_w.load(std::memory_order_acquire);
        if (w - r < n) return false;
        for (size_t i = 0; i < n; ++i) out[i] = m_buf[(r + i) & m_mask];
        m_r.store(r + n, std::memory_order_release);
        return true;
    }

private:
    std::vector<T> m_buf;
    size_t m_mask;
    std::atomic<size_t> m_w{0}, m_r{0};
};

} // namespace grv
