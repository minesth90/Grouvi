#pragma once
// GROUVI - atualização automática (Windows e Linux compartilham este código).
// Fluxo: baixa manifest.txt + manifest.txt.sig -> confere a assinatura Ed25519 -> compara versões -> baixa o executável
// da plataforma -> confere tamanho e SHA-256 -> testa o novo executável (--version) -> troca o arquivo, guardando o antigo.
// Configurações e dados do usuário ficam fora do executável e não são tocados.
#include <functional>
#include <memory>
#include <string>

namespace grv {

struct UpdateParams {
    std::string baseUrl, currentVersion, exePath, platformKey;
    std::string pubKeyHex;
    bool install = true;          // false = só verifica
    bool allowInsecureHttp = false;   // só para testes automatizados
};
struct UpdateResult {
    enum Outcome { UpToDate, Available, Installed, Error } outcome = Error;
    std::string version, message;
};

std::string platformKey();                                   // "windows-x64", "linux-x64", ...
int         compareVersions(const std::string &a, const std::string &b);   // <0, 0, >0 ; -2 se inválida
UpdateResult checkAndUpdate(const UpdateParams &p);

// Serviço em segundo plano: verifica ao iniciar e depois a cada 6 h; para depois de instalar uma atualização.
class Updater {
public:
    struct Info { UpdateResult::Outcome outcome = UpdateResult::UpToDate; bool busy = false, valid = false; std::string version, message; };
    Updater();
    ~Updater();
    void start(bool install);      // inicia (ou reinicia) as verificações; install=false só avisa
    void checkNow(bool install);   // verificação imediata
    Info status() const;
    void setOnChange(std::function<void()> f);   // chamado de OUTRA thread quando surge algo novo (use para acordar a interface)
    bool takeChanged();            // true uma vez a cada mudança relevante (para a interface avisar o usuário)
    static bool enabled();         // false em builds sem endereço/chave configurados
    struct Impl;
private:
    std::shared_ptr<Impl> m;
};

} // namespace grv
