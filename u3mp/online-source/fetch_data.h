// fetch_data.h - the online library's (u3_online) game-data downloads: Uncharted 3's PS3 "game data" (fetch_data.cpp: what
// PS3 1.19 writes to dev_hdd0/game/BCES01670DATA2 when it goes online) and the part of Uncharted 2's PS3 live data the
// U2 import reads (fetch_data_u2.cpp: dev_hdd0/game/NPUA80698DATA2), fetched the way the games do.
#pragma once
#include "fetch_common.h"

// argv[0] is "--fetch-game-data"; argv[1] the DNS server's IPv4, argv[2] the output folder (files go to
// <out>/USRDIR/...), argv[3] the decrypted PS3 1.19 EBOOT.elf (its seal keys). Progress lines go to `sink`.
// Returns the exit code: 0 all needed files, 1 some needed file failed, 2 bad arguments / EBOOT / DNS.
int fetch_game_data(int argc, wchar_t **argv, fetchc::Sink sink, void *ctx);

// the same for Uncharted 2: argv[0] is "--fetch-game-data-u2", argv[3] the decrypted PS3 EBOOT.elf (Game of the Year
// 1.10, NPUA80698, or the disc release's update 1.09)
int fetch_game_data_u2(int argc, wchar_t **argv, fetchc::Sink sink, void *ctx);
