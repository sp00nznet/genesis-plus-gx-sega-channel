/****************************************************************************
 *  Genesis Plus GX - Sega Channel Network Client
 *
 *  Connects to the Sega Channel backend server to fetch game ROMs.
 *
 *  Cross-platform: uses Winsock on Windows, BSD sockets on Unix.
 *
 ****************************************************************************************/

#include "shared.h"
#include "sc_net.h"

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #define SC_SOCKET SOCKET
  #define SC_INVALID_SOCKET INVALID_SOCKET
  #define sc_closesocket closesocket
  #define SC_EINPROGRESS WSAEWOULDBLOCK
  static int wsa_initialized = 0;
#else
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <arpa/inet.h>
  #include <netdb.h>
  #include <unistd.h>
  #include <errno.h>
  #define SC_SOCKET int
  #define SC_INVALID_SOCKET (-1)
  #define sc_closesocket close
  #define SC_EINPROGRESS EINPROGRESS
#endif

/* Global state */
sc_net_t sc_net;

/* Internal helpers */
static int sc_recv_exact(uint8 *buf, uint32 size);
static int sc_send_all(const uint8 *buf, uint32 size);

void sc_net_init(const char *host, int port)
{
  memset(&sc_net, 0, sizeof(sc_net));
  sc_net.socket_fd = -1;
  sc_net.connected = 0;

  if (host)
  {
    strncpy(sc_net.host, host, sizeof(sc_net.host) - 1);
  }
  else
  {
    strncpy(sc_net.host, "127.0.0.1", sizeof(sc_net.host) - 1);
  }

  sc_net.port = (port > 0) ? port : SC_DEFAULT_PORT;

#ifdef _WIN32
  if (!wsa_initialized)
  {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0)
    {
      wsa_initialized = 1;
    }
  }
#endif
}

void sc_net_shutdown(void)
{
  if (sc_net.socket_fd >= 0)
  {
    sc_closesocket((SC_SOCKET)sc_net.socket_fd);
    sc_net.socket_fd = -1;
  }
  sc_net.connected = 0;

#ifdef _WIN32
  if (wsa_initialized)
  {
    WSACleanup();
    wsa_initialized = 0;
  }
#endif
}

int sc_net_connect(void)
{
  struct addrinfo hints, *result, *rp;
  char port_str[16];
  SC_SOCKET sock;
  int flag;

  if (sc_net.connected)
    return 1;

  /* Close any stale socket */
  if (sc_net.socket_fd >= 0)
  {
    sc_closesocket((SC_SOCKET)sc_net.socket_fd);
    sc_net.socket_fd = -1;
  }

  memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;

  snprintf(port_str, sizeof(port_str), "%d", sc_net.port);

  if (getaddrinfo(sc_net.host, port_str, &hints, &result) != 0)
  {
    return 0;
  }

  sock = SC_INVALID_SOCKET;
  for (rp = result; rp != NULL; rp = rp->ai_next)
  {
    sock = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
    if (sock == SC_INVALID_SOCKET)
      continue;

    if (connect(sock, rp->ai_addr, (int)rp->ai_addrlen) == 0)
      break;

    sc_closesocket(sock);
    sock = SC_INVALID_SOCKET;
  }

  freeaddrinfo(result);

  if (sock == SC_INVALID_SOCKET)
    return 0;

  /* Disable Nagle's algorithm for low latency */
  flag = 1;
  setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, (const char *)&flag, sizeof(flag));

  sc_net.socket_fd = (int)sock;
  sc_net.connected = 1;

  return 1;
}

int sc_net_ping(void)
{
  uint8 cmd = SC_CMD_PING;
  uint8 rsp;

  if (!sc_net_connect())
    return 0;

  if (!sc_send_all(&cmd, 1))
  {
    sc_net.connected = 0;
    return 0;
  }

  if (!sc_recv_exact(&rsp, 1))
  {
    sc_net.connected = 0;
    return 0;
  }

  return (rsp == SC_RSP_PONG) ? 1 : 0;
}

uint32 sc_net_fetch_rom(uint16 game_id, uint8 *dest, uint32 max_size)
{
  uint8 cmd[3];
  uint8 rsp_header[5];
  uint32 rom_size;
  uint32 to_read;

  if (!sc_net_connect())
    return 0;

  /* Send FETCH command + game_id */
  cmd[0] = SC_CMD_FETCH;
  cmd[1] = (game_id >> 8) & 0xFF;
  cmd[2] = game_id & 0xFF;

  if (!sc_send_all(cmd, 3))
  {
    sc_net.connected = 0;
    return 0;
  }

  /* Read response header */
  if (!sc_recv_exact(rsp_header, 5))
  {
    sc_net.connected = 0;
    return 0;
  }

  /* Check for error */
  if (rsp_header[0] == SC_RSP_ERROR)
  {
    /* Skip the error message */
    uint8 msg_len = rsp_header[1];
    uint8 msg_buf[256];
    if (msg_len > 0)
      sc_recv_exact(msg_buf, msg_len);
    return 0;
  }

  if (rsp_header[0] != SC_RSP_ROMDATA)
    return 0;

  /* Parse ROM size */
  rom_size = ((uint32)rsp_header[1] << 24) |
             ((uint32)rsp_header[2] << 16) |
             ((uint32)rsp_header[3] << 8) |
             ((uint32)rsp_header[4]);

  /* Clamp to buffer size */
  to_read = (rom_size <= max_size) ? rom_size : max_size;

  /* Read ROM data */
  if (!sc_recv_exact(dest, to_read))
  {
    sc_net.connected = 0;
    return 0;
  }

  /* If ROM was larger than buffer, drain remaining bytes */
  if (rom_size > max_size)
  {
    uint8 drain[4096];
    uint32 remaining = rom_size - max_size;
    while (remaining > 0)
    {
      uint32 chunk = (remaining > sizeof(drain)) ? sizeof(drain) : remaining;
      if (!sc_recv_exact(drain, chunk))
        break;
      remaining -= chunk;
    }
  }

  return to_read;
}

uint32 sc_net_fetch_menudata(uint8 *dest, uint32 max_size)
{
  uint8 cmd = SC_CMD_MENUDATA;
  uint8 rsp_header[5];
  uint32 data_size;
  uint32 to_read;

  if (!sc_net_connect())
    return 0;

  if (!sc_send_all(&cmd, 1))
  {
    sc_net.connected = 0;
    return 0;
  }

  if (!sc_recv_exact(rsp_header, 5))
  {
    sc_net.connected = 0;
    return 0;
  }

  if (rsp_header[0] == SC_RSP_ERROR)
  {
    uint8 msg_len = rsp_header[1];
    uint8 msg_buf[256];
    if (msg_len > 0)
      sc_recv_exact(msg_buf, msg_len);
    return 0;
  }

  if (rsp_header[0] != SC_RSP_MENUDATA)
    return 0;

  data_size = ((uint32)rsp_header[1] << 24) |
              ((uint32)rsp_header[2] << 16) |
              ((uint32)rsp_header[3] << 8) |
              ((uint32)rsp_header[4]);

  to_read = (data_size <= max_size) ? data_size : max_size;

  if (!sc_recv_exact(dest, to_read))
  {
    sc_net.connected = 0;
    return 0;
  }

  if (data_size > max_size)
  {
    uint8 drain[4096];
    uint32 remaining = data_size - max_size;
    while (remaining > 0)
    {
      uint32 chunk = (remaining > sizeof(drain)) ? sizeof(drain) : remaining;
      if (!sc_recv_exact(drain, chunk))
        break;
      remaining -= chunk;
    }
  }

  return to_read;
}

uint16 sc_net_get_queued_game(void)
{
  uint8 cmd = SC_CMD_QUEUE;
  uint8 rsp[3];

  if (!sc_net_connect())
    return 0;

  if (!sc_send_all(&cmd, 1))
  {
    sc_net.connected = 0;
    return 0;
  }

  if (!sc_recv_exact(rsp, 3))
  {
    sc_net.connected = 0;
    return 0;
  }

  if (rsp[0] != SC_RSP_QUEUE)
    return 0;

  return ((uint16)rsp[1] << 8) | (uint16)rsp[2];
}

/* ---- Internal helpers ---- */

static int sc_recv_exact(uint8 *buf, uint32 size)
{
  uint32 received = 0;
  while (received < size)
  {
    int n = recv((SC_SOCKET)sc_net.socket_fd, (char *)(buf + received),
                 (int)(size - received), 0);
    if (n <= 0)
      return 0;
    received += (uint32)n;
  }
  return 1;
}

static int sc_send_all(const uint8 *buf, uint32 size)
{
  uint32 sent = 0;
  while (sent < size)
  {
    int n = send((SC_SOCKET)sc_net.socket_fd, (const char *)(buf + sent),
                 (int)(size - sent), 0);
    if (n <= 0)
      return 0;
    sent += (uint32)n;
  }
  return 1;
}
