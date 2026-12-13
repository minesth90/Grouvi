# Grouvi — JUST VOICE. NOTHING ELSE.

Uma base de código, dois sistemas (Windows e Linux).

```
src/core/               código comum: rede, sessão, áudio, configurações, atualizador, criptografia
src/platform/windows/   interface Win32, recursos (ícone/manifesto), WinHTTP para atualizar
src/platform/linux/     interface Xlib+Xft, ícone da janela, curl/wget para atualizar
third_party/            miniaudio, RNNoise (+ licencas/)
tests/  tools/  docs/   testes, ferramentas de release, documentação
```

Por que há duas interfaces: Win32 e Xlib são APIs de janela diferentes; cada uma é só a "casca" fina sobre o mesmo núcleo.
Toda regra, protocolo, áudio, perfil, configuração e atualização mora em `src/core/` e vale para os dois.

## Compilar
Linux (Debian/Ubuntu): `sudo apt install g++ cmake pkg-config libx11-dev libxft-dev libopus-dev` e `./build.sh` → `build/Grouvi-linux`.
Windows: MSYS2 MINGW64 (`mingw-w64-x86_64-{gcc,cmake,ninja,pkgconf,opus}`) e `cmake -S . -B build -G Ninja && cmake --build build` → `build/Grouvi.exe`.
Testes (Linux): `ctest --test-dir build`.

## Lançar versão e atualizações automáticas
Ver `docs/ATUALIZACOES.md`. Resumo: mude `GRV_VERSION` em `src/core/version.h`, `git tag vX.Y.Z && git push --tags`.

Uso do programa: `LEIA-ME.txt`.
