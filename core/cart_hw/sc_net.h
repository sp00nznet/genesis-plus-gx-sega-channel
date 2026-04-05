/****************************************************************************
 *  Genesis Plus GX - Sega Channel Network Client
 *
 *  Connects to the Sega Channel backend server to fetch game ROMs
 *  on demand when the menu ROM requests a game load.
 *
 ****************************************************************************************/

#ifndef _SC_NET_H_
#define _SC_NET_H_

/* Protocol constants (must match server) */
#define SC_CMD_CATALOG   0x01
#define SC_CMD_FETCH     0x02
#define SC_CMD_MENUDATA  0x03
#define SC_CMD_QUEUE     0x04
#define SC_CMD_PING      0xFF

#define SC_RSP_CATALOG   0x01
#define SC_RSP_ROMDATA   0x02
#define SC_RSP_MENUDATA  0x03
#define SC_RSP_QUEUE     0x04
#define SC_RSP_ERROR     0xFE
#define SC_RSP_PONG      0xFF

#define SC_DEFAULT_PORT  7654

/* Connection state */
typedef struct
{
  int socket_fd;          /* -1 if not connected */
  char host[256];         /* server hostname */
  int port;               /* server port */
  uint8 connected;        /* connection active flag */
} sc_net_t;

extern sc_net_t sc_net;

/* Initialize the network subsystem */
extern void sc_net_init(const char *host, int port);

/* Shut down and close any open connection */
extern void sc_net_shutdown(void);

/* Connect to the server (if not already connected) */
extern int sc_net_connect(void);

/* Fetch a game ROM by ID.
 * Returns the number of bytes written to dest, or 0 on error.
 * dest must be large enough to hold the ROM (up to 4MB).
 */
extern uint32 sc_net_fetch_rom(uint16 game_id, uint8 *dest, uint32 max_size);

/* Fetch menu data (SCMENU.BIN) from the server.
 * Returns bytes written to dest, or 0 on error.
 */
extern uint32 sc_net_fetch_menudata(uint8 *dest, uint32 max_size);

/* Send a ping, return 1 if server responds, 0 if not */
extern int sc_net_ping(void);

/* Query the server for the queued game ID (set via web UI).
 * Returns the game ID (>0) or 0 if no game is queued. */
extern uint16 sc_net_get_queued_game(void);

#endif /* _SC_NET_H_ */
