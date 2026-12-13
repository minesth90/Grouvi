#pragma once
// GROUVI - o que o atualizador precisa do sistema operacional. Implementado em
// platform/windows/updater_win.cpp (WinHTTP) e platform/linux/updater_posix.cpp (curl/wget). Todo o resto é código comum.
#include <cstdint>
#include <string>

namespace grv { namespace plat {

bool        httpFetch(const std::string &url, const std::string &dest, uint64_t maxBytes, int timeoutSec, std::string &err);
bool        readFile(const std::string &path, std::string &out, size_t maxBytes);
void        removeFile(const std::string &path);
std::string exePath();                                                         // caminho do executável em execução
bool        runVersionCheck(const std::string &path, std::string &err);       // roda "<path> --version" e exige saída 0
bool        installOver(const std::string &staged, const std::string &exe, std::string &err);  // troca o executável (guarda <exe>.old)
void        cleanupOld(const std::string &exe);                                // apaga <exe>.old e restos de atualizações

}} // namespace grv::plat
