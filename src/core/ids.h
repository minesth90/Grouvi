#pragma once
// GROUVI - Core: Room ID e token de sessão.
#include "common.h"

namespace grv {

inline std::string generateRoomId()
{
    static const char alphabet[] = "23456789ABCDEFGHJKMNPQRSTUVWXYZ";   // sem 0/O/1/I/L
    const unsigned n = sizeof(alphabet) - 1;
    uint8_t r[5];
    secureRandom(r, sizeof r);
    std::string id = "GRV-";
    for (int i = 0; i < 5; ++i) id += alphabet[r[i] % n];
    return id;
}

inline bool isValidRoomId(const std::string &id)
{
    static const std::string ok = "23456789ABCDEFGHJKMNPQRSTUVWXYZ";
    if (id.size() != 9 || id.compare(0, 4, "GRV-") != 0) return false;
    for (size_t i = 4; i < 9; ++i) if (ok.find(id[i]) == std::string::npos) return false;
    return true;
}

inline uint32_t generateToken()
{
    uint32_t t = 0;
    while (t == 0) secureRandom(&t, sizeof t);
    return t;
}

// Registro dos Room IDs: cada sala criada recebe um ID novo, único entre as salas ativas deste PC
// (no Windows, também entre várias janelas do Grouvi) e nunca repetido durante a execução.
// Ao desfazer a sala, o ID é liberado/descartado. (Definições em session.cpp.)
namespace roomids {
std::string acquire();                       // gera e reserva um ID novo ("" se não conseguir)
void release(const std::string &id);         // descarta o ID (sala desfeita)
bool isActive(const std::string &id);        // o ID pertence a uma sala ativa agora?
bool claim(const std::string &id);           // reserva um ID específico (false se já ativo); usado nos testes
}

} // namespace grv
