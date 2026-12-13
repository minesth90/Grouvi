#pragma once
// GROUVI - criptografia mínima para o atualizador (sem dependências externas):
// SHA-256 (integridade do arquivo baixado) e Ed25519 (autenticidade do manifesto de versão).
#include <cstdint>
#include <cstddef>
#include <string>

namespace grv {

std::string sha256Hex(const void *data, size_t n);                       // 64 caracteres hexadecimais minúsculos
void        sha512(const void *data, size_t n, uint8_t out[64]);
// Verifica uma assinatura Ed25519 (64 bytes) de 'msg' com a chave pública (32 bytes).
bool        ed25519Verify(const uint8_t sig[64], const void *msg, size_t n, const uint8_t pub[32]);
bool        hexDecode(const std::string &hex, uint8_t *out, size_t n);   // exige exatamente 2*n dígitos hexadecimais

} // namespace grv
