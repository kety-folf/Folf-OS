#pragma once

#include <stdint.h>

// The icons of files, for the desktop and the file explorer. Programs can use this too.

enum Kind {
    KIND_DRIVE,
    KIND_FOLDER,
    KIND_PICTURE,
    KIND_TEXT,
    KIND_PROGRAM,
    KIND_OTHER,
    KIND_SOUND,
};

// 16 rows of 16 letters. Each is a color: 'a' is the first. A space shows what is behind it.
extern const char* const file_icons[][16];
extern const uint32_t file_icon_colors[]; // 0xRRGGBB
