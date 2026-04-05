# Sega Channel Adapter Fork

![Custom Menus on Sega Channel - Movie Theater Theme](custommenus.png)

This fork adds **Sega Channel adapter emulation** to Genesis Plus GX, enabling the original Sega Channel menu ROMs to browse, download, and play games from a modern backend server.

## What This Fork Adds

**Sega Channel Adapter Mapper** (`core/cart_hw/sega_channel.c`)
- Full emulation of the SC adapter's bank switching registers ($A130F0-$A130FA)
- Data transfer port ($A13040) and status register ($A13042)
- SRAM overlay mode at $200000
- Non-blocking serial port patches for adapter communication
- Adapter state block initialization at $FF8400
- Auto-detection via "Sega Channel" in ROM header

**Network Game Loading** (`core/cart_hw/sc_net.c`)
- TCP client connecting to the [Sega Channel backend server](https://github.com/sp00nznet/sega-channel)
- On-demand ROM fetching: games download from the server when selected
- Cross-platform: Winsock on Windows, BSD sockets on Unix
- Configurable via `SC_SERVER_HOST` / `SC_SERVER_PORT` env vars

**Menu-Driven Game Selection**
- Navigate the authentic Sega Channel menu UI
- Select any game -> fetched from server -> boots and plays
- Backspace to return to the SC menu
- F3/F4 to cycle game IDs, F5 for direct boot

**ROM Patching Support**
- Works with patched SC ROMs that have custom game titles and categories
- The companion [rom_patcher.py](https://github.com/sp00nznet/sega-channel/blob/master/tools/rom_patcher.py) tool creates custom menus from any SC ROM

## Why

Sega Channel (1994-1998) was the world's first video game streaming service. A special cartridge-slot adapter connected to your cable TV line and downloaded Genesis games directly to its 4MB DRAM. 50 games rotated monthly. It was way ahead of its time.

This fork brings that experience back -- the real menu ROMs running on an accurate emulator, connected to a server that streams games from your own collection. The Thanksgiving 1995 menu with its autumn leaves. The category screens. The "Now Playing" banner. All of it, working again.

See the [main project repo](https://github.com/sp00nznet/sega-channel) for the full server, tools, and hardware documentation.

----

*Original Genesis Plus GX README follows:*

----

Genesis Plus GX is an open-source Sega 8/16 bit emulator focused on accuracy and portability. Initially ported and developped on Gamecube / Wii consoles through [libogc / devkitPPC](http://sourceforge.net/projects/devkitpro/), this emulator is now available on many other platforms through various frontends such as:

* [Retroarch (libretro)](http://www.libretro.com)

* [Bizhawk](http://tasvideos.org/Bizhawk.html)

* [OpenEmu](http://openemu.org/)

----

The source code, initially based on Genesis Plus 1.2a by [Charles MacDonald](http://www.techno-junk.org/ ) has been heavily modified & enhanced, with respect to original goals and design, in order to improve emulation accuracy as well as adding support for new peripherals, cartridge or console hardware and many other exciting [features](https://github.com/ekeeke/Genesis-Plus-GX/blob/master/wiki/Features.md).

The result is that Genesis Plus GX is now more a continuation of the original project than a simple port, providing very accurate emulation and [100% compatibility](https://github.com/ekeeke/Genesis-Plus-GX/blob/master/wiki/Compatibility.md) with Genesis / Mega Drive, Sega/Mega CD, Master System, Game Gear & SG-1000 released software (including all unlicensed or pirate known dumps), also emulating backwards compatibility modes when available. All the people who contributed (directly or indirectly) to this project are listed on the [Credits](https://github.com/ekeeke/Genesis-Plus-GX/blob/master/wiki/Credits.md) page.

----

Multi-platform sourcecode (core), which is made available for use under a specific non-commercial [license](https://github.com/ekeeke/Genesis-Plus-GX/blob/master/LICENSE.txt), is maintained on [Bitbucket](https://bitbucket.org/eke/genesis-plus-gx/src/) / [Github](https://github.com/ekeeke/Genesis-Plus-GX) so that other Genesis Plus ports can benefit of it, as I really wish this emulator becomes a reference for _portable_ and _accurate_ Sega 8/16-bit emulation. If you ported this emulator to other platforms or need help porting it, feel free to contact me.

----

Latest official Gamecube / Wii standalone port (screenshots below) is available [here](https://github.com/ekeeke/Genesis-Plus-GX/tree/master/builds). Be sure to check the included [user manual](https://github.com/ekeeke/Genesis-Plus-GX/blob/master/gx/docs/README.pdf) first. A [startup guide](https://github.com/ekeeke/Genesis-Plus-GX/blob/master/wiki/Getting%20Started.md) and a [FAQ](https://github.com/ekeeke/Genesis-Plus-GX/blob/master/wiki/Frequently%20Asked%20Questions.md) are also available.

![MainMenu.png](https://bitbucket.org/repo/7AjE6M/images/3565283297-MainMenu.png)
![menu_load.png](https://bitbucket.org/repo/7AjE6M/images/164055790-menu_load.png)

![RomBrowser.png](https://bitbucket.org/repo/7AjE6M/images/1972035547-RomBrowser.png)
![CtrlMenu.png](https://bitbucket.org/repo/7AjE6M/images/2283464354-CtrlMenu.png)

----

You can also test latest compiled builds for Gamecube / Wii and Retroarch (Windows 32-bit version only) by downloading them from [here](https://github.com/ekeeke/Genesis-Plus-GX/tree/master/builds).

----

[![btn_donate_LG.gif](https://www.paypalobjects.com/en_US/i/btn/btn_donate_LG.gif)](https://www.paypal.com/cgi-bin/webscr?cmd=_s-xclick&hosted_button_id=2966212) If you like this project and want to show your appreciation, Paypal donations are always welcomed.
