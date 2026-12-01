// uncharted_toast.h - short notifications at the top right of the game window (for example "<friend> is online"), for
// Uncharted 2 and Uncharted 3 multiplayer.
//
// uncharted_toast(text) may be called from any thread: the text is copied (cut to UNCHARTED_TOAST_MAX_BYTES at a
// UTF-8 boundary, line breaks become spaces) and queued; the in-game overlay (gpu/shim/gow3_overlay.cpp) shows each
// one for about 5 s, fading out at the end, newest on top, at most three at once (later ones wait for a free place).
//
// Callers:
//   - the runtime's own code (src/u2mp/, ...): include this header and call uncharted_toast directly;
//   - the Uncharted 3 helper (guest code, System V calls): the host table's `toast` member (uncharted_host.h);
//   - anything that looks the runtime up by name: the executable exports uncharted_toast (a dllexport on Windows; on
//     Linux a default-visibility symbol the link's -rdynamic puts in the dynamic symbol table; on macOS an
//     executable's symbols are visible to dlsym without a flag), as uncharted_u3_voice (u3voice/u3voice.h).
// Implementation: gpu/shim/gow3_toast.cpp. Test at start: UNCHARTED_TOAST_TEST=1 (README.md).
#ifndef UNCHARTED_TOAST_H
#define UNCHARTED_TOAST_H

#ifdef _WIN32
#define UNCHARTED_TOAST_EXPORT __declspec(dllexport)
#else
#define UNCHARTED_TOAST_EXPORT __attribute__((visibility("default")))
#endif

#define UNCHARTED_TOAST_MAX_BYTES 160

#ifdef __cplusplus
extern "C" {
#endif
UNCHARTED_TOAST_EXPORT void uncharted_toast(const char *utf8_text);
#ifdef __cplusplus
}
#endif

#endif
