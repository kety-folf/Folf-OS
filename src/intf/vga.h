#pragma once

#include <stdint.h>

// A second screen for games. It uses other parts of the video memory than the
// normal one in print.c, which stays complete and can even change meanwhile.
// Games also get their own characters, all 16 colors as background, and
// characters that are 8 pixels wide without a gap between them.
#define VGA_WIDTH 80
#define VGA_HEIGHT 25
#define VGA_CHARACTER_SIZE 16 // one byte for each row, left pixel first

void vga_start_game();
void vga_end_game(); // does nothing if there is none, and is safe in a crash

// Each cell is a character and its colors: character | text << 8 | background << 12
void vga_show(const uint16_t cells[VGA_WIDTH * VGA_HEIGHT]);
void vga_set_character(uint8_t character, const uint8_t rows[VGA_CHARACTER_SIZE]);

// Get the normal characters, for drawing them in graphics mode. Call in text mode.
void vga_read_font();
const uint8_t (*vga_font())[VGA_CHARACTER_SIZE];
