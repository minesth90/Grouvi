// Chamado por tests/run_updater_test.sh: executa checkAndUpdate contra um servidor HTTP local.
#include "updater.h"
#include <cstdio>
#include <signal.h>
int main(int argc, char **argv)
{
    if (argc < 6) return 2;
    signal(SIGCHLD, SIG_IGN);   // igual ao app
    grv::UpdateParams p;
    p.baseUrl = argv[1]; p.currentVersion = argv[2]; p.exePath = argv[3]; p.pubKeyHex = argv[4]; p.install = argv[5][0] == '1';
    p.platformKey = grv::platformKey(); p.allowInsecureHttp = true;
    const grv::UpdateResult r = grv::checkAndUpdate(p);
    static const char *n[] = {"UpToDate", "Available", "Installed", "Error"};
    printf("%s|%s|%s\n", n[r.outcome], r.version.c_str(), r.message.c_str());
    return 0;
}
