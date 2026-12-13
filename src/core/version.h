#pragma once
// GROUVI - versão e configuração do atualizador. É AQUI que a versão do programa é definida (uma vez só, para Windows e Linux).
// Para lançar uma versão nova: mude GRV_VERSION, faça commit e crie a tag "vX.Y.Z" (ver docs/ATUALIZACOES.md).

#define GRV_VERSION "0.3.0"

// Endereço (pasta) onde ficam manifest.txt, manifest.txt.sig e os executáveis de cada versão.
// O workflow de release injeta o endereço do seu repositório automaticamente (-DGRV_UPDATE_BASE_URL=...).
// Enquanto contiver "SEU-USUARIO", o atualizador fica desligado (builds locais não consultam a rede).
#ifndef GRV_UPDATE_BASE_URL
#define GRV_UPDATE_BASE_URL "https://github.com/SEU-USUARIO/grouvi/releases/latest/download/"
#endif

// Chave PÚBLICA Ed25519 (32 bytes em hexadecimal) que valida o manifest.txt. A chave privada fica só com você (tools/gen-keys.sh).
#ifndef GRV_UPDATE_PUBKEY_HEX
#define GRV_UPDATE_PUBKEY_HEX "23997441e5c569eb1d87c1a72a88961ecab670cd1869e8260fb01e1789adc1c2"
#endif
