#ifndef TRT_BRIDGE_BINK_H
#define TRT_BRIDGE_BINK_H

#ifdef __cplusplus
extern "C" {
#endif

int trt_bridge_register_bink(void);

// What one Bink handle really holds: the parsed container header, the selected
// audio track and its volume, the IO/presentation flags and the async state.
// Host-side only (no guest export); the gate test uses it to prove the bridge
// stores what the title set.
struct trt_bink_snapshot {
  unsigned width;
  unsigned height;
  unsigned frames;
  unsigned frame_num;
  unsigned frame_rate;
  unsigned frame_rate_div;
  unsigned bink_type;  // 1 = Bink 1 (.bik), 2 = Bink 2 (.bk2)
  unsigned num_tracks;
  int paused;
  int track;
  int volume;
  unsigned io_size;
  int background_io;
  int registered_buffers;
  int has_frame_buffers;
  int sound_on;
  int video_on;
  int async_frame_pending;
  int async_threads;
  int has_file;
  unsigned long long file_size;
};

int trt_bink_snapshot_state(void* bnk, struct trt_bink_snapshot* out);

#ifdef __cplusplus
}
#endif

#endif
