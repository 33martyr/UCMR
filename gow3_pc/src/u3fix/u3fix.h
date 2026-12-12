/* u3fix: Uncharted 3 fixes in C++, built into the runtime (Windows build: gpu/CMakeLists.txt compiles every .cpp file in src/u3fix).
 * The C runtime calls u3fix_install once, after the image is linked and before the game runs. Every fix finds its place
 * by bytes and does nothing in an image that is not the Uncharted 3 1.02 build it was written for. */
#ifndef U3FIX_H
#define U3FIX_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* image: the guest image base; size: its size. Returns the number of fixes applied. */
int u3fix_install(unsigned char *image, uint64_t size);

#ifdef __cplusplus
}

#include <string>
namespace level_sync {
struct RegistryChange;
}
namespace u3fix {
/* the level sync's updater of the game's level table (runtime_level_sync.h, RegistryUpdater; level_defs.cpp) once
 * u3fix_install found its bytes, else null */
using LevelTableUpdater = bool (*)(int game, const level_sync::RegistryChange &change, std::string &why);
LevelTableUpdater level_table_updater();
/* why level_table_updater() is null (the level sync's log line names it); "" when there is one */
const char *level_table_unavailable();
/* the size of a guest file as the game's own stat sees it (overlays included), -1 when there is none
 * (runtime_file_size): the script module loader's reservation follows it (module_size.cpp) */
using GuestFileSize = int64_t (*)(const char *guest_path);
void set_guest_file_size(GuestFileSize size);
/* true once u3fix_install placed the script module loader's reservation hook (module_size.cpp): a module file the level
 * sync makes bigger is then loaded whole; without it such a change needs a restart */
bool module_sizes_follow_files();
/* the calling thread's guest TCB (runtime_thread_guest_tcb): the updater checks it runs on a game thread */
using GuestTcb = uint64_t *(*)();
void set_guest_tcb(GuestTcb tcb);
/* splitscreen (split_view.cpp): called when the game queues a frame's render job, with the frame's number and the
 * screen (0 or 1) it shows or -1 for one full view (gow3gpu_split_view: the presenter puts each screen's frames in
 * its part of the window) */
void set_split_view_sink(void (*sink)(long long frame, int screen));
/* splitscreen (split_emblem.cpp): called when a screen's player's emblem changes, with its picture (edge x edge
 * pixels of red, green, blue, alpha, the colours multiplied by alpha, top row first) or edge 0 when the screen shows
 * none (gow3gpu_split_emblem: the presenter shows it in the screen's free corner) */
void set_split_emblem_sink(void (*sink)(int screen, int edge, const unsigned char *rgba));
}  // namespace u3fix
#endif
#endif
