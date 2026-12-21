// host_rt.h - controls of the host runtime (rt_host.cpp) for the unit tests: a block of "game memory" at PS3
// addresses 0x10000000.., fake game functions (OPDs), fake imports / original imports, frames.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace rt_host {

typedef uint64_t (*Fn)(const uint64_t *args, int n);

void init(uint32_t game, const char *title_id, const char *usrdir);   // once, before anything else
uint32_t galloc(uint32_t n);                 // zeroed game memory (PS3 address), never freed
uint8_t *gptr(uint32_t a);                   // = rt::ptr
uint32_t make_opd(Fn fn);                    // a fake game function: its descriptor address
void set_import(uint32_t nid, Fn fn);        // rt::import(nid, ...) calls fn
void set_orig(uint32_t nid, Fn fn);          // rt::orig(nid, ...) calls fn (default: counts and returns 0x0ddba11)
uint32_t orig_calls(uint32_t nid);
void run_frame();                            // runs the rt::on_frame functions once
size_t heap_in_use();
size_t heap_peak();
void quiet(bool q);                          // rt::log lines off / on

}  // namespace rt_host
