// third_party/innoextract-uwp/inno_api.h - see inno_api.cpp
#ifndef TIRAMISU_INNO_API_H
#define TIRAMISU_INNO_API_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*inno_progress_fn)(void* ctx, unsigned long long done, unsigned long long total);
// 0 = unpacked; 1 = failed (err says why); 2 = unpacked with errors.
int inno_extract(const char* installer_utf8, const char* out_dir_utf8, inno_progress_fn progress,
                 void* ctx, char* err, size_t err_size, char* log, size_t log_size);
#ifdef __cplusplus
}
#endif
#endif
