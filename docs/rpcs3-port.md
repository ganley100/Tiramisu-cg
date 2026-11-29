# RPCS3 (PS3) core — port roadmap

Goal: PS3 games launch from Tiramisu's shelf on Xbox Dev Mode through a
built-in RPCS3 core, next to native PC games. This page records what the
shelf already does, what the RPCS3 source needs, and the order of work.

## Done (shelf side)

- **Detection** (`src/host/platforms.h`, `game_library.cpp`): a folder with
  `PS3_GAME\USRDIR\EBOOT.BIN` + `PS3_GAME\PARAM.SFO` (disc dump) or
  `USRDIR\EBOOT.BIN` + `PARAM.SFO` (HDD/PSN install) is a PS3 game. Its title
  and `TITLE_ID` come from `PARAM.SFO`. Gate: `tests/test_platforms.cpp`.
- **Art**: posters and heroes from SteamGridDB, matched by title within the
  PS3 era (2006–2017). Needs `steamgriddb_api_key` in Settings. Gate:
  `tests/test_steamgriddb.cpp`.
- **Library**: ALL GAMES / PC / PS3 / USB collections (LT / RT), a PS3 badge,
  and a "Core: RPCS3" slot in the action bar.
- **Launch routing** (`src/host/emulator_cores.h`, `main.cpp`): a non-PC game
  never reaches the PE loader. Today Play on a PS3 game says the core is not
  built in yet (toast, log, dashboard launch result).

## What the RPCS3 source looks like (surveyed at upstream HEAD)

| Area | Finding | Consequence for Xbox |
|---|---|---|
| Licence | GPL-2.0 | Shipping the core makes the combined Tiramisu binary GPL-2.0 (MIT code can be included in a GPL work). Source for every release must be published. |
| Size | ~720 .cpp files; ~355k lines under `rpcs3/Emu` | Large but plain C++20; builds with clang-cl. |
| Front-end | Qt only in `rpcs3qt/` and `main_application`/`headless_application`; **0 Qt includes** in `Emu`, `Loader`, `Crypto`, `Utilities` | Tiramisu replaces the front-end: its own `EmuCallbacks`, no Qt. |
| Guest memory | `util/vm_native.cpp` reserves 8 GiB of address space at `0x2_0000_0000` with `VirtualAlloc2` placeholders + `MapViewOfFile3` | UWP has `VirtualAlloc2FromApp`, `MapViewOfFile3FromApp`, `CreateFileMappingFromApp` (Win10 1803+). Address space only; commit stays inside the 5 GB Game-mode budget. |
| JIT | `Utilities/JITASM.cpp` (asmjit, 1 GiB region) and `JITLLVM.cpp` allocate **RWX** (`protection::wx`) | UWP forbids RWX (see GAP-MAP W3). Needs write-then-flip (RW → RX via `VirtualProtectFromApp`) or a dual RW/RX view of one section. Tiramisu's Mono path already proves RW→RX works on console. |
| PPU/SPU | Interpreters, asmjit SPU recompiler, LLVM PPU/SPU recompilers | Bring-up on interpreters (slow, no LLVM); speed needs LLVM built for UWP (static, clang-cl). |
| Graphics | RSX backends: **Vulkan, OpenGL, Null**. No Direct3D | Xbox UWP has only D3D11/D3D12. Candidate: Mesa **Dozen** (Vulkan on D3D12, MIT) under the Vulkan backend; fallback: Tiramisu's own Vulkan→D3D11 ICD (too small for RSX today). OpenGL is a dead end (needs desktop GL 4.3+). |
| Audio | `Emu/Audio/XAudio2` backend exists | Works on Xbox as-is. |
| Input | `Input/xinput_pad_handler` exists | Works on Xbox as-is. |
| Firmware | Needs the user's `PS3UPDAT.PUP` installed (`dev_flash`) | Never bundled. Dashboard upload + install step. |

## Phases

1. **Core builds** — RPCS3 `Emu`/`Loader`/`Crypto`/`Utilities` + asmjit +
   needed 3rdparty (zlib, zstd, pugixml, yaml-cpp, wolfssl, SoundTouch,
   FAudio/XAudio2) compiled with the uwp-crossbuild wrapper into a static
   library. Qt, Discord, gamemode, OpenXR, camera, MIDI, UPnP left out.
2. **Boots headless** — Tiramisu `EmuCallbacks`, `*FromApp` memory, W^X JIT
   flip, Null renderer, PPU/SPU interpreters. Milestone: firmware installs
   from the dashboard and a homebrew ELF runs, with output in `tiramisu.log`.
3. **Draws** — Vulkan backend on Mesa Dozen (D3D12) in the CoreWindow
   swapchain. Milestone: a 2D/lightweight title renders a frame on the TV.
4. **Plays** — XInput pad, XAudio2 audio, saves under the games drive,
   per-game RPCS3 config from the shelf. Target titles: Ridge Racer 7,
   NBA Jam (lightweight, good first tests).
5. **Fast** — LLVM PPU/SPU recompilers built for UWP, persistent caches on
   `D:\DevelopmentFiles`.

## Constraints to keep in mind

- **Memory**: Dev Mode Game packages get ~5 GB. RPCS3 commonly needs 2–4 GB
  plus caches; heavier titles will not fit.
- **CPU**: Series X|S Zen 2 has AVX2; One/One S/One X (Jaguar) is far too slow
  for PS3 emulation — the core should be Series-only.
- **Legal**: users supply their own firmware and game dumps; nothing from
  Sony is shipped or downloaded by Tiramisu.
