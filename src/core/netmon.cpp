#include "netmon.h"
#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <iphlpapi.h>
  #include <vector>
#else
  #include <ifaddrs.h>
  #include <net/if.h>
  #include <netinet/in.h>
  #include <sys/socket.h>
#endif

namespace grv {

bool hasUsableNetwork()
{
#ifdef _WIN32
    ULONG len = 16 * 1024;
    std::vector<unsigned char> buf(len);
    ULONG r = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                   nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data()), &len);
    if (r == ERROR_BUFFER_OVERFLOW) { buf.resize(len); r = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data()), &len); }
    if (r != NO_ERROR) return true;                         // não deu para consultar: não derruba ninguém por engano
    for (IP_ADAPTER_ADDRESSES *a = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next) {
            if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
            const sockaddr_in *sa = reinterpret_cast<const sockaddr_in *>(u->Address.lpSockaddr);
            const unsigned char *b = reinterpret_cast<const unsigned char *>(&sa->sin_addr);
            if (b[0] == 169 && b[1] == 254) continue;       // 169.254.x.x = sem DHCP, não conta
            if (b[0] == 0 || b[0] == 127) continue;
            return true;
        }
    }
    return false;
#else
    ifaddrs *ifa = nullptr;
    if (getifaddrs(&ifa) != 0) return true;
    bool ok = false;
    for (ifaddrs *p = ifa; p && !ok; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
        if ((p->ifa_flags & IFF_LOOPBACK) || !(p->ifa_flags & IFF_UP) || !(p->ifa_flags & IFF_RUNNING)) continue;   // RUNNING = com sinal (cabo/Wi-Fi)
        const unsigned char *b = reinterpret_cast<const unsigned char *>(&reinterpret_cast<sockaddr_in *>(p->ifa_addr)->sin_addr);
        if ((b[0] == 169 && b[1] == 254) || b[0] == 0 || b[0] == 127) continue;
        ok = true;
    }
    freeifaddrs(ifa);
    return ok;
#endif
}

} // namespace grv
