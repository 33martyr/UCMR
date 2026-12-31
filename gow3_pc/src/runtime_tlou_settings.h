/* runtime_tlou_settings: the launcher's cheats, game speeds and debug mode in The Last of Us Remastered. */
#pragma once
#include <cstdint>

void runtime_tlou_settings_install(unsigned char *image, uint64_t size);
/* The pad's held buttons as the game may see them: the ones that opened a debug menu are left out. */
extern "C" uint32_t runtime_tlou_menu_buttons(uint32_t buttons);
