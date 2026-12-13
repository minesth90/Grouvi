#include "updater.h"
#include "updater_platform.h"
#include "crypto.h"
#include "version.h"
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <map>
#include <mutex>
#include <thread>

namespace grv {

std::string platformKey()
{
#if defined(_WIN32)
    return "windows-x64";
#elif defined(__aarch64__)
    return "linux-arm64";
#else
    return "linux-x64";
#endif
}

static bool parseVersion(const std::string &s, long v[3])
{
    v[0] = v[1] = v[2] = 0;
    size_t i = 0;
    for (int k = 0; k < 3; ++k) {
        if (i >= s.size() || s[i] < '0' || s[i] > '9') return false;
        long n = 0;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') { n = n * 10 + (s[i] - '0'); if (n > 1000000) return false; ++i; }
        v[k] = n;
        if (k < 2) { if (i >= s.size() || s[i] != '.') return false; ++i; }
    }
    return i == s.size();
}
int compareVersions(const std::string &a, const std::string &b)
{
    long x[3], y[3];
    if (!parseVersion(a, x) || !parseVersion(b, y)) return -2;
    for (int i = 0; i < 3; ++i) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

static std::map<std::string, std::string> parseManifest(const std::string &text)
{
    std::map<std::string, std::string> m;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t e = text.find('\n', pos); if (e == std::string::npos) e = text.size();
        std::string line = text.substr(pos, e - pos); pos = e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (eq != std::string::npos && eq > 0) m[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return m;
}

static UpdateResult fail(const std::string &msg) { UpdateResult r; r.outcome = UpdateResult::Error; r.message = msg; return r; }

UpdateResult checkAndUpdate(const UpdateParams &p)
{
    if (p.baseUrl.empty() || p.baseUrl.find("SEU-USUARIO") != std::string::npos) return fail("Atualizador não configurado nesta compilação.");
    const bool https = p.baseUrl.rfind("https://", 0) == 0;
    if (!https && !(p.allowInsecureHttp && p.baseUrl.rfind("http://", 0) == 0)) return fail("Endereço de atualização precisa ser https.");
    uint8_t pub[32];
    if (!hexDecode(p.pubKeyHex, pub, 32)) return fail("Chave pública de atualização inválida.");
    std::string base = p.baseUrl; if (base.back() != '/') base += '/';

    const std::string tmpM = p.exePath + ".manifest.tmp", tmpS = p.exePath + ".sig.tmp", staged = p.exePath + ".new";
    struct Cleanup { std::string a, b; ~Cleanup() { plat::removeFile(a); plat::removeFile(b); } } cl{tmpM, tmpS};
    std::string err, mani, sig;
    if (!plat::httpFetch(base + "manifest.txt", tmpM, 64 * 1024, 20, err) || !plat::readFile(tmpM, mani, 64 * 1024))
        return fail("Não foi possível consultar atualizações: " + err);
    if (!plat::httpFetch(base + "manifest.txt.sig", tmpS, 1024, 20, err) || !plat::readFile(tmpS, sig, 1024))
        return fail("Não foi possível obter a assinatura: " + err);
    while (!sig.empty() && (sig.back() == '\n' || sig.back() == '\r' || sig.back() == ' ')) sig.pop_back();
    uint8_t sg[64];
    if (!hexDecode(sig, sg, 64) || !ed25519Verify(sg, mani.data(), mani.size(), pub)) return fail("Assinatura da atualização inválida; ignorada.");

    const auto m = parseManifest(mani);
    auto get = [&](const std::string &k) { auto it = m.find(k); return it == m.end() ? std::string() : it->second; };
    if (get("grouvi-manifest") != "1") return fail("Formato de manifesto desconhecido.");
    const std::string ver = get("version");
    const int cmp = compareVersions(ver, p.currentVersion);
    if (cmp == -2) return fail("Versão inválida no manifesto.");
    UpdateResult r; r.version = ver;
    if (cmp <= 0) { r.outcome = UpdateResult::UpToDate; r.message = "Grouvi está atualizado (v" + p.currentVersion + ")."; return r; }

    const std::string url = get(p.platformKey + ".url"), sha = get(p.platformKey + ".sha256");
    const unsigned long long size = strtoull(get(p.platformKey + ".size").c_str(), nullptr, 10);
    if (url.empty() || sha.size() != 64 || size == 0 || size > 200ull * 1024 * 1024) return fail("Esta versão não tem arquivo para " + p.platformKey + ".");
    if (!p.install) { r.outcome = UpdateResult::Available; r.message = "Nova versão disponível: v" + ver + "."; return r; }

    std::string full = url.find("://") == std::string::npos ? base + url : url;
    if (!(full.rfind("https://", 0) == 0 || (p.allowInsecureHttp && full.rfind("http://", 0) == 0))) return fail("Endereço do arquivo precisa ser https.");
    plat::removeFile(staged);
    if (!plat::httpFetch(full, staged, size, 300, err)) { plat::removeFile(staged); return fail("Falha ao baixar a v" + ver + ": " + err); }
    std::string data;
    if (!plat::readFile(staged, data, size + 1) || data.size() != size || sha256Hex(data.data(), data.size()) != sha) {
        plat::removeFile(staged); return fail("Arquivo baixado não confere com o manifesto (tamanho/SHA-256); descartado.");
    }
    data.clear(); data.shrink_to_fit();
    if (!plat::runVersionCheck(staged, err)) { plat::removeFile(staged); return fail("O arquivo novo não executa neste sistema: " + err); }
    if (!plat::installOver(staged, p.exePath, err)) { plat::removeFile(staged); return fail("Não foi possível instalar a v" + ver + ": " + err); }
    r.outcome = UpdateResult::Installed;
    r.message = "Grouvi v" + ver + " instalado. Reinicie o programa para usar a nova versão.";
    return r;
}

// ------------------------------------------------------------------ serviço em segundo plano
struct Updater::Impl {
    std::mutex mu; std::condition_variable cv;
    std::function<void()> onChange;
    Info st; bool changed = false, running = false, wantNow = false, install = true, quit = false;
    uint64_t gen = 0;
};

Updater::Updater() : m(std::make_shared<Impl>()) {}
Updater::~Updater() { std::lock_guard<std::mutex> lk(m->mu); m->quit = true; m->cv.notify_all(); }   // a thread (destacada) encerra sozinha

bool Updater::enabled()
{
    return std::string(GRV_UPDATE_BASE_URL).find("SEU-USUARIO") == std::string::npos;
}

static void loop(std::shared_ptr<Updater::Impl> m)
{
    using namespace std::chrono;
    std::unique_lock<std::mutex> lk(m->mu);
    m->cv.wait_for(lk, seconds(8), [&] { return m->quit || m->wantNow; });   // deixa o app abrir antes de usar a rede
    while (!m->quit) {
        m->wantNow = false; m->st.busy = true;
        const bool inst = m->install;
        lk.unlock();
        UpdateParams p;
        p.baseUrl = GRV_UPDATE_BASE_URL; p.currentVersion = GRV_VERSION; p.exePath = plat::exePath();
        p.platformKey = platformKey(); p.pubKeyHex = GRV_UPDATE_PUBKEY_HEX; p.install = inst;
        const UpdateResult r = checkAndUpdate(p);
        lk.lock();
        m->st.busy = false; m->st.valid = true; m->st.outcome = r.outcome; m->st.version = r.version; m->st.message = r.message;
        if (r.outcome == UpdateResult::Installed || r.outcome == UpdateResult::Available) {
            m->changed = true;
            if (m->onChange) { auto cb = m->onChange; lk.unlock(); cb(); lk.lock(); }
        }
        if (r.outcome == UpdateResult::Installed) break;               // nada mais a fazer até reiniciar
        m->cv.wait_for(lk, hours(6), [&] { return m->quit || m->wantNow; });
    }
    m->running = false;
}

void Updater::start(bool install)
{
    if (!enabled()) return;
    std::lock_guard<std::mutex> lk(m->mu);
    m->install = install;
    if (m->running) { m->wantNow = true; m->cv.notify_all(); return; }
    if (m->st.valid && m->st.outcome == UpdateResult::Installed) return;
    m->running = true;
    std::thread(loop, m).detach();
}
void Updater::checkNow(bool install) { start(install); }
Updater::Info Updater::status() const { std::lock_guard<std::mutex> lk(m->mu); return m->st; }
void Updater::setOnChange(std::function<void()> f) { std::lock_guard<std::mutex> lk(m->mu); m->onChange = std::move(f); }
bool Updater::takeChanged() { std::lock_guard<std::mutex> lk(m->mu); const bool c = m->changed; m->changed = false; return c; }

} // namespace grv
