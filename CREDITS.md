# Credits

Code from other people in this repository, and what it builds on.

## Code taken from others

| Where | From | People |
| --- | --- | --- |
| `toolchain/libcxx-ps4.cmake`: the libc++/libc++abi configuration (static, libc++abi merged in, musl, pthreads, no compiler-rt, the feature switches) | [skate3-ps4](https://github.com/OnlyMoisties/skate3-ps4) `toolchain/libcxx-ps4.cmake` | XeMoisties (OnlyMoisties) |
| `rexglue/patches/0003`: `keystroke_synth.h/.cpp`, keystroke code moved out of ReXGlue's SDL and XInput drivers (headers kept) | [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk), from [Xenia](https://github.com/xenia-project/xenia) | Tom Clay, Ben Vanik |

## Built on

| Project | People | Used for | License |
| --- | --- | --- | --- |
| [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) | Tom Clay and contributors | The recompiler and runtime; `rexglue/patches/` is a series on v0.10.0. | GPL-3.0 |
| [Xenia](https://github.com/xenia-project/xenia) | Ben Vanik and contributors | ReXGlue's runtime grew from Xenia; file headers keep their copyright. | BSD-3-Clause |
| [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) | OpenOrbis contributors | PS4 SDK headers, libc, linker setup, PkgTool. In the toolchain bundle. | GPL-3.0 |
| [orbis-ports](https://github.com/orbis-ports) (porting kit, orbis-compat, mesa-ps4) | orbis-ports contributors | Package build, compat headers, the Mesa RADV Vulkan driver for the PS4. In the toolchain bundle. | MIT; Mesa's licenses |
| [LLVM](https://llvm.org) | LLVM contributors | clang 22, libc++ and libc++abi. | Apache-2.0 with LLVM exception |
| [skate3-ps4](https://github.com/OnlyMoisties/skate3-ps4) | XeMoisties (OnlyMoisties) | Proved this stack on the PS4. Our PS4 input, audio and headless presenter follow its layout (same class names; bodies are ours). | none stated |
| [gta4-ps4](https://github.com/plastikman/gta4-ps4) | plastikman | Prior art (Mesa RADV, OpenOrbis). No code taken. | |
