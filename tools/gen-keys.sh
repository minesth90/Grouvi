#!/bin/sh
# GROUVI - cria o par de chaves do atualizador (faça UMA vez). Requer OpenSSL.
#  - updater-private.pem : SECRETA. Guarde em local seguro e no segredo GRV_UPDATE_KEY do GitHub. Nunca publique.
#  - a chave pública (64 hex) vai em src/core/version.h (GRV_UPDATE_PUBKEY_HEX).
# ATENÇÃO: trocar a chave depois de lançar versões impede que instalações antigas aceitem atualizações novas.
set -e
OUT=${1:-updater-private.pem}
[ -e "$OUT" ] && { echo "$OUT já existe; não sobrescrevo."; exit 1; }
openssl genpkey -algorithm ed25519 -out "$OUT"
chmod 600 "$OUT"
echo "Chave pública (cole em GRV_UPDATE_PUBKEY_HEX):"
openssl pkey -in "$OUT" -pubout -outform DER | tail -c 32 | od -An -tx1 -v | tr -d ' \n'; echo
