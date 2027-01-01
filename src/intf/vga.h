#pragma once

#include <stdbool.h>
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

// ---- For the desktop ----

// Get the normal characters. Only in text mode.
void vga_read_font(uint8_t font[256][VGA_CHARACTER_SIZE]);

// In graphics mode there is no text screen. Keep the normal one and the one for
// games in memory instead. Call before leaving text mode (after vga_read_font),
// and with false when it is back.
void vga_use_memory(bool use);

// What would be on the text screen now
struct VgaPicture {
    const uint16_t* cells;
    const uint8_t (*font)[VGA_CHARACTER_SIZE];
    uint32_t font_version; // changes with the font
    int cursor; // the number of the cell, or -1 for none
};
void vga_get_picture(struct VgaPicture* picture);
