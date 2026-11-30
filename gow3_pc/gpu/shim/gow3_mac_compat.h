// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 (macOS): the POSIX helper the renderer uses for thread identity that macOS's C library lacks. Force-included
// into the GPU library on macOS only (CMakeLists.txt), the counterpart of gow3_win_compat.h; src/linux_compat.h gives
// the runtime's own C++ files the same function.
#pragma once
#if defined(__APPLE__) && !defined(GOW3_HAVE_GETTID)
#define GOW3_HAVE_GETTID 1
#include <pthread.h>
#ifdef __cplusplus
extern "C++" {
#endif
// The calling thread's number: its Mach thread port, unique among the process's running threads (what the renderer
// compares to recognise its GPU thread, and what thread names in the logs carry).
static inline int gettid(void) { return (int)pthread_mach_thread_np(pthread_self()); }
#ifdef __cplusplus
}
#endif
#endif
// std::jthread and std::stop_token: Apple's C++ library does not have them yet; shadPS4's polyfill gives them (it
// uses the library's own when there is one)
#if defined(__APPLE__) && defined(__cplusplus) && __cplusplus >= 202002L   // (a C++20 header; older files use no jthread)
#include "../shadps4/common/polyfill_thread.h"
// Boost.Asio's execution headers use std::nested_exception without naming <exception>; Apple's C++23 library headers
// do not bring it along as GCC's do
#include <exception>
#endif
