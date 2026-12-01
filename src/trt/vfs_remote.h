// tiramisu/src/trt/vfs_remote.h
// Read-only LAN HTTP/1.1 Range Virtual File Streamer for Z: game assets.
//
// When a game directory contains a one-line `tiramisu_remote.txt` pointing to
// an HTTP Range asset server (e.g. `http://10.0.0.97:9130`), Tiramisu fetches
// `/__index__` once at launch and transparently serves any read-only Z:\ files
// absent from local storage over persistent HTTP/1.1 Keep-Alive connections
// backed by a 16 MiB LRU block cache. This enables multi-gigabyte PC titles
// (e.g. 13+ GB Sekiro archives) to run on storage-constrained Xbox Dev Mode
// consoles with zero local archive duplication.
#pragma once
#include "trt.h"

#ifdef __cplusplus
extern "C" {
#endif

struct trt_remote_file;

// Initialize or clear remote Z: streaming for `game_dir`.
// Reads `<game_dir>/tiramisu_remote.txt` if present; no-op (clears state) if absent.
void trt_vfs_remote_init(const char* game_dir);

// Clear any active remote Z: index and close pooled sockets.
void trt_vfs_remote_clear(void);

// Returns 1 if a remote asset server index is currently active, 0 otherwise.
int trt_vfs_remote_active(void);

// Stat a guest path against the remote Z: index.
// Returns 1 if found (populating size_out and is_dir_out), 0 otherwise.
int trt_vfs_remote_stat_utf16(const u16* guest_path, u64* size_out, int* is_dir_out);

// Open a read-only handle to a remote Z: file. Returns nullptr if not found or directory.
struct trt_remote_file* trt_vfs_remote_open_utf16(const u16* guest_path);

// Close a handle returned by trt_vfs_remote_open_utf16.
void trt_vfs_remote_close(struct trt_remote_file* f);

// File size in bytes (64-bit).
u64 trt_vfs_remote_size(const struct trt_remote_file* f);

// Seek (whence: 0=SEEK_SET, 1=SEEK_CUR, 2=SEEK_END). Returns new offset or -1 on error.
i64 trt_vfs_remote_seek(struct trt_remote_file* f, i64 dist, int whence);

// Current sequential file pointer.
u64 trt_vfs_remote_tell(const struct trt_remote_file* f);

// Positional read (thread-safe, does not modify sequential position).
// Returns 1 on success (including clean EOF with *got_out == 0), 0 on I/O error.
int trt_vfs_remote_pread(struct trt_remote_file* f, u64 offset, void* dst,
                         size_t bytes, size_t* got_out);

// Sequential read from current position; advances position by *got_out.
int trt_vfs_remote_read(struct trt_remote_file* f, void* dst, size_t bytes,
                        size_t* got_out);

#ifdef __cplusplus
}
#endif
