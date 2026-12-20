/* dirent.h for the UWP build of unshield. The app gives unshield its own
   directory callbacks (disc images), so the default POSIX ones are stubs. */
#ifndef UNSHIELD_UWP_DIRENT_H
#define UNSHIELD_UWP_DIRENT_H
struct dirent { char d_name[260]; };
typedef struct unshield_uwp_dir DIR;
static __inline DIR* opendir(const char* n) { (void)n; return 0; }
static __inline int closedir(DIR* d) { (void)d; return 0; }
static __inline struct dirent* readdir(DIR* d) { (void)d; return 0; }
#endif
