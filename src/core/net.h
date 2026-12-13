#pragma once
// GROUVI - pequena camada de sockets (Winsock no Windows, BSD sockets no Linux).
#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  typedef SOCKET sock_t;
  #define GRV_INVALID_SOCK INVALID_SOCKET
  inline void netInit() { static bool done = false; if (!done) { WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); done = true; } }
  inline void closeSock(sock_t s) { closesocket(s); }
  inline void setNonBlocking(sock_t s) { u_long m = 1; ioctlsocket(s, FIONBIO, &m); }
  inline bool wouldBlock() { int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEINTR; }
  inline bool connInProgress() { int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
  typedef int socklen_compat;
  #define GRV_SEND_FLAGS 0
#else
  #include <sys/types.h>
  #include <sys/socket.h>
  #include <sys/select.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <arpa/inet.h>
  #include <netdb.h>
  #include <fcntl.h>
  #include <unistd.h>
  #include <errno.h>
  typedef int sock_t;
  #define GRV_INVALID_SOCK (-1)
  inline void netInit() {}
  inline void closeSock(sock_t s) { ::close(s); }
  inline void setNonBlocking(sock_t s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
  inline bool wouldBlock() { return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR; }
  inline bool connInProgress() { return errno == EINPROGRESS || errno == EINTR; }
  typedef socklen_t socklen_compat;
  #define GRV_SEND_FLAGS MSG_NOSIGNAL
#endif
