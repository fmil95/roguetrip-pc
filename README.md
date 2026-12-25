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
