/* host_linux.h - the runtime's Linux platform functions (host_linux.cpp, C++): the OS calls the loader and the C
 * runtime files make on Linux where Windows uses its own bodies (probe.c, runtime_file.c). Windows does not build
 * host_linux.cpp; its bodies stay where they are. Declarations only, for the C and the C++ side. */
#ifndef GOW3_HOST_LINUX_H
#define GOW3_HOST_LINUX_H
#ifndef _WIN32
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* What the signal handlers need from the loader: where the guest image is and whether the GPU library tracks guest
 * pages. Pointers to the loader's own variables, read when a signal arrives. */
typedef struct {
    unsigned char *const *image;
    const int *gpu_enabled;
} HostLinuxGuest;

/* The fault, thread-dump and watchdog handlers (the Linux counterpart of the Windows vectored exception handler):
 * SIGSEGV, SIGBUS, SIGILL, SIGFPE and SIGTRAP; SIGUSR2 dumps the receiving thread's frames; SIGALRM after
 * timeout_seconds (0: no watchdog, as on Windows) dumps every thread and ends the process. */
void host_linux_install_signals(const HostLinuxGuest *guest, unsigned timeout_seconds);

/* GOW3_EXEC_WATCH / GOW3_EXEC_WATCH_FILE (diagnostics, as probe.c's Windows exec watch): hardware breakpoints on every
 * thread through perf events, hits logged by the SIGTRAP handler. Called once the guest image is loaded, before guest
 * code starts; does nothing without either variable. */
void host_linux_start_exec_watch(void);

/* The in-game restart (settings menu): runs GOW3_RESTART_COMMAND through /bin/sh in place of this process. */
void host_linux_restart(void) __attribute__((noreturn));

/* bytes of fresh memory (prot: PROT_* bits) in the free space between lo and hi, the lowest address first, 64 KiB
 * aligned as on Windows; NULL when nothing fits. For stubs that must be within a relative jump of the image. */
unsigned char *host_linux_alloc_between(uintptr_t lo, uintptr_t hi, size_t bytes, int prot);

/* path is a host path whose first fixed_length bytes (a game folder) exist as given. Linux file systems keep case
 * and the PS4 (like Windows) does not: each later component that does not exist as written is looked up in its
 * folder without ASCII case, and the name found there replaces it. path is left as it is when nothing matches.
 * Returns 1 when it changed path. */
int host_linux_fold_case(char *path, size_t fixed_length);

#ifdef __APPLE__
/* macOS (host_macos.cpp): makes a heap in [8 GiB, 32 GiB) the default malloc zone, so host objects handed to the guest
 * fit its 40-bit pointers as on Linux and Windows. 1 when it is in place. Called first thing in main. */
int host_macos_low_heap(void);
/* (host_macos.cpp) how many frees that heap passed on to the zone that owns the block (memory the system's zones gave
 * out before the heap became the default zone) */
uint64_t host_macos_foreign_frees(void);
/* (runtime_memory.cpp) the first mapping that overlaps [lo, hi), as "0x...-0x... (tag N)" in text, or "nothing found"; for
 * the messages when a range the runtime reserves is taken already (under Rosetta 2 something sits in both). */
void host_macos_first_mapping(uintptr_t lo, uintptr_t hi, char *text, size_t size);
/* (runtime_memory.cpp) where that first mapping ends; 0 when nothing overlaps [lo, hi) */
uintptr_t host_macos_mapping_end(uintptr_t lo, uintptr_t hi);
/* (host_macos.cpp) Apple silicon: Rosetta 2 runs AVX (macOS 15 and newer) but names it in CPUID only to a process
 * started with ROSETTA_ADVERTISE_AVX=1, and the games need AVX (cpu_check.cpp). Under Rosetta without that variable the
 * runtime starts itself again with it (execv: the same process id, arguments and files); elsewhere nothing happens.
 * Called first thing in main. */
void host_macos_rosetta_avx(char **argv);
/* (host_linux_shared.cpp) a lock taken with a deadline where macOS has no timed form: attempt(lock) (a try-lock: 0,
 * EBUSY or an error) is repeated until it is not EBUSY or the CLOCK_REALTIME deadline has passed (ETIMEDOUT). */
struct timespec;
int host_macos_timed(int (*attempt)(void *), void *lock, const struct timespec *deadline);
/* the Linux names macOS spells another way */
#ifndef PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP PTHREAD_RECURSIVE_MUTEX_INITIALIZER
#endif
#endif

/* In host_linux_shared.cpp, which the runtime's tests link (as they link compat_win.cpp on Windows) without the signal
 * handlers of host_linux.cpp: */
/* The CPU's time stamp counter frequency in Hz, measured across a 100 ms sleep (GOW3_NATIVE_TSC, runtime_kernel.c). */
uint64_t host_linux_tsc_hz(void);
/* Deletes path and everything below it (symbolic links themselves, not what they point to); 0 when it is gone or was
 * never there, -1 when something could not be deleted. The Windows body is in compat_win.cpp. */
int compat_remove_tree(const char *path);

#ifdef __cplusplus
}
#endif
#endif
#endif
