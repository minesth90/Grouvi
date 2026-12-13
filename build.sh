#!/bin/sh
# Compila o Grouvi para o sistema atual (Linux ou Windows/MSYS2) com o MESMO CMakeLists.txt.
set -e
cd "$(dirname "$0")"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release "$@"
cmake --build build -j
echo "OK: veja a pasta build/ (Grouvi-linux ou Grouvi.exe)"
