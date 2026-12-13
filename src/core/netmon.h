#pragma once
// GROUVI - o computador tem alguma rede utilizável agora? (Wi-Fi/cabo/VPN ligados, com endereço IPv4 válido.)
// Funciona nos dois sistemas. É só a verificação rápida de "placa de rede"; a queda real de conexão com a sala é confirmada
// pelo batimento (ping) entre cliente e host, que também pega o caso "Wi-Fi conectado, mas sem internet".
namespace grv { bool hasUsableNetwork(); }
