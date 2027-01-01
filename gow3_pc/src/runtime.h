#ifndef GOW3_RUNTIME_H
#define GOW3_RUNTIME_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#ifdef _WIN32
#include "compat_win.h"
/* No signals on Windows: the exception handler resumes the thread in gow3_longjmp
 * (gpu/shim/gow3_toggles.h uses the same buffer type). */
typedef gow3_jmp_buf sigjmp_buf;
#define sigsetjmp(buffer, save) gow3_setjmp(buffer)
#else
#include <setjmp.h>
#include "host_linux.h"
#endif
/* The runtime's functions keep C names, as when part of it was C: its files and the GPU library declare them so. */
#ifdef __cplusplus
extern "C" {
#endif
/* Recovery point for speculative guest memory reads on this thread (probe.c fault handler). */
extern __thread sigjmp_buf *runtime_fault_recover;
/* Restarts the game (in-game settings menu, render resolution change). */
void runtime_restart(void);
#define ABI __attribute__((sysv_abi))
typedef void (ABI *GuestCallback)(void);
void runtime_start(uint64_t capabilities);
uintptr_t runtime_resolve(const char *name, int is_data);
void runtime_report(void);
void runtime_finalize(void *dso);
uintptr_t runtime_mutex_resolve(const char *name);
uintptr_t runtime_fiber_resolve(const char *name);
void **runtime_thread_fiber_slot(void);
uint64_t *runtime_thread_guest_tcb(void);
void runtime_mutex_report(void);
uintptr_t runtime_memory_resolve(const char *name);
void runtime_memory_report(void);
int runtime_memory_is_mapped(uintptr_t address, uint64_t size);
/* gow3 5 Nov 2026: from the fault handler: a fault inside a partial remap in progress (or just
 * ended) waits for it; 1: retry the access. */
int runtime_memory_wait_carve(uintptr_t address);
const char *runtime_import_name(const char *name);
uintptr_t runtime_rwlock_resolve(const char *name);
void runtime_rwlock_report(void);
void runtime_set_libc_tls(const void *data, uint64_t filesz, uint64_t memsz);
void runtime_set_module_tls(uint64_t module, const void *data, uint64_t filesz, uint64_t memsz);
void runtime_set_procparam(void *param);
void **runtime_application_heap_api(void);
uintptr_t runtime_thread_resolve(const char *name);
void runtime_thread_report(void);
void runtime_set_main_tls(const void *data, uint64_t filesz, uint64_t memsz, uint64_t align);
void runtime_thread_attach_main(void);
int32_t *runtime_errno(void);
uintptr_t runtime_sema_resolve(const char *name);
void runtime_sema_report(void);
unsigned runtime_sema_waiters(uint32_t id);
uintptr_t runtime_time_resolve(const char *name);
void runtime_content_configure(const uint32_t values[5]);
uintptr_t runtime_content_resolve(const char *name);
void runtime_content_report(void);
/* One entry of a module's export table (PS4 name -> host function); in C++ files any function's address (declared
 * outside the C-name block: a type needs no C name, and C++ does not allow its template constructor in there). */
#ifdef __cplusplus
}
#endif
typedef struct RuntimeExport {
    const char *name;
    void *function;
#ifdef __cplusplus
    template <class F> RuntimeExport(const char *n, F *f) : name(n), function(reinterpret_cast<void *>(f)) {}
#endif
} RuntimeExport;
#ifdef __cplusplus
extern "C" {
#endif
#define RUNTIME_LOOKUP(table, nid) runtime_lookup(table, sizeof(table)/sizeof(*(table)), nid)
const char *runtime_symbol(const char *nid);
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *nid);
uintptr_t runtime_kernel_resolve(const char *name);
uintptr_t runtime_file_resolve(const char *name);
uintptr_t runtime_services_resolve(const char *name);
void runtime_file_report(void);
void runtime_file_configure(const char *app0, const char *user);
int runtime_file_mount(const char *guest, const char *host);
void runtime_file_mount_server_films(const char *user);   /* U3 Cinema films per server (UNCHARTED_U3MP_SERVER) */
void runtime_file_unmount(const char *guest);
int runtime_file_translate(const char *guest, char *out, size_t size);
int64_t runtime_file_size(const char *guest);
int runtime_file_add_overlay(const char *root);
int64_t runtime_file_open(const char *path, int flags, int mode);
int64_t runtime_file_close(int fd);
int64_t runtime_file_read(int fd, void *buffer, uint64_t size);
int64_t runtime_file_pread(int fd, void *buffer, uint64_t size, int64_t offset);
int64_t runtime_file_write(int fd, const void *buffer, uint64_t size);
int64_t runtime_file_lseek(int fd, int64_t offset, int whence);
int64_t runtime_file_stat(const char *path, void *guest_stat);
int64_t runtime_file_fstat(int fd, void *guest_stat);
int64_t runtime_file_getdents(int fd, char *buffer, uint64_t size, int64_t *base);
void runtime_thread_keys_cleanup(void);
/* Guest-visible errno values are FreeBSD's. */
int32_t runtime_guest_errno(int host_errno);
void *runtime_low_map(size_t size, int prot);
/* Windows: reserves the PS4 user address range as a placeholder (no-op elsewhere). */
void runtime_memory_reserve(void);
/* After the image is linked: when the system holds the start of the PS4 range (Apple silicon's GPU carve-out), the
 * games' memory areas (Uncharted 2 and 3: one base the areas take in turn, 0x1000000000 on PS4) start above it.
 * Nothing happens elsewhere. 1 when it moved them. */
int runtime_memory_fit_areas(unsigned char *image, uint64_t size);
uintptr_t runtime_ajm_resolve(const char *name);
void runtime_ajm_report(void);
/* AjmDecMp3ParseFrame (guest layout). */
typedef struct {
    uint64_t frame_size;
    uint32_t num_channels, samples_per_channel, bitrate, sample_rate, encoder_delay, num_frames, total_samples, ofl_type;
} Mp3Frame;
typedef struct Mp3Decoder Mp3Decoder;
int runtime_mp3_parse(const unsigned char *data, uint32_t size, int parse_ofl, int layer3_only, Mp3Frame *frame);
Mp3Decoder *runtime_mp3_open(void);
void runtime_mp3_close(Mp3Decoder *decoder);
void runtime_mp3_reset(Mp3Decoder *decoder);
int runtime_mp3_decode(Mp3Decoder *decoder, const unsigned char *data, int size, float *pcm, int max_samples, int *channels);
uintptr_t runtime_videodec_resolve(const char *name);
uintptr_t runtime_videodec2_resolve(const char *name);
uintptr_t runtime_audio_resolve(const char *name);
void runtime_audio_report(void);
uintptr_t runtime_pad_resolve(const char *name);
void runtime_pad_report(void);
uintptr_t runtime_rtc_resolve(const char *name);
/* The Last of Us Remastered (UNCHARTED_GAME=tlou, set by the launcher). Whatever only that game needs asks this first,
 * so that the Uncharted games run exactly as without it. */
int runtime_is_tlou(void);
void runtime_direct_size_told(uint32_t megabytes); /* the size sceKernelGetDirectMemorySize returns, set before the game starts */
void runtime_tlou_install(unsigned char *image, uint64_t size);
const char *runtime_tlou_symbol(const char *nid); /* names of the functions only it imports, */
uintptr_t runtime_tlou_resolve(const char *name); /* and those functions; 0 in another game */
void runtime_tlou_online_install(const unsigned char *image, uint64_t size);
uintptr_t runtime_tlou_online_resolve(const char *name); /* its network calls once signed in to RPCN; asked first */
uintptr_t runtime_tlou_voice_resolve(const char *name);  /* the voice library its voice chat uses, in the same case */
/* The game's own segments (address, size, ELF flags), for the functions that describe loaded modules. */
void runtime_set_main_segments(const uint64_t (*segments)[3], uint32_t count);
const char *runtime_file_user_dir(void);
/* Recomp Achievements (runtime_achievements.cpp): with RL_SESSION set (RecompLauncher), the trophies go to the launcher
 * as achievements. start: connect once (from the first trophy context); trophy: a newly earned trophy of list 1-3;
 * quiet: 1 when the launcher shows the toast, so the runtime shows no popup of its own. */
void runtime_achievements_start(void);
void runtime_achievements_trophy(int list, int id);
int runtime_achievements_quiet(void);
void runtime_trophies_unlock_all(void); /* runtime_services.cpp: every trophy of the running game */
int32_t runtime_file_available_space_kb(const char *guest,uint64_t *kb);
void runtime_savedata_configure(const char *title);
uintptr_t runtime_savedata_resolve(const char *name);
void runtime_savedata_report(void);
/* OrbisSaveDataParam (1328 bytes) of a save directory of the current title. */
#define RUNTIME_SAVE_PARAM_SIZE 1328
int runtime_savedata_param(int32_t user, const char *dir, void *param);
int runtime_savedata_icon(int32_t user, const char *dir, char *out, size_t size);
/* gow3 24 Oct 2026 (GitHub #66, save profiles): the PS4 user the games play as. Their saves live
 * in <user>/savedata/<user id>/, so each launcher save profile is a user of its own
 * (GOW3_USER_ID, 1-16; default 1, the folder every earlier version used). */
inline int32_t runtime_user_id(void) {
    static const int32_t id=[] {
        const char *v=getenv("GOW3_USER_ID");
        const int n=v ? atoi(v) : 1;
        return n>=1 && n<=16 ? n : 1;
    }();
    return id;
}
/* Save list delete: moves the save aside into savedata-deleted (not erased); 0 on success. */
int runtime_savedata_trash(int32_t user, const char *dir_name);
void runtime_thread_attach_host(const char *name);
#ifdef __cplusplus
}
#endif
#endif
