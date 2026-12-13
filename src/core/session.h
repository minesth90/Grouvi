#pragma once
// GROUVI - Room Manager (Etapa 1): uma Session é host OU cliente de uma sala.
// Topologia em estrela: o host recebe a voz de cada cliente e a retransmite aos demais.
// Uma thread de rede (select) cuida de TCP (controle) e UDP (voz). Sem Qt, sem dependências externas.
#include <atomic>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <utility>
#include "audio_engine.h"
#include "protocol.h"
#include "net.h"
#include "netmon.h"

namespace grv {

class Session {
public:
    enum Role { None, Host, Client };
    enum EventType { EvJoined, EvParticipants, EvDisconnected, EvConnectionLost, EvReconnecting, EvReconnected };
    // Chamado da thread de rede (fora de qualquer lock). EvDisconnected traz o motivo.
    // Queda de conexão: EvConnectionLost (texto = segundos restantes) -> EvReconnecting a cada segundo (texto = segundos)
    // -> EvReconnected (voltou à sala) ou EvDisconnected (passou o tempo limite).
    using EventFn = std::function<void(EventType, const std::string &)>;

    explicit Session(AudioEngine *audio);
    ~Session();

    void setEventHandler(EventFn f) { m_handler = std::move(f); }
    // Tempos do monitor de conexão (padrões = produção; os testes usam valores menores).
    struct Timings { int pingMs = 2000, silenceMs = 6000, windowMs = 30000, ghostMs = 40000, probeMs = 1000, retryMs = 1500, attemptMs = 5000; };
    void setTimings(const Timings &t) { std::lock_guard<std::mutex> l(m_mtx); m_t = t; }
    void setNetworkProbe(std::function<bool()> f) { std::lock_guard<std::mutex> l(m_mtx); m_probe = std::move(f); }   // padrão: hasUsableNetwork()
    static constexpr const char *kMsgTimeout = "Sua conexão não foi restabelecida dentro do tempo limite. Você foi desconectado da sala.";
    void setIdleMs(int ms) { m_idleMs.store(ms < 20 ? 20 : (ms > 250 ? 250 : ms)); }   // perfil: quanto a rede dorme quando parada

    bool createRoom(const std::string &name, uint16_t port, const std::string &password, int maxPeers, std::string *error);
    void joinRoom(const std::string &name, const std::string &host, uint16_t port, const std::string &roomId, const std::string &password);
    void leave();
    void kick(uint8_t id);

    Role role() const;
    std::string roomId() const;
    uint8_t myId() const;
    uint16_t port() const;
    std::vector<std::pair<uint8_t, std::string>> participants() const;

private:
    struct Peer {
        uint8_t id = 0; std::string name; sock_t s = GRV_INVALID_SOCK; uint32_t token = 0;
        sockaddr_in udp{}; bool udpKnown = false, authed = false, closing = false;
        Bytes in, out; int64_t since = 0, lastSeen = 0; bool hb = false;   // hb: cliente novo (manda batimento), sujeito à remoção de fantasma
    };
    enum CState { CIdle, CReconnect, CResolve, CConnecting, CHandshake, CWelcomed };   // CReconnect: esperando a próxima tentativa
    struct Ev { EventType t; std::string text; };

    void loop();
    void processCommands(std::vector<Ev> &evs);
    void timers(std::vector<Ev> &evs);
    void handleSockets(fd_set &rf, fd_set &wf, std::vector<Ev> &evs);
    void resetLocked();
    void disconnectLocked(const std::string &reason, std::vector<Ev> &evs);
    void stopThread();
    void sendVoice(const uint8_t *opus, size_t n);

    // host
    void acceptPeers();
    void hostReadPeer(Peer &p, std::vector<uint8_t> &dead, std::vector<Ev> &evs);
    void handleHello(Peer &p, const Bytes &body, std::vector<Ev> &evs);
    void hostUdp(const sockaddr_in &from, const UdpHeader &h, const uint8_t *pl, size_t n);
    void removePeer(uint8_t id, std::vector<Ev> &evs);
    bool suspendPeer(Peer &p);
    bool handleResume(Peer &p, const Bytes &body, std::vector<uint8_t> &dead);
    void sendWelcome(Peer &p);
    void netCheckHost(int64_t now, std::vector<Ev> &evs);
    bool netUp() { return m_probe ? m_probe() : hasUsableNetwork(); }
    void queue(Peer &p, const Bytes &frame);
    void broadcast(const Bytes &frame, int exceptId = -1);
    bool flushPeer(Peer &p);

    // cliente
    void clientStep(fd_set &rf, fd_set &wf, std::vector<Ev> &evs);
    void clientCtrl(uint8_t type, const Bytes &body, std::vector<Ev> &evs);
    void flushClient();
    void beginRecovery(int64_t now, std::vector<Ev> &evs);
    void attemptFailed(int64_t now);

    void readUdp();

    AudioEngine *m_audio;
    EventFn m_handler;
    mutable std::mutex m_mtx;
    std::thread m_thread;

    Role m_role = None;
    std::string m_roomId, m_password, m_myName;
    uint8_t m_myId = 0;
    uint16_t m_port = 0, m_seq = 0;
    int m_maxPeers = 8;
    bool m_wantLeave = false;
    std::vector<uint8_t> m_kickQueue;

    sock_t m_udp = GRV_INVALID_SOCK;
    // host
    sock_t m_listen = GRV_INVALID_SOCK;
    std::map<uint8_t, Peer> m_peers;
    std::map<uint8_t, std::string> m_all;
    // cliente
    CState m_cstate = CIdle;
    sock_t m_tcp = GRV_INVALID_SOCK;
    Bytes m_tcpIn, m_tcpOut;
    std::string m_hostName;
    sockaddr_in m_hostAddr{};
    uint32_t m_token = 0;
    int64_t m_connStart = 0, m_lastHello = 0;
    bool m_helloSent = false;
    std::atomic<int> m_idleMs{50};
    // monitor de conexão
    Timings m_t;
    std::function<bool()> m_probe;
    bool m_recovering = false, m_resumeFailed = false, m_hostAddrValid = false;
    uint8_t m_hostCaps = 0;
    int64_t m_recoverDeadline = 0, m_nextAttempt = 0, m_lastRx = 0, m_lastPingSent = 0, m_lastProbe = 0, m_lastPing = 0, m_netDownSince = 0;
    int m_lastSecs = -1;
};

} // namespace grv
