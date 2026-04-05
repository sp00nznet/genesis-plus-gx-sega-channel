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

/* Game selection state */
uint16 sc_selected_game_id = 1;
static uint16 sc_max_game_id = 810;

/* Saved menu ROM for restore after game play */
static uint8 *sc_saved_menu_rom = NULL;
static uint32 sc_saved_menu_size = 0;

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

    /* Connect to server (non-blocking — just establishes connection) */
    if (sc_net_connect())
    {
      fprintf(stderr, "[SEGA CHANNEL] Connected to server at %s:%d\n",
              sc_net.host, sc_net.port);
    }
    else
    {
      fprintf(stderr, "[SEGA CHANNEL] No server connection (games can be fetched later with F5)\n");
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
      fprintf(stderr, "[SEGA CHANNEL] Patched $5D08: bypass comm buffer check\n");

      /* Patch $5CFA: replace the entire comm buffer check with a
       * direct jump to $5D1C (the code that reads the game address
       * from the comm buffer and proceeds with loading).
       *
       * $5D1C expects the game slot value in d0 (from buffer[$1E1]).
       * We set d0 = 1 (any non-zero value works).
       *
       * Patching $5CFA-$5D1B (34 bytes, 17 words):
       * $5CFA: moveq #1, d0   → 7001
       * $5CFC: bra.w $5D1C    → 6000 001E
       * Rest: NOP fill
       */
      cart.rom[0x5CFB] = 0x70;  /* moveq #1, d0 */
      cart.rom[0x5CFA] = 0x01;
      cart.rom[0x5CFD] = 0x60;  /* bra.w */
      cart.rom[0x5CFC] = 0x00;
      cart.rom[0x5CFF] = 0x00;  /* displacement to $5D1C: $5D1C - $5CFE = $1E */
      cart.rom[0x5CFE] = 0x1E;
      fprintf(stderr, "[SEGA CHANNEL] Patched $5CFA: skip checks, jump to $5D1C with d0=1\n");

      /* Patch the decompression/serial-receive loop at $40F0.
       * This function does blocking serial reads to receive compressed
       * game data from the cable signal. Since we pre-load game data
       * directly into DRAM, we skip decompression entirely.
       *
       * Original: jsr $B60E; jsr $B626; tst.w d0; bne $40F0; moveq #0,d0; unlk a6; rts
       * Patch to: moveq #0, d0; unlk a6; rts (instant success)
       *
       * GPGX byte-swap: 68K addr N -> cart.rom[N^1]
       */
      cart.rom[0x40F1] = 0x70;  /* moveq #0, d0 → 7000 */
      cart.rom[0x40F0] = 0x00;
      cart.rom[0x40F3] = 0x4E;  /* unlk a6 → 4E5E */
      cart.rom[0x40F2] = 0x5E;
      cart.rom[0x40F5] = 0x4E;  /* rts → 4E75 */
      cart.rom[0x40F4] = 0x75;
      fprintf(stderr, "[SEGA CHANNEL] Patched $40F0: skip serial decompression\n");

      /* Patch the blocking serial receive function at $B60E.
       * Original: move.w $e41a.w, d0; cmp.w $e418.w, d0; beq.b $b612
       * This spins forever when no serial data arrives.
       * Patch to: moveq #0, d0; rts (return 0 immediately)
       * 68K addr $B60E: 7000 = moveq #0, d0
       * 68K addr $B610: 4E75 = rts
       */
      cart.rom[0xB60F] = 0x70;  /* moveq #0, d0 */
      cart.rom[0xB60E] = 0x00;
      cart.rom[0xB611] = 0x4E;  /* rts */
      cart.rom[0xB610] = 0x75;
      fprintf(stderr, "[SEGA CHANNEL] Patched $B60E: non-blocking serial receive\n");

      /* Also patch the serial transmit at $B5F2 which blocks on TX ready.
       * btst.b #0, $a10019; bne.b $b5f6 — spins until TX ready
       * Patch to: rts (return immediately, data is "sent")
       */
      cart.rom[0xB5F3] = 0x4E;  /* rts */
      cart.rom[0xB5F2] = 0x75;
      fprintf(stderr, "[SEGA CHANNEL] Patched $B5F2: non-blocking serial transmit\n");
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

  /* IMPORTANT: Do NOT write to $FF8408-$FF8411!
   * These addresses overlap with the bytecode interpreter's state
   * when A5=$FF83AA:
   *   $FF8408 = $5E(a5) = bytecode script pointer
   *   $FF840C = $62(a5) = interpreter state
   * Writing zeros here destroys the script pointer and breaks the menu.
   * The ROM's own init code will set these fields correctly.
   */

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
  static int frame_count = 0;
  static uint16 a5_offset = 0;
  static uint8 game_loaded = 0;
  uint32 game_addr = 0x200000;

  /* Only active when Sega Channel mapper is loaded */
  if (cart.hw.time_w != mapper_sega_channel_w)
  {
    frame_count = 0;
    a5_offset = 0;
    game_loaded = 0;
    return;
  }

  frame_count++;

  /* Keep the serial RX buffer non-empty to prevent busy-wait hangs.
   * The menu ROM's serial receive at $B60E spins until
   * work_ram[$E41A] (read index) != work_ram[$E418] (write index).
   * If they're equal, it loops forever waiting for serial data.
   *
   * We advance the write index by 1 each frame so there's always
   * "data" available. The actual data in the RX buffer ($FFE318)
   * will be zeros, which the menu ROM interprets as idle/no-op
   * responses from the adapter's tuner.
   */
  {
    uint8 write_idx = work_ram[0xE419];  /* $FFE418 low byte (8-bit index) */
    uint8 read_idx = work_ram[0xE41B];   /* $FFE41A low byte */
    if (write_idx == read_idx)
    {
      /* Advance write index so RX appears non-empty */
      work_ram[0xE419] = (write_idx + 1) & 0xFF;
    }
  }

  /* Phase 1: Read A5 directly from the 68K CPU register.
   * A5 = m68k.dar[13]. Convert to work_ram offset. */
  if (frame_count == 180)
  {
    uint32 a5_reg = m68k.dar[13];
    /* 68K uses 24-bit addressing; $FFxxxxxx wraps to $FFxxxx */
    uint32 a5_24 = a5_reg & 0x00FFFFFF;
    if (a5_24 >= 0xFF0000)
    {
      a5_offset = a5_24 & 0xFFFF;
      fprintf(stderr, "[SEGA CHANNEL] A5 register = $%06X (work_ram offset $%04X)\n",
              a5_reg, a5_offset);
      fprintf(stderr, "[SEGA CHANNEL]   $2C(a5) = %02X\n", work_ram[a5_offset + 0x2C]);
      fprintf(stderr, "[SEGA CHANNEL]   $56(a5) = %02X%02X%02X%02X\n",
              work_ram[a5_offset + 0x56], work_ram[a5_offset + 0x57],
              work_ram[a5_offset + 0x58], work_ram[a5_offset + 0x59]);
      fprintf(stderr, "[SEGA CHANNEL]   $5E(a5) = %02X%02X%02X%02X\n",
              work_ram[a5_offset + 0x5E], work_ram[a5_offset + 0x5F],
              work_ram[a5_offset + 0x60], work_ram[a5_offset + 0x61]);
    }
    else
    {
      fprintf(stderr, "[SEGA CHANNEL] A5 register = $%06X (not in work_ram!)\n", a5_reg);
    }
  }

  /* Phase 2: After menu init is complete (~5 seconds / 300 frames),
   * pre-load the selected game into DRAM and start signaling
   * download completion. The menu's own boot flow will then
   * read the game address from the comm buffer and boot it.
   *
   * We MUST wait for init to finish because the same completion
   * flag ($2c(a5) bit 0) is used during menu startup. Setting
   * it too early breaks the init sequence (logo loops forever). */
  if (frame_count == 300 && !game_loaded)
  {
    uint32 rom_bytes;
    uint32 si;

    fprintf(stderr, "[SEGA CHANNEL] Pre-loading game ID %d for menu download...\n",
            sc_selected_game_id);

    rom_bytes = sc_net_fetch_rom(sc_selected_game_id,
                                 cart.rom + game_addr,
                                 MAXROMSIZE - game_addr);
    if (rom_bytes > 0)
    {
      /* Byte-swap for GPGX LSB_FIRST */
      for (si = game_addr; si < game_addr + rom_bytes; si += 2)
      {
        uint8 temp = cart.rom[si];
        cart.rom[si] = cart.rom[si + 1];
        cart.rom[si + 1] = temp;
      }

      /* Update ROM size to include the game data */
      if (game_addr + rom_bytes > cart.romsize)
      {
        uint32 size;
        cart.romsize = game_addr + rom_bytes;
        size = 0x10000;
        while (cart.romsize > size) size <<= 1;
        cart.mask = size - 1;
      }

      /* Refresh bank mappings */
      {
        int j;
        for (j = 0; j < 6; j++)
          sega_channel_update_bank(j);
      }

      game_loaded = 1;
      fprintf(stderr, "[SEGA CHANNEL] Game loaded at DRAM $%06X (%u bytes)\n",
              game_addr, rom_bytes);
    }
    else
    {
      fprintf(stderr, "[SEGA CHANNEL] Failed to fetch game from server\n");
    }

    /* Save menu ROM for Backspace restore */
    if (!sc_saved_menu_rom)
    {
      sega_channel_save_menu_rom();
    }
  }

  /* State monitoring: dump state every 2 sec after frame 300.
   * Re-read A5 from CPU each time in case it changes. */
  if (frame_count > 300 && (frame_count % 5 == 0))
  {
    static uint8 last_2c = 0;
    static uint8 last_1c = 0;
    static uint8 last_23 = 0;
    uint32 a5v = m68k.dar[13] & 0xFFFF;
    a5_offset = a5v;

    if (a5v + 0x60 < 0x10000)
    {
      uint8 cur_2c = work_ram[a5v + 0x2C];
      uint8 cur_1c = work_ram[a5v + 0x1C];
      uint8 cur_23 = work_ram[a5v + 0x23];

      /* Detect game info screen entry: $23 changes to $C0.
       * When this happens, the user has selected a game.
       * Trigger the game boot directly. */
      if (cur_23 == 0xC0 && last_23 != 0xC0 && game_loaded)
      {
        fprintf(stderr, "[SC] GAME SELECTED! $23=$C0 — booting game from DRAM...\n");
        /* Use the F5-style direct boot */
        sega_channel_boot_selected();
      }

      /* Log whenever key state bytes change */
      if (cur_2c != last_2c || cur_1c != last_1c || cur_23 != last_23)
      {
        uint32 scr = (work_ram[a5v + 0x5E] << 24) | (work_ram[a5v + 0x5F] << 16) |
                     (work_ram[a5v + 0x60] << 8) | work_ram[a5v + 0x61];
        fprintf(stderr, "[SC] STATE f=%d $1C=%02X $23=%02X $2C=%02X scr=$%06X $4A=%02X%02X\n",
                frame_count,
                cur_1c, cur_23, cur_2c, scr,
                work_ram[a5v + 0x4A], work_ram[a5v + 0x4B]);
        last_2c = cur_2c;
        last_1c = cur_1c;
        last_23 = cur_23;
      }
    }
  }

  /* Phase 3: After game is loaded, continuously signal availability.
   * Set the completion flag and populate the comm buffer every frame.
   * The bytecode handler at $1302 checks $2c(a5) bit 0:
   *   bclr.b #0, $2c(a5)  — test-and-clear
   *   beq wait             — if was 0, retry next frame
   *   continue             — if was 1, proceed with boot
   *
   * We set it every frame so whenever the handler runs, it finds it set. */
  if (game_loaded && a5_offset != 0 && frame_count > 300)
  {
    /* Set completion flag: $2c(a5) bit 0 */
    work_ram[a5_offset + 0x2C] |= 0x01;

    /* Populate comm buffer with game address.
     * buffer[$CC]    = 0x01 (game available)
     * buffer[$1E1]   = game slot (non-zero, non-$FF)
     * buffer[$1E2-5] = 32-bit DRAM address
     *
     * Also set the comm buffer index ($FFE2A8) to $1E1 so that
     * the next read_next() call reads from $1E2 (the address bytes).
     * The $5CFA patch skips the read_at calls, so we must set
     * the index manually.
     */
    work_ram[0xE1A8 + 0xCC]  = 0x01;
    work_ram[0xE1A8 + 0x1E1] = 0x01;
    work_ram[0xE1A8 + 0x1E2] = (game_addr >> 24) & 0xFF;
    work_ram[0xE1A8 + 0x1E3] = (game_addr >> 16) & 0xFF;
    work_ram[0xE1A8 + 0x1E4] = (game_addr >> 8) & 0xFF;
    work_ram[0xE1A8 + 0x1E5] = game_addr & 0xFF;

    /* Set comm buffer index to $1E1 so read_next starts at $1E2 */
    work_ram[0xE2A8] = 0x01;  /* high byte of index word */
    work_ram[0xE2A9] = 0xE1;  /* low byte of index word = $01E1 */

    /* NOTE: Do NOT overwrite $FF8400 here — it overlaps with
     * $56(a5) which the bytecode interpreter uses as state.
     * The adapter state at $FF8400 was set during init and
     * the ROM will read it when needed. */
  }
}

/************************************************************
 *  Game selection for F5 boot
 ************************************************************/
void sega_channel_select_next(int step)
{
  sc_selected_game_id += step;
  if (sc_selected_game_id > sc_max_game_id)
    sc_selected_game_id = 1;
  fprintf(stderr, "[SEGA CHANNEL] Selected game ID: %d  (F5 to boot)\n", sc_selected_game_id);
}

void sega_channel_select_prev(int step)
{
  if (sc_selected_game_id <= step)
    sc_selected_game_id = sc_max_game_id;
  else
    sc_selected_game_id -= step;
  fprintf(stderr, "[SEGA CHANNEL] Selected game ID: %d  (F5 to boot)\n", sc_selected_game_id);
}

void sega_channel_select_set(uint16 id)
{
  if (id >= 1 && id <= sc_max_game_id)
    sc_selected_game_id = id;
  fprintf(stderr, "[SEGA CHANNEL] Selected game ID: %d  (F5 to boot)\n", sc_selected_game_id);
}

int sega_channel_boot_selected(void)
{
  uint32 rom_bytes;
  uint32 si;
  uint32 size;

  fprintf(stderr, "[SEGA CHANNEL] Fetching game ID %d from server...\n", sc_selected_game_id);

  /* Save menu ROM so we can restore later (F1) */
  if (!sc_saved_menu_rom)
  {
    sega_channel_save_menu_rom();
  }

  /* Fetch the selected game into a temp area at $200000+ in cart.rom */
  rom_bytes = sc_net_fetch_rom(sc_selected_game_id,
                               cart.rom + 0x200000,
                               MAXROMSIZE - 0x200000);

  if (rom_bytes == 0)
  {
    fprintf(stderr, "[SEGA CHANNEL] Failed to fetch game ID %d\n", sc_selected_game_id);
    return 0;
  }

  fprintf(stderr, "[SEGA CHANNEL] Fetched %u bytes, byte-swapping...\n", rom_bytes);

  /* Byte-swap for GPGX's LSB_FIRST format */
  for (si = 0x200000; si < 0x200000 + rom_bytes; si += 2)
  {
    uint8 temp = cart.rom[si];
    cart.rom[si] = cart.rom[si + 1];
    cart.rom[si + 1] = temp;
  }

  /* Copy game to start of cart.rom */
  memmove(cart.rom, cart.rom + 0x200000, rom_bytes);

  /* Update ROM size and mask */
  cart.romsize = rom_bytes;
  size = 0x10000;
  while (cart.romsize > size) size <<= 1;
  cart.mask = size - 1;

  /* Clear Sega Channel mapper so game runs as normal cart */
  cart.hw.time_w = NULL;
  cart.hw.time_r = NULL;
  cart.hw.bankshift = 0;

  fprintf(stderr, "[SEGA CHANNEL] Booting game (size=%u, mask=$%06X)\n",
          cart.romsize, cart.mask);

  /* Hard reset to boot the game */
  gen_reset(1);
  return 1;
}

/************************************************************
 *  Menu ROM save/restore
 ************************************************************/
void sega_channel_save_menu_rom(void)
{
  if (sc_saved_menu_rom)
  {
    free(sc_saved_menu_rom);
    sc_saved_menu_rom = NULL;
  }
  sc_saved_menu_size = cart.romsize;
  sc_saved_menu_rom = (uint8 *)malloc(sc_saved_menu_size);
  if (sc_saved_menu_rom)
  {
    memcpy(sc_saved_menu_rom, cart.rom, sc_saved_menu_size);
    fprintf(stderr, "[SEGA CHANNEL] Saved menu ROM (%u bytes)\n", sc_saved_menu_size);
  }
}

int sega_channel_restore_menu_rom(void)
{
  uint32 size;

  if (!sc_saved_menu_rom || sc_saved_menu_size == 0)
  {
    fprintf(stderr, "[SEGA CHANNEL] No saved menu ROM to restore\n");
    return 0;
  }

  /* Restore the menu ROM */
  memcpy(cart.rom, sc_saved_menu_rom, sc_saved_menu_size);
  cart.romsize = sc_saved_menu_size;

  /* Recalculate mask */
  size = 0x10000;
  while (cart.romsize > size) size <<= 1;
  cart.mask = size - 1;

  /* Re-enable the SC mapper */
  cart.hw.time_w = mapper_sega_channel_w;
  cart.hw.time_r = mapper_sega_channel_r;
  cart.hw.bankshift = 1;

  fprintf(stderr, "[SEGA CHANNEL] Restored menu ROM (%u bytes), resetting...\n", sc_saved_menu_size);

  /* Hard reset to reboot SC menu */
  gen_reset(1);
  return 1;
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
