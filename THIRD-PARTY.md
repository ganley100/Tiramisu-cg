# Third-party components

Vendored, with licenses preserved in their directories:

| Component | Where | License | Why |
|---|---|---|---|
| RPCS3 (via the `rpcs3-xbox` Xbox Dev Mode port) | built as a packaged DLL (`librpcs3core.dll`, in progress) | GPL-2.0 | PlayStation 3 emulator core; see docs/rpcs3-port.md |
| Xenia Canary (Xbox Dev Mode port used by Game Vault) | built by `tools/build-xenia.sh` (in progress) | BSD-3-Clause | Xbox 360 emulator core; see docs/xbox-cores.md |
| miniz | `src/host/vendor/` | MIT | PNG inflate, zip (phone transfer) |
| Zstandard | `third_party/zstd.h`, `third_party/zstddeclib.c` | BSD-3-Clause | Decoder-only Zstd 1.5.6 for Steam `VSZa` depot chunks |
| stb_image | `src/host/vendor/stb_image.h` | public domain / MIT | image-format fallback loader |
| mojoshader | `third_party/mojoshader` | zlib | GLSL → HLSL translation |
| d3d8to9 | `third_party/d3d8to9` | MIT | D3D8 semantics reference for the d3d8 bridge |
| gl4es | `third_party/gl4es` | MIT | OpenGL surface semantics reference |
| FNA | `third_party/fna-src`, built as `Microsoft.Xna.Framework` 4.0.0.0 in `third_party/fna/out` | MS-PL | XNA 4.0 reimplementation; Celeste's XNA stack under Mono (Path B) |
| FNA3D | `third_party/fna3d-src`, built in `third_party/fna3d/out` | zlib | FNA's 3D renderer (OpenGL offline; D3D11 adaptation is a later step) |
| FAudio | `third_party/faudio-src`, built in `third_party/faudio/out` (Linux, SDL2) and compiled into the UWP host (`third_party/faudio/uwp/`, XAudio2) | zlib | FNA's XAudio2 reimplementation (audio-device dependency; FNA audio backend on the console) |
| Mono 6.8.0.105 | `third_party/mono` (Ubuntu noble `.deb`s, extracted, never installed); `third_party/mono-uwp` (stock 6.8.0.105 source built as a static UWP lib, incl. a TEB fallback typedef from the Unity mono fork) | MIT | Embedding headers + SGen runtime for `src/trt/mono_host.cpp` (shared lib on Linux, static lib on UWP) |
| stb_vorbis | `src/trt/vendor_stb_vorbis.c` | public domain | Ogg Vorbis decoder (v1.24) for FSB5 sample playback in the FMOD Studio bridge |
| dr_mp3 | `src/trt/vendor_dr_mp3.h`, `vendor_dr_mp3.c` | public domain / MIT-0 | MP3 decoder (v0.7.5) for FMOD payloads; closes the last common legacy-FMOD container class |

Everything else in this repository is original code, MIT licensed — see
`LICENSE`. D3D9/D3D8/DDraw bridges follow the published semantics of
D3D9On12 and cnc-ddraw (both MIT) without shipping their code.

No game files, game assets, SDK binaries, or credentials are committed.

## How the app is licensed

Chris Game Library includes RPCS3, which is GPL-2.0, so the app as a whole
is distributed under **GPL-2.0** (`LICENSE`). The code this repository
started from was published under the MIT licence; that notice is kept in
`LICENSE-MIT.txt` and still applies to that code.

Licence decisions taken for GPL-2.0 compatibility:

- **FSB5 Vorbis setup packets** (TriMO-FSB5, Apache-2.0) are no longer
  shipped; Apache-2.0 is not compatible with GPL-2.0. The FMOD bridge reads
  them at runtime from `LocalState\fmod\vorbis_setup_<CRC32>.bin` if the
  user provides them (`trt_fmod_set_vorbis_setup_dir`).
- **FNA** (MS-PL) is kept. It is not compiled into the executable: it ships
  as separate .NET assemblies (`fna/Microsoft.Xna.Framework*.dll`) loaded by
  Mono at runtime. MS-PL is listed by the FSF as GPL-incompatible; keeping
  FNA as a separately loaded component was a deliberate choice by the
  project owner, not a legal opinion.
