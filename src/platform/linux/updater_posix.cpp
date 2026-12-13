// GROUVI (Linux) - parte do atualizador que depende do sistema: baixa com curl (ou wget), troca o executável por rename().
// Obs.: o app ignora SIGCHLD, então o código de saída dos processos filhos é lido por um pipe (o shell imprime "$?"), não por waitpid.
#include "updater_platform.h"
#include <cerrno>
#include <cstdlib>
#include <vector>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace grv { namespace plat {

// Roda "sh -c script sh args..." e devolve a saída (stdout). false = não terminou a tempo / não iniciou.
static bool runSh(const char *script, const std::vector<std::string> &args, int timeoutSec, std::string &out)
{
    int fd[2]; if (pipe(fd) != 0) return false;
    const pid_t pid = fork();
    if (pid < 0) { close(fd[0]); close(fd[1]); return false; }
    if (pid == 0) {
        dup2(fd[1], 1); close(fd[0]); close(fd[1]);
        const int nul = open("/dev/null", O_RDWR); if (nul >= 0) { dup2(nul, 0); dup2(nul, 2); }
        std::vector<char *> av = {const_cast<char *>("sh"), const_cast<char *>("-c"), const_cast<char *>(script), const_cast<char *>("sh")};
        for (const auto &a : args) av.push_back(const_cast<char *>(a.c_str()));
        av.push_back(nullptr);
        execv("/bin/sh", av.data());
        _exit(127);
    }
    close(fd[1]);
    out.clear();
    bool done = false;
    for (int waited = 0; waited <= timeoutSec * 10; ++waited) {
        pollfd pf{fd[0], POLLIN, 0};
        const int r = poll(&pf, 1, 100);
        if (r > 0) {
            char b[256]; const ssize_t n = read(fd[0], b, sizeof b);
            if (n > 0) { out.append(b, size_t(n)); if (out.size() > 4096) break; continue; }
            done = true; break;                                    // EOF: o filho terminou
        }
    }
    close(fd[0]);
    if (!done) kill(pid, SIGKILL);
    waitpid(pid, nullptr, WNOHANG);
    return done;
}

bool httpFetch(const std::string &url, const std::string &dest, uint64_t maxBytes, int timeoutSec, std::string &err)
{
    static const char *script =
        "t=$1; d=$2; u=$3; n=$4; pr=$5\n"
        "if command -v curl >/dev/null 2>&1; then curl -fsSL --proto \"$pr\" --proto-redir \"$pr\" --max-time \"$t\" --max-filesize \"$n\" -o \"$d\" -- \"$u\"; echo $?\n"
        "elif command -v wget >/dev/null 2>&1; then wget -q -T \"$t\" -O \"$d\" \"$u\"; echo $?\n"
        "else echo 127; fi\n";
    const std::string pr = url.rfind("https://", 0) == 0 ? "=https" : "=http,https";
    std::string out;
    removeFile(dest);
    if (!runSh(script, {std::to_string(timeoutSec), dest, url, std::to_string(maxBytes), pr}, timeoutSec + 10, out)) { err = "tempo esgotado"; removeFile(dest); return false; }
    const int code = atoi(out.c_str());
    if (code == 127) { err = "instale curl ou wget para receber atualizações"; return false; }
    if (code != 0) { err = "download falhou (código " + std::to_string(code) + ")"; removeFile(dest); return false; }
    struct stat st; if (stat(dest.c_str(), &st) != 0 || uint64_t(st.st_size) > maxBytes) { err = "arquivo ausente ou grande demais"; removeFile(dest); return false; }
    return true;
}

bool readFile(const std::string &path, std::string &out, size_t maxBytes)
{
    FILE *f = fopen(path.c_str(), "rb"); if (!f) return false;
    out.clear(); char b[65536]; size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) { out.append(b, n); if (out.size() > maxBytes) { fclose(f); return false; } }
    fclose(f); return true;
}
void removeFile(const std::string &path) { unlink(path.c_str()); }

std::string exePath()
{
    char b[4096]; const ssize_t n = readlink("/proc/self/exe", b, sizeof b - 1);
    return n > 0 ? std::string(b, size_t(n)) : std::string("grouvi");
}

bool runVersionCheck(const std::string &path, std::string &err)
{
    chmod(path.c_str(), 0755);
    std::string out;
    if (!runSh("\"$1\" --version >/dev/null 2>&1; echo $?\n", {path}, 15, out)) { err = "não respondeu"; return false; }
    if (atoi(out.c_str()) != 0) { err = "código de saída " + std::to_string(atoi(out.c_str())); return false; }
    return true;
}

bool installOver(const std::string &staged, const std::string &exe, std::string &err)
{
    struct stat st; mode_t mode = 0755;
    if (stat(exe.c_str(), &st) == 0) mode = (st.st_mode & 07777) | 0111;
    chmod(staged.c_str(), mode);
    const std::string old = exe + ".old";
    unlink(old.c_str());
    if (link(exe.c_str(), old.c_str()) != 0) {}                    // cópia de segurança do binário atual (mesmo inode, sem custo)
    if (rename(staged.c_str(), exe.c_str()) != 0) { err = strerror(errno); unlink(old.c_str()); return false; }
    return true;
}

void cleanupOld(const std::string &exe)
{
    unlink((exe + ".old").c_str()); unlink((exe + ".new").c_str());
    unlink((exe + ".manifest.tmp").c_str()); unlink((exe + ".sig.tmp").c_str());
}

}} // namespace grv::plat
