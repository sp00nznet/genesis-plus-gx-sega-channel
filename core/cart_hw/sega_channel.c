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

#include "shared.h"
#include "sega_channel.h"

static void sega_channel_update_bank(int bank_num);
static void sega_channel_update_sram_overlay(int enable);
static void sega_channel_init_adapter_state(void);
static unsigned int sega_channel_sram_read8(unsigned int address);
static unsigned int sega_channel_sram_read16(unsigned int address);
static void sega_channel_sram_write8(unsigned int address, unsigned int data);
static void sega_channel_sram_write16(unsigned int address, unsigned int data);

/* Adapter state */
sega_channel_t sc_adapter;

void sega_channel_init(void)
{
  memset(&sc_adapter, 0, sizeof(sc_adapter));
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
  /* Use actual loaded ROM size, clamped to 4MB DRAM */
  uint32 size = (cart.romsize > 0x400000) ? 0x400000 : cart.romsize;

  /* gen_reset() has just cleared work RAM, so only the two non-zero fields are written */
  WRITE_WORD_LONG(work_ram, 0x8400, size);
  WRITE_WORD_LONG(work_ram, 0x8404, size);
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
 *  Menu state
 *
 *  Every known menu ROM keeps a small navigation stack in 68K work RAM:
 *    $FFF750 (word)  - address of the current stack entry
 *    $FFF752...      - 8-byte entries: node address (long), first visible row
 *                      (byte), selected item (byte), 0 (word)
 *  Entry 0 is the category screen, 1 the game list, 2 the game's description
 *  and 3 the loading screen, where the menu waits for the adapter to deliver.
 *
 *  A node holds the address of its table of items at +8. An item holds the
 *  address of its display script at +0 and that script ends, at the address
 *  in item +12, after two cursor states that each carry "$02E4 $0278" and
 *  the address of the title text.
 *  The sega-channel repository has the details (docs/menu_format.md).
 ************************************************************/
#define SC_NAV_TOP   0xf750
#define SC_NAV_STACK 0xf752

int sega_channel_menu_depth(void)
{
  int offset;

  if (cart.hw.time_w != mapper_sega_channel_w)
  {
    return -1;
  }

  offset = *(uint16 *)(work_ram + SC_NAV_TOP) - SC_NAV_STACK;
  return ((offset < 0) || (offset > 24) || (offset & 7)) ? -1 : (offset >> 3);
}

static uint32 sc_rom_long(uint32 address)
{
  if ((address & 1) || (address > cart.romsize - 4))
  {
    return 0;
  }

  return READ_WORD_LONG(cart.rom, address);
}

int sega_channel_menu_title(char *title, int size)
{
  uint32 node   = READ_WORD_LONG(work_ram, SC_NAV_STACK + 8);
  uint32 cursor = *(uint16 *)(work_ram + SC_NAV_STACK + 12) & 0xff;
  uint32 item   = sc_rom_long(sc_rom_long(node + 8) + cursor * 4);
  uint32 script = sc_rom_long(item);
  uint32 end    = sc_rom_long(item + 12);
  uint32 text   = 0;
  int length    = 0;

  for (; (script < end) && !text; script += 2)
  {
    if (sc_rom_long(script) == 0x02E40278)
    {
      text = sc_rom_long(script + 4);
    }
  }

  while (text && (text < cart.romsize) && (length < size - 1))
  {
    char c = READ_BYTE(cart.rom, text);
    if (!c) break;
    if (length || (c != ' ')) title[length++] = c;
    text++;
  }

  while (length && (title[length - 1] == ' ')) length--;
  title[length] = 0;
  return length;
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
