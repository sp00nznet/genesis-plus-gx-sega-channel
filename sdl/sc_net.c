/****************************************************************************
 *  Genesis Plus GX - Sega Channel network client
 *
 *  One connection per game. The protocol is described in docs/protocol.md
 *  of the sega-channel repository.
 *
 *  Cross-platform: uses Winsock on Windows, BSD sockets on Unix.
 *
 ****************************************************************************************/

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #define SC_SOCKET SOCKET
  #define SC_INVALID_SOCKET INVALID_SOCKET
  #define sc_closesocket closesocket
#else
  #include <sys/types.h>
  #include <sys/socket.h>
  #include <sys/time.h>
  #include <netdb.h>
  #include <unistd.h>
  #define SC_SOCKET int
  #define SC_INVALID_SOCKET (-1)
  #define sc_closesocket close
#endif

#ifndef MSG_NOSIGNAL
  #define MSG_NOSIGNAL 0
#endif

#include "shared.h"
#include "sc_net.h"

#define SC_CMD_PLAY      0x05
#define SC_RSP_ROMDATA   0x02
#define SC_RSP_ERROR     0xFE

#define SC_TIMEOUT       10  /* seconds without data before giving up */

static SC_SOCKET sc_connect(const char *host, const char *port)
{
  struct addrinfo hints, *result, *rp;
  SC_SOCKET sock = SC_INVALID_SOCKET;
#ifdef _WIN32
  DWORD timeout = SC_TIMEOUT * 1000;
  static WSADATA wsa;
  if (!wsa.wVersion && WSAStartup(MAKEWORD(2, 2), &wsa)) return SC_INVALID_SOCKET;
#else
  struct timeval timeout;
  timeout.tv_sec = SC_TIMEOUT;
  timeout.tv_usec = 0;
#endif

  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host, port, &hints, &result) != 0) return SC_INVALID_SOCKET;

  for (rp = result; rp != NULL; rp = rp->ai_next)
  {
    sock = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
    if (sock == SC_INVALID_SOCKET) continue;
    if (connect(sock, rp->ai_addr, (int)rp->ai_addrlen) == 0) break;
    sc_closesocket(sock);
    sock = SC_INVALID_SOCKET;
  }
  freeaddrinfo(result);

  if (sock != SC_INVALID_SOCKET)
  {
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
  }

  return sock;
}

static int sc_recv_exact(SC_SOCKET sock, uint8 *buf, uint32 size)
{
  while (size > 0)
  {
    int n = recv(sock, (char *)buf, (int)size, 0);
    if (n <= 0) return 0;
    buf += n;
    size -= n;
  }
  return 1;
}

uint32 sc_net_play(const char *title, uint8 *dest, uint32 max_size,
                   char *error, size_t error_size)
{
  const char *host = getenv("SC_SERVER_HOST");
  const char *port = getenv("SC_SERVER_PORT");
  uint8 buf[256];
  uint32 size = 0;
  int length = (int)strlen(title);
  SC_SOCKET sock;

  if (!host || !*host) host = "127.0.0.1";
  if (!port || !*port) port = "7654";
  if (length > 200) length = 200;

  sock = sc_connect(host, port);
  if (sock == SC_INVALID_SOCKET)
  {
    snprintf(error, error_size, "No Sega Channel server at %s:%s. Is it running?", host, port);
    return 0;
  }

  snprintf(error, error_size, "The Sega Channel server at %s:%s stopped answering.", host, port);

  buf[0] = SC_CMD_PLAY;
  buf[1] = (uint8)length;
  memcpy(buf + 2, title, length);

  /* a few bytes on a new connection always fit in the send buffer */
  if ((send(sock, (const char *)buf, length + 2, MSG_NOSIGNAL) == length + 2) && sc_recv_exact(sock, buf, 1))
  {
    if (buf[0] == SC_RSP_ERROR)
    {
      if (sc_recv_exact(sock, buf, 1) && sc_recv_exact(sock, buf + 1, buf[0]))
      {
        snprintf(error, error_size, "%.*s", (int)buf[0], (char *)buf + 1);
      }
    }
    else if ((buf[0] == SC_RSP_ROMDATA) && sc_recv_exact(sock, buf, 4))
    {
      size = ((uint32)buf[0] << 24) | (buf[1] << 16) | (buf[2] << 8) | buf[3];
      if (size > max_size)
      {
        snprintf(error, error_size, "%s is too big to be a Genesis game.", title);
        size = 0;
      }
      else if (!sc_recv_exact(sock, dest, size))
      {
        size = 0;
      }
    }
  }

  sc_closesocket(sock);
  return size;
}
