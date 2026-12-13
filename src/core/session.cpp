#include "session.h"
#include "ids.h"
#include <algorithm>
#include <cstring>

#include <random>
#include <set>
#ifdef _WIN32
  #include <windows.h>
  extern "C" BOOLEAN NTAPI SystemFunction036(PVOID, ULONG);   // RtlGenRandom (advapi32)
#endif

namespace grv {

void secureRandom(void *buf, size_t n)
{
    bool ok = false;
#ifdef _WIN32
    ok = SystemFunction036(buf, ULONG(n)) != 0;
#else
    if (FILE *f = std::fopen("/dev/urandom", "rb")) { ok = std::fread(buf, 1, n, f) == n; std::fclose(f); }
#endif
    if (!ok) {                                   // plano B: nunca deixar o ID sair de bytes não inicializados
        std::random_device rd;
        for (size_t i = 0; i < n; ++i) static_cast<uint8_t *>(buf)[i] = uint8_t(rd());
    }
}

// ---------------------------------------------------------------- registro de Room IDs
namespace roomids {
static std::mutex g_mu;
static std::set<std::string> g_active, g_used;                 // ativos agora / já usados nesta execução
#ifdef _WIN32
static std::map<std::string, HANDLE> g_os;                     // objeto do Windows que reserva o ID entre janelas do Grouvi
#endif

static bool osClaim(const std::string &id)
{
#ifdef _WIN32
    HANDLE h = CreateMutexA(nullptr, FALSE, ("Local\\GrouviRoom-" + id).c_str());
    if (!h) return false;
    if (GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(h); return false; }
    g_os[id] = h;
#else
    (void)id;
#endif
    return true;
}

bool claim(const std::string &id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_active.count(id) || !osClaim(id)) return false;
    g_active.insert(id); g_used.insert(id);
    return true;
}

std::string acquire()
{
    for (int i = 0; i < 500; ++i) {
        const std::string id = generateRoomId();
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_used.count(id)) continue;                    // nunca repete um ID desta execução
        }
        if (claim(id)) return id;
    }
    return {};
}

void release(const std::string &id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    g_active.erase(id);
#ifdef _WIN32
    auto it = g_os.find(id);
    if (it != g_os.end()) { CloseHandle(it->second); g_os.erase(it); }
#endif
}

bool isActive(const std::string &id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    return g_active.count(id) != 0;
}
} // namespace roomids

Session::Session(AudioEngine *audio) : m_audio(audio)
{
    netInit();
    m_audio->onEncodedFrame = [this](const uint8_t *d, size_t n) { sendVoice(d, n); };
}

Session::~Session()
{
    m_audio->onEncodedFrame = nullptr;
    stopThread();
    std::lock_guard<std::mutex> lk(m_mtx);
    resetLocked();
}

// ---------------------------------------------------------------- estado
Session::Role Session::role() const { std::lock_guard<std::mutex> l(m_mtx); return m_role; }
std::string Session::roomId() const { std::lock_guard<std::mutex> l(m_mtx); return m_roomId; }
uint8_t Session::myId() const { std::lock_guard<std::mutex> l(m_mtx); return m_myId; }
uint16_t Session::port() const { std::lock_guard<std::mutex> l(m_mtx); return m_port; }
std::vector<std::pair<uint8_t, std::string>> Session::participants() const
{
    std::lock_guard<std::mutex> l(m_mtx);
    return {m_all.begin(), m_all.end()};
}

void Session::resetLocked()
{
    if (m_role == Host && !m_roomId.empty()) roomids::release(m_roomId);     // sala desfeita: o ID deixa de existir
    m_roomId.clear();
    for (auto &kv : m_peers) if (kv.second.s != GRV_INVALID_SOCK) closeSock(kv.second.s);
    m_peers.clear(); m_all.clear();
    if (m_listen != GRV_INVALID_SOCK) { closeSock(m_listen); m_listen = GRV_INVALID_SOCK; }
    if (m_tcp != GRV_INVALID_SOCK)    { closeSock(m_tcp);    m_tcp = GRV_INVALID_SOCK; }
    if (m_udp != GRV_INVALID_SOCK)    { closeSock(m_udp);    m_udp = GRV_INVALID_SOCK; }
    m_tcpIn.clear(); m_tcpOut.clear(); m_kickQueue.clear(); m_helloSent = false;
    m_role = None; m_cstate = CIdle; m_myId = 0; m_token = 0; m_seq = 0; m_wantLeave = false;
    m_recovering = false; m_resumeFailed = false; m_hostAddrValid = false; m_hostCaps = 0;
    m_recoverDeadline = m_nextAttempt = m_lastRx = m_lastPingSent = m_lastProbe = m_lastPing = m_netDownSince = 0; m_lastSecs = -1;
}

void Session::disconnectLocked(const std::string &reason, std::vector<Ev> &evs)
{
    resetLocked();
    evs.push_back({EvDisconnected, reason});
}

void Session::stopThread()
{
    { std::lock_guard<std::mutex> l(m_mtx); if (m_role != None) m_wantLeave = true; }
    if (m_thread.joinable()) m_thread.join();
}

// ---------------------------------------------------------------- API
bool Session::createRoom(const std::string &name, uint16_t port, const std::string &password, int maxPeers, std::string *error)
{
    stopThread();
    std::lock_guard<std::mutex> lk(m_mtx);
    resetLocked();
    auto fail = [&](const std::string &m) { if (error) *error = m; resetLocked(); return false; };

    m_listen = ::socket(AF_INET, SOCK_STREAM, 0);
    m_udp = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (m_listen == GRV_INVALID_SOCK || m_udp == GRV_INVALID_SOCK) return fail("Não foi possível criar os sockets.");
#ifndef _WIN32
    int one = 1; setsockopt(m_listen, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
#endif
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons(port);
    if (::bind(m_listen, (sockaddr *)&a, sizeof a) != 0 || ::listen(m_listen, 16) != 0)
        return fail("Não foi possível abrir a porta TCP " + std::to_string(port) + " (já está em uso?).");
    if (::bind(m_udp, (sockaddr *)&a, sizeof a) != 0)
        return fail("Não foi possível abrir a porta UDP " + std::to_string(port) + " (já está em uso?).");
    setNonBlocking(m_listen); setNonBlocking(m_udp);

    const std::string rid = roomids::acquire();                  // ID novo e único para esta sala
    if (rid.empty()) return fail("Não foi possível gerar um Room ID único. Tente de novo.");
    m_role = Host; m_roomId = rid; m_password = password; m_myName = name;
    m_maxPeers = std::max(2, maxPeers); m_port = port; m_myId = 0;
    m_all[0] = name.empty() ? "Host" : name;
    m_lastPing = m_lastProbe = nowMs();
    m_thread = std::thread([this] { loop(); });
    return true;
}

void Session::joinRoom(const std::string &name, const std::string &host, uint16_t port, const std::string &roomId, const std::string &password)
{
    stopThread();
    std::lock_guard<std::mutex> lk(m_mtx);
    resetLocked();
    m_role = Client; m_cstate = CResolve;
    m_roomId = roomId; std::transform(m_roomId.begin(), m_roomId.end(), m_roomId.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    m_password = password; m_myName = name; m_hostName = host; m_port = port; m_connStart = nowMs();
    m_thread = std::thread([this] { loop(); });
}

void Session::leave()
{
    stopThread();
    std::lock_guard<std::mutex> lk(m_mtx);
    resetLocked();
}

void Session::kick(uint8_t id)
{
    std::lock_guard<std::mutex> lk(m_mtx);
    if (m_role == Host) m_kickQueue.push_back(id);
}

// ---------------------------------------------------------------- thread de rede
void Session::loop()
{
    for (;;) {
        std::vector<Ev> evs;
        fd_set rf, wf; FD_ZERO(&rf); FD_ZERO(&wf);
        int maxfd = 0;
        bool exitNow = false;
        {
            std::lock_guard<std::mutex> lk(m_mtx);
            if (m_role == None) exitNow = true;
            else {
                processCommands(evs);
                if (m_role == None) exitNow = true;
                else {
                    timers(evs);
                    if (m_role == None) exitNow = true;
                }
            }
            if (!exitNow) {
                auto add = [&](sock_t s, fd_set &set) { FD_SET(s, &set); maxfd = std::max(maxfd, int(s)); };
                if (m_udp != GRV_INVALID_SOCK) add(m_udp, rf);
                if (m_role == Host) {
                    add(m_listen, rf);
                    for (auto &kv : m_peers) { if (kv.second.s == GRV_INVALID_SOCK) continue; add(kv.second.s, rf); if (!kv.second.out.empty()) add(kv.second.s, wf); }
                } else if (m_tcp != GRV_INVALID_SOCK) {
                    add(m_tcp, rf);
                    if (m_cstate == CConnecting || !m_tcpOut.empty()) add(m_tcp, wf);
                }
            }
        }
        if (!exitNow) {
            if (maxfd == 0) {                       // ainda sem sockets (resolvendo o endereço)
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                FD_ZERO(&rf); FD_ZERO(&wf);
            } else {
                timeval tv{0, m_idleMs.load() * 1000};
                const int r = ::select(maxfd + 1, &rf, &wf, nullptr, &tv);
                if (r < 0) { FD_ZERO(&rf); FD_ZERO(&wf); }
            }
            std::lock_guard<std::mutex> lk(m_mtx);
            if (m_role != None) handleSockets(rf, wf, evs);
        }
        if (m_handler) for (auto &e : evs) m_handler(e.t, e.text);
        if (exitNow) break;
    }
}

void Session::processCommands(std::vector<Ev> &evs)
{
    if (m_role == Host) {
        for (uint8_t id : m_kickQueue) {
            auto it = m_peers.find(id);
            if (it != m_peers.end() && it->second.authed) {
                if (it->second.s == GRV_INVALID_SOCK) removePeer(id, evs);       // já estava sem conexão: tira da lista na hora
                else { queue(it->second, frameCtrl(C_Kicked)); it->second.closing = true; }
            }
        }
        m_kickQueue.clear();
    }
    if (m_wantLeave) {
        // Avisa os outros e tenta entregar antes de fechar.
        if (m_role == Host) {
            broadcast(frameCtrl(C_Closed));
            for (auto &kv : m_peers) flushPeer(kv.second);
        } else if (m_role == Client && m_cstate >= CHandshake) {
            m_tcpOut.insert(m_tcpOut.end(), {0, 1, C_Bye});
            flushClient();
        }
        resetLocked();
    }
}

void Session::timers(std::vector<Ev> &evs)
{
    const int64_t now = nowMs();
    if (m_role == Host) {
        std::vector<uint8_t> dead;
        for (auto &kv : m_peers) {
            const Peer &p = kv.second;
            if (!p.authed && now - p.since > 5000) dead.push_back(kv.first);
            else if (p.authed && p.hb && now - p.lastSeen > m_t.ghostMs) dead.push_back(kv.first);   // fantasma: sumiu sem avisar
        }
        for (uint8_t id : dead) removePeer(id, evs);                  // avisa os demais e libera o socket
        if (now - m_lastPing >= m_t.pingMs) { m_lastPing = now; broadcast(frameCtrl(C_Ping)); }
        netCheckHost(now, evs);
    } else if (m_role == Client) {
        if (m_recovering) {
            const int64_t rem = m_recoverDeadline - now;
            if (rem <= 0) { disconnectLocked(kMsgTimeout, evs); return; }
            const int secs = int((rem + 999) / 1000);
            if (secs != m_lastSecs) { m_lastSecs = secs; evs.push_back({EvReconnecting, std::to_string(secs)}); }
        }
        const int64_t attemptMs = m_recovering ? m_t.attemptMs : 8000;
        if ((m_cstate == CConnecting || m_cstate == CHandshake) && now - m_connStart > attemptMs) {
            if (m_recovering) attemptFailed(now);
            else disconnectLocked("Falha na conexão: tempo esgotado (host inacessível ou sala inexistente).", evs);
        } else if (m_cstate == CReconnect) {
            if (now >= m_nextAttempt && netUp()) m_cstate = CResolve;
        } else if (m_cstate == CWelcomed) {
            if (now - m_lastHello >= 1000) {
                UdpHeader h; h.type = UdpHello; h.sender = m_myId; h.token = m_token;
                const Bytes p = packUdp(h);
                ::sendto(m_udp, (const char *)p.data(), int(p.size()), 0, (sockaddr *)&m_hostAddr, sizeof m_hostAddr);
                m_lastHello = now;
            }
            if (m_hostCaps && now - m_lastPingSent >= m_t.pingMs) {
                const Bytes f = frameCtrl(C_Ping);
                m_tcpOut.insert(m_tcpOut.end(), f.begin(), f.end());
                flushClient(); m_lastPingSent = now;
            }
            if (now - m_lastProbe >= m_t.probeMs) {
                m_lastProbe = now;
                if (!netUp()) { beginRecovery(now, evs); return; }          // Wi-Fi/cabo caiu
            }
            if (m_hostCaps && now - m_lastRx > m_t.silenceMs) beginRecovery(now, evs);   // rede "ligada", mas o host não responde
        }
    }
}

// Host: se o computador ficar sem rede nenhuma, conta a mesma janela e depois encerra a sala (libera portas e participantes).
void Session::netCheckHost(int64_t now, std::vector<Ev> &evs)
{
    if (now - m_lastProbe >= m_t.probeMs) {
        m_lastProbe = now;
        if (!netUp()) {
            if (!m_netDownSince) { m_netDownSince = now; m_lastSecs = (m_t.windowMs + 999) / 1000; evs.push_back({EvConnectionLost, std::to_string(m_lastSecs)}); }
        } else if (m_netDownSince) { m_netDownSince = 0; evs.push_back({EvReconnected, ""}); }
    }
    if (m_netDownSince) {
        const int64_t rem = m_t.windowMs - (now - m_netDownSince);
        if (rem <= 0) { disconnectLocked(std::string(kMsgTimeout) + " A sala foi encerrada.", evs); return; }
        const int secs = int((rem + 999) / 1000);
        if (secs != m_lastSecs) { m_lastSecs = secs; evs.push_back({EvReconnecting, std::to_string(secs)}); }
    }
}

void Session::beginRecovery(int64_t now, std::vector<Ev> &evs)
{
    if (m_tcp != GRV_INVALID_SOCK) { closeSock(m_tcp); m_tcp = GRV_INVALID_SOCK; }
    if (m_udp != GRV_INVALID_SOCK) { closeSock(m_udp); m_udp = GRV_INVALID_SOCK; }
    m_tcpIn.clear(); m_tcpOut.clear(); m_helloSent = false;
    m_recovering = true; m_resumeFailed = false; m_recoverDeadline = now + m_t.windowMs;
    m_lastSecs = (m_t.windowMs + 999) / 1000;
    m_cstate = CReconnect; m_nextAttempt = now;
    evs.push_back({EvConnectionLost, std::to_string(m_lastSecs)});
}

void Session::attemptFailed(int64_t now)
{
    if (m_tcp != GRV_INVALID_SOCK) { closeSock(m_tcp); m_tcp = GRV_INVALID_SOCK; }
    if (m_udp != GRV_INVALID_SOCK) { closeSock(m_udp); m_udp = GRV_INVALID_SOCK; }
    m_tcpIn.clear(); m_tcpOut.clear(); m_helloSent = false;
    m_cstate = CReconnect; m_nextAttempt = now + m_t.retryMs;
}

void Session::handleSockets(fd_set &rf, fd_set &wf, std::vector<Ev> &evs)
{
    if (m_udp != GRV_INVALID_SOCK && FD_ISSET(m_udp, &rf)) readUdp();
    if (m_role == Host) {
        if (FD_ISSET(m_listen, &rf)) acceptPeers();
        std::vector<uint8_t> dead;
        for (auto &kv : m_peers) {
            Peer &p = kv.second;
            if (p.s != GRV_INVALID_SOCK && FD_ISSET(p.s, &rf)) hostReadPeer(p, dead, evs);
        }
        for (auto &kv : m_peers) {
            Peer &p = kv.second;
            if (p.s == GRV_INVALID_SOCK) continue;
            if (!p.out.empty() && !flushPeer(p)) { if (!suspendPeer(p)) dead.push_back(p.id); }
            else if (p.closing && p.out.empty()) dead.push_back(p.id);
        }
        std::sort(dead.begin(), dead.end()); dead.erase(std::unique(dead.begin(), dead.end()), dead.end());
        for (uint8_t id : dead) removePeer(id, evs);
    } else {
        clientStep(rf, wf, evs);
    }
}

// ---------------------------------------------------------------- HOST
// Cliente novo que perdeu a conexão sem se despedir (sem C_Bye): mantém a vaga por até ghostMs para ele retomar sem ninguém notar.
// Passado esse tempo sem sinal, timers() remove (e avisa os demais). Clientes antigos continuam sendo removidos na hora.
bool Session::suspendPeer(Peer &p)
{
    if (!(p.authed && p.hb && !p.closing)) return false;
    if (p.s != GRV_INVALID_SOCK) { closeSock(p.s); p.s = GRV_INVALID_SOCK; }
    p.in.clear(); p.out.clear();
    return true;
}

void Session::queue(Peer &p, const Bytes &f)
{
    if (p.s == GRV_INVALID_SOCK) return;
    if (p.out.size() > 65536) { p.closing = true; return; }
    p.out.insert(p.out.end(), f.begin(), f.end());
}

void Session::broadcast(const Bytes &f, int exceptId)
{
    for (auto &kv : m_peers) if (kv.second.authed && kv.first != exceptId) queue(kv.second, f);
}

bool Session::flushPeer(Peer &p)
{
    while (!p.out.empty()) {
        const int n = ::send(p.s, (const char *)p.out.data(), int(p.out.size()), GRV_SEND_FLAGS);
        if (n < 0) return wouldBlock();
        if (n == 0) return false;
        p.out.erase(p.out.begin(), p.out.begin() + n);
    }
    return true;
}

void Session::acceptPeers()
{
    for (int i = 0; i < 8; ++i) {
        sockaddr_in a{}; socklen_compat l = sizeof a;
        sock_t s = ::accept(m_listen, (sockaddr *)&a, &l);
        if (s == GRV_INVALID_SOCK) break;
        uint8_t id = 0;
        for (int k = 1; k < 255; ++k) if (!m_peers.count(uint8_t(k))) { id = uint8_t(k); break; }
        if (!id || m_peers.size() >= size_t(m_maxPeers + 4)) { closeSock(s); continue; }
        setNonBlocking(s);
        Peer p; p.id = id; p.s = s; p.since = p.lastSeen = nowMs();
        m_peers[id] = std::move(p);
    }
}

void Session::hostReadPeer(Peer &p, std::vector<uint8_t> &dead, std::vector<Ev> &evs)
{
    uint8_t buf[2048];
    const int n = ::recv(p.s, (char *)buf, sizeof buf, 0);
    if (n == 0 || (n < 0 && !wouldBlock())) { if (!suspendPeer(p)) dead.push_back(p.id); return; }
    if (n < 0) return;
    p.lastSeen = nowMs();
    p.in.insert(p.in.end(), buf, buf + n);
    if (p.in.size() > size_t(4 * kMaxTcpFrame)) { dead.push_back(p.id); return; }
    uint8_t type; Bytes body;
    for (;;) {
        const int r = takeFrame(p.in, type, body);
        if (r == 0) break;
        if (r < 0) { dead.push_back(p.id); return; }
        if (type == C_Hello && !p.authed && !p.closing) handleHello(p, body, evs);
        else if (type == C_Resume && !p.authed && !p.closing) { if (handleResume(p, body, dead)) { dead.push_back(p.id); return; } }
        else if (type == C_Ping) p.hb = true;
        else if (type == C_Bye) { dead.push_back(p.id); return; }
    }
}

void Session::handleHello(Peer &p, const Bytes &body, std::vector<Ev> &evs)
{
    Reader r(body.data(), body.size());
    const std::string room = r.str(), name = r.str(), pass = r.str();
    auto deny = [&](const char *why) { queue(p, frameCtrl(C_Deny, Writer().str(why))); p.closing = true; };
    if (!r.ok) { p.closing = true; return; }
    if (room != m_roomId) return deny("Sala não encontrada (Room ID incorreto).");
    if (!m_password.empty() && pass != m_password) return deny("Senha incorreta.");
    int authed = 0; for (auto &kv : m_peers) if (kv.second.authed) ++authed;
    if (authed + 2 > m_maxPeers) return deny("Sala cheia.");

    p.authed = true;
    p.name = name.substr(0, 32);
    if (p.name.empty()) p.name = "Jogador " + std::to_string(p.id);
    p.token = generateToken();
    m_all[p.id] = p.name;
    sendWelcome(p);
    broadcast(frameCtrl(C_Joined, Writer().u8(p.id).str(p.name)), p.id);
    evs.push_back({EvParticipants, ""});
}

void Session::sendWelcome(Peer &p)
{
    Writer w; w.u8(p.id).u32(p.token).u8(uint8_t(m_all.size()));
    for (auto &kv : m_all) w.u8(kv.first).str(kv.second);
    w.u8(kCapPingResume);                                   // avisa que este host faz batimento e aceita retomada
    queue(p, frameCtrl(C_Welcome, w));
}

// Cliente voltando depois de uma queda: prova que é ele (id + token) e reassume a mesma vaga, sem Joined/Left para os outros.
bool Session::handleResume(Peer &p, const Bytes &body, std::vector<uint8_t> &dead)
{
    Reader r(body.data(), body.size());
    const std::string room = r.str(); const uint8_t id = r.u8(); const uint32_t tok = r.u32();
    auto deny = [&](const char *why) { queue(p, frameCtrl(C_Deny, Writer().str(why))); p.closing = true; return false; };
    if (!r.ok) { p.closing = true; return false; }
    if (room != m_roomId) return deny("Sala não encontrada (Room ID incorreto).");
    auto it = m_peers.find(id);
    if (it == m_peers.end() || it->second.id == p.id || !it->second.authed || tok == 0 || it->second.token != tok) return deny(kDenySessionExpired);
    Peer &q = it->second;
    std::swap(q.s, p.s);                                   // q passa a usar a conexão nova; p fica com a antiga e será descartado
    q.in = std::move(p.in); p.in.clear(); q.out.clear(); q.closing = false; q.udpKnown = false; q.hb = true; q.lastSeen = nowMs();
    dead.erase(std::remove(dead.begin(), dead.end(), q.id), dead.end());
    sendWelcome(q);
    return true;
}

void Session::removePeer(uint8_t id, std::vector<Ev> &evs)
{
    auto it = m_peers.find(id);
    if (it == m_peers.end()) return;
    const bool was = it->second.authed;
    if (it->second.s != GRV_INVALID_SOCK) closeSock(it->second.s);
    m_peers.erase(it);
    if (was) {
        m_all.erase(id);
        m_audio->removeSource(id);
        broadcast(frameCtrl(C_Left, Writer().u8(id)));
        evs.push_back({EvParticipants, ""});
    }
}

void Session::hostUdp(const sockaddr_in &from, const UdpHeader &h, const uint8_t *pl, size_t n)
{
    auto it = m_peers.find(h.sender);
    if (it == m_peers.end()) return;
    Peer &p = it->second;
    if (!p.authed || p.token != h.token) return;                       // id + token
    p.lastSeen = nowMs();
    if (p.udpKnown && (p.udp.sin_addr.s_addr != from.sin_addr.s_addr || p.udp.sin_port != from.sin_port)) return;
    if (!p.udpKnown) { p.udp = from; p.udpKnown = true; }
    if (h.type != UdpVoice) return;

    m_audio->pushIncoming(h.sender, pl, n);
    UdpHeader o; o.type = UdpVoice; o.sender = h.sender; o.token = 0; o.seq = h.seq;
    const Bytes pkt = packUdp(o, pl, n);
    for (auto &kv : m_peers) {
        Peer &q = kv.second;
        if (q.authed && q.udpKnown && q.id != h.sender)
            ::sendto(m_udp, (const char *)pkt.data(), int(pkt.size()), 0, (sockaddr *)&q.udp, sizeof q.udp);
    }
}

// ---------------------------------------------------------------- CLIENTE
void Session::flushClient()
{
    while (!m_tcpOut.empty()) {
        const int n = ::send(m_tcp, (const char *)m_tcpOut.data(), int(m_tcpOut.size()), GRV_SEND_FLAGS);
        if (n <= 0) break;
        m_tcpOut.erase(m_tcpOut.begin(), m_tcpOut.begin() + n);
    }
}

void Session::clientStep(fd_set &rf, fd_set &wf, std::vector<Ev> &evs)
{
    if (m_cstate == CResolve) {
        const int64_t t0 = nowMs();
        if (!m_hostAddrValid) {                              // numa retomada reaproveita o endereço (sem DNS com a rede caída)
            addrinfo hints{}; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
            addrinfo *res = nullptr;
            if (::getaddrinfo(m_hostName.c_str(), nullptr, &hints, &res) != 0 || !res) {
                if (m_recovering) { attemptFailed(t0); return; }
                disconnectLocked("Endereço do host inválido ou não encontrado.", evs); return;
            }
            m_hostAddr = *(sockaddr_in *)res->ai_addr; m_hostAddr.sin_port = htons(m_port);
            ::freeaddrinfo(res);
            m_hostAddrValid = true;
        }
        m_tcp = ::socket(AF_INET, SOCK_STREAM, 0);
        m_udp = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (m_tcp == GRV_INVALID_SOCK || m_udp == GRV_INVALID_SOCK) {
            if (m_recovering) { attemptFailed(t0); return; }
            disconnectLocked("Não foi possível criar os sockets.", evs); return;
        }
        sockaddr_in any{}; any.sin_family = AF_INET; any.sin_addr.s_addr = htonl(INADDR_ANY); any.sin_port = 0;
        ::bind(m_udp, (sockaddr *)&any, sizeof any);
        setNonBlocking(m_tcp); setNonBlocking(m_udp);
        m_connStart = nowMs();
        const int c = ::connect(m_tcp, (sockaddr *)&m_hostAddr, sizeof m_hostAddr);
        if (c == 0) m_cstate = CHandshake;
        else if (connInProgress() || wouldBlock()) m_cstate = CConnecting;
        else { if (m_recovering) { attemptFailed(nowMs()); return; } disconnectLocked("Falha na conexão com o host.", evs); return; }
    }
    if (m_cstate == CConnecting && FD_ISSET(m_tcp, &wf)) {
        int err = 0; socklen_compat l = sizeof err;
        getsockopt(m_tcp, SOL_SOCKET, SO_ERROR, (char *)&err, &l);
        if (err != 0) {
            if (m_recovering) { attemptFailed(nowMs()); return; }
            disconnectLocked("Falha na conexão: host recusou ou está inacessível (firewall/VPN?).", evs); return;
        }
        m_cstate = CHandshake;
    }
    if (m_cstate == CHandshake && !m_helloSent) {
        if (m_recovering && m_hostCaps && !m_resumeFailed) m_tcpOut = frameCtrl(C_Resume, Writer().str(m_roomId).u8(m_myId).u32(m_token));   // mesma vaga
        else m_tcpOut = frameCtrl(C_Hello, Writer().str(m_roomId).str(m_myName).str(m_password));
        m_helloSent = true;
    }
    if (!m_tcpOut.empty()) flushClient();
    if (m_tcp != GRV_INVALID_SOCK && m_cstate >= CHandshake && FD_ISSET(m_tcp, &rf)) {
        uint8_t buf[2048];
        const int n = ::recv(m_tcp, (char *)buf, sizeof buf, 0);
        if (n == 0 || (n < 0 && !wouldBlock())) {
            if (m_cstate == CWelcomed) beginRecovery(nowMs(), evs);                 // caiu a conexão: espera voltar (até o limite)
            else if (m_recovering) attemptFailed(nowMs());
            else disconnectLocked("Falha na conexão: o host fechou a conexão.", evs);
            return;
        }
        if (n > 0) {
            m_lastRx = nowMs();
            m_tcpIn.insert(m_tcpIn.end(), buf, buf + n);
            uint8_t type; Bytes body;
            for (;;) {
                const int r = takeFrame(m_tcpIn, type, body);
                if (r == 0) break;
                if (r < 0) { if (m_recovering) attemptFailed(nowMs()); else disconnectLocked("Resposta inválida do host.", evs); return; }
                clientCtrl(type, body, evs);
                if (m_role != Client) return;
            }
        }
    }
}

void Session::clientCtrl(uint8_t type, const Bytes &body, std::vector<Ev> &evs)
{
    Reader r(body.data(), body.size());
    switch (type) {
    case C_Welcome: {
        const uint8_t newId = r.u8(); const uint32_t tok = r.u32();
        const int n = r.u8();
        std::map<uint8_t, std::string> fresh;
        for (int i = 0; i < n; ++i) { const uint8_t id = r.u8(); fresh[id] = r.str(); }
        const uint8_t caps = (r.ok && r.pos < r.n) ? r.u8() : 0;      // hosts antigos não mandam este byte
        if (!r.ok || tok == 0) { disconnectLocked("Resposta inválida do host.", evs); return; }
        const bool restored = m_recovering;
        if (restored) for (auto &kv : m_all) if (newId != m_myId || !fresh.count(kv.first)) m_audio->removeSource(kv.first);   // quem saiu durante a queda
        m_myId = newId; m_token = tok; m_all = fresh; m_hostCaps = caps;
        const int64_t now = nowMs();
        m_cstate = CWelcomed; m_lastHello = 0; m_lastRx = m_lastProbe = now; m_lastPingSent = 0;   // 0 = manda o primeiro batimento já no próximo ciclo
        if (restored) { m_recovering = false; m_resumeFailed = false; evs.push_back({EvReconnected, ""}); }
        else evs.push_back({EvJoined, ""});
        evs.push_back({EvParticipants, ""});
        break; }
    case C_Deny: {
        const std::string why = r.str();
        if (m_recovering && why == kDenySessionExpired) { m_resumeFailed = true; attemptFailed(nowMs()); m_nextAttempt = nowMs(); }   // vaga antiga expirou: entra de novo
        else disconnectLocked(why, evs);
        break; }
    case C_Joined: { const uint8_t id = r.u8(); m_all[id] = r.str(); evs.push_back({EvParticipants, ""}); break; }
    case C_Left:   { const uint8_t id = r.u8(); m_all.erase(id); m_audio->removeSource(id); evs.push_back({EvParticipants, ""}); break; }
    case C_Kicked: disconnectLocked("Você foi removido da sala pelo host.", evs); break;
    case C_Closed: disconnectLocked("O host encerrou a sala.", evs); break;
    default: break;
    }
}

// ---------------------------------------------------------------- UDP / voz
void Session::readUdp()
{
    uint8_t buf[1500];
    for (int i = 0; i < 64; ++i) {
        sockaddr_in from{}; socklen_compat fl = sizeof from;
        const int n = ::recvfrom(m_udp, (char *)buf, sizeof buf, 0, (sockaddr *)&from, &fl);
        if (n <= 0) break;
        UdpHeader h; const uint8_t *pl = nullptr; size_t pn = 0;
        if (!parseUdp(buf, size_t(n), h, pl, pn)) continue;           // validação de pacote
        if (m_role == Host) hostUdp(from, h, pl, pn);
        else if (m_role == Client && m_cstate == CWelcomed) {
            if (from.sin_addr.s_addr != m_hostAddr.sin_addr.s_addr) continue;    // só aceita do host
            m_lastRx = nowMs();
            if (h.type == UdpVoice && h.sender != m_myId) m_audio->pushIncoming(h.sender, pl, pn);
        }
    }
}

void Session::sendVoice(const uint8_t *opus, size_t n)
{
    std::lock_guard<std::mutex> lk(m_mtx);
    if (m_role == None || m_udp == GRV_INVALID_SOCK) return;
    ++m_seq;
    if (m_role == Host) {
        UdpHeader h; h.type = UdpVoice; h.sender = 0; h.token = 0; h.seq = m_seq;
        const Bytes pkt = packUdp(h, opus, n);
        for (auto &kv : m_peers) {
            Peer &p = kv.second;
            if (p.authed && p.udpKnown) ::sendto(m_udp, (const char *)pkt.data(), int(pkt.size()), 0, (sockaddr *)&p.udp, sizeof p.udp);
        }
    } else if (m_cstate == CWelcomed) {
        UdpHeader h; h.type = UdpVoice; h.sender = m_myId; h.token = m_token; h.seq = m_seq;
        const Bytes pkt = packUdp(h, opus, n);
        ::sendto(m_udp, (const char *)pkt.data(), int(pkt.size()), 0, (sockaddr *)&m_hostAddr, sizeof m_hostAddr);
    }
}

} // namespace grv
