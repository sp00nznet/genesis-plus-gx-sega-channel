/****************************************************************************
 *  Genesis Plus GX - Sega Channel Adapter Emulation
 *
 *  Copyright (C) 2026
 *
 *  Emulates the Sega Channel adapter hardware.
 *
 *  The Sega Channel adapter is a cartridge-slot device containing 4MB DRAM.
 *  The Genesis CPU sees it as a normal cartridge ROM. The menu ROM runs from
 *  DRAM, displays a game catalog UI, and when a game is selected, game ROM
 *  data is loaded into DRAM (replacing the menu) and the Genesis reboots
 *  into the game.
 *
 *  Register map (active on !TIME signal, $A130xx):
 *    $A130F0      - Bank 0 select + SRAM mode (bit 0: 1=SRAM overlay at $200000)
 *    $A130F2-FA   - Bank 1-5 select
 *    $A13040      - Data transfer port (word writes feed DRAM)
 *    $A13042      - Status/verify register (read returns transfer checksum)
 *    $A13010-$34  - Control registers (accept writes, mostly status)
 *
 *  SRAM overlay:
 *    When $A130F0 bit 0 = 1, the $200000-$203FFF range maps to 16KB SRAM
 *    instead of DRAM. Only odd-byte writes are meaningful (8-bit bus).
 *
 ****************************************************************************************/

#include <stdlib.h>
#include "shared.h"
#include "sega_channel.h"
#include "sc_net.h"

/* Forward declarations of static functions */
static void sega_channel_update_bank(int bank_num);
static void sega_channel_update_sram_overlay(int enable);
static void sega_channel_init_adapter_state(void);
static void sega_channel_try_fetch_game(uint16 game_id);
static unsigned int sega_channel_sram_read8(unsigned int address);
static unsigned int sega_channel_sram_read16(unsigned int address);
static void sega_channel_sram_write8(unsigned int address, unsigned int data);
static void sega_channel_sram_write16(unsigned int address, unsigned int data);

/* Adapter state */
sega_channel_t sc_adapter;

void sega_channel_init(void)
{
  fprintf(stderr, "[SEGA CHANNEL] Adapter initialized - ROM detected as Sega Channel\n");
  memset(&sc_adapter, 0, sizeof(sc_adapter));

  /* Default bank mapping: linear (bank N = page N) */
  sc_adapter.bank_regs[0] = 0;
  sc_adapter.bank_regs[1] = 1;
  sc_adapter.bank_regs[2] = 2;
  sc_adapter.bank_regs[3] = 3;
  sc_adapter.bank_regs[4] = 4;
  sc_adapter.bank_regs[5] = 5;

  sc_adapter.sram_mode = 0;
  sc_adapter.data_port_addr = 0;
  sc_adapter.status_value = 0;

  /* Initialize network connection to backend server.
   * Host/port can be overridden via environment variables:
   *   SC_SERVER_HOST (default: 127.0.0.1)
   *   SC_SERVER_PORT (default: 7654)
   */
  {
    const char *host = getenv("SC_SERVER_HOST");
    const char *port_str = getenv("SC_SERVER_PORT");
    int port = port_str ? atoi(port_str) : SC_DEFAULT_PORT;
    sc_net_init(host, port);
  }
}

void sega_channel_reset(int hard_reset)
{
  int i;

  /* Reset bank registers to linear mapping */
  sc_adapter.bank_regs[0] = 0;
  sc_adapter.bank_regs[1] = 1;
  sc_adapter.bank_regs[2] = 2;
  sc_adapter.bank_regs[3] = 3;
  sc_adapter.bank_regs[4] = 4;
  sc_adapter.bank_regs[5] = 5;

  sc_adapter.sram_mode = 0;
  sc_adapter.data_port_addr = 0;

  /* Apply default bank mapping to memory map */
  for (i = 0; i < 6; i++)
  {
    sega_channel_update_bank(i);
  }

  /* Ensure $200000 region is mapped to DRAM (not SRAM) */
  sega_channel_update_sram_overlay(0);

  /* On hard reset (power on), populate the adapter state block in 68K work RAM.
   * The real adapter hardware writes this before releasing the CPU from reset.
   * The menu ROM reads these values but never writes them — they come from
   * the adapter's own initialization of the DRAM contents.
   *
   * On soft reset (/VRES from game boot), do NOT overwrite — the game boot
   * sequence triggers a soft reset after loading game data into DRAM, and
   * the adapter state block has been updated to reflect the loaded game.
   *
   * Memory layout: work_ram[0x8400] = $FF8400 in 68K address space.
   */
  if (hard_reset)
  {
    sega_channel_init_adapter_state();

    /* Try to pre-load a game ROM from the server into DRAM.
     * This simulates what the cable signal did: filling DRAM with
     * game data before the user could select anything.
     * The game is loaded at the end of the menu ROM data.
     */
    {
      uint32 load_offset = cart.romsize;
      uint32 rom_bytes;

      if (load_offset < 0x300000)  /* Only if there's room in 4MB DRAM */
      {
        fprintf(stderr, "[SEGA CHANNEL] Attempting to pre-load game from server...\n");
        /* Try game ID 1 as a default. In the future, the web UI will
         * configure which game IDs map to which menu entries. */
        rom_bytes = sc_net_fetch_rom(1, cart.rom + load_offset, 0x400000 - load_offset);
        if (rom_bytes > 0)
        {
          fprintf(stderr, "[SEGA CHANNEL] Pre-loaded %u bytes at DRAM $%06X\n", rom_bytes, load_offset);
          /* Update state block to reflect the loaded game */
          cart.romsize = load_offset + rom_bytes;

          /* Recalculate ROM mask */
          {
            uint32 size = 0x10000;
            while (cart.romsize > size) size <<= 1;
            cart.mask = size - 1;
          }

          /* Re-apply bank mapping with new ROM size */
          {
            int j;
            for (j = 0; j < 6; j++)
              sega_channel_update_bank(j);
          }

          /* Update $FF8400 pointer to show game is available */
          work_ram[0x8400] = (cart.romsize >> 24) & 0xFF;
          work_ram[0x8401] = (cart.romsize >> 16) & 0xFF;
          work_ram[0x8402] = (cart.romsize >> 8) & 0xFF;
          work_ram[0x8403] = cart.romsize & 0xFF;
          work_ram[0x8404] = (cart.romsize >> 24) & 0xFF;
          work_ram[0x8405] = (cart.romsize >> 16) & 0xFF;
          work_ram[0x8406] = (cart.romsize >> 8) & 0xFF;
          work_ram[0x8407] = cart.romsize & 0xFF;
        }
        else
        {
          fprintf(stderr, "[SEGA CHANNEL] No server connection or no games available\n");
        }
      }
    }

    /* Patch the game selection check at $5CFA to bypass the comm buffer
     * protocol and directly use our pre-loaded game address.
     *
     * Original code at $5CFA:
     *   move.w #$cc, -(a7)     ; 3F3C 00CC
     *   bsr.w  $569e           ; 6100 F99E
     *   addq.w #2, a7          ; 544F
     *   cmpi.b #1, d0          ; 0C00 0001
     *   bne.b  $5d1a           ; 6610
     *
     * We patch cmpi.b #1,d0 / bne to always fall through (nop the branch):
     *   At $5D08 (the bne.b): replace 6610 with 4E71 4E71 (two nops)
     *   At $5D14 (cmpi.b #$ff / bne after read_at $1E1): replace 6602 with 4E71
     *
     * This makes the menu ROM always proceed as if the comm buffer
     * said "game ready". It will then read the DRAM address from
     * the comm buffer slots we populate.
     */
    if (cart.romsize > 0x5D1A)
    {
      /* Patch: bne.b $5d1a -> nop (skip "buffer[$CC] != 1" check)
       * NOTE: GPGX stores ROM data word-swapped for little-endian.
       * So byte at 68K addr $5D08 is cart.rom[0x5D09], and
       *    byte at 68K addr $5D09 is cart.rom[0x5D08].
       */
      cart.rom[0x5D09] = 0x4E;  /* NOP high byte (68K addr $5D08) */
      cart.rom[0x5D08] = 0x71;  /* NOP low byte  (68K addr $5D09) */
      fprintf(stderr, "[SEGA CHANNEL] Patched game selection at $5D08 (bypass comm buffer check)\n");
    }

    fprintf(stderr, "[SEGA CHANNEL] Hard reset - adapter state block written to $FF8400\n");
    fprintf(stderr, "[SEGA CHANNEL]   DRAM ptr=$%06X  ROM size=$%06X\n",
            (work_ram[0x8400]<<24)|(work_ram[0x8401]<<16)|(work_ram[0x8402]<<8)|work_ram[0x8403],
            (work_ram[0x8404]<<24)|(work_ram[0x8405]<<16)|(work_ram[0x8406]<<8)|work_ram[0x8407]);
  }
}

/*
 * Write the adapter state block into 68K work RAM ($FF8400-$FF841F).
 *
 * This simulates what the real adapter hardware does before booting:
 * it sets up a descriptor block in RAM telling the menu ROM where
 * data lives in DRAM, how big it is, etc.
 *
 * Field map (68K addresses, big-endian):
 *   $FF8400 (long)  - DRAM data pointer (end of menu ROM data = start of free space)
 *   $FF8404 (long)  - Total ROM/data size loaded in DRAM
 *   $FF8408 (long)  - Game data offset (0 = no game loaded)
 *   $FF840C (word)  - Block size / page count
 *   $FF840E (long)  - Expected transfer data length
 *   $FF8412 (word)  - Header source flag (0 = read from DRAM)
 *   $FF841A (word)  - Current game ID (0 = menu mode)
 *   $FF841C (byte)  - SRAM write pending flag
 *   $FF841D (byte)  - SRAM write data byte
 *   $FF841E (byte)  - Adapter mode (0 = normal)
 */
static void sega_channel_init_adapter_state(void)
{
  uint32 rom_data_size;

  /* Use actual loaded ROM size, clamped to 4MB DRAM */
  rom_data_size = cart.romsize;
  if (rom_data_size > 0x400000)
    rom_data_size = 0x400000;

  /* $FF8400: DRAM data pointer — points to end of loaded data
   * This tells the menu ROM where free DRAM starts.
   * The DRAM fill routine fills from here up to $400000.
   * The $600C code subtracts $100000 and divides by $F6 to get entry count.
   */
  work_ram[0x8400] = (rom_data_size >> 24) & 0xFF;
  work_ram[0x8401] = (rom_data_size >> 16) & 0xFF;
  work_ram[0x8402] = (rom_data_size >> 8) & 0xFF;
  work_ram[0x8403] = rom_data_size & 0xFF;

  /* $FF8404: ROM/data size — compared against $200000 and $300000 */
  work_ram[0x8404] = (rom_data_size >> 24) & 0xFF;
  work_ram[0x8405] = (rom_data_size >> 16) & 0xFF;
  work_ram[0x8406] = (rom_data_size >> 8) & 0xFF;
  work_ram[0x8407] = rom_data_size & 0xFF;

  /* $FF8408: Game data offset — 0 for menu-only boot */
  work_ram[0x8408] = 0;
  work_ram[0x8409] = 0;
  work_ram[0x840A] = 0;
  work_ram[0x840B] = 0;

  /* $FF840C: Block count — 0 for initial boot */
  work_ram[0x840C] = 0;
  work_ram[0x840D] = 0;

  /* $FF840E: Expected transfer length — 0 for initial boot */
  work_ram[0x840E] = 0;
  work_ram[0x840F] = 0;
  work_ram[0x8410] = 0;
  work_ram[0x8411] = 0;

  /* $FF8412: Header source flag — 0 = read header from DRAM */
  work_ram[0x8412] = 0;
  work_ram[0x8413] = 0;

  /* $FF841A: Game ID — 0 = no game selected (menu mode) */
  work_ram[0x841A] = 0;
  work_ram[0x841B] = 0;

  /* $FF841C: SRAM write pending — 0 = no write pending */
  work_ram[0x841C] = 0;

  /* $FF841D: SRAM write data — 0 */
  work_ram[0x841D] = 0;

  /* $FF841E: Adapter mode — 0 = normal */
  work_ram[0x841E] = 0;
}

/*
 * Update a single 512KB bank in the memory map.
 * Bank N covers address range (N*0x80000) to ((N+1)*0x80000 - 1).
 * Each bank is 8 x 64KB pages in m68k.memory_map[].
 */
static void sega_channel_update_bank(int bank_num)
{
  int i;
  int map_base = bank_num * 8;
  uint8 page = sc_adapter.bank_regs[bank_num];
  uint8 *src = cart.rom + ((page << 19) & cart.mask);

  for (i = 0; i < 8; i++)
  {
    m68k.memory_map[map_base + i].base = src + (i << 16);
  }
}

/*
 * Toggle SRAM overlay at $200000-$203FFF.
 * When enabled, memory_map entry 0x20 maps to adapter SRAM.
 *
 * Address $200000 falls in memory_map index 0x20.
 * In normal mode, this is part of whichever 512KB DRAM bank is mapped
 * at $200000 (the 5th 64KB page within bank 4: $200000-$27FFFF).
 */
static void sega_channel_update_sram_overlay(int enable)
{
  uint8 page;
  uint8 *src;

  if (enable)
  {
    /* Map SRAM at $200000 (memory_map entry 0x20) */
    m68k.memory_map[0x20].base    = sc_adapter.sram;
    m68k.memory_map[0x20].read8   = sega_channel_sram_read8;
    m68k.memory_map[0x20].read16  = sega_channel_sram_read16;
    m68k.memory_map[0x20].write8  = sega_channel_sram_write8;
    m68k.memory_map[0x20].write16 = sega_channel_sram_write16;
    zbank_memory_map[0x20].read   = sega_channel_sram_read8;
    zbank_memory_map[0x20].write  = sega_channel_sram_write8;
  }
  else
  {
    /* Restore DRAM mapping at $200000 */
    /* $200000 is in bank 4 (0x20 >> 3 = 4), offset 0 within that bank */
    page = sc_adapter.bank_regs[4];
    src = cart.rom + ((page << 19) & cart.mask);
    m68k.memory_map[0x20].base    = src;
    m68k.memory_map[0x20].read8   = NULL;
    m68k.memory_map[0x20].read16  = NULL;
    m68k.memory_map[0x20].write8  = m68k_unused_8_w;
    m68k.memory_map[0x20].write16 = m68k_unused_16_w;
    zbank_memory_map[0x20].read   = NULL;
    zbank_memory_map[0x20].write  = zbank_unused_w;
  }
}

/*
 * SRAM read/write handlers.
 */
static unsigned int sega_channel_sram_read8(unsigned int address)
{
  return sc_adapter.sram[address & 0x3FFF];
}

static unsigned int sega_channel_sram_read16(unsigned int address)
{
  uint8 hi = sc_adapter.sram[address & 0x3FFE];
  uint8 lo = sc_adapter.sram[(address & 0x3FFE) + 1];
  return (hi << 8) | lo;
}

static void sega_channel_sram_write8(unsigned int address, unsigned int data)
{
  sc_adapter.sram[address & 0x3FFF] = data;
}

static void sega_channel_sram_write16(unsigned int address, unsigned int data)
{
  sc_adapter.sram[address & 0x3FFE] = (data >> 8) & 0xFF;
  sc_adapter.sram[(address & 0x3FFE) + 1] = data & 0xFF;
}

/************************************************************
 *  !TIME signal write handler ($A130xx)
 *  Called when the 68K writes to the $A130xx address range.
 ************************************************************/
void mapper_sega_channel_w(unsigned int address, unsigned int data)
{
  int bank_num;
  int reg;

  /* Bank switching registers: $A130F0-$A130FA (word-aligned, even addresses) */
  if (address >= 0xA130F0 && address <= 0xA130FA)
  {
    bank_num = (address - 0xA130F0) >> 1; /* 0-5 */
    fprintf(stderr, "[SEGA CHANNEL] Bank reg %d = %d (addr=$%06X)\n", bank_num, data & 0xFF, address);

    if (bank_num == 0)
    {
      /* $A130F0: Bank 0 select + SRAM mode control */
      sc_adapter.bank_regs[0] = data & 0xFF;

      if (data & 1)
      {
        /* SRAM overlay mode */
        if (!sc_adapter.sram_mode)
        {
          sc_adapter.sram_mode = 1;
          sega_channel_update_sram_overlay(1);
        }
      }
      else
      {
        /* Normal DRAM mode */
        if (sc_adapter.sram_mode)
        {
          sc_adapter.sram_mode = 0;
          sega_channel_update_sram_overlay(0);
        }

        /* Update bank 0 mapping */
        sega_channel_update_bank(0);
      }
    }
    else if (bank_num <= 5)
    {
      /* Banks 1-5: standard page select */
      sc_adapter.bank_regs[bank_num] = data & 0xFF;
      sega_channel_update_bank(bank_num);
    }

    return;
  }

  /* Data transfer port: $A13040 */
  if ((address & 0xFFFFFE) == 0xA13040)
  {
    /* Check if this is the start of a game data transfer. */
    if (sc_adapter.data_port_addr == 0)
    {
      uint16 game_id = (work_ram[0x841A] << 8) | work_ram[0x841B];
      fprintf(stderr, "[SEGA CHANNEL] Data port write - game_id=$%04X\n", game_id);
      if (game_id != 0)
      {
        sega_channel_try_fetch_game(game_id);
      }
    }

    /* Write word to DRAM at current data port position */
    if (sc_adapter.data_port_addr + 1 < cart.romsize)
    {
      cart.rom[sc_adapter.data_port_addr]     = (data >> 8) & 0xFF;
      cart.rom[sc_adapter.data_port_addr + 1] = data & 0xFF;
      sc_adapter.data_port_addr += 2;

      /* Update running checksum for status verification */
      sc_adapter.status_value += data;
    }

    return;
  }

  /* Control registers: $A13000-$A1303F */
  if (address >= 0xA13000 && address < 0xA13040)
  {
    reg = address & 0x3F;
    sc_adapter.ctrl_regs[reg] = data & 0xFF;
    if (reg + 1 < 64)
    {
      sc_adapter.ctrl_regs[reg + 1] = (data >> 8) & 0xFF;
    }

    return;
  }

  /* Unknown registers in $A130xx range - accept silently */
}

/************************************************************
 *  !TIME signal read handler ($A130xx)
 ************************************************************/
unsigned int mapper_sega_channel_r(unsigned int address)
{
  int bank_num;

  /* Status/verify register: $A13042 */
  if ((address & 0xFFFFFE) == 0xA13042)
  {
    if (address & 1)
    {
      return sc_adapter.status_value & 0xFF;
    }
    return (sc_adapter.status_value >> 8) & 0xFF;
  }

  /* Data port read: $A13040 */
  if ((address & 0xFFFFFE) == 0xA13040)
  {
    return 0;
  }

  /* Bank switch registers: return current bank value */
  if (address >= 0xA130F0 && address <= 0xA130FA)
  {
    bank_num = (address - 0xA130F0) >> 1;
    if (bank_num <= 5)
    {
      return sc_adapter.bank_regs[bank_num];
    }
  }

  /* Control registers */
  if (address >= 0xA13000 && address < 0xA13040)
  {
    return sc_adapter.ctrl_regs[address & 0x3F];
  }

  return 0xFF;
}

/************************************************************
 *  Network game loading
 *
 *  When the menu ROM selects a game, we intercept and fetch
 *  the ROM from the backend server. The interception happens
 *  when the game boot sequence at $5C02 reads the game ID
 *  from $FF841A — at that point we detect a non-zero game ID
 *  has been written and fetch the ROM data.
 *
 *  The fetch is triggered from the data port write handler:
 *  the transfer routine at $FAE8 sets up bank registers and
 *  starts writing through $A13040. When we see the first
 *  data port write after a game selection, we know the menu
 *  ROM is trying to load a game, so we fetch it from the server
 *  and pre-fill the DRAM region the transfer expects to read from.
 ************************************************************/
static void sega_channel_try_fetch_game(uint16 game_id)
{
  uint32 rom_size;
  uint32 load_addr;
  int i;

  if (game_id == 0)
    return;

  /* Fetch the ROM from the server into DRAM.
   * Place it after the menu ROM data, starting at the address
   * indicated by $FF8400 (DRAM data pointer).
   */
  load_addr = (work_ram[0x8400] << 24) | (work_ram[0x8401] << 16) |
              (work_ram[0x8402] << 8) | work_ram[0x8403];

  /* Ensure load address is within DRAM bounds */
  if (load_addr >= 0x400000)
    load_addr = 0x200000; /* fallback: load after 2MB mark */

  rom_size = sc_net_fetch_rom(game_id,
                              cart.rom + load_addr,
                              0x400000 - load_addr);

  if (rom_size > 0)
  {
    /* Update the adapter state to reflect the loaded game */
    uint32 new_end = load_addr + rom_size;

    /* $FF8400: update DRAM pointer to end of loaded data */
    work_ram[0x8400] = (new_end >> 24) & 0xFF;
    work_ram[0x8401] = (new_end >> 16) & 0xFF;
    work_ram[0x8402] = (new_end >> 8) & 0xFF;
    work_ram[0x8403] = new_end & 0xFF;

    /* $FF8404: update size */
    work_ram[0x8404] = (new_end >> 24) & 0xFF;
    work_ram[0x8405] = (new_end >> 16) & 0xFF;
    work_ram[0x8406] = (new_end >> 8) & 0xFF;
    work_ram[0x8407] = new_end & 0xFF;

    /* $FF8408: game data offset */
    work_ram[0x8408] = (load_addr >> 24) & 0xFF;
    work_ram[0x8409] = (load_addr >> 16) & 0xFF;
    work_ram[0x840A] = (load_addr >> 8) & 0xFF;
    work_ram[0x840B] = load_addr & 0xFF;

    /* $FF840E: game data size */
    work_ram[0x840E] = (rom_size >> 24) & 0xFF;
    work_ram[0x840F] = (rom_size >> 16) & 0xFF;
    work_ram[0x8410] = (rom_size >> 8) & 0xFF;
    work_ram[0x8411] = rom_size & 0xFF;

    /* $FF841A: game ID */
    work_ram[0x841A] = (game_id >> 8) & 0xFF;
    work_ram[0x841B] = game_id & 0xFF;

    /* Refresh memory map so the new ROM data is visible */
    for (i = 0; i < 6; i++)
    {
      sega_channel_update_bank(i);
    }
  }
}

/************************************************************
 *  Per-frame comm buffer update
 *
 *  The Sega Channel adapter continuously updates the comm buffer
 *  ($FFE1A8 in 68K work RAM) to indicate which games are available
 *  in DRAM. The menu ROM polls these values when the user selects
 *  a game.
 *
 *  We write the values every frame because:
 *  1. The ROM's init code clears work_ram on boot
 *  2. The menu ROM may clear comm buffer slots during operation
 *  3. The original adapter updated continuously from cable signal
 *
 *  Comm buffer layout (offsets from $FFE1A8):
 *    $CC     = command byte (1 = game data available)
 *    $1E1    = game slot index (non-zero, non-$FF)
 *    $1E2-5  = 32-bit DRAM address of game data (big-endian,
 *              read via 4x read_next with ror.l #8 reconstruction)
 ************************************************************/
void sega_channel_frame_update(void)
{
  uint32 game_addr;

  /* Only active when Sega Channel mapper is loaded */
  if (cart.hw.time_w != mapper_sega_channel_w)
    return;

  /* Check if we have game data loaded beyond the menu ROM. */
  if (cart.romsize <= 0x200000)
    return;

  game_addr = 0x200000;

  /* The download progress is driven by bit 0 of $2c(a5) in the
   * bytecode interpreter. The handler at $1302 checks this bit:
   *   bclr.b #0, $2c(a5)  -- test and clear
   *   beq    wait          -- if was 0, retry next frame
   *   continue             -- if was 1, download "complete"
   *
   * We need to find A5's value in RAM and set that bit.
   * A5 typically points to a state block in work_ram.
   * Common values: $FF8000, $FFE000, etc.
   *
   * Rather than guess, scan work_ram for a marker pattern.
   * The code at $5DB2 does: move.l $8400.w, $56(a5)
   * So work_ram[$56 + (a5 & 0xFFFF)] should contain the value
   * that was at $FF8400 (our DRAM pointer = $200000 or $400000).
   *
   * Brute force: try setting the completion bit at multiple
   * possible A5 base offsets.
   */
  {
    static int frame_count = 0;
    static uint16 a5_offset = 0;
    frame_count++;

    /* Wait 60 frames (1 second) for the ROM to finish init,
     * then start signaling download complete every frame. */
    if (frame_count > 60)
    {
      /* Try to find A5 by scanning for our known state value.
       * $56(a5) should contain the DRAM pointer we wrote to $FF8400.
       * Search work_ram for the pattern. */
      if (a5_offset == 0)
      {
        uint32 dram_ptr = (work_ram[0x8400] << 24) | (work_ram[0x8401] << 16) |
                          (work_ram[0x8402] << 8) | work_ram[0x8403];
        uint16 i;
        for (i = 0; i < 0xE000; i += 2)
        {
          uint32 val = (work_ram[i + 0x56] << 24) | (work_ram[i + 0x57] << 16) |
                       (work_ram[i + 0x58] << 8) | work_ram[i + 0x59];
          if (val == dram_ptr && dram_ptr != 0)
          {
            a5_offset = i;
            fprintf(stderr, "[SEGA CHANNEL] Found A5 base: $FF%04X (state[$56]=$%06X matches DRAM ptr)\n",
                    a5_offset, dram_ptr);
            break;
          }
        }

        if (a5_offset == 0 && frame_count == 120)
        {
          fprintf(stderr, "[SEGA CHANNEL] Could not find A5 by scanning, using ROM patch.\n");
        }
      }

      if (a5_offset != 0)
      {
        /* Set bit 0 of $2c(a5) = download complete */
        work_ram[a5_offset + 0x2C] |= 0x01;
      }

      /* Patch the bytecode handler at $1302 to always succeed.
       * Original: bclr.b #0, $2c(a5) / beq.b $130e (wait)
       * Patch the beq to NOP so it always falls through to "continue".
       */
      if (frame_count == 61)
      {
        /* The pre-loaded game data was written to cart.rom AFTER
         * the ROM byte-swap, so the game data is in file order (big-endian).
         * We need to byte-swap it to match GPGX's LSB_FIRST format.
         */
        {
          uint32 swap_start = 0x200000;
          uint32 swap_end = cart.romsize;
          uint32 si;
          for (si = swap_start; si < swap_end; si += 2)
          {
            uint8 temp = cart.rom[si];
            cart.rom[si] = cart.rom[si + 1];
            cart.rom[si + 1] = temp;
          }
          fprintf(stderr, "[SEGA CHANNEL] Byte-swapped game data at $%06X-$%06X for LSB_FIRST\n",
                  swap_start, swap_end);
        }

        /* Patch all download completion wait handlers.
         * GPGX word-swaps ROM: 68K addr N → cart.rom[N^1]
         * beq.b (67 xx) -> NOP (4E 71)
         */
        cart.rom[0x1309] = 0x4E; cart.rom[0x1308] = 0x71;  /* $1308 */
        cart.rom[0x132F] = 0x4E; cart.rom[0x132E] = 0x71;  /* $132E */
        cart.rom[0x1385] = 0x4E; cart.rom[0x1384] = 0x71;  /* $1384 */
        fprintf(stderr, "[SEGA CHANNEL] Patched download wait handlers\n");

        /* Also set up bank 0 to point to the game data.
         * When the game boot sequence at $5C02 runs, it copies from
         * $FF8400 (the adapter state pointer). Set $FF8400 to point
         * to the game data at $200000.
         * But the REAL fix is making $FF8400 point to a valid game
         * header that the boot code can use.
         */
        work_ram[0x8400] = 0x00;
        work_ram[0x8401] = 0x20;
        work_ram[0x8402] = 0x00;
        work_ram[0x8403] = 0x00;
        fprintf(stderr, "[SEGA CHANNEL] Set $FF8400 = $200000 (game data location)\n");
      }
    }
  }

  /* Also keep the comm buffer populated */
  work_ram[0xE1A8 + 0xCC] = 0x01;
  work_ram[0xE1A8 + 0x1E1] = 0x01;
  work_ram[0xE1A8 + 0x1E2] = (game_addr >> 24) & 0xFF;
  work_ram[0xE1A8 + 0x1E3] = (game_addr >> 16) & 0xFF;
  work_ram[0xE1A8 + 0x1E4] = (game_addr >> 8) & 0xFF;
  work_ram[0xE1A8 + 0x1E5] = game_addr & 0xFF;
}

/************************************************************
 *  State serialization
 ************************************************************/
int sega_channel_context_save(uint8 *state)
{
  int bufferptr = 0;
  save_param(&sc_adapter, sizeof(sc_adapter));
  return bufferptr;
}

int sega_channel_context_load(uint8 *state)
{
  int i;
  int bufferptr = 0;
  load_param(&sc_adapter, sizeof(sc_adapter));

  /* Restore memory map from loaded state */
  for (i = 0; i < 6; i++)
  {
    sega_channel_update_bank(i);
  }
  sega_channel_update_sram_overlay(sc_adapter.sram_mode);

  return bufferptr;
}
