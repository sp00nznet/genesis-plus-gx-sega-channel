# Genesis Plus GX with the Sega Channel adapter

This is a fork of [Genesis Plus GX](https://github.com/ekeeke/Genesis-Plus-GX),
the Sega emulator by Eke-Eke, based on Genesis Plus by Charles MacDonald. All the
emulation is their work. The fork adds one thing: original Sega Channel menu ROMs
run, and the game you pick in the menu starts from your own collection.

![Browsing a Sega Channel menu, starting a game and returning to the menu](sega_channel.gif)

It needs the server from
[Sega Channel Revival](https://github.com/sp00nznet/sega-channel).
**[The steps are in that repository's README](https://github.com/sp00nznet/sega-channel#getting-started)**:
build, start the server, play. No ROMs are included.

## What is different from Genesis Plus GX

- `core/cart_hw/sega_channel.c`: the adapter's bank registers, its SRAM and the
  state the menu reads at startup, and the code that sees which game is picked. A
  ROM with "Sega Channel" in its header gets it. `core/cart_hw/md_cart.c` has the
  hooks.
- `sdl/sc_net.c`: asks the server for a game over TCP. `SC_SERVER_HOST` and
  `SC_SERVER_PORT` set its address (default `127.0.0.1` and `7654`).
- `sdl/sdl2/main.c`: starts the game, keeps its saves in `sc_<checksum>.srm`, and
  returns to the menu with Backspace. It also fixes the keypad keys of the
  10-key Smash Controller, which read past the end of SDL2's key table.
  The sound buffer no longer overflows when the emulator runs ahead of the sound.
- `sdl/Makefile.sdl2`: the new files, and a flag that current GCC needs on Linux.

Only the SDL2 version plays Sega Channel games.

## Building

Windows, in an [MSYS2](https://www.msys2.org/) UCRT64 window:

```bash
pacman -S --needed git make mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-SDL2 mingw-w64-ucrt-x86_64-zlib
cd sdl
make -f Makefile.sdl2
./gen_sdl2 sega_channel.bin
```

On Debian or Ubuntu, install `build-essential libsdl2-dev zlib1g-dev` and run
the same last three commands.

Arrow keys move, F is START and selects, A, S and D are A, B and C, Esc quits.
There is no gamepad support in the SDL2 version yet.

## License

Genesis Plus GX has a [license that doesn't allow commercial use](LICENSE.txt),
and this fork stays under it, additions included. You may not sell it or use it
in something you sell, and builds you pass on must come with the source.

----

*The README of Genesis Plus GX follows.*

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
