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

/* Forward declarations of static functions */
static void sega_channel_update_bank(int bank_num);
static void sega_channel_update_sram_overlay(int enable);
static unsigned int sega_channel_sram_read8(unsigned int address);
static unsigned int sega_channel_sram_read16(unsigned int address);
static void sega_channel_sram_write8(unsigned int address, unsigned int data);
static void sega_channel_sram_write16(unsigned int address, unsigned int data);

/* Adapter state */
sega_channel_t sc_adapter;

void sega_channel_init(void)
{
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
}

void sega_channel_reset(void)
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
