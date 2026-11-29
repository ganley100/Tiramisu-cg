# Xbox 360 and original Xbox cores — roadmap

Goal: Xbox 360 and original Xbox discs launch from Tiramisu's shelf on Xbox
Dev Mode through built-in emulator cores, next to PC and PS3 games.

## Done (shelf side)

- **Detection** (`src/host/xbox_disc.h`, `game_library.cpp`):
  - Disc images (`.iso`) in XDVDFS, the file system of both consoles' discs:
    trimmed XISO images and full XGD1 / XGD2 / XGD3 dumps (game partition at
    0, 0x18300000, 0xFD90000 or 0x2080000). `default.xex` at the disc root
    means Xbox 360, `default.xbe` means original Xbox.
  - Extracted discs: a folder with `default.xex` or `default.xbe` at its top.
  - Original Xbox titles take their name and title id from the XBE
    certificate. Xbox 360 titles use the file/folder name for now.
  - Gate: `tests/test_xbox_disc.cpp`.
- **Art**: SteamGridDB posters and heroes, matched by title within the
  platform's era (Xbox 360: 2005–2016, original Xbox: 2001–2009).
- **Library**: X360 and XBOX collections and badges; "Core: Xenia" /
  "Core: xemu" in the action bar.
- **Launch routing** (`emulator_cores.h`): Play says the core is not built in
  yet instead of handing the disc to the PE loader.

Not detected yet: Xbox 360 Games-on-Demand / XBLA packages (STFS/GOD
containers), and `.xiso`/`.cso` style compressed images.

## Xbox 360 — Xenia

| Topic | Notes |
|---|---|
| Licence | BSD-3-Clause: can be compiled into Tiramisu without changing its MIT licence (attribution in THIRD_PARTY). |
| Graphics | Xenia has a native **Direct3D 12** backend — the API Xbox UWP apps get. No translation layer needed. |
| UWP precedent | GAP-MAP W3 cites an existing `xenia-canary-uwp` port for Dev Mode; its memory and W^X handling is the starting point. |
| Memory | Maps the 4 GB guest address space with file-mapping views at fixed addresses → `CreateFileMappingFromApp` / `MapViewOfFile3FromApp`. |
| CPU | x64 JIT for the PowerPC guest → W^X write-then-flip (Tiramisu's Mono path proves RW→RX works on console). |
| Hardware | Series X|S. Xbox One-family consoles are too slow. |

Phases: build Xenia's core libraries with the uwp-crossbuild wrapper → boot to
the D3D12 swapchain inside Tiramisu's CoreWindow → XInput / XAudio2 → per-game
config and caches on the games drive.

## Original Xbox — xemu (or Cxbx-Reloaded)

| Topic | xemu | Cxbx-Reloaded |
|---|---|---|
| Licence | GPL-2.0 (combined binary becomes GPL) | GPL-2.0 |
| Approach | Full system emulation (QEMU) | High-level emulation; runs the Xbox's x86 code directly |
| Graphics | OpenGL / Vulkan — no Direct3D, so it needs a translation layer on Xbox | Direct3D-based on Windows — closer to what Xbox apps have |
| Needs from the user | MCPX boot ROM, flash BIOS, HDD image dumped from their own console | No BIOS, but less compatible |
| Risk | Same graphics problem as RPCS3 | Xbox titles expect memory at very low fixed addresses, which a UWP app may not be allowed to map |

Recommended order: Xbox 360 (Xenia) first — permissive licence, D3D12
already, a UWP port to learn from — then the original Xbox.

## Legal

Users supply their own disc dumps, and for xemu their own console's boot ROM,
BIOS and HDD image. Nothing from Microsoft is shipped or downloaded by
Tiramisu.
