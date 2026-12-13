// Testes da queda de conexão / reconexão (Linux). Um proxy local entre cliente e host simula a internet caindo:
// "blackhole" = some todo o tráfego sem fechar nada (Wi-Fi conectado, mas sem internet); "killAll" = conexões cortadas.
// Os tempos são reduzidos ~12x em relação à produção (30 s -> 2,5 s), mas a lógica é a mesma.
#include <atomic>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <poll.h>
#include <signal.h>
#include <unistd.h>
#include "session.h"
#include "audio_engine.h"
using namespace grv;
static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) ++g_pass; else { ++g_fail; std::printf("  FALHOU: %s (linha %d)\n", #c, __LINE__); } } while (0)
static void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static bool waitFor(const std::function<bool()> &c, int ms) { const int64_t t0 = nowMs(); while (!c() && nowMs() - t0 < ms) sleepMs(10); return c(); }

struct Proxy {
    int hostPort, port; std::atomic<bool> blackhole{false}, quit{false}; std::atomic<int> epoch{0};
    int lst = -1, udp = -1; std::vector<std::thread> th; std::mutex mu; std::vector<int> fds;
    sockaddr_in cli{}; bool haveCli = false, ok = false;
    Proxy(int hp, int p) : hostPort(hp), port(p)
    {
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons(port);
        lst = socket(AF_INET, SOCK_STREAM, 0); int one = 1; setsockopt(lst, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        ok = bind(lst, (sockaddr *)&a, sizeof a) == 0 && listen(lst, 8) == 0;
        udp = socket(AF_INET, SOCK_DGRAM, 0); ok = ok && bind(udp, (sockaddr *)&a, sizeof a) == 0;
        th.emplace_back([this] { acceptLoop(); }); th.emplace_back([this] { udpLoop(); });
    }
    ~Proxy() { quit = true; shutdown(lst, SHUT_RDWR); close(lst); for (auto &t : th) t.join(); close(udp); killAll(); }
    void killAll() { std::lock_guard<std::mutex> l(mu); ++epoch; for (int f : fds) shutdown(f, SHUT_RDWR); }
    void pipeLoop(int from, int to, int ep)
    {
        char b[4096];
        while (!quit && epoch == ep) {
            pollfd pf{from, POLLIN, 0};
            if (poll(&pf, 1, 50) <= 0) continue;
            const ssize_t n = read(from, b, sizeof b);
            if (n <= 0) { if (blackhole) { sleepMs(20); continue; } break; }   // com a rede "caída" nem o FIN passa
            if (!blackhole) { if (write(to, b, size_t(n)) < 0) break; }
        }
        shutdown(from, SHUT_RDWR); shutdown(to, SHUT_RDWR);
    }
    void acceptLoop()
    {
        while (!quit) {
            pollfd pf{lst, POLLIN, 0};
            if (poll(&pf, 1, 50) <= 0) continue;
            const int c = accept(lst, nullptr, nullptr); if (c < 0) continue;
            const int h = socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons(hostPort);
            if (connect(h, (sockaddr *)&a, sizeof a) != 0) { close(c); close(h); continue; }
            { std::lock_guard<std::mutex> l(mu); fds.push_back(c); fds.push_back(h); }
            const int ep = epoch;
            std::thread([=] { pipeLoop(c, h, ep); }).detach(); std::thread([=] { pipeLoop(h, c, ep); }).detach();
        }
    }
    void udpLoop()
    {
        char b[2048];
        while (!quit) {
            pollfd pf{udp, POLLIN, 0};
            if (poll(&pf, 1, 50) <= 0) continue;
            sockaddr_in from{}; socklen_t fl = sizeof from;
            const ssize_t n = recvfrom(udp, b, sizeof b, 0, (sockaddr *)&from, &fl); if (n <= 0) continue;
            if (blackhole) continue;
            sockaddr_in host{}; host.sin_family = AF_INET; host.sin_addr.s_addr = htonl(INADDR_LOOPBACK); host.sin_port = htons(hostPort);
            if (ntohs(from.sin_port) == hostPort) { if (haveCli) sendto(udp, b, size_t(n), 0, (sockaddr *)&cli, sizeof cli); }
            else { cli = from; haveCli = true; sendto(udp, b, size_t(n), 0, (sockaddr *)&host, sizeof host); }
        }
    }
};

struct Rec {
    std::mutex mu; std::vector<std::pair<int, std::string>> ev;
    void attach(Session &s) { s.setEventHandler([this](Session::EventType t, const std::string &x) { std::lock_guard<std::mutex> l(mu); ev.emplace_back(int(t), x); }); }
    int count(Session::EventType t) { std::lock_guard<std::mutex> l(mu); int n = 0; for (auto &e : ev) n += e.first == int(t); return n; }
    std::string last(Session::EventType t) { std::lock_guard<std::mutex> l(mu); std::string r; for (auto &e : ev) if (e.first == int(t)) r = e.second; return r; }
    std::vector<std::string> all(Session::EventType t) { std::lock_guard<std::mutex> l(mu); std::vector<std::string> r; for (auto &e : ev) if (e.first == int(t)) r.push_back(e.second); return r; }
    void clear() { std::lock_guard<std::mutex> l(mu); ev.clear(); }
};

static bool g_real = false;   // ./test_reconnect real : tempos de produção (30 s de verdade), só o cenário de queda definitiva
static Session::Timings fast() { if (g_real) return Session::Timings(); Session::Timings t; t.pingMs = 150; t.silenceMs = 500; t.windowMs = 2500; t.ghostMs = 3500; t.probeMs = 100; t.retryMs = 150; t.attemptMs = 400; return t; }
static int g_port = 30000 + int((nowMs() * 7 + getpid()) % 8000) * 4;

struct Room {
    AudioEngine ha, ca; Session host, client; Rec hr, cr; std::unique_ptr<Proxy> px; int hp, pp;
    Room() : host(&ha), client(&ca)
    {
        host.setTimings(fast()); client.setTimings(fast()); hr.attach(host); cr.attach(client);
        for (int tries = 0; tries < 30; ++tries) {                      // acha um par de portas livre (evita colisão com outros testes)
            hp = g_port; pp = g_port + 1; g_port += 4;
            std::string err;
            if (!host.createRoom("Host", uint16_t(hp), "", 8, &err)) continue;
            px.reset(new Proxy(hp, pp));
            if (px->ok) break;
            px.reset(); host.leave();
        }
        client.joinRoom("Cli", "127.0.0.1", uint16_t(pp), host.roomId(), "");
    }
    bool joined() { return waitFor([&] { return host.participants().size() == 2 && client.participants().size() == 2; }, 3000); }
};

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    if (argc > 1 && !strcmp(argv[1], "real")) {
        g_real = true; std::printf("[tempos reais: queda definitiva]\n");
        Room r; CHECK(r.joined()); sleepMs(300); r.px->blackhole = true; const int64_t t0 = nowMs();
        CHECK(waitFor([&] { return r.cr.count(Session::EvConnectionLost) == 1; }, 9000));
        std::printf("  queda detectada apos %lld ms; contagem inicial: %ss\n", (long long)(nowMs() - t0), r.cr.last(Session::EvConnectionLost).c_str());
        CHECK(r.cr.last(Session::EvConnectionLost) == "30");
        CHECK(waitFor([&] { return r.cr.count(Session::EvDisconnected) == 1; }, 40000));
        std::printf("  removido apos %lld ms; %zu avisos de contagem; mensagem: %s\n", (long long)(nowMs() - t0), r.cr.all(Session::EvReconnecting).size(), r.cr.last(Session::EvDisconnected).c_str());
        CHECK(r.cr.last(Session::EvDisconnected) == Session::kMsgTimeout && r.cr.all(Session::EvReconnecting).size() >= 28);
        CHECK(waitFor([&] { return r.host.participants().size() == 1; }, 12000));
        std::printf("  host removeu o fantasma apos %lld ms\n", (long long)(nowMs() - t0));
        std::printf("\nResultado: %d ok, %d falhas\n", g_pass, g_fail); return g_fail ? 1 : 0;
    }
    // 1) queda curta (sem internet por ~1,2 s): volta sozinho, mesma vaga, ninguém percebe
    { std::printf("[queda curta: reconecta sozinho]\n");
      Room r; CHECK(r.joined()); sleepMs(200); const uint8_t id = r.client.myId(); const int partEv = r.hr.count(Session::EvParticipants);
      r.px->blackhole = true;
      CHECK(waitFor([&] { return r.cr.count(Session::EvConnectionLost) == 1; }, 2500));      // detectou a queda
      CHECK(r.cr.last(Session::EvConnectionLost) == "3");                                    // janela de 2,5 s => "3" no relógio
      sleepMs(1200); r.px->blackhole = false; r.px->killAll();
      CHECK(waitFor([&] { return r.cr.count(Session::EvReconnected) == 1; }, 3000));
      CHECK(r.cr.count(Session::EvDisconnected) == 0);
      CHECK(r.client.myId() == id);                                                          // retomou a MESMA vaga
      CHECK(r.client.participants().size() == 2 && r.host.participants().size() == 2);
      CHECK(r.hr.count(Session::EvParticipants) == partEv);                                  // o host não viu ninguém sair/entrar
      CHECK(r.cr.count(Session::EvReconnecting) >= 1);                                       // a contagem foi atualizada
      CHECK(r.client.role() == Session::Client);
      const auto secs = r.cr.all(Session::EvReconnecting); bool desc = true; int prev = 99; for (auto &s : secs) { const int v = atoi(s.c_str()); if (v >= prev) desc = false; prev = v; }
      CHECK(desc);                                                                           // regressiva: 2, 1...
    }
    // 2) queda definitiva: depois do limite sai da sala, libera tudo e o host remove o fantasma
    { std::printf("[queda definitiva: remocao apos o limite]\n");
      Room r; CHECK(r.joined()); sleepMs(300); r.px->blackhole = true;
      const int64_t t0 = nowMs();
      CHECK(waitFor([&] { return r.cr.count(Session::EvDisconnected) == 1; }, 6000));
      const int64_t dt = nowMs() - t0;
      std::printf("  desconectou %lld ms depois da queda (detecção 0,5 s + janela 2,5 s)\n", (long long)dt);
      CHECK(dt >= 2800 && dt < 4500);
      CHECK(r.cr.last(Session::EvDisconnected) == Session::kMsgTimeout);
      CHECK(r.client.role() == Session::None && r.client.participants().empty());            // recursos liberados
      CHECK(r.cr.count(Session::EvReconnected) == 0);
      const int64_t th = nowMs();
      CHECK(waitFor([&] { return r.host.participants().size() == 1; }, 5000));                // host removeu o fantasma
      std::printf("  host removeu o fantasma %lld ms depois da queda (limite de silêncio 3,5 s)\n", (long long)(nowMs() - t0)); (void)th;
      CHECK(waitFor([&] { return r.hr.count(Session::EvParticipants) >= 2; }, 500));        // e atualizou a lista
    }
    // 3) Wi-Fi/cabo caiu (sonda de interface): detecção imediata e volta quando a rede volta
    { std::printf("[placa de rede desligada]\n");
      Room r; CHECK(r.joined()); std::atomic<bool> up{true}; r.client.setNetworkProbe([&] { return up.load(); });
      const uint8_t id = r.client.myId(); up = false;
      CHECK(waitFor([&] { return r.cr.count(Session::EvConnectionLost) == 1; }, 800));      // sem esperar o batimento
      sleepMs(900); CHECK(r.cr.count(Session::EvReconnected) == 0);                          // sem rede não tem como reconectar
      up = true;
      CHECK(waitFor([&] { return r.cr.count(Session::EvReconnected) == 1; }, 3000));
      CHECK(r.client.myId() == id && r.client.participants().size() == 2 && r.host.participants().size() == 2);
    }
    // 4) conexão cortada (host já descartou a vaga): entra de novo sozinho, sem o usuário fazer nada
    { std::printf("[conexao cortada (RST/FIN): retoma a mesma vaga]\n");
      Room r; CHECK(r.joined()); sleepMs(200); const uint8_t id = r.client.myId(); const int partEv = r.hr.count(Session::EvParticipants); r.px->killAll();
      CHECK(waitFor([&] { return r.cr.count(Session::EvConnectionLost) >= 1; }, 2000));
      CHECK(waitFor([&] { return r.cr.count(Session::EvReconnected) >= 1; }, 4000));
      CHECK(r.cr.count(Session::EvDisconnected) == 0);
      CHECK(waitFor([&] { return r.host.participants().size() == 2 && r.client.participants().size() == 2; }, 4000));
      CHECK(r.client.myId() == id); sleepMs(200); CHECK(r.hr.count(Session::EvParticipants) == partEv);   // mesma vaga, host sem alteração
    }
    // 5) host fica sem rede: conta a janela e encerra a sala; se voltar antes, continua
    { std::printf("[host sem rede]\n");
      Room r; CHECK(r.joined()); std::atomic<bool> up{true}; r.host.setNetworkProbe([&] { return up.load(); });
      up = false; CHECK(waitFor([&] { return r.hr.count(Session::EvConnectionLost) == 1; }, 800));
      sleepMs(700); up = true; CHECK(waitFor([&] { return r.hr.count(Session::EvReconnected) == 1; }, 800));
      sleepMs(2500); CHECK(r.host.role() == Session::Host && r.hr.count(Session::EvDisconnected) == 0);   // voltou a tempo
      up = false;
      CHECK(waitFor([&] { return r.hr.count(Session::EvDisconnected) == 1; }, 4500));
      CHECK(r.host.role() == Session::None && r.host.roomId().empty());                      // sala encerrada, portas liberadas
    }
    // 6) segurança/compatibilidade do protocolo
    { std::printf("[protocolo: retomada invalida e cliente antigo]\n");
      Room r; CHECK(r.joined());
      auto rawConn = [&]() { int s = socket(AF_INET, SOCK_STREAM, 0); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons(r.hp); connect(s, (sockaddr *)&a, sizeof a); return s; };
      auto readFrame = [&](int s, uint8_t &type, Bytes &body, int ms) { Bytes buf; const int64_t t0 = nowMs(); while (nowMs() - t0 < ms) { pollfd pf{s, POLLIN, 0}; if (poll(&pf, 1, 50) > 0) { uint8_t b[512]; const ssize_t n = read(s, b, sizeof b); if (n <= 0) return false; buf.insert(buf.end(), b, b + n); if (takeFrame(buf, type, body) == 1) return true; } } return false; };
      // retomar com token errado -> negado (ninguém sequestra a vaga dos outros)
      { int s = rawConn(); const Bytes f = frameCtrl(C_Resume, Writer().str(r.host.roomId()).u8(r.client.myId()).u32(12345)); write(s, f.data(), f.size());
        uint8_t t = 0; Bytes b; CHECK(readFrame(s, t, b, 1500) && t == C_Deny); Reader rd(b.data(), b.size()); CHECK(rd.str() == kDenySessionExpired); close(s); }
      CHECK(r.host.participants().size() == 2);                                              // vaga real intacta
      // cliente ANTIGO (só Hello, sem batimento): nunca é removido por silêncio
      { int s = rawConn(); const Bytes f = frameCtrl(C_Hello, Writer().str(r.host.roomId()).str("Antigo").str("")); write(s, f.data(), f.size());
        uint8_t t = 0; Bytes b; CHECK(readFrame(s, t, b, 1500) && t == C_Welcome);
        CHECK(waitFor([&] { return r.host.participants().size() == 3; }, 1000));
        sleepMs(4500);                                                                       // > ghostMs (3,5 s), em silêncio total
        CHECK(r.host.participants().size() == 3);
        close(s); CHECK(waitFor([&] { return r.host.participants().size() == 2; }, 2000)); } // fechar a conexão continua removendo na hora
      // saída normal (Bye) continua imediata
      r.client.leave(); CHECK(waitFor([&] { return r.host.participants().size() == 1; }, 1500));
    }
    std::printf("\nResultado: %d ok, %d falhas\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
