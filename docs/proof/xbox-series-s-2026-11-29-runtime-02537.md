# Tiramisu runtime validation

The tests cover the shared runtime changes originally validated in isolated
snapshots. The runtime sources and this evidence were integrated into the
Mineplex Tiramisu checkout while preserving its remote asset-streaming edits.
Release validation remains open.

## Xbox Series S

The installed `0.2.5.36` private candidate used the `Xan.Tiramisu` identity.
It detected Xbox Series S with no LocalState console profile override.

| Normal Play probe | Observed result |
| --- | --- |
| PE64 directory | Opened the mounted directory, returned the two matching filenames, and reported exhaustion. |
| PE32 directory | Returned the same results through the 32-bit ABI. |
| D3D9 | The synthetic guest returned all 14 API test flags. |
| OpenGL | The synthetic guest returned all eight API test flags. |
| Asset read | The PE64 probe checked bytes on each side of the archive boundary and received its ReadFileEx completion callback. |
| Save creation on 0.2.5.36 | The isolated probe stopped inside CREATE_NEW before any write. |
| Save persistence on 0.2.5.37 | The signed, isolated validation package wrote four bytes on its first Play launch and read the same bytes on its second. Both runs returned zero. |
| Physical input | GameInput initialized and detected a keyboard-class device. A physical keyboard, mouse and controller switching pass remains open. |

The temporary validation package was removed and the normal 0.2.5.36
dashboard restored. The standard-identity 0.2.5.37 package compiled, signed,
and passed its packaging checks. Its SHA-256 is
`69cc509522facb610ddf7489f555a18d0284a579a0a16c1b51cdbdd91d24b59e`.

The graphics results measure API behavior in authored programs. Game menu,
gameplay, rendering correctness, and frame rate each require separate evidence.

## Focused offline regression checks

- NT directory enumeration returns filenames, byte counts and exhaustion
  status. PE32 offers the eight-byte IO_STATUS_BLOCK and preserves adjacent
  guest memory.
- Three instruction regressions failed on the original x86 implementation and
  passed after correcting stack-pointer operation ordering and register moves.
- Console model parsing passed 84 checks after resolving three failures.
- The generic PAK test failed on the original analyzer and passed after the
  Unreal detection correction. The Unreal directory layout still classifies.
- ACM passed 45 checks. Microsoft ADPCM and Wwise IMA WAV tests checked actual
  PCM data. The original decoder failed the new assertions.
- The offline D3D9, OpenGL, D3D12 descriptor, root signature and triangle
  fixtures passed.

The full offline gate reached the PE32 ABI conformance check. It found 64
middleware entries beyond the checked-in gap baseline, spread across Bink,
Miles and Wwise aliases. The unmodified build had the same 64 gaps. The NT
filesystem, asynchronous I/O and mapped-file suites passed after the final
file-creation change.

## Release gates still open

Real PE32 runtime DLL loading, COM and callback lifetimes, game save and reload,
GoldSrc and Source gameplay, D3D12 gameplay and physical input switching require
additional validation. Media Foundation still needs a real source reader path,
and Celeste's FSB5 Vorbis output needs a hardware pass. Xbox One family and
Series X profiles still need their own consoles for detection and gameplay
checks.

The synthetic save probe verified the host atomic-create path. A real game
save/load pass remains open.
