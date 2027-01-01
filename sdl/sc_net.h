/****************************************************************************
 *  Genesis Plus GX - Sega Channel network client
 *
 *  Asks the Sega Channel server for the game picked in the menu.
 *
 ****************************************************************************************/

#ifndef _SC_NET_H_
#define _SC_NET_H_

/* Fetch the game the menu calls 'title' into 'dest' (at most max_size bytes).
 * The server is SC_SERVER_HOST:SC_SERVER_PORT from the environment,
 * 127.0.0.1:7654 by default.
 * Returns the size of the ROM, or 0 with a message for the player in 'error'.
 */
extern uint32 sc_net_play(const char *title, uint8 *dest, uint32 max_size,
                          char *error, size_t error_size);

#endif /* _SC_NET_H_ */
