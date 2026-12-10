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
/* the calling thread's guest TCB (runtime_thread_guest_tcb): the updater checks it runs on a game thread */
using GuestTcb = uint64_t *(*)();
void set_guest_tcb(GuestTcb tcb);
}  // namespace u3fix
#endif
#endif
