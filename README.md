# Rogue Trip: Vacation 2012, PC port

A native Windows build of the PlayStation game (USA, SLUS-00643), made from its
[decompilation](https://github.com/fmil95/roguetrip-decomp). The game's own C++
is compiled for x86 and linked to a new implementation of the PlayStation
libraries. There is no PS1 CPU, GPU, GTE or memory map underneath.

You need your own disc image (`.cue` with its `.bin`): put it in the `disk` folder next
to the launcher, with any names. Nothing from the game is
included here.

## Building

Visual Studio 2022 (C++ desktop workload), CMake and Python 3. The decompilation
is a submodule in `decomp/`, on its `pc-port` branch, which has the port's changes.

    git clone https://github.com/fmil95/roguetrip-pc
    cd roguetrip-pc
    git submodule update --init
    cmake -S . -B build -A Win32
    cmake --build build --config Release

This gives `launcher.exe`, `roguetrip.exe` and `psx.dll` in `build/bin/Release`.
Move your disc image to the empty `disk` folder there and start the launcher: it sets
the video options and starts the game. If there is no image in `disk`, it lets you
choose one elsewhere (`disc=` in `roguetrip.ini`, a file or a folder). It is a 32-bit program because the game keeps pointers in
32-bit fields.

There are two builds:

| | |
| --- | --- |
| `--config Release` | optimized (`/O2`): the one to play |
| `--config Debug` | not optimized at all (`/Od`, what `-O0` is elsewhere), in `build/bin/Debug`: for stepping through the code |

Only Debug comes with `.pdb` and `.map` files, so only its crash reports in
`roguetrip.log` have the names of the functions. The first line of the log says
which build ran. Both need the same C runtime.

## Widescreen

**Hor+** in the launcher's Display list is a borderless window over the whole
screen in which the levels show more at the sides, at the same height, instead
of being stretched or having bars. It follows the shape of the screen (16:9,
16:10, 21:9...) and works with both renderers and with split screen. The menus
and movies were drawn for 4:3 and are stretched to the screen.

Fullscreen keeps the game's own 4:3 shape, with bars at the sides. Windowed and
Borderless stretch it to the window.

## Controls

**Keyboard and Mouse** and **Joystick** in the launcher set what every key, mouse
button and controller button does, for each of the two players: click a box and press
the new one. Joystick also has which controller is whose; it takes XInput (Xbox)
controllers, which are DualShocks to the game, with vibration. A stick's direction
that is given an action does only that.

At first player 1 has the keyboard, and each player a controller. The keyboard:

| PlayStation | Keys |
| --- | --- |
| D-pad | arrows or WASD |
| Cross | K, right Ctrl, and Space in the menus |
| Square | J, and left Shift in the menus |
| Circle | L, left Ctrl |
| Triangle | I, Backspace, Esc |
| L1 / R1 | Q / E |
| L2 / R2 | Z / C, or the right / left mouse button |
| Start / Select | Enter / Tab |

And in a level:

| | |
| --- | --- |
| Left mouse button | machine gun |
| Right mouse button | special weapon |
| Mouse wheel | next or previous weapon, as E and Q |
| Mouse movement | steers the Prowler: up is up |
| Space | jump (L1 + R1) |
| Left Shift | turbo, without pressing the gas twice |
| Right Shift | energy shield, without its button combination |
| M | drops a mine behind the car, without its button combination; it takes as much energy |
| F | under a weapon upgrader: upgrades the chosen weapon, as the right button does |

While a Prowler flies, W, A, S and D do not steer it; the arrows and a controller do,
as on the PlayStation (up is down). **Invert Prowler controls**, in the Keyboard and
Mouse window, swaps up and down for the mouse and for the arrows; a controller stays
as it is. `mouse_speed=200` in `roguetrip.ini` turns it twice
as fast as the usual 100.

In the main menu, Esc twice closes the game.

With one controller and the keyboard, two can play: **Swap Players** in either window
gives the keyboard to player 2, or the controller. The mouse flies the Prowler for the
player who has mouse buttons. Esc is always Triangle too.

## Stable 3D

This setting of the launcher (with the hardware renderer) draws models without the
PS1's wobble and bent textures, and in full detail at any distance: the original
shows simpler models and ground far away, or leaves them out until they are near.
It also closes the cracks the original shows between pieces of the ground.

What is behind a wall or a hill is hidden by it, where the original could draw it on
top, and rooms can be seen into from the outside: the original only showed what is in
them from the moment you were in.

## FPS Limit

The game runs at 20 frames a second. With **60 FPS** it still does, so that nothing
in it changes, and two pictures are drawn between each two of its own, with the
camera, the level, the cars and the other models part of the way. It adds no delay.
Shots, smoke, the radar and the like still move 20 times a second, and so does
everything on a split screen.

It is smoothest with a resolution of 60 Hz (or 120), and with Stable 3D.

## Skip Intros

This setting of the launcher starts the game at the main menu (**Skip to Menu**),
or straight in a one-player Vacation at medium difficulty (**Skip to Game**).
Quitting that game leads to the main menu.

With Skip to Game, **Level** is the level it starts in, and the Vacation goes on
from there; **Auto Mercenary** is who you play as, also the bosses and the two
bonus vehicles. Big Daddy exists only in Nuke York, so he starts there.

**Enable Credits music** plays a song during the credits after the ending, which were
silent on the PlayStation. It is on the disc, as the last track, but the game never
played it.

**Show Upgraders in minimap** marks on the radar where cars are repaired (a red cross
on white) and where weapons are upgraded (a rocket). Those too far away
are at its edge, as the cars are.

**Add missing sprite to Cash pickup** corrects a mistake in the game's own data: one of the
16 pictures of the turning money could only be seen from one side, so from others
the money was gone for a moment at each turn.

**Animate Stinger pickup** makes the Stinger's three darts turn, as the other pickups
do. In the original they stand still.

**Show Cash needed for weapon upgrades** makes the message at the top of the screen
say "YOU NEED 1000 CASH" (or 2000, for the RLBs) when you try to upgrade a
weapon without the money for it. The original says nothing.

## Updates

**Update** in the launcher looks for a newer release on GitHub and, if you say so,
downloads it, replaces the program's files and starts the launcher again. It looks
only when you click it. `roguetrip.ini` and the memory cards stay as they are.

To make a release: change `PORT_VERSION` in `CMakeLists.txt` (the launcher shows it at
the bottom left), commit and push, and run

    python port/tools/package.py --publish

It builds both versions from scratch, packs each into a `.zip` in `build/package`, and
makes the GitHub release, with that version as its tag (`Beta 2` is `beta-2`, `Beta (hotfix 1)` is `beta-hotfix-1`) and
`port/tools/release.md` as its text. Without `--publish` it only makes the files.

The launcher takes the newest release, prereleases too, and any tag that is
not its own version is an update. Of its files, a Debug launcher installs the `.zip`
with `Debug` in its name, and a Release one the other.

## How it is made

| | |
| --- | --- |
| `decomp/` | the game. Changes for PC are behind `PLATFORM_PC`, or in macros that give the original text on the PS1 |
| `port/src/game/` | what joins the two: entry point, overlays, model file loading |
| `port/src/psx/` | `psx.dll`: the PlayStation libraries and the platform (window, renderers, audio, input) |
| `port/include/` | the libraries' headers |
| `port/tools/` | `gen_overlays.py` runs in the build; `check_layouts.py` checks that MSVC lays the game's structs out as the PS1's compiler did |

- **Overlays.** The PS1 loaded each level's code to one address. Here all 13 are
  linked in, with names of their own, and "loading" one puts its variables back
  to their first values and points the shared entry points at it.
- **Models.** The `.DMD` files contain pointers for the PS1 address they were
  loaded to. `model_file.cpp` walks the tree and relocates them.
- **60 FPS.** `tween.cpp` keeps where the camera and everything that moves were a
  step ago, walks the models again for each picture in between, and copies the rest
  of the step's picture, moved as the camera. `behind.c` draws each picture on a
  thread of its own while the game makes the next.
- **Null pointers.** The PS1 had readable memory at address 0, and the game
  reads through null pointers in places. Those found are guarded in the code;
  `nullread.c` lets any others through and logs each place once.

### What is still emulated

Two parts, each behind a small interface so that a native version can replace it
without touching the rest:

- **Sound chip**: `spu.h` is the interface, `spu.c` the emulation (sound RAM,
  ADPCM voices, envelopes, reverb). `libsnd.c`, the movies and the CD music only
  call `spu.h`. A native mixer implements the same functions.
- **Memory card**: `libmcrd.c` gives the game its files;
  only `card.c` knows that they live in a 128 KB card image
  (`memcards/card1.mcd`, the format emulators use). A native version replaces
  `card.c` with plain save files.

### Not there

The link cable (`libcomb`): the menu entry is there, but no other console is ever
found.

## Settings and debugging

`roguetrip.ini` is next to the program; the launcher writes it. Not in the launcher:

- `level=0` to `11`: start that level, whatever is chosen
- `pillarbox=0` or `1`: without or with the bars that keep 4:3, whatever the
  display; the launcher takes this line out again
- `horplus=1`: Hor+ with any `display=`, for the shape that `resolution=` has
- `dump=N`: save every Nth frame as a `.bmp`
- `trace=1`: log where each second's time went

`roguetrip.log` has what happened, with a stack trace after a crash. For tests,
the environment variable `ROGUETRIP_INPUT="600+10=START,900+10=2CROSS"` presses
buttons at given vertical blanks (`2` for the second player), and
`ROGUETRIP_WAV=file` records the sound. `ROGUETRIP_HWSHOT=900+10` saves the window's
picture at blank 900, and the 10 after it (Direct3D 11).

`cmake -S . -B build/asan -A Win32 -DGAME_ASAN=ON` builds the game with
AddressSanitizer, which finds the places that relied on what the PS1's linker put
after an array.
