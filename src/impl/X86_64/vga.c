#include "vga.h"
#include "bios.h"
#include "port.h"
#include "print.h"
#include "string.h"

#include <stddef.h>

#define MISC_READ 0x3CC
#define MISC_WRITE 0x3C2
#define MISC_CLOCK (3 << 2)
#define ATTRIBUTE 0x3C0 // the number and then the value, both to this port
#define ATTRIBUTE_READ 0x3C1
#define ATTRIBUTE_RESET 0x3DA // reading this makes the next write a number
#define ATTRIBUTE_SCREEN_ON 0x20
#define SEQUENCER 0x3C4
#define GRAPHICS 0x3CE
#define CRT 0x3D4

// Sequencer
#define SEQ_RESET 0
#define SEQ_CLOCK 1
#define SEQ_PLANES 2
#define SEQ_FONT 3
#define SEQ_MEMORY 4
// Attributes
#define ATTRIBUTE_MODE 0x10
#define ATTRIBUTE_SHIFT 0x13
#define MODE_BLINK (1 << 3)

// Text pages are 4 KB. The normal screen is page 0; games switch between these,
// so that nobody sees a half finished picture.
#define TEXT_MEMORY 0xB8000ull
#define PAGE_SIZE 0x1000
#define FIRST_GAME_PAGE 1

// Fonts are in plane 2, which is only visible here while it is being changed.
// Each character has room for 32 rows.
#define FONT_MEMORY 0xA0000ull
#define GAME_FONT 0x4000 // the second of 8 fonts
#define SELECT_GAME_FONT 5
#define FONT_ROWS 32

// Ask the BIOS where its characters of 8 x 16 pixels are
#define BIOS_FIND_FONT 0x1130
#define BIOS_FONT_16 (6 << 8)

static bool is_started = false;
static int page;

// Used instead of the video card while the desktop runs
static bool is_in_memory = false;
static uint16_t normal_cells[VGA_WIDTH * VGA_HEIGHT];
static uint16_t game_cells[VGA_WIDTH * VGA_HEIGHT];
static uint8_t normal_font[256][VGA_CHARACTER_SIZE];
static uint8_t game_font[256][VGA_CHARACTER_SIZE];
static uint32_t font_version = 0;

// The normal settings
static uint8_t old_misc;
static uint8_t old_clock;
static uint8_t old_mode;
static uint8_t old_shift;

static void write_register(uint16_t port, uint8_t number, uint8_t value) {
    port_write(port, number);
    port_write(port + 1, value);
}

static uint8_t read_register(uint16_t port, uint8_t number) {
    port_write(port, number);
    return port_read(port + 1);
}

static void write_attribute(uint8_t number, uint8_t value) {
    port_read(ATTRIBUTE_RESET);
    port_write(ATTRIBUTE, number | ATTRIBUTE_SCREEN_ON);
    port_write(ATTRIBUTE, value);
}

static uint8_t read_attribute(uint8_t number) {
    port_read(ATTRIBUTE_RESET);
    port_write(ATTRIBUTE, number | ATTRIBUTE_SCREEN_ON);
    uint8_t value = port_read(ATTRIBUTE_READ);
    port_read(ATTRIBUTE_RESET);
    return value;
}

static void set_width(uint8_t misc, uint8_t clock) {
    write_register(SEQUENCER, SEQ_RESET, 1); // stop while the clock changes
    port_write(MISC_WRITE, misc);
    write_register(SEQUENCER, SEQ_CLOCK, clock);
    write_register(SEQUENCER, SEQ_RESET, 3);
}

static void set_page(int number) {
    // the lower half of the address is always 0
    write_register(CRT, 0x0D, 0);
    write_register(CRT, 0x0C, number * (PAGE_SIZE / 2) >> 8);
}

static void open_fonts() {
    write_register(SEQUENCER, SEQ_PLANES, 1 << 2);
    write_register(SEQUENCER, SEQ_MEMORY, 6); // one byte after the other
    write_register(GRAPHICS, 4, 2); // read plane 2
    write_register(GRAPHICS, 5, 0);
    write_register(GRAPHICS, 6, 4); // at FONT_MEMORY
}

static void close_fonts() {
    write_register(SEQUENCER, SEQ_PLANES, 3);
    write_register(SEQUENCER, SEQ_MEMORY, 2); // characters and colors take turns
    write_register(GRAPHICS, 4, 0);
    write_register(GRAPHICS, 5, 0x10);
    write_register(GRAPHICS, 6, 0xE); // at TEXT_MEMORY
}

void vga_start_game() {
    volatile uint8_t* fonts = (volatile uint8_t*) FONT_MEMORY;

    if (is_in_memory) {
        memcpy(game_font, normal_font, sizeof(game_font));
        memset(game_cells, 0, sizeof(game_cells));
        font_version++;
        is_started = true;
        return;
    }

    if (!is_started) {
        old_misc = port_read(MISC_READ);
        old_clock = read_register(SEQUENCER, SEQ_CLOCK);
        old_mode = read_attribute(ATTRIBUTE_MODE);
        old_shift = read_attribute(ATTRIBUTE_SHIFT);
        is_started = true;
    }

    // start with the normal characters
    open_fonts();
    for (int i = 0; i < 256 * FONT_ROWS; i++) {
        fonts[GAME_FONT + i] = fonts[i];
    }
    close_fonts();

    page = FIRST_GAME_PAGE;
    volatile uint16_t* cells = (volatile uint16_t*) (TEXT_MEMORY + page * PAGE_SIZE);
    for (int i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++) {
        cells[i] = ' ';
    }
    set_page(page);

    set_width(old_misc & ~MISC_CLOCK, old_clock | 1); // 8 pixels instead of 9
    write_register(SEQUENCER, SEQ_FONT, SELECT_GAME_FONT);
    write_attribute(ATTRIBUTE_MODE, old_mode & ~MODE_BLINK);
    write_attribute(ATTRIBUTE_SHIFT, 0);
}

void vga_end_game() {
    if (!is_started) {
        return;
    }
    if (is_in_memory) {
        is_started = false;
        font_version++;
        return;
    }

    close_fonts(); // in case of a crash while they were open
    set_page(0);
    write_register(SEQUENCER, SEQ_FONT, 0);
    write_attribute(ATTRIBUTE_MODE, old_mode);
    write_attribute(ATTRIBUTE_SHIFT, old_shift);
    set_width(old_misc, old_clock);
    is_started = false;
}

void vga_show(const uint16_t cells[VGA_WIDTH * VGA_HEIGHT]) {
    if (is_in_memory) {
        memcpy(game_cells, cells, sizeof(game_cells));
        return;
    }

    page = page == FIRST_GAME_PAGE ? FIRST_GAME_PAGE + 1 : FIRST_GAME_PAGE;
    volatile uint16_t* memory = (volatile uint16_t*) (TEXT_MEMORY + page * PAGE_SIZE);

    for (int i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++) {
        memory[i] = cells[i];
    }
    set_page(page);
}

void vga_set_character(uint8_t character, const uint8_t rows[VGA_CHARACTER_SIZE]) {
    volatile uint8_t* font = (volatile uint8_t*) (FONT_MEMORY + GAME_FONT + character * FONT_ROWS);

    if (is_in_memory) {
        memcpy(game_font[character], rows, VGA_CHARACTER_SIZE);
        font_version++;
        return;
    }

    open_fonts();
    for (int i = 0; i < VGA_CHARACTER_SIZE; i++) {
        font[i] = rows[i];
    }
    close_fonts();
}

// The characters of the text screen are made for a gap after each, which there
// isn't in graphics mode. So prefer those of the BIOS, which have their own.
static bool read_bios_font() {
    struct BiosRegisters registers = { .eax = BIOS_FIND_FONT, .ebx = BIOS_FONT_16 };

    bios_video(&registers, NULL);
    uint64_t address = (registers.es & 0xFFFF) * 16ull + (registers.ebp & 0xFFFF);
    if (address < 0xC0000 || address + sizeof(normal_font) > 0x100000) {
        return false; // not in the BIOS
    }
    memcpy(normal_font, (const void*) address, sizeof(normal_font));

    // there must be something in an A, and nothing in a space
    static const uint8_t empty[VGA_CHARACTER_SIZE] = { 0 };
    return memcmp(normal_font['A'], empty, sizeof(empty)) != 0 && memcmp(normal_font[' '], empty, sizeof(empty)) == 0;
}

void vga_read_font(uint8_t font[256][VGA_CHARACTER_SIZE]) {
    const volatile uint8_t* fonts = (const volatile uint8_t*) FONT_MEMORY;

    if (!read_bios_font()) {
        open_fonts();
        for (int character = 0; character < 256; character++) {
            for (int i = 0; i < VGA_CHARACTER_SIZE; i++) {
                normal_font[character][i] = fonts[character * FONT_ROWS + i];
            }
        }
        close_fonts();
    }
    memcpy(font, normal_font, sizeof(normal_font));
}

void vga_use_memory(bool use) {
    is_in_memory = use;
    is_started = false;
    print_move(use ? normal_cells : NULL);
}

void vga_get_picture(struct VgaPicture* picture) {
    *picture = (struct VgaPicture) {
        .cells = is_started ? game_cells : print_get_cells(),
        .font = is_started ? game_font : normal_font,
        .font_version = font_version,
        .cursor = is_started ? -1 : print_get_cursor(),
    };
}
