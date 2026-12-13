#!/bin/bash
# Teste ponta a ponta do atualizador (Linux): servidor HTTP local + manifesto assinado + troca real do executável.
set -u
cd "$(dirname "$0")/.."
T=$(mktemp -d); trap 'kill $SRV 2>/dev/null; rm -rf "$T"' EXIT
g++ -std=c++17 -O1 -Isrc/core tests/test_updater.cpp src/core/updater.cpp src/core/crypto.cpp src/platform/linux/updater_posix.cpp -o "$T/tu" -lpthread || exit 1
PUBOF() { openssl pkey -in "$1" -pubout -outform DER | tail -c 32 | od -An -tx1 -v | tr -d ' \n'; }
openssl genpkey -algorithm ed25519 -out "$T/k.pem" 2>/dev/null; openssl genpkey -algorithm ed25519 -out "$T/evil.pem" 2>/dev/null
PUB=$(PUBOF "$T/k.pem")
mkdir -p "$T/srv"; cp /bin/true "$T/newbin"; cp /bin/true "$T/newbin_win"
PORT=$((20000 + RANDOM % 20000)); python3 -m http.server $PORT --bind 127.0.0.1 --directory "$T/srv" >/dev/null 2>&1 & SRV=$!; sleep 1
URL="http://127.0.0.1:$PORT/"
mkrel() { # versão chave
  sed "s/#define GRV_VERSION \".*\"/#define GRV_VERSION \"$1\"/" src/core/version.h > "$T/version.h.bak"
  python3 - "$1" "$2" "$T" <<'PY'
import sys,hashlib,subprocess,os,shutil
v,key,T=sys.argv[1:4]; s=T+"/srv/"
shutil.copy(T+"/newbin",s+"Grouvi-linux-x64"); shutil.copy(T+"/newbin_win",s+"Grouvi-windows-x64.exe")
d=open(s+"Grouvi-linux-x64","rb").read()
m=f"grouvi-manifest=1\nversion={v}\nnotes=x\nlinux-x64.url=Grouvi-linux-x64\nlinux-x64.sha256={hashlib.sha256(d).hexdigest()}\nlinux-x64.size={len(d)}\nwindows-x64.url=Grouvi-windows-x64.exe\nwindows-x64.sha256={hashlib.sha256(d).hexdigest()}\nwindows-x64.size={len(d)}\n"
open(s+"manifest.txt","w").write(m)
sig=subprocess.run(["openssl","pkeyutl","-sign","-inkey",key,"-rawin","-in",s+"manifest.txt"],capture_output=True).stdout
open(s+"manifest.txt.sig","w").write(sig.hex()+"\n")
PY
}
fresh() { printf '#!/bin/sh\necho old\n' > "$T/app"; chmod 755 "$T/app"; }
FAIL=0
check() { if [ "$2" = "$3" ]; then echo "PASS  $1"; else echo "FAIL  $1 (esperado '$3', veio '$2')"; FAIL=1; fi; }
run() { "$T/tu" "$URL" "$1" "$T/app" "$2" "$3"; }
oc() { echo "$1" | cut -d'|' -f1; }

mkrel 0.2.0 "$T/k.pem"; fresh
check "mesma versão -> UpToDate" "$(oc "$(run 0.2.0 $PUB 1)")" UpToDate
check "versão do servidor mais antiga -> sem downgrade" "$(oc "$(run 0.3.0 $PUB 1)")" UpToDate
check "só verificar -> Available, exe intocado" "$(oc "$(run 0.1.0 $PUB 0)")" Available
check "exe intocado após só verificar" "$(head -c2 $T/app)" '#!'
OUT=$(run 0.1.0 $PUB 1); echo "      $OUT"
check "versão nova -> Installed" "$(oc "$OUT")" Installed
check "exe foi trocado pelo novo" "$(cmp -s $T/app $T/newbin && echo same)" same
check "backup .old do exe antigo existe" "$(head -c2 $T/app.old 2>/dev/null)" '#!'
check "exe novo é executável" "$([ -x $T/app ] && echo x)" x
check "sem restos temporários" "$(ls $T | grep -c -E 'manifest.tmp|sig.tmp|\.new')" 0
# adulterações
fresh; mkrel 0.2.0 "$T/evil.pem"
check "assinatura de outra chave -> Error" "$(oc "$(run 0.1.0 $PUB 1)")" Error
check "exe intacto após assinatura falsa" "$(head -c2 $T/app)" '#!'
mkrel 0.2.0 "$T/k.pem"; echo "tamper" >> "$T/srv/Grouvi-linux-x64"
check "binário adulterado (SHA-256) -> Error" "$(oc "$(run 0.1.0 $PUB 1)")" Error
check "exe intacto após binário adulterado" "$(head -c2 $T/app)" '#!'
check "binário adulterado descartado" "$(ls $T/app.new 2>/dev/null | wc -l)" 0
mkrel 0.2.0 "$T/k.pem"; sed -i 's/version=0.2.0/version=9.9.9/' "$T/srv/manifest.txt"
check "manifesto adulterado -> Error" "$(oc "$(run 0.1.0 $PUB 1)")" Error
mkrel 0.2.0 "$T/k.pem"; cp /bin/false "$T/newbin"; mkrel 0.2.0 "$T/k.pem"; fresh
check "binário que não roda (--version != 0) -> Error" "$(oc "$(run 0.1.0 $PUB 1)")" Error
check "exe intacto após binário quebrado" "$(head -c2 $T/app)" '#!'
check "servidor fora do ar -> Error" "$("$T/tu" http://127.0.0.1:1/ 0.1.0 $T/app $PUB 1 | cut -d'|' -f1)" Error
[ $FAIL = 0 ] && echo "TUDO OK" || { echo "HÁ FALHAS"; exit 1; }
