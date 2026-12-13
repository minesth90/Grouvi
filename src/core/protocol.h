#pragma once
// GROUVI - formato dos pacotes.
//
// TCP (controle): [u16 BE tamanho][u8 tipo][corpo]   (tamanho = 1 + tamanho do corpo)
// UDP:            'G' 'V' | tipo(u8) | sender(u8) | token(u32 BE) | seq(u16 BE) | payload   (cabeçalho = 10 bytes)
//
// ETAPA 1: sem criptografia. O token só identifica o participante no UDP.
#include "common.h"

namespace grv {

constexpr int kUdpHeader   = 10;
constexpr int kMaxTcpFrame = 2048;

enum UdpType : uint8_t { UdpHello = 1, UdpVoice = 2 };

enum CtrlType : uint8_t {
    C_Hello = 1,    // cliente->host: str sala, str nome, str senha
    C_Welcome = 2,  // host->cliente: u8 id, u32 token, u8 n, n*(u8 id, str nome)
    C_Deny = 3,     // host->cliente: str motivo
    C_Joined = 4,   // host->todos:   u8 id, str nome
    C_Left = 5,     // host->todos:   u8 id
    C_Kicked = 6,   // host->cliente
    C_Closed = 7,   // host->todos
    C_Bye = 8,      // cliente->host
    C_Ping = 9,     // nos dois sentidos, sem corpo: batimento (detecta queda de internet)
    C_Resume = 10   // cliente->host: str sala, u8 id, u32 token (volta à sala sem sair/entrar)
};

// C_Welcome pode terminar com um byte de recursos do host (hosts antigos não enviam; clientes antigos ignoram).
constexpr uint8_t kCapPingResume = 1;
// Motivo do C_Deny quando a sessão antiga já não existe no host (o cliente então entra de novo normalmente).
constexpr const char *kDenySessionExpired = "SESSAO_EXPIRADA";

struct UdpHeader { uint8_t type = 0, sender = 0; uint32_t token = 0; uint16_t seq = 0; };

inline Bytes packUdp(const UdpHeader &h, const uint8_t *pl = nullptr, size_t n = 0)
{
    Bytes d;
    d.reserve(kUdpHeader + n);
    d.push_back('G'); d.push_back('V'); d.push_back(h.type); d.push_back(h.sender);
    d.push_back(uint8_t(h.token >> 24)); d.push_back(uint8_t(h.token >> 16));
    d.push_back(uint8_t(h.token >> 8));  d.push_back(uint8_t(h.token));
    d.push_back(uint8_t(h.seq >> 8));    d.push_back(uint8_t(h.seq));
    if (n) d.insert(d.end(), pl, pl + n);
    return d;
}

inline bool parseUdp(const uint8_t *d, size_t len, UdpHeader &h, const uint8_t *&pl, size_t &n)
{
    if (len < size_t(kUdpHeader) || d[0] != 'G' || d[1] != 'V') return false;
    h.type = d[2]; h.sender = d[3];
    h.token = (uint32_t(d[4]) << 24) | (uint32_t(d[5]) << 16) | (uint32_t(d[6]) << 8) | d[7];
    h.seq = uint16_t((d[8] << 8) | d[9]);
    if (h.type != UdpHello && h.type != UdpVoice) return false;
    pl = d + kUdpHeader; n = len - kUdpHeader;
    if (h.type == UdpVoice && (n == 0 || n > size_t(kMaxOpusBytes))) return false;
    return true;
}

struct Writer {
    Bytes b;
    Writer &u8(uint8_t v) { b.push_back(v); return *this; }
    Writer &u32(uint32_t v) { for (int s = 24; s >= 0; s -= 8) b.push_back(uint8_t(v >> s)); return *this; }
    Writer &str(const std::string &s) {
        const size_t n = s.size() > 255 ? 255 : s.size();
        b.push_back(uint8_t(n)); b.insert(b.end(), s.begin(), s.begin() + n); return *this;
    }
};

struct Reader {
    const uint8_t *p; size_t n; size_t pos = 0; bool ok = true;
    Reader(const uint8_t *d, size_t len) : p(d), n(len) {}
    uint8_t u8() { if (pos + 1 > n) { ok = false; return 0; } return p[pos++]; }
    uint32_t u32() { uint32_t v = 0; for (int i = 0; i < 4; ++i) v = (v << 8) | u8(); return v; }
    std::string str() {
        const size_t l = u8();
        if (pos + l > n) { ok = false; return {}; }
        std::string s(reinterpret_cast<const char *>(p + pos), l); pos += l; return s;
    }
};

inline Bytes frameCtrl(CtrlType t, const Writer &w = Writer())
{
    const size_t len = 1 + w.b.size();
    Bytes f; f.reserve(2 + len);
    f.push_back(uint8_t(len >> 8)); f.push_back(uint8_t(len)); f.push_back(t);
    f.insert(f.end(), w.b.begin(), w.b.end());
    return f;
}

// Extrai um frame de 'buf'. 1 = lido (type/body preenchidos), 0 = incompleto, -1 = inválido.
inline int takeFrame(Bytes &buf, uint8_t &type, Bytes &body)
{
    if (buf.size() < 2) return 0;
    const size_t len = (size_t(buf[0]) << 8) | buf[1];
    if (len < 1 || len > size_t(kMaxTcpFrame)) return -1;
    if (buf.size() < 2 + len) return 0;
    type = buf[2];
    body.assign(buf.begin() + 3, buf.begin() + 2 + len);
    buf.erase(buf.begin(), buf.begin() + 2 + len);
    return 1;
}

} // namespace grv
