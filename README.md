# PS4 Recomp Toolchain

The game-free half of porting statically recompiled Xbox 360 games (ReXGlue) to a jailbroken PS4.
Built in public CI so anyone can reproduce it.

First user: [WWE-AllStars-PS4-Recomp](https://github.com/Console-Modding-Arena/WWE-AllStars-PS4-Recomp).

## What lives here

- PS4 toolchain setup: OpenOrbis, libc++ for Orbis, Mesa RADV (Vulkan)
- The ReXGlue runtime's PS4 platform layer (memory, threads, video out, audio, input)
- A hello-world eboot used as a go/no-go test on real hardware
- CI that builds all of the above

Before a new port or a long debug session, read [docs/ps4-notes.md](docs/ps4-notes.md):
the traps already hit on the PS4, a checklist for the first run, and the debugging kit.

## What never lives here

No game files, no `default.xex`, no recompiled game code, no shaders converted from a game,
no saves. Code generation from a game runs only on the player's own machine. Pull requests that
add any of these are closed.

## Prior work this follows

- [skate3-ps4](https://github.com/OnlyMoisties/skate3-ps4): Skate 3, ReXGlue, OpenOrbis, Mesa RADV
- [gta4-ps4](https://github.com/plastikman/gta4-ps4): GTA IV, LibertyRecomp, OpenOrbis, Mesa RADV

See [CREDITS.md](CREDITS.md) for code taken from others and the projects this builds on.
