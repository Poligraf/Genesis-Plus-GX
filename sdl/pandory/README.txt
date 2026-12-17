GENESIS PLUS GX for Pandory DX
==============================
Sega Mega Drive / Genesis, Master System, Game Gear, SG-1000 and Sega CD emulator.
Upstream: https://github.com/ekeeke/Genesis-Plus-GX  (this port is based on commit 2499cd3, 11 Nov 2026)

WHAT YOU MUST ADD
  Your games, in ONE of these folders (the first one that exists is used):
     <card>/roms_md/                     (the default; can have sub-folders)
     <card>/roms_pandory/genesis/        (older choice, used only if roms_md does not exist)
     <card>/pandory/genesis/roms/        (used only if neither of the above exists)
  Formats: .md .bin .gen .smd .mdx .sms .gg .sg .sc .zip (one game per zip) and, for Sega CD, .cue .chd .iso
  Sega CD also needs its BIOS files in <card>/pandory/genesis/ with exactly these names:
     bios_CD_U.bin (USA)   bios_CD_E.bin (Europe)   bios_CD_J.bin (Japan)
  Optional: bios_MD.bin (Mega Drive boot ROM), bios_U.sms / bios_E.sms / bios_J.sms, bios.gg.

START
  Start "genesis" from the front end. A game list opens: Up/Down to move, A to open or start, B for the folder
  above. No keyboard needed.

CONTROLS (cabinet)
  Directions ............ D-pad
  Buttons 1-6 ........... cabinet keys A B C D E F = the pad's A B C X Y Z
                          (player 2: K L M N O P, the same order)
  Start 1 / Start 2 ..... Start of that player
  Select (I / 9) ........ Mode
  Master System / Game Gear: Button 1 or 2 = pad button 1, Button 3 = pad button 2
  Start 1 + Start 2 ..... the menu (press again to close it)
  Select 1 + Select 2 ... the same menu (I + 9 together)
  In the menu / game list: directions move, A (K) chooses, B (L) goes back, Left/Right change a value.
  A USB keyboard also works: Esc or F1 = menu, Enter = choose, Backspace = back.

THE MENU
  Resume, Load game..., Save state (slots 1-4), Load state, Reset, Volume, Quit.
  Volume: the game's own volume starts at 10% because the system mixer starts at its maximum; change it here
  (it is remembered). Quit returns to the front end.

FILES IT CREATES (delete to reset)
  saves/<game>.srm   battery save of that game (also written every ~10 s while playing, and when you open the menu)
  saves/<game>.gp1-4 save states
  saves/scd.brm, cart.brm   Sega CD backup memory
  settings.cfg       the volume
  genesis.log        only with a "debug" file (below)

SWITCHES (empty files in <card>/pandory/genesis/)
  debug      write genesis.log: start-up lines, keys pressed, and a timing line every 2 seconds
  noskip     never leave a picture undrawn when a game runs late (default: a late frame skips the NEXT picture, never two
             in a row; the game itself and the sound always run every frame)
  nothread   draw the picture on the emulation's own thread (default: a separate thread, so a second core does it)

NOT SUPPORTED ON THE CABINET: light-gun, mouse and paddle games (no such device); they start but cannot be controlled.

LICENCE: Genesis Plus GX licence (LICENSE.txt: not for commercial use; modified versions must come with their source).
The source of this build is the upstream commit above plus the genesis-plus-gx-pandory.patch that comes with it.
Third-party licences are in licenses/. Built with Linaro GCC 6.3.1 against SDL 2.0.7 (the device's own).
