/****************************************************************************
 *  Genesis Plus GX - Sega Channel Adapter Emulation
 *
 *  Copyright (C) 2026
 *
 *  Emulates the Sega Channel adapter hardware:
 *  - 4MB DRAM mapped into cartridge address space ($000000-$3FFFFF)
 *  - Bank switching registers ($A130F0-$A130FA) - SSF2-style
 *  - Data transfer port ($A13040)
 *  - Status/verify register ($A13042)
 *  - Control registers ($A13010-$A13034)
 *  - SRAM overlay at $200000 when $A130F0 = 1
 *
 *  Hardware documentation reverse-engineered from Sega Channel menu ROM dumps
 *  (Pacific SoftScape Inc., 1994-1997)
 *
 ****************************************************************************************/

#ifndef _SEGA_CHANNEL_H_
#define _SEGA_CHANNEL_H_

/* Sega Channel adapter state */
typedef struct
{
  uint8 bank_regs[6];       /* $A130F0-$A130FA bank select registers */
  uint8 sram_mode;          /* $A130F0 bit 0: 0=ROM, 1=SRAM overlay */
  uint8 ctrl_regs[64];      /* $A13000-$A1303F control registers */
  uint32 data_port_addr;    /* current write position for data port */
  uint32 status_value;      /* value returned by $A13042 status register */
  uint8 sram[0x4000];       /* 16KB SRAM (mapped at $200000 in SRAM mode) */
} sega_channel_t;

/* Global state */
extern sega_channel_t sc_adapter;

/* Initialization */
extern void sega_channel_init(void);
extern void sega_channel_reset(int hard_reset);

/* !TIME signal handlers ($A130xx) */
extern void mapper_sega_channel_w(unsigned int address, unsigned int data);
extern unsigned int mapper_sega_channel_r(unsigned int address);

/* Per-frame update — populates comm buffer for game availability */
extern void sega_channel_frame_update(void);

/* Called from SDL event handler when user presses A/Start */
extern void sega_channel_button_pressed(void);

/* Flag: set by frame_update, checked by main loop to trigger boot */
extern int sc_boot_pending;

/* Game selection for F5 boot */
extern uint16 sc_selected_game_id;  /* current game ID for F5 boot */
extern void sega_channel_select_next(int step);
extern void sega_channel_select_prev(int step);
extern void sega_channel_select_set(uint16 id);
extern int sega_channel_boot_selected(void);  /* returns 1 on success */

/* Save/restore menu ROM for returning to SC menu */
extern void sega_channel_save_menu_rom(void);
extern int sega_channel_restore_menu_rom(void);

/* Context save/load for state serialization */
extern int sega_channel_context_save(uint8 *state);
extern int sega_channel_context_load(uint8 *state);

#endif /* _SEGA_CHANNEL_H_ */
